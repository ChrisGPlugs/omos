// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The library probe (docs/libraries_plan.md, phase 1). Read only: it confirms, on the kernel it runs on, each kernel service
// the EEPROM and hard disk security libraries will use, and prints one line per check to the debug output (the serial log
// in xemu) and to the screen, then RESULT: PASSED or RESULT: FAILED.
//
// What it never does: write the EEPROM, the disk or any file; send an ATA command other than IDENTIFY DEVICE; print EEPROM
// contents, a key, the online key or a password. Keys are only tested for being all zeros.
//
// The EEPROM layout it checks against (sections, checksums, the setting indexes) is the public one (xboxdevwiki, "EEPROM"
// and "ExQueryNonVolatileSetting"); the ATA fields are from the ATA/ATAPI command set (ACS): IDENTIFY DEVICE words 10-19
// (serial), 27-46 (model), 128 (security status) and 255 (integrity word).

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <xodk.hpp>

// --- Kernel exports the probe uses (imported by name through libxodk.a; none is wrapped by XODK's public API)

extern "C" {
struct KernelString {
    uint16_t Length;
    uint16_t MaximumLength;
    char *Buffer;
};
struct KernelObjectAttributes {
    void *RootDirectory;
    KernelString *ObjectName;
    unsigned long Attributes;
};
struct KernelIoStatusBlock {
    long Status;
    unsigned long Information;
};
__declspec(dllimport) long __stdcall ExQueryNonVolatileSetting(unsigned long ValueIndex, unsigned long *Type, void *Value,
                                                               unsigned long ValueLength, unsigned long *ResultLength);
__declspec(dllimport) long __stdcall HalReadSMBusValue(unsigned char Address, unsigned char Command, unsigned char ReadWord,
                                                       unsigned long *Value);
__declspec(dllimport) long __stdcall ExReadWriteRefurbInfo(void *RefurbInfo, unsigned long ValueLength, unsigned char DoWrite);
__declspec(dllimport) void __stdcall XcHMAC(unsigned char *Key, unsigned long KeyLength, unsigned char *Input,
                                            unsigned long InputLength, unsigned char *Input2, unsigned long Input2Length,
                                            unsigned char *Digest);
__declspec(dllimport) long __stdcall NtOpenFile(void **FileHandle, unsigned long DesiredAccess, KernelObjectAttributes *Attributes,
                                                KernelIoStatusBlock *IoStatus, unsigned long ShareAccess, unsigned long OpenOptions);
__declspec(dllimport) long __stdcall NtDeviceIoControlFile(void *FileHandle, void *Event, void *ApcRoutine, void *ApcContext,
                                                           KernelIoStatusBlock *IoStatus, unsigned long IoControlCode,
                                                           void *InputBuffer, unsigned long InputLength, void *OutputBuffer,
                                                           unsigned long OutputLength);
__declspec(dllimport) long __stdcall NtClose(void *Handle);
__declspec(dllimport) extern unsigned char XboxHDKey[16];
__declspec(dllimport) extern unsigned char XboxEEPROMKey[16];
__declspec(dllimport) extern KernelString HalDiskModelNumber;
__declspec(dllimport) extern KernelString HalDiskSerialNumber;
}

