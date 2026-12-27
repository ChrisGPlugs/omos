// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console side of the chip drivers (src/chip): port I/O, the LPC flash window mapped from physical 0xFF000000, a millisecond
// clock, and restarting the console into another bank.
#pragma once

#include <cstdint>

#include "../chip/chip.hpp"

namespace omos::console {

class ConsoleBus : public chip::Bus {
public:
    // Maps the window (MmMapIoSpace, uncached); false when the kernel would not map it.
    [[nodiscard]] bool Open();
    uint8_t In(uint16_t port) override;
    void Out(uint16_t port, uint8_t value) override;
    uint8_t Read(uint32_t windowOffset) override;
    // Interrupts off (titles run in ring 0), so no interrupt handler's port or flash access comes between a register's
    // checked reads and the write they qualify.
    void BeginExclusive() override;
    void EndExclusive() override;
    void Write(uint32_t windowOffset, uint8_t value) override;
    void ReadBlock(uint32_t windowOffset, uint8_t *out, uint32_t length) override;  // 32-bit reads where aligned
    uint32_t Milliseconds() override;

private:
    volatile uint8_t *window_ = nullptr;  // physical 0xFF000000, WINDOW_SIZE bytes
    uint32_t flags_ = 0;                  // EFLAGS at BeginExclusive
};

// How the console restarts into a bank.
enum class Restart : uint8_t {
    RESET,        // HalReturnToFirmware(HalRebootRoutine): the kernel's warm reboot (OXOS: the SMC's reset)
    POWER_CYCLE,  // the SMC's power cycle (SMBus 0x20, register 0x02, 0x40)
};

// Selects slot on the chip (slot 0: the console's own flash) and restarts the console. Returns only when the chip did not
// take the bank, or its driver had stopped: then nothing restarts and the caller says why. A chip whose bank register does
// not survive a power cycle (the Aladdin's CPLD loses it with the power) always restarts with RESET. beforeRestart (when not
// null) runs once the bank is taken, just before the restart.
[[nodiscard]] chip::Result BootSlot(chip::Chip &chip, uint8_t slot, Restart restart, void (*beforeRestart)() = nullptr);

// Turns the console off as the kernel does it: the disk is spun down first. Returns at once; the power goes a moment later.
void PowerOff();
// Restarts without selecting a bank (no chip was found).
[[noreturn]] void RestartOnly();

// Sets the kernel's clock and the clock chip: 100 ns units since 1601, UTC.
[[nodiscard]] bool SetClock(int64_t time);

}  // namespace omos::console
