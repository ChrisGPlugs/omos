// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The hard disk security library's xemu test (docs/libraries_plan.md, phase 5). One step per power-on; the step to run
// is in E:\OMOSTEST\HDD\STEP.TXT, which each step writes for the next (tools/tests/xemu/test_hdd_security.py powers xemu off and on
// between them, and checks xemu's ATA security log and state file):
//   lock    the drive is not secured: Operation A has nothing to do; Operation B locks it (master and derived user
//           password, HIGH) and stops at "awaiting power cycle"; B again is refused; the pending check is saved, and
//           does not verify yet (no cold boot since).
//   unlock  after a power cycle: the drive came up locked and the kernel unlocked it, so the pending check verifies
//           (same drive, the power-cycle count went up, enabled and unlocked); Operation A then removes the password.
//   final   after another power cycle: the drive is not secured.
// Then RESULT: PASSED or RESULT: FAILED. No key or password is printed.
//
// It locks and unlocks the drive, so it runs only on xemu's drive ("QEMU HARDDISK"). On a console it sends nothing and
// fails.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <xodk.hpp>

#include "../../../src/files/files.hpp"
#include "../../../src/hdd_security/console/adapter.hpp"
#include "../../../src/hdd_security/hdd_security.hpp"
#include "../../../src/hdd_security/operations.hpp"

extern "C" {
struct TestKernelString {
    uint16_t Length;
    uint16_t MaximumLength;
    char *Buffer;
};
__declspec(dllimport) extern TestKernelString HalDiskModelNumber;
}

namespace {

using namespace omos;
using hdd::Operation;
using hdd::Stage;
using secure::Result;

namespace safe_save = xodk::runtime::files::safe_save;

constexpr char STEP_PATH[] = "E:\\OMOSTEST\\HDD\\STEP.TXT";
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

bool OnXemu()
{
    const char model[] = "QEMU";
    return HalDiskModelNumber.Buffer != nullptr && HalDiskModelNumber.Length >= sizeof(model) - 1 &&
           std::memcmp(HalDiskModelNumber.Buffer, model, sizeof(model) - 1) == 0;
}

const char *R(Result result)
{
    return secure::DescribeResult(result);
}

std::string ReadStep()
{
    std::string text;
    if (safe_save::ReadFileContents(STEP_PATH, &text) != safe_save::Result::SUCCESS)
        return "lock";
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
        text.pop_back();
    return text;
}

bool WriteStep(const char *step)
{
    mkdir("E:\\OMOSTEST", 0777);
    mkdir("E:\\OMOSTEST\\HDD", 0777);
    return safe_save::ReplaceFileContents(STEP_PATH, std::string(step) + "\n") == safe_save::Result::SUCCESS;
}

void ShowDrive(const hdd::Drive &drive)
{
    const hdd::SecurityState &s = drive.security;
    Line("INFO drive \"%s\", serial \"%s\", security word %#06x (supported %d, enabled %d, locked %d, frozen %d, expired %d, maximum %d)",
         drive.model.c_str(), drive.serial.c_str(), s.word, s.supported, s.enabled, s.locked, s.frozen, s.countExpired, s.maximum);
}

bool ReadDrive(hdd::IAtaDevice &device, hdd::Drive *drive)
{
    hdd::IdentifyData data{};
    Result sent = device.Identify(&data);
    Result parsed = sent == Result::OK ? hdd::ParseIdentify(data, drive) : sent;
    return Check(parsed == Result::OK, "IDENTIFY DEVICE (%s)", R(parsed));
}

void StepLock(hdd::IKeyProvider &keys, hdd::ICrypto &crypto, hdd::IAtaDevice &device)
{
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    ShowDrive(drive);
    if (!Check(drive.security.supported && !drive.security.enabled && !drive.security.locked, "the drive starts not secured"))
        return;

    hdd::Prepared a = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, device);
    hdd::Report report = hdd::Execute(a, keys, crypto, device);
    Check(a.result == Result::OK && a.nothingToDo && report.result == Result::OK && report.stage == Stage::DONE,
          "Operation A on a drive not secured: nothing to do (%s, %s)", R(report.result), hdd::DescribeStage(report.stage));

