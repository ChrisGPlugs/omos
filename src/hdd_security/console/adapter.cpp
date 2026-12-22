// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk security operations' console side (adapter.hpp). The kernel exports are declared here, as libprobe does;
// libprobe confirmed each on the pinned kernel, in xemu and on a console (L12-L14).

#include "adapter.hpp"

#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <xodk.hpp>

extern "C" {
struct HddKernelString {
    uint16_t Length;
    uint16_t MaximumLength;
    char *Buffer;
};
struct HddKernelObjectAttributes {
    void *RootDirectory;
    HddKernelString *ObjectName;
    unsigned long Attributes;
};
struct HddKernelIoStatusBlock {
    long Status;
    unsigned long Information;
};
__declspec(dllimport) long __stdcall NtOpenFile(void **FileHandle, unsigned long DesiredAccess, HddKernelObjectAttributes *Attributes,
                                                HddKernelIoStatusBlock *IoStatus, unsigned long ShareAccess, unsigned long OpenOptions);
__declspec(dllimport) long __stdcall NtDeviceIoControlFile(void *FileHandle, void *Event, void *ApcRoutine, void *ApcContext,
                                                           HddKernelIoStatusBlock *IoStatus, unsigned long IoControlCode,
                                                           void *InputBuffer, unsigned long InputLength, void *OutputBuffer,
                                                           unsigned long OutputLength);
__declspec(dllimport) long __stdcall NtClose(void *Handle);
__declspec(dllimport) long __stdcall ExReadWriteRefurbInfo(void *RefurbInfo, unsigned long ValueLength, unsigned char DoWrite);
__declspec(dllimport) void __stdcall XcHMAC(unsigned char *Key, unsigned long KeyLength, unsigned char *Input,
                                            unsigned long InputLength, unsigned char *Input2, unsigned long Input2Length,
                                            unsigned char *Digest);
__declspec(dllimport) extern unsigned char XboxHDKey[16];
}

