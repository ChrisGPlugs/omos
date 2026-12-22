// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The EEPROM library on the maintainer's console (docs/libraries_plan.md, phase 7). One step per build, chosen with
// OMOS_HW_STEP (make STEP=backup|edit|restore), so a run can do only the step agreed for it:
//   backup:  reads the EEPROM and backs it up to E:\OMOS\EEPROM; reads the backup back and checks it equals the chip,
//            and records its path in E:\OMOS\EEPROMHW.TXT for the next steps. Writes no EEPROM.
//   edit:    the chip must equal that backup. Writes one user setting, the language, through the kernel's indexed save;
//            the chip, the kernel's copy and the kernel's own setting read must show it.
//   restore: restores that backup (Restore backs up the chip first), after checking that the backup is this console's
//            (only editable user fields differ); the chip must then equal the backup.
// Only setting names and results are printed (gdb and the screen), never the EEPROM's contents.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <xodk.hpp>

#include "../../../src/eeprom/console/adapter.hpp"
#include "../../../src/eeprom/eeprom.hpp"
#include "../../../src/eeprom/service.hpp"
#include "../../../src/files/files.hpp"

#if !defined(OMOS_HW_STEP) || OMOS_HW_STEP < 1 || OMOS_HW_STEP > 3
#error "build with make STEP=backup, STEP=edit or STEP=restore"
#endif

extern "C" {
__declspec(dllimport) long __stdcall ExQueryNonVolatileSetting(unsigned long ValueIndex, unsigned long *Type, void *Value,
                                                               unsigned long ValueLength, unsigned long *ResultLength);
}