namespace {

constexpr unsigned long REG_BINARY = 3;
constexpr unsigned long REG_DWORD = 4;
constexpr unsigned char EEPROM_SMBUS_ADDRESS = 0xA8;
constexpr unsigned long EEPROM_WHOLE = 0xFFFF;       // ExQueryNonVolatileSetting: all 256 bytes
constexpr unsigned long EEPROM_ENCRYPTED = 0xFFFE;   // the encrypted section, 0x00-0x2F
constexpr unsigned long IOCTL_IDE_PASS_THROUGH = 0x4D028;
constexpr unsigned long OBJ_CASE_INSENSITIVE = 0x40;
constexpr unsigned long FILE_READ_DATA = 0x0001, FILE_WRITE_DATA = 0x0002, SYNCHRONIZE = 0x00100000;
constexpr unsigned long FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2;
constexpr unsigned long FILE_SYNCHRONOUS_IO_NONALERT = 0x20;
constexpr uint8_t ATA_IDENTIFY_DEVICE = 0xEC;
constexpr uint8_t ATA_STATUS_ERR = 0x01;

bool g_failed = false;

// One line to the debug output and the screen.
void Line(const char *format, ...) __attribute__((format(printf, 1, 2)));
void Line(const char *format, ...)
{
    char text[200];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    printf("%s\n", text);
    xodk::debug::screen::Print("%s\n", text);
}

void Check(bool passed, const char *format, ...) __attribute__((format(printf, 2, 3)));
void Check(bool passed, const char *format, ...)
{
    char text[180];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (!passed)
        g_failed = true;
    Line("%s %s", passed ? "PASS" : "FAIL", text);
}

// Clears a buffer that held EEPROM contents (the compiler may not drop the stores).
void Wipe(void *buffer, size_t length)
{
    volatile uint8_t *bytes = static_cast<volatile uint8_t *>(buffer);
    for (size_t i = 0; i < length; i++)
        bytes[i] = 0;
}

bool AllZero(const volatile uint8_t *bytes, size_t length)
{
    uint8_t any = 0;
    for (size_t i = 0; i < length; i++)
        any |= bytes[i];
    return any == 0;
}

// --- EEPROM

// A section is valid when its 32-bit little-endian words, added with the carries folded back in, sum to 0xFFFFFFFF.
bool SectionValid(const uint8_t *image, unsigned offset, unsigned length)
{
    uint64_t sum = 0;
    for (unsigned i = 0; i < length; i += 4) {
        uint32_t word;
        memcpy(&word, image + offset + i, 4);
        sum += word;
    }
    while (sum >> 32)
        sum = (sum & 0xFFFFFFFF) + (sum >> 32);
    return sum == 0xFFFFFFFF;
}

bool ReadEepromOverSmbus(uint8_t *image)
{
    for (unsigned i = 0; i < 256; i++) {
        unsigned long value = 0;
        if (HalReadSMBusValue(EEPROM_SMBUS_ADDRESS, static_cast<unsigned char>(i), 0, &value) < 0)
            return false;
        image[i] = static_cast<uint8_t>(value);
    }
    return true;
}

// A setting the kernel reads by index, and where the public layout puts it in the image.
struct Setting {
    unsigned long index;
    unsigned offset;
    unsigned size;
    unsigned long type;
    const char *name;
};
constexpr Setting SETTINGS[] = {
    {0x100, 0x34, 12, REG_BINARY, "serial number"},
    {0x101, 0x40, 6, REG_BINARY, "MAC address"},
    {0x102, 0x48, 16, REG_BINARY, "online key"},
    {0x103, 0x58, 4, REG_DWORD, "video standard"},
    {0x00, 0x64, 4, REG_DWORD, "time zone bias"},
    {0x01, 0x68, 4, REG_BINARY, "time zone standard name"},
    {0x02, 0x78, 4, REG_BINARY, "time zone standard date"},
    {0x03, 0x88, 4, REG_DWORD, "time zone standard bias"},
    {0x04, 0x6C, 4, REG_BINARY, "time zone daylight name"},
    {0x05, 0x7C, 4, REG_BINARY, "time zone daylight date"},
    {0x06, 0x8C, 4, REG_DWORD, "time zone daylight bias"},
    {0x07, 0x90, 4, REG_DWORD, "language"},
    {0x08, 0x94, 4, REG_DWORD, "video flags"},
    {0x09, 0x98, 4, REG_DWORD, "audio flags"},
    {0x0A, 0x9C, 4, REG_DWORD, "parental control games"},
    {0x0B, 0xA0, 4, REG_DWORD, "parental control password"},
    {0x0C, 0xA4, 4, REG_DWORD, "parental control movies"},
    {0x0D, 0xA8, 4, REG_DWORD, "online IP address"},
    {0x0E, 0xAC, 4, REG_DWORD, "online DNS address"},
    {0x0F, 0xB0, 4, REG_DWORD, "online gateway"},
    {0x10, 0xB4, 4, REG_DWORD, "online subnet mask"},
    {0x11, 0xB8, 4, REG_DWORD, "misc flags"},
    {0x12, 0xBC, 4, REG_DWORD, "DVD region"},
};

void ProbeEeprom()
{
    Line("-- EEPROM");
    static uint8_t kernelImage[256], smbusFirst[256], smbusSecond[256];

    unsigned long type = 0, length = 0;
    long status = ExQueryNonVolatileSetting(EEPROM_WHOLE, &type, kernelImage, sizeof(kernelImage), &length);
    bool kernelRead = status >= 0 && length == 256 && type == REG_BINARY;
    Check(kernelRead, "kernel whole-image read (0xFFFF): status %08lx, %lu bytes, type %lu", static_cast<unsigned long>(status),
          length, type);

    bool firstRead = ReadEepromOverSmbus(smbusFirst);
    bool secondRead = firstRead && ReadEepromOverSmbus(smbusSecond);
    Check(firstRead && secondRead, "SMBus read of the chip (0xA8), twice");
    if (firstRead && secondRead)
        Check(memcmp(smbusFirst, smbusSecond, 256) == 0, "the two SMBus reads agree");
    if (kernelRead && firstRead)
        Check(memcmp(kernelImage, smbusFirst, 256) == 0, "the kernel's copy equals the chip");

    const uint8_t *image = firstRead ? smbusFirst : kernelImage;
    if (firstRead || kernelRead) {
        Check(!AllZero(image, 256), "the image is not all zeros");
        unsigned blank = 0;
        while (blank < 256 && image[blank] == 0xFF)
            blank++;
        Check(blank < 256, "the image is not blank (all 0xFF)");
        Check(SectionValid(image, 0x30, 0x30), "factory section checksum (0x30-0x5F)");
        Check(SectionValid(image, 0x60, 0x60), "user section checksum (0x60-0xBF)");

        uint8_t encrypted[0x30];
        type = length = 0;
        status = ExQueryNonVolatileSetting(EEPROM_ENCRYPTED, &type, encrypted, sizeof(encrypted), &length);
        Check(status >= 0 && length == 0x30 && memcmp(encrypted, image, 0x30) == 0,
              "kernel encrypted-section read (0xFFFE) equals bytes 0x00-0x2F (status %08lx)", static_cast<unsigned long>(status));
        Wipe(encrypted, sizeof(encrypted));

        int mismatched = 0, failed = 0;
        for (const Setting &setting : SETTINGS) {
            uint8_t value[16] = {};
            type = length = 0;
            status = ExQueryNonVolatileSetting(setting.index, &type, value, sizeof(value), &length);
            if (status < 0) {
                failed++;
                Line("     index %#lx (%s): status %08lx", setting.index, setting.name, static_cast<unsigned long>(status));
            } else if (length != setting.size || type != setting.type || memcmp(value, image + setting.offset, setting.size) != 0) {
                mismatched++;
                Line("     index %#lx (%s): length %lu type %lu, not at %#x", setting.index, setting.name, length, type,
                     setting.offset);
            }
            Wipe(value, sizeof(value));
        }
        Check(failed == 0 && mismatched == 0, "%d indexed settings read and found at their offsets (%d failed, %d elsewhere)",
              static_cast<int>(sizeof(SETTINGS) / sizeof(SETTINGS[0])), failed, mismatched);

        // Not secret: shown so a run can be compared with the console's dashboard.
        uint32_t language, region;
        memcpy(&language, image + 0x90, 4);
        memcpy(&region, image + 0xBC, 4);
        Line("INFO language %lu, DVD region %lu", static_cast<unsigned long>(language), static_cast<unsigned long>(region));
    }
    Wipe(kernelImage, sizeof(kernelImage));
    Wipe(smbusFirst, sizeof(smbusFirst));
    Wipe(smbusSecond, sizeof(smbusSecond));
}

// --- Keys and crypto

struct HmacCase {
    const char *name;
    uint8_t key[20];
    unsigned keyLength;
    const char *data;     // nullptr: dataByte repeated dataLength times
    uint8_t dataByte;
    unsigned dataLength;
    uint8_t digest[20];
};

// RFC 2202, HMAC-SHA1 test cases 1-3.
const HmacCase HMAC_CASES[] = {
    {"RFC 2202 case 1",
     {0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b},
     20, "Hi There", 0, 8,
     {0xb6, 0x17, 0x31, 0x86, 0x55, 0x05, 0x72, 0x64, 0xe2, 0x8b, 0xc0, 0xb6, 0xfb, 0x37, 0x8c, 0x8e, 0xf1, 0x46, 0xbe, 0x00}},
    {"RFC 2202 case 2", {'J', 'e', 'f', 'e'}, 4, "what do ya want for nothing?", 0, 28,
     {0xef, 0xfc, 0xdf, 0x6a, 0xe5, 0xeb, 0x2f, 0xa2, 0xd2, 0x74, 0x16, 0xd5, 0xf1, 0x84, 0xdf, 0x9c, 0x25, 0x9a, 0x7c, 0x79}},
    {"RFC 2202 case 3",
     {0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa},
     20, nullptr, 0xdd, 50,
     {0x12, 0x5d, 0x73, 0x42, 0xb9, 0xac, 0x11, 0xcd, 0x91, 0xa3, 0x9a, 0xf4, 0x8a, 0xa1, 0x7b, 0x4f, 0x63, 0xf1, 0x75, 0xd3}},
};

void ProbeCrypto()
{
    Line("-- Keys and XcHMAC");
    // The hard disk key the kernel decrypted at boot: zero when the EEPROM's security section did not authenticate.
    Check(!AllZero(XboxHDKey, 16), "XboxHDKey is set (not all zeros)");
    // Expected zero for a retail title (the kernel clears it before starting one); recorded, not judged.
    Line("INFO XboxEEPROMKey is %s", AllZero(XboxEEPROMKey, 16) ? "all zeros" : "set");

    for (const HmacCase &test : HMAC_CASES) {
        uint8_t data[64], key[20], digest[20] = {};
        if (test.data)
            memcpy(data, test.data, test.dataLength);
        else
            memset(data, test.dataByte, test.dataLength);
        memcpy(key, test.key, test.keyLength);
        XcHMAC(key, test.keyLength, data, test.dataLength, nullptr, 0, digest);
        bool whole = memcmp(digest, test.digest, 20) == 0;
        // The same message in two segments, as the drive password passes model and serial.
        unsigned split = test.dataLength / 3;
        memset(digest, 0, sizeof(digest));
        XcHMAC(key, test.keyLength, data, split, data + split, test.dataLength - split, digest);
        bool segments = memcmp(digest, test.digest, 20) == 0;
        Check(whole && segments, "XcHMAC %s (one segment %s, two segments %s)", test.name, whole ? "ok" : "WRONG",
              segments ? "ok" : "WRONG");
    }
}

// --- The hard disk

struct RefurbInfo {
    uint32_t signature;
    uint32_t powerCycleCount;
    uint64_t firstSetTime;
};

struct AtaPassThrough {
    uint8_t features;
    uint8_t sectorCount;
    uint8_t sectorNumber;
    uint8_t cylinderLow;
    uint8_t cylinderHigh;
    uint8_t driveHead;
    uint8_t command;  // on return: the drive's status
    uint8_t hostSendsData;
    uint32_t dataBufferSize;
    void *dataBuffer;
};
static_assert(sizeof(AtaPassThrough) == 16);

// An IDENTIFY string: words in ATA order (first character in the high byte), trailing spaces removed.
void IdentifyString(const uint16_t *words, unsigned firstWord, unsigned wordCount, char *out)
{
    unsigned n = 0;
    for (unsigned i = 0; i < wordCount; i++) {
        out[n++] = static_cast<char>(words[firstWord + i] >> 8);
        out[n++] = static_cast<char>(words[firstWord + i] & 0xFF);
    }
    while (n > 0 && out[n - 1] == ' ')
        n--;
    out[n] = '\0';
}

bool SameAsKernelString(const char *text, const KernelString &kernel)
{
    size_t length = strlen(text);
    return kernel.Buffer && kernel.Length == length && memcmp(kernel.Buffer, text, length) == 0;
}

void ProbeDisk()
{
    Line("-- Hard disk");
    RefurbInfo refurb = {};
    long status = ExReadWriteRefurbInfo(&refurb, sizeof(refurb), 0);
    Check(status >= 0, "refurb record read (status %08lx)", static_cast<unsigned long>(status));
    if (status >= 0)
        Line("INFO refurb record %s, power cycles %lu", refurb.signature == 0x52465242 ? "present" : "absent",
             static_cast<unsigned long>(refurb.powerCycleCount));

    char name[] = "\\Device\\Harddisk0\\Partition0";
    KernelString path = {static_cast<uint16_t>(strlen(name)), static_cast<uint16_t>(sizeof(name)), name};
    KernelObjectAttributes attributes = {nullptr, &path, OBJ_CASE_INSENSITIVE};
    KernelIoStatusBlock io = {};
    void *disk = nullptr;
    // The pass-through IOCTL's code asks for read and write access; IDENTIFY itself writes nothing.
    status = NtOpenFile(&disk, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        FILE_SYNCHRONOUS_IO_NONALERT);
    Check(status >= 0, "open Partition0 (status %08lx)", static_cast<unsigned long>(status));
    if (status < 0)
        return;

    alignas(16) static uint16_t identify[256];
    memset(identify, 0, sizeof(identify));
    AtaPassThrough command = {};
    command.command = ATA_IDENTIFY_DEVICE;
    command.hostSendsData = 0;
    command.dataBufferSize = sizeof(identify);
    command.dataBuffer = identify;
    io = {};
    status = NtDeviceIoControlFile(disk, nullptr, nullptr, nullptr, &io, IOCTL_IDE_PASS_THROUGH, &command, sizeof(command), &command,
                                   sizeof(command));
    NtClose(disk);
    bool ok = status >= 0 && !(command.command & ATA_STATUS_ERR);
    Check(ok, "IDENTIFY DEVICE through the pass-through (status %08lx, drive status %#x, error %#x)",
          static_cast<unsigned long>(status), command.command, command.features);
    if (!ok)
        return;

    const uint8_t *bytes = reinterpret_cast<const uint8_t *>(identify);
    if ((identify[255] & 0xFF) == 0xA5) {
        uint8_t sum = 0;
        for (unsigned i = 0; i < 512; i++)
            sum += bytes[i];
        Check(sum == 0, "IDENTIFY integrity word");
    } else {
        Line("INFO IDENTIFY has no integrity word");
    }

    char model[41], serial[21];
    IdentifyString(identify, 27, 20, model);
    IdentifyString(identify, 10, 10, serial);
    Line("INFO model \"%s\", serial \"%s\"", model, serial);
    Check(SameAsKernelString(model, HalDiskModelNumber), "model equals HalDiskModelNumber");
    Check(SameAsKernelString(serial, HalDiskSerialNumber), "serial equals HalDiskSerialNumber");

    uint16_t security = identify[128];
    Line("INFO security word %#06x: supported %d, enabled %d, locked %d, frozen %d, count expired %d, level %s", security,
         security & 1, (security >> 1) & 1, (security >> 2) & 1, (security >> 3) & 1, (security >> 4) & 1,
         (security & 0x100) ? "MAXIMUM" : "HIGH");
    // A title only runs once the kernel's boot unlock worked, so an enabled drive must read as unlocked here.
    Check(!((security & 2) && (security & 4)), "an enabled drive reads as unlocked");
}

}  // namespace

int main()
{
    const bool video = xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    Line("OMOS library probe (read only)");
    if (!video)
        printf("INFO no video mode: the report goes to the debug output only\n");
    printf("READY\n");
    ProbeEeprom();
    ProbeCrypto();
    ProbeDisk();
    Line("RESULT: %s", g_failed ? "FAILED" : "PASSED");
    Line("Press BACK to leave.");

    xodk::input::gamepad::Start(false);
    for (;;) {
        xodk::input::gamepad::ButtonEvent event;
        while (xodk::input::gamepad::NextButtonEvent(&event)) {
            if (event.pressed && event.button == xodk::input::gamepad::Button::BACK)
                xodk::title::LaunchDashboard(xodk::title::DashboardPage::MAIN);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}
