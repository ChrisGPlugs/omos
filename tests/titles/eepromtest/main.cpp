// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The EEPROM library's xemu test (docs/libraries_plan.md, phase 3). In order, each step checked before the next:
//   1. read the EEPROM (the kernel's copy and the chip twice agree, both checksums valid);
//   2. back it up to E:\OMOSTEST\EEPROM, read the backup back, and check that a second backup gets its own name;
//   3. edit user settings (the language, the DVD region, the daylight-saving switch) and write them through the kernel's
//      indexed saves; the chip, the kernel's copy and the kernel's own setting reads must show the edit;
//   4. restore an edited image (a video setting changed) with a whole-image write, after the backup Restore takes first;
//   5. restore the backup of step 2: the chip must be as it was at the start.
// Then RESULT: PASSED or RESULT: FAILED. Only setting names and results are printed, never the EEPROM's contents.
//
// It writes the EEPROM, so it runs only on xemu's drive ("QEMU HARDDISK"): xodk-run.sh gives each run a new eeprom.bin.
// On a console it writes nothing and fails.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <xodk.hpp>

#include "../../../src/eeprom/console/adapter.hpp"
#include "../../../src/eeprom/eeprom.hpp"
#include "../../../src/eeprom/service.hpp"
#include "../../../src/files/files.hpp"

extern "C" {
struct KernelString {
    uint16_t Length;
    uint16_t MaximumLength;
    char *Buffer;
};
__declspec(dllimport) extern KernelString HalDiskModelNumber;
__declspec(dllimport) long __stdcall ExQueryNonVolatileSetting(unsigned long ValueIndex, unsigned long *Type, void *Value,
                                                               unsigned long ValueLength, unsigned long *ResultLength);
}