namespace {

using namespace omos;
using eeprom::Field;
using eeprom::Image;
using secure::Result;

constexpr char FOLDER[] = "E:\\OMOS\\EEPROM";
constexpr char RECORD[] = "E:\\OMOS\\EEPROMHW.TXT";
constexpr const char *STEP_NAMES[] = {"", "backup", "edit", "restore"};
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

// The kernel's own read of a DWORD setting, by index.
bool KernelSetting(Field field, uint32_t *value)
{
    unsigned long type = 0, length = 0;
    return ExQueryNonVolatileSetting(eeprom::InfoOf(field).settingIndex, &type, value, sizeof(*value), &length) >= 0 && length == 4;
}

// The backup the first step made, as recorded.
bool LoadRecordedBackup(eeprom::IStorage &storage, std::string *path, Image *backup)
{
    std::vector<uint8_t> contents;
    if (!CheckResult(storage.Read(RECORD, 260, &contents), "the backup step's record read"))
        return false;
    path->assign(contents.begin(), contents.end());
    while (!path->empty() && (path->back() == '\n' || path->back() == '\r'))
        path->pop_back();
    Line("INFO backup %s", path->c_str());
    eeprom::Validation validation;
    return CheckResult(eeprom::LoadBackup(storage, *path, backup, &validation), "the backup loads and is usable");
}

void Backup(eeprom::IStorage &storage, const Image &current)
{
    if (storage.Exists(RECORD)) {
        Check(false, "a backup step already ran (E:\\OMOS\\EEPROMHW.TXT is there): nothing done");
        return;
    }
    std::string path;
    if (!CheckResult(eeprom::SaveBackup(storage, FOLDER, current, eeprom::console::MakeBackupContext("eepromhw"), &path),
                     "backup saved and read back"))
        return;
    Line("INFO backup %s", path.c_str());
    Check(storage.Exists(path.substr(0, path.size() - 4) + ".json"), "backup metadata beside it");
    Image loaded{};
    eeprom::Validation validation;
    CheckResult(eeprom::LoadBackup(storage, path, &loaded, &validation), "backup loads");
    Check(loaded == current, "backup equals the chip");
    std::string record = path + "\r\n";
    CheckResult(storage.WriteNew(RECORD, std::span(reinterpret_cast<const uint8_t *>(record.data()), record.size())),
                "backup's path recorded for the edit and restore steps");
}

void Edit(eeprom::console::KernelTransport &transport, eeprom::IStorage &storage, const Image &current)
{
    std::string path;
    Image backup{};
    if (!LoadRecordedBackup(storage, &path, &backup))
        return;
    if (!Check(backup == current, "the chip equals the backup (nothing changed since): edit allowed"))
        return;
    Image edited = current;
    uint32_t before = eeprom::ReadDword(current, Field::LANGUAGE);
    uint32_t language = before == 4 ? 1 : 4;  // French, or English when it is French
    if (!CheckResult(eeprom::SetDword(&edited, Field::LANGUAGE, language), "edit the language"))
        return;
    Line("INFO language %s -> %s", eeprom::FormatValue(current, Field::LANGUAGE).c_str(), eeprom::FormatValue(edited, Field::LANGUAGE).c_str());
    eeprom::Difference difference = eeprom::Compare(current, edited);
    if (!Check(difference.fields.size() == 1 && difference.fields[0] == Field::LANGUAGE && !difference.encryptedDiffers &&
                   !difference.otherBytesDiffer,
               "the edit differs in the language only"))
        return;
    eeprom::WriteReport report = eeprom::ApplyEdits(transport, current, edited);
    if (report.chipWritten && report.result != Result::OK)
        Line("WARNING the EEPROM may be partly written: run the restore step");
    if (!CheckResult(report.result, "edit written: the chip and the kernel's copy equal the edited image"))
        return;
    uint32_t value = 0;
    Check(KernelSetting(Field::LANGUAGE, &value) && value == language, "the kernel reads the new language");
    Image after{};
    eeprom::Validation validation;
    CheckResult(eeprom::ReadCurrent(transport, &after, &validation), "read after the edit: both checksums valid");
    Check(after == edited, "the chip equals the edited image");
}

void Restore(eeprom::console::KernelTransport &transport, eeprom::IStorage &storage, const Image &current)
{
    std::string path;
    Image backup{};
    if (!LoadRecordedBackup(storage, &path, &backup))
        return;
    eeprom::Difference difference = eeprom::Compare(current, backup);
    bool userOnly = !difference.encryptedDiffers && !difference.otherBytesDiffer;
    for (Field field : difference.fields) {
        Line("INFO differs: %s", eeprom::InfoOf(field).name);
        userOnly = userOnly && eeprom::InfoOf(field).editable;
    }
    if (!Check(userOnly, "the backup is this console's: only editable user fields differ"))
        return;
    if (!difference.Any()) {
        Line("INFO the chip already equals the backup: restored anyway, to test the whole-image write");
    }
    eeprom::WriteReport report = eeprom::Restore(transport, storage, FOLDER, backup, eeprom::console::MakeBackupContext("eepromhw"));
    if (!report.backupPath.empty())
        Line("INFO backup taken first %s", report.backupPath.c_str());
    if (report.chipWritten && report.result != Result::OK)
        Line("WARNING the EEPROM may be partly written: the backups stay on E:\\OMOS\\EEPROM");
    if (!CheckResult(report.result, "restore written: the chip and the kernel's copy equal the backup"))
        return;
    Check(!report.backupPath.empty(), "restore took a backup first");
    Image after{};
    eeprom::Validation validation;
    CheckResult(eeprom::ReadCurrent(transport, &after, &validation), "read after the restore: both checksums valid");
    Check(after == backup, "the EEPROM is as the backup");
    uint32_t value = 0;
    Check(KernelSetting(Field::LANGUAGE, &value) && value == eeprom::ReadDword(backup, Field::LANGUAGE), "the kernel reads the backup's language");
}

void Run()
{
    files::Start();
    eeprom::console::KernelTransport transport;
    eeprom::console::HardDiskStorage storage;
    Image current{};
    eeprom::Validation validation;
    if (!CheckResult(eeprom::ReadCurrent(transport, &current, &validation), "read: the kernel's copy and two chip reads agree, image usable"))
        return;
    switch (OMOS_HW_STEP) {
    case 1: Backup(storage, current); break;
    case 2: Edit(transport, storage, current); break;
    case 3: Restore(transport, storage, current); break;
    }
    secure::Wipe(current.data(), current.size());
}

}  // namespace

int main()
{
    const bool video = xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    Line("OMOS EEPROM hardware test, step: %s", STEP_NAMES[OMOS_HW_STEP]);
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
