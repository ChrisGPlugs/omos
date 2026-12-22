// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The hard disk security library on the maintainer's console (docs/libraries_plan.md, phase 7), on a drive the maintainer
// called expendable. One step per build, chosen with OMOS_HW_STEP (make STEP=a|b|verify), so a run can do only the step
// agreed for it. A power cycle comes between the steps.
//   a       Operation A on a drive secured with this console's key (the kernel unlocked it at boot): removes its password;
//           the drive must then be not secured.
//   b       Operation B on a drive not secured: the Team Assembly master password (see src/hdd_security/hdd_security.cpp) and this console's derived user
//           password, HIGH; the drive must then be enabled and unlocked. Saves the post-power-cycle check
//           (E:\OMOS\HDDLOCK.TXT).
//   verify  after a cold boot: the kernel unlocked the drive (same drive, the power-cycle count went up, enabled and
//           unlocked), so the lock works; removes the check.
// No key or password is printed. Nothing is retried; no ERASE, no FREEZE.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>
#include <xodk.hpp>

#include "../../../src/files/files.hpp"
#include "../../../src/hdd_security/console/adapter.hpp"
#include "../../../src/hdd_security/hdd_security.hpp"
#include "../../../src/hdd_security/operations.hpp"

#if !defined(OMOS_HW_STEP) || OMOS_HW_STEP < 1 || OMOS_HW_STEP > 3
#error "build with make STEP=a, STEP=b or STEP=verify"
#endif

namespace {

using namespace omos;
using hdd::Operation;
using hdd::Stage;
using secure::Result;

constexpr const char *STEP_NAMES[] = {"", "a (unlock and disable)", "b (lock to this console)", "verify (after a cold boot)"};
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

bool Check(bool passed, const char *format, ...) __attribute__((format(printf, 2, 3)));
bool Check(bool passed, const char *format, ...)
{
    char text[180];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (!passed)
        g_failed = true;
    Line("%s %s", passed ? "PASS" : "FAIL", text);
    return passed;
}

const char *R(Result result)
{
    return secure::DescribeResult(result);
}

void ShowDrive(const hdd::Drive &drive)
{
    const hdd::SecurityState &s = drive.security;
    Line("INFO drive \"%s\", security word %#06x (supported %d, enabled %d, locked %d, frozen %d, expired %d, maximum %d)",
         drive.model.c_str(), s.word, s.supported, s.enabled, s.locked, s.frozen, s.countExpired, s.maximum);
}

bool ReadDrive(hdd::IAtaDevice &device, hdd::Drive *drive)
{
    hdd::IdentifyData data{};
    Result sent = device.Identify(&data);
    Result parsed = sent == Result::OK ? hdd::ParseIdentify(data, drive) : sent;
    if (!Check(parsed == Result::OK, "IDENTIFY DEVICE (%s)", R(parsed)))
        return false;
    ShowDrive(*drive);
    return true;
}

void ReportExecute(const hdd::Report &report)
{
    if (report.result != Result::OK && report.securityChanged)
        Line("WARNING a security command completed before the failure: the drive is not as it was (stage %s)", hdd::DescribeStage(report.stage));
}

void StepA(hdd::IKeyProvider &keys, hdd::ICrypto &crypto, hdd::IAtaDevice &device)
{
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    if (!Check(drive.security.enabled && !drive.security.locked && !drive.security.frozen && !drive.security.countExpired,
               "the drive is secured, unlocked by the kernel at boot, not frozen"))
        return;
    hdd::Prepared a = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, device);
    if (!Check(a.result == Result::OK && !a.nothingToDo, "Operation A prepared (%s at %s)", R(a.result), hdd::DescribeStage(a.stage)))
        return;
    hdd::Report report = hdd::Execute(a, keys, crypto, device);
    ReportExecute(report);
    if (!Check(report.result == Result::OK && report.stage == Stage::DONE, "Operation A: password removed, verified (%s, %s, error %#x)", R(report.result),
               hdd::DescribeStage(report.stage), report.ataError))
        return;
    Check(!report.finalState.enabled && !report.finalState.locked, "the drive is not secured");
    hdd::Drive after;
    if (ReadDrive(device, &after))
        Check(!after.security.enabled && hdd::SameDrive(drive, after), "a fresh IDENTIFY agrees: same drive, not secured");
    Line("NEXT power cycle, then step b");
}