namespace {

using namespace omos;
using eeprom::Field;
using eeprom::Image;
using secure::Result;

constexpr char FOLDER[] = "E:\\OMOSTEST\\EEPROM";
bool g_failed = false;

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

bool Check(bool passed, const char *what)
{
    if (!passed)
        g_failed = true;
    Line("%s %s", passed ? "PASS" : "FAIL", what);
    return passed;
}

bool CheckResult(Result result, const char *what)
{
    char text[160];
    std::snprintf(text, sizeof(text), "%s (%s)", what, secure::DescribeResult(result));
    return Check(result == Result::OK, text);
}

bool OnXemu()
{
    const char model[] = "QEMU";
    return HalDiskModelNumber.Buffer != nullptr && HalDiskModelNumber.Length >= sizeof(model) - 1 &&
           std::memcmp(HalDiskModelNumber.Buffer, model, sizeof(model) - 1) == 0;
}

// The kernel's own read of a DWORD setting, by index (it checks the section's checksum on the chip's image).
bool KernelSetting(Field field, uint32_t *value)
{
    unsigned long type = 0, length = 0;
    return ExQueryNonVolatileSetting(eeprom::InfoOf(field).settingIndex, &type, value, sizeof(*value), &length) >= 0 && length == 4;
}

void Run()
{
    if (!OnXemu()) {
        Check(false, "this title writes the EEPROM and runs only in xemu: nothing written");
        return;
    }
    files::Start();
    eeprom::console::KernelTransport transport;
    eeprom::console::HardDiskStorage storage;

    // 1. Read.
    Image original{};
    eeprom::Validation validation;
    if (!CheckResult(eeprom::ReadCurrent(transport, &original, &validation), "read: kernel copy and two chip reads agree, image usable"))
        return;

    // 2. Back up.
    std::string backupPath, secondPath;
    if (!CheckResult(eeprom::SaveBackup(storage, FOLDER, original, eeprom::console::MakeBackupContext("eepromtest"), &backupPath),
                     "backup saved and read back"))
        return;
    Line("INFO backup %s", backupPath.c_str());
    Check(storage.Exists(backupPath.substr(0, backupPath.size() - 4) + ".json"), "backup metadata beside it");
    Image loaded{};
    CheckResult(eeprom::LoadBackup(storage, backupPath, &loaded, &validation), "backup loads");
    Check(loaded == original, "backup equals the chip");
    CheckResult(eeprom::SaveBackup(storage, FOLDER, original, eeprom::console::MakeBackupContext("eepromtest"), &secondPath),
                "second backup saved");
    Check(!secondPath.empty() && secondPath != backupPath, "second backup has its own name");
    Check(storage.WriteNew(backupPath, original) == Result::ALREADY_EXISTS, "an existing backup is not overwritten");

    // 3. Edit user settings through the kernel's indexed saves.
    Image edited = original;
    uint32_t language = eeprom::ReadDword(original, Field::LANGUAGE) == 3 ? 4 : 3;
    uint32_t region = eeprom::ReadDword(original, Field::DVD_REGION) == 2 ? 5 : 2;
    bool daylight = (eeprom::ReadDword(original, Field::MISC_FLAGS) & eeprom::misc_flags::DISABLE_DST) != 0;
    if (!CheckResult(eeprom::SetDword(&edited, Field::LANGUAGE, language), "edit language") ||
        !CheckResult(eeprom::SetDword(&edited, Field::DVD_REGION, region), "edit DVD region") ||
        !CheckResult(eeprom::SetDaylightSaving(&edited, daylight), "edit daylight saving"))
        return;
    eeprom::Difference difference = eeprom::Compare(original, edited);
    Check(difference.fields.size() == 3 && !difference.encryptedDiffers && !difference.otherBytesDiffer, "the edit differs in three fields only");
    eeprom::WriteReport report = eeprom::ApplyEdits(transport, original, edited);
    if (!CheckResult(report.result, "edit written: chip and kernel copy equal the edited image"))
        return;
    uint32_t value = 0;
    Check(KernelSetting(Field::LANGUAGE, &value) && value == language, "kernel reads the new language");
    Check(KernelSetting(Field::DVD_REGION, &value) && value == region, "kernel reads the new DVD region");
    Check(eeprom::ApplyEdits(transport, original, edited).result == Result::VERIFY_MISMATCH, "an edit of a stale image is refused");

    // 4. Restore an edited image with a whole-image write.
    Image other = edited;
    uint32_t video = eeprom::ReadDword(edited, Field::VIDEO_FLAGS) ^ eeprom::video_flags::HDTV_720P;
    if (!CheckResult(eeprom::SetDword(&other, Field::VIDEO_FLAGS, video), "edit video settings for a restore"))
        return;
    report = eeprom::Restore(transport, storage, FOLDER, other, eeprom::console::MakeBackupContext("eepromtest"));
    if (!CheckResult(report.result, "restore of an edited image: chip and kernel copy equal it"))
        return;
    Check(!report.backupPath.empty(), "restore took a backup first");
    Check(KernelSetting(Field::VIDEO_FLAGS, &value) && value == video, "kernel reads the restored video settings");

    // 5. Restore the first backup.
    Image backup{};
    if (!CheckResult(eeprom::LoadBackup(storage, backupPath, &backup, &validation), "first backup loads"))
        return;
    report = eeprom::Restore(transport, storage, FOLDER, backup, eeprom::console::MakeBackupContext("eepromtest"));
    CheckResult(report.result, "restore of the first backup");
    Image final{};
    CheckResult(eeprom::ReadCurrent(transport, &final, &validation), "read after restore");
    Check(final == original, "the EEPROM is as it was at the start");
    Check(KernelSetting(Field::LANGUAGE, &value) && value == eeprom::ReadDword(original, Field::LANGUAGE), "kernel reads the original language");
}

}  // namespace

int main()
{
    const bool video = xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    Line("OMOS EEPROM test (writes the EEPROM: xemu only)");
    if (!video)
        printf("INFO no video mode: the report goes to the debug output only\n");
    printf("READY\n");
    Run();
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
