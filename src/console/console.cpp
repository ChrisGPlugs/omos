// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console side of the Xenium driver (console.hpp). The kernel calls are the Xbox kernel's exports, which XODK's
// import library provides; their signatures are the kernel's public interface.

#include "console.hpp"

#include <chrono>
#include <cstdio>

extern "C" {
__declspec(dllimport) void *__stdcall MmMapIoSpace(unsigned long PhysicalAddress, unsigned long NumberOfBytes, unsigned long Protect);
__declspec(dllimport) void __stdcall HalReturnToFirmware(unsigned long Routine);
__declspec(dllimport) long __stdcall HalWriteSMBusValue(unsigned char Address, unsigned char Command, unsigned char WriteWord, unsigned long Value);
__declspec(dllimport) void __stdcall HalInitiateShutdown(void);
__declspec(dllimport) long __stdcall NtSetSystemTime(const int64_t *SystemTime, int64_t *PreviousTime);
}

namespace omos::console {

namespace {

constexpr unsigned long WINDOW_PHYSICAL = 0xFF000000;      // the LPC flash window's first megabyte
constexpr unsigned long PAGE_READWRITE = 0x04, PAGE_NOCACHE = 0x200;
constexpr unsigned long HAL_REBOOT_ROUTINE = 1;
constexpr unsigned char SMC_ADDRESS = 0x20, SMC_POWER = 0x02, SMC_POWER_CYCLE = 0x40;

}  // namespace

bool ConsoleBus::Open()
{
    window_ = static_cast<volatile uint8_t *>(MmMapIoSpace(WINDOW_PHYSICAL, chip::WINDOW_SIZE, PAGE_READWRITE | PAGE_NOCACHE));
    return window_ != nullptr;
}

uint8_t ConsoleBus::In(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void ConsoleBus::Out(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %w1" : : "a"(value), "Nd"(port));
}

void ConsoleBus::BeginExclusive()
{
    __asm__ volatile("pushfl\n\tpopl %0\n\tcli" : "=r"(flags_) : : "memory");
}

void ConsoleBus::EndExclusive()
{
    if (flags_ & 0x200)  // IF: interrupts were on before
        __asm__ volatile("sti" : : : "memory");
}

uint8_t ConsoleBus::Read(uint32_t windowOffset)
{
    return window_[windowOffset];
}

void ConsoleBus::Write(uint32_t windowOffset, uint8_t value)
{
    window_[windowOffset] = value;
}

void ConsoleBus::ReadBlock(uint32_t windowOffset, uint8_t *out, uint32_t length)
{
    uint32_t i = 0;
    for (; i < length && ((windowOffset + i) & 3) != 0; i++)
        out[i] = window_[windowOffset + i];
    for (; i + 4 <= length; i += 4) {
        uint32_t word = *reinterpret_cast<volatile const uint32_t *>(window_ + windowOffset + i);
        out[i] = static_cast<uint8_t>(word);
        out[i + 1] = static_cast<uint8_t>(word >> 8);
        out[i + 2] = static_cast<uint8_t>(word >> 16);
        out[i + 3] = static_cast<uint8_t>(word >> 24);
    }
    for (; i < length; i++)
        out[i] = window_[windowOffset + i];
}

uint32_t ConsoleBus::Milliseconds()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

chip::Result BootSlot(chip::Chip &chip, uint8_t slot, Restart restart, void (*beforeRestart)())
{
    if (!chip.KeepsBankOverPowerCycle())
        restart = Restart::RESET;
    std::printf("OMOS: boot slot %u (%s)\n", slot, restart == Restart::RESET ? "reset" : "power cycle");
    if (chip.Faulted()) {
        std::printf("OMOS: boot slot %u refused: %s\n", slot, chip::ResultName(chip::Result::FAULTED));
        return chip::Result::FAULTED;
    }
    (void)chip.SetLed(chip::Led::GREEN);
    // The window shows the bank from now on: nothing reads flash until the restart.
    chip::Result r = slot == chip::SLOT_TSOP ? chip.HandoffToTsop() : chip.SelectBank(slot);
    if (r != chip::Result::OK) {
        std::printf("OMOS: boot slot %u refused: %s\n", slot, chip::ResultName(r));
        (void)chip.SetLed(chip::Led::RED);
        return r;
    }
    if (beforeRestart != nullptr)
        beforeRestart();
    if (restart == Restart::POWER_CYCLE) {
        for (int i = 0; i < 5 && HalWriteSMBusValue(SMC_ADDRESS, SMC_POWER, 0, SMC_POWER_CYCLE) < 0; i++) {
            // Retry until the SMC takes it.
        }
    }
    HalReturnToFirmware(HAL_REBOOT_ROUTINE);
    for (;;) {
        // The console restarts.
    }
}

void PowerOff()
{
    HalInitiateShutdown();
}

void RestartOnly()
{
    HalReturnToFirmware(HAL_REBOOT_ROUTINE);
    for (;;) {
        // The console restarts.
    }
}

bool SetClock(int64_t time)
{
    return NtSetSystemTime(&time, nullptr) >= 0;
}

}  // namespace omos::console