namespace omos::hdd::console {

namespace {

constexpr unsigned long IOCTL_IDE_PASS_THROUGH = 0x4D028;
constexpr unsigned long OBJ_CASE_INSENSITIVE = 0x40;
constexpr unsigned long FILE_READ_DATA = 0x0001, FILE_WRITE_DATA = 0x0002, SYNCHRONIZE = 0x00100000;
constexpr unsigned long FILE_SHARE_READ = 1, FILE_SHARE_WRITE = 2;
constexpr unsigned long FILE_SYNCHRONOUS_IO_NONALERT = 0x20;
constexpr long STATUS_IO_TIMEOUT = static_cast<long>(0xC00000B5);
constexpr long STATUS_REQUEST_ABORTED = static_cast<long>(0xC0000240);  // the drive stayed busy: the kernel reset the channel
constexpr uint8_t STATUS_ERR = 0x01, STATUS_BSY = 0x80;
constexpr uint32_t REFURB_SIGNATURE = 0x52465242;  // "RBRF"

namespace safe_save = xodk::runtime::files::safe_save;

struct AtaPassThrough {
    uint8_t features;  // on return: the error register
    uint8_t sectorCount;
    uint8_t sectorNumber;
    uint8_t cylinderLow;
    uint8_t cylinderHigh;
    uint8_t driveHead;
    uint8_t command;  // on return: the status register
    uint8_t hostSendsData;
    uint32_t dataBufferSize;
    void *dataBuffer;
};
static_assert(sizeof(AtaPassThrough) == 16);

struct RefurbInfo {
    uint32_t signature;
    uint32_t powerCycleCount;
    uint64_t firstSetTime;
};

// One command through the pass-through, its 512-byte block in or out.
Result PassThrough(uint8_t command, bool hostSendsData, uint8_t *block, uint8_t *ataError)
{
    char name[] = "\\Device\\Harddisk0\\Partition0";
    HddKernelString path = {static_cast<uint16_t>(sizeof(name) - 1), static_cast<uint16_t>(sizeof(name)), name};
    HddKernelObjectAttributes attributes = {nullptr, &path, OBJ_CASE_INSENSITIVE};
    HddKernelIoStatusBlock io = {};
    void *disk = nullptr;
    long status = NtOpenFile(&disk, FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             FILE_SYNCHRONOUS_IO_NONALERT);
    if (status < 0)
        return Result::TRANSPORT_FAILED;
    AtaPassThrough request = {};
    request.command = command;
    request.hostSendsData = hostSendsData ? 1 : 0;
    request.dataBufferSize = BLOCK_SIZE;
    request.dataBuffer = block;
    io = {};
    // The kernel uses the buffer in place: input and output are the same request.
    status = NtDeviceIoControlFile(disk, nullptr, nullptr, nullptr, &io, IOCTL_IDE_PASS_THROUGH, &request, sizeof(request), &request,
                                   sizeof(request));
    NtClose(disk);
    if (status == STATUS_IO_TIMEOUT || status == STATUS_REQUEST_ABORTED || (status >= 0 && (request.command & STATUS_BSY)))
        return Result::TIMEOUT;
    if (status < 0)
        return Result::TRANSPORT_FAILED;
    if (request.command & STATUS_ERR) {
        if (ataError != nullptr)
            *ataError = request.features;
        return Result::COMMAND_REJECTED;
    }
    return Result::OK;
}

}  // namespace

Result PassThroughDevice::Identify(IdentifyData *data)
{
    alignas(16) uint8_t buffer[BLOCK_SIZE] = {};
    uint8_t error = 0;
    Result result = PassThrough(ata::IDENTIFY_DEVICE, false, buffer, &error);
    if (result == Result::OK)
        std::memcpy(data->data(), buffer, BLOCK_SIZE);
    return result;
}

Result PassThroughDevice::SecurityCommand(uint8_t command, const Block &block, uint8_t *ataError)
{
    if (command != ata::SECURITY_SET_PASSWORD && command != ata::SECURITY_UNLOCK && command != ata::SECURITY_DISABLE_PASSWORD)
        return Result::INVALID_INPUT;  // no ERASE, no FREEZE LOCK (L3)
    alignas(16) uint8_t buffer[BLOCK_SIZE];
    std::memcpy(buffer, block.data(), BLOCK_SIZE);
    Result result = PassThrough(command, true, buffer, ataError);
    secure::Wipe(buffer, sizeof(buffer));
    return result;
}

Result KernelKeyProvider::HddKey(hdd::HddKey *key)
{
    std::memcpy(key->data(), XboxHDKey, KEY_SIZE);
    return key->IsAllZero() ? Result::KEY_UNAVAILABLE : Result::OK;
}

Result KernelCrypto::HmacSha1(std::span<const uint8_t> key, std::span<const uint8_t> first, std::span<const uint8_t> second,
                              std::span<uint8_t, PASSWORD_SIZE> digest)
{
    // XcHMAC takes non-const pointers and reads them only.
    XcHMAC(const_cast<uint8_t *>(key.data()), static_cast<unsigned long>(key.size()), const_cast<uint8_t *>(first.data()),
           static_cast<unsigned long>(first.size()), const_cast<uint8_t *>(second.data()), static_cast<unsigned long>(second.size()),
           digest.data());
    return Result::OK;
}

Result ReadPowerCycles(uint32_t *count)
{
    RefurbInfo refurb = {};
    if (ExReadWriteRefurbInfo(&refurb, sizeof(refurb), 0) < 0 || refurb.signature != REFURB_SIGNATURE)
        return Result::STORAGE_FAILED;
    *count = refurb.powerCycleCount;
    return Result::OK;
}

Result SavePendingCheck(const PendingCheck &check)
{
    mkdir("E:\\OMOS", 0777);  // there already, or made now; the save below says whether it worked
    std::string text = FormatPendingCheck(check);
    return safe_save::ReplaceFileContents(PENDING_CHECK_PATH, text) == safe_save::Result::SUCCESS ? Result::OK : Result::STORAGE_FAILED;
}

Result LoadPendingCheck(PendingCheck *check)
{
    std::string text;
    if (safe_save::ReadFileContents(PENDING_CHECK_PATH, &text) != safe_save::Result::SUCCESS)
        return Result::STORAGE_FAILED;
    return ParsePendingCheck(text, check);
}

Result RemovePendingCheck()
{
    struct stat status;
    if (stat(PENDING_CHECK_PATH, &status) != 0)
        return Result::OK;
    return std::remove(PENDING_CHECK_PATH) == 0 ? Result::OK : Result::STORAGE_FAILED;
}

}  // namespace omos::hdd::console