void StepB(hdd::IKeyProvider &keys, hdd::ICrypto &crypto, hdd::IAtaDevice &device)
{
    hdd::PendingCheck old;
    if (!Check(hdd::console::LoadPendingCheck(&old) == Result::STORAGE_FAILED, "no earlier lock's check is waiting"))
        return;
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    if (!Check(drive.security.supported && !drive.security.enabled && !drive.security.locked && !drive.security.frozen,
               "the drive is not secured and not frozen (Operation A held across the power cycle)"))
        return;
    hdd::Prepared b = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, device);
    if (!Check(b.result == Result::OK, "Operation B prepared (%s at %s)", R(b.result), hdd::DescribeStage(b.stage)))
        return;
    uint32_t cycles = 0;
    if (!Check(hdd::console::ReadPowerCycles(&cycles) == Result::OK, "power-cycle count read"))
        return;
    hdd::Report report = hdd::Execute(b, keys, crypto, device);
    ReportExecute(report);
    if (!Check(report.result == Result::OK && report.stage == Stage::AWAITING_POWER_CYCLE,
               "Operation B: master and user passwords set, verified for this session (%s, %s, error %#x)", R(report.result),
               hdd::DescribeStage(report.stage), report.ataError))
        return;
    Check(report.finalState.enabled && !report.finalState.locked && !report.finalState.maximum, "the drive is enabled, unlocked, HIGH");
    Line("INFO power cycles %lu", static_cast<unsigned long>(cycles));
    hdd::PendingCheck pending{drive.model, drive.serial, cycles};
    if (!Check(hdd::console::SavePendingCheck(pending) == Result::OK, "post-power-cycle check saved (E:\\OMOS\\HDDLOCK.TXT)"))
        return;
    hdd::PendingCheck loaded;
    Check(hdd::console::LoadPendingCheck(&loaded) == Result::OK && loaded.model == pending.model && loaded.serial == pending.serial &&
              loaded.powerCycles == cycles,
          "the check reads back");
    hdd::Drive now;
    if (ReadDrive(device, &now))
        Check(hdd::VerifyAfterPowerCycle(loaded, now, cycles) == Result::NOT_VERIFIED, "not verified before a power cycle");
    Line("NEXT power cycle (pull the power), then step verify");
}

void StepVerify(hdd::IAtaDevice &device)
{
    hdd::PendingCheck pending;
    if (!Check(hdd::console::LoadPendingCheck(&pending) == Result::OK, "the lock's check found"))
        return;
    uint32_t cycles = 0;
    if (!Check(hdd::console::ReadPowerCycles(&cycles) == Result::OK, "power-cycle count read"))
        return;
    Line("INFO power cycles %lu (%lu when locked)", static_cast<unsigned long>(cycles), static_cast<unsigned long>(pending.powerCycles));
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    Result verified = hdd::VerifyAfterPowerCycle(pending, drive, cycles);
    if (!Check(verified == Result::OK, "Operation B verified: same drive, a cold boot since, enabled and unlocked by the kernel (%s)", R(verified)))
        return;
    Check(hdd::console::RemovePendingCheck() == Result::OK, "the check removed");
}

void Run()
{
    files::Start();
    hdd::console::KernelKeyProvider keys;
    hdd::console::KernelCrypto crypto;
    hdd::console::PassThroughDevice device;
    switch (OMOS_HW_STEP) {
    case 1: StepA(keys, crypto, device); break;
    case 2: StepB(keys, crypto, device); break;
    case 3: StepVerify(device); break;
    }
}

}  // namespace

int main()
{
    const bool video = xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    Line("OMOS HDD security hardware test, step: %s", STEP_NAMES[OMOS_HW_STEP]);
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