    hdd::Prepared b = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, device);
    if (!Check(b.result == Result::OK, "Operation B prepared (%s at %s)", R(b.result), hdd::DescribeStage(b.stage)))
        return;
    report = hdd::Execute(b, keys, crypto, device);
    if (!Check(report.result == Result::OK && report.stage == Stage::AWAITING_POWER_CYCLE, "Operation B: passwords set, verified for this session (%s, %s, error %#x)",
               R(report.result), hdd::DescribeStage(report.stage), report.ataError))
        return;
    Check(report.finalState.enabled && !report.finalState.locked && !report.finalState.maximum, "the drive is enabled, unlocked, HIGH");

    hdd::Prepared again = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, device);
    Check(again.result == Result::UNEXPECTED_STATE, "Operation B on a secured drive is refused (%s)", R(again.result));

    uint32_t cycles = 0;
    if (!Check(hdd::console::ReadPowerCycles(&cycles) == Result::OK, "power-cycle count read"))
        return;
    Line("INFO power cycles %lu", static_cast<unsigned long>(cycles));
    hdd::PendingCheck pending{drive.model, drive.serial, cycles};
    if (!Check(hdd::console::SavePendingCheck(pending) == Result::OK, "pending check saved"))
        return;
    hdd::PendingCheck loaded;
    Check(hdd::console::LoadPendingCheck(&loaded) == Result::OK && loaded.model == pending.model && loaded.serial == pending.serial &&
              loaded.powerCycles == cycles,
          "pending check reads back");
    hdd::Drive now;
    if (ReadDrive(device, &now))
        Check(hdd::VerifyAfterPowerCycle(loaded, now, cycles) == Result::NOT_VERIFIED, "not verified before a power cycle");
    Check(WriteStep("unlock"), "next step saved: unlock");
    Line("NEXT power cycle");
}

void StepUnlock(hdd::IKeyProvider &keys, hdd::ICrypto &crypto, hdd::IAtaDevice &device)
{
    hdd::PendingCheck pending;
    if (!Check(hdd::console::LoadPendingCheck(&pending) == Result::OK, "pending check found"))
        return;
    uint32_t cycles = 0;
    if (!Check(hdd::console::ReadPowerCycles(&cycles) == Result::OK, "power-cycle count read"))
        return;
    Line("INFO power cycles %lu (%lu when locked)", static_cast<unsigned long>(cycles), static_cast<unsigned long>(pending.powerCycles));
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    ShowDrive(drive);
    Result verified = hdd::VerifyAfterPowerCycle(pending, drive, cycles);
    if (!Check(verified == Result::OK, "Operation B verified after the power cycle: same drive, a cold boot, enabled and unlocked by the kernel (%s)",
               R(verified)))
        return;

    hdd::Prepared a = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, device);
    if (!Check(a.result == Result::OK && !a.nothingToDo, "Operation A prepared (%s at %s)", R(a.result), hdd::DescribeStage(a.stage)))
        return;
    hdd::Report report = hdd::Execute(a, keys, crypto, device);
    if (!Check(report.result == Result::OK && report.stage == Stage::DONE, "Operation A: password removed, verified (%s, %s, error %#x)", R(report.result),
               hdd::DescribeStage(report.stage), report.ataError))
        return;
    Check(!report.finalState.enabled && !report.finalState.locked, "the drive is not secured");
    Check(hdd::console::RemovePendingCheck() == Result::OK, "pending check removed");
    Check(WriteStep("final"), "next step saved: final");
    Line("NEXT power cycle");
}

void StepFinal(hdd::IAtaDevice &device)
{
    hdd::Drive drive;
    if (!ReadDrive(device, &drive))
        return;
    ShowDrive(drive);
    Check(drive.security.supported && !drive.security.enabled && !drive.security.locked, "after the power cycle the drive is still not secured");
    hdd::PendingCheck pending;
    Check(hdd::console::LoadPendingCheck(&pending) == Result::STORAGE_FAILED, "no pending check left");
    Check(std::remove(STEP_PATH) == 0, "step file removed");
    Line("NEXT done");
}

void Run()
{
    if (!OnXemu()) {
        Check(false, "this title locks and unlocks the drive and runs only in xemu: nothing sent");
        return;
    }
    files::Start();
    hdd::console::KernelKeyProvider keys;
    hdd::console::KernelCrypto crypto;
    hdd::console::PassThroughDevice device;
    std::string step = ReadStep();
    Line("STEP %s", step.c_str());
    if (step == "lock")
        StepLock(keys, crypto, device);
    else if (step == "unlock")
        StepUnlock(keys, crypto, device);
    else if (step == "final")
        StepFinal(device);
    else
        Check(false, "unknown step \"%s\"", step.c_str());
}

}  // namespace

int main()
{
    const bool video = xodk::graphics::video::SetMode(640, 480, 32, xodk::graphics::video::DEFAULT_REFRESH_HZ);
    Line("OMOS HDD security test (locks and unlocks the drive: xemu only)");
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
