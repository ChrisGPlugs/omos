// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The 1 MB Aladdin driver: an Aladdin XT on its stock CPLD (Aladdin-Lattice's 1MB_LPCmod_OSSupport build) with an
// SST49LF080A LPC flash. docs/aladdin.md has every fact used here and where it comes from (the CPLD's VHDL and the
// flash's datasheet, DS20005086B). Open sources only; no PrometheOS or XeniumOS material.
//
// The CPLD's control register is I/O port 0xF70F, write only (reads return the CPLD's ID, 0x11): bits 1-0 the bank,
// bit 2 keeps the chip on, bit 5 the kill bit. It keeps its value across resets until the power goes. The driver
// therefore remembers the bank it last selected: at the manager's start that is the boot bank, where the 2BL left it.
//
// OMOS's layout:
//   0x000000-0x07DFFF  slot 2, value 0x04 (the 512 KiB bank): the manager
//   0x07E000, 0x07F000 settings copies A and B (4 KiB sectors, the flash's smallest erase unit)
//   0x080000-0x0BFFFF  slot 3, value 0x06: the user bank
//   0x0C0000-0x0FFFFF  slot 1, value 0x07: the boot bank (the power-on bank)
//   slot 0, value 0x20: the chip off (D0 released, kill set), the console's own flash until power-off
//
// The flash has no software block locks (only its TBL# and WP# pins), so every erase and program is checked after it
// ran: data the chip left unchanged is reported as PROTECTED_BY_CHIP. The hard guard allows erase and program only in
// the user bank and the two settings sectors.
#pragma once

#include <array>
#include <cstdint>

#include "../chip/chip.hpp"

namespace omos::aladdin {

using chip::Result;
using chip::Slot;

constexpr uint16_t PORT_CONTROL = 0xF70F;
constexpr uint8_t ID_1MB = 0x11, ID_2MB = 0x69;  // what 0xF70F reads on the 1 MB and the 2 MB builds
constexpr uint8_t VALUE_CONSOLE_FLASH = 0x20, VALUE_BOOT = 0x07, VALUE_MANAGER = 0x04, VALUE_USER = 0x06;
constexpr uint8_t SLOT_USER = 3;

constexpr uint32_t FLASH_SIZE = 0x100000;
constexpr uint8_t FLASH_MANUFACTURER = 0xBF, FLASH_DEVICE = 0x5B;  // SST, SST49LF080A
constexpr uint32_t SECTOR_SIZE = 0x1000, BLOCK_SIZE = 0x10000;

constexpr std::array<Slot, 3> SLOTS = {{
    {chip::SLOT_BOOT, 0x0C0000, 0x40000},
    {chip::SLOT_MANAGER, 0x000000, 0x80000},
    {SLOT_USER, 0x080000, 0x40000},
}};
constexpr uint32_t MANAGER_SPACE = 0x7E000;  // the manager's part of its bank, below the settings
constexpr uint32_t SETTINGS_SECTOR_A = 0x07E000, SETTINGS_SECTOR_B = 0x07F000, SETTINGS_SECTOR_SIZE = SECTOR_SIZE;

// OMOS's own regions (an install's scope): the manager's space (below the settings sectors) and the boot bank.
constexpr std::array<chip::Region, 2> OWNED = {{
    {"manager", 0x000000, MANAGER_SPACE},
    {"boot bank", 0x0C0000, 0x40000},
}};

// The control register's value for slot id (0-3).
[[nodiscard]] uint8_t ValueFor(uint8_t id);
// The manager's guard (WriteScope::BANKS): whether [address, address + length) may be erased or programmed: inside the
// user bank, or wholly inside one settings sector.
[[nodiscard]] bool IsWriteAllowed(uint32_t address, uint32_t length);

class Driver final : public chip::Chip {
public:
    explicit Driver(chip::Bus &bus) : Chip(bus) {}

    [[nodiscard]] const char *Name() const override { return "ALADDIN 1MB"; }
    [[nodiscard]] chip::Kind Kind() const override { return chip::Kind::ALADDIN_1MB; }
    [[nodiscard]] bool Detect() override;
    [[nodiscard]] chip::Status ReadStatus() override;
    Result SetLed(chip::Led) override { return Result::OK; }  // the Aladdin has no LED the CPLD drives
    // The control register is write-only (reads give the CPLD's ID): the write cannot be checked, so this is always OK.
    [[nodiscard]] Result SelectBank(uint8_t id) override;
    [[nodiscard]] Result HandoffToTsop() override { return SelectBank(chip::SLOT_TSOP); }
    [[nodiscard]] bool KeepsBankOverPowerCycle() const override { return false; }

    [[nodiscard]] std::span<const Slot> Slots() const override { return SLOTS; }
    [[nodiscard]] bool IsUserSlot(uint8_t id) const override { return id == SLOT_USER; }
    int ListBanks(uint8_t layout, std::array<uint8_t, 4> *slots) const override;
    [[nodiscard]] bool IsLayoutValid(uint8_t layout) const override { return layout == 0; }

    [[nodiscard]] uint32_t FlashSize() const override { return FLASH_SIZE; }
    [[nodiscard]] std::array<uint32_t, 2> SettingsSlots() const override { return {SETTINGS_SECTOR_A, SETTINGS_SECTOR_B}; }  // a sector each
    [[nodiscard]] uint32_t SettingsSlotSize() const override { return SETTINGS_SECTOR_SIZE; }
    [[nodiscard]] uint32_t ManagerAddress() const override { return 0; }
    [[nodiscard]] std::span<const chip::Region> OwnedRegions() const override { return OWNED; }
    [[nodiscard]] bool IsBankWriteAllowed(uint32_t address, uint32_t length) const override { return aladdin::IsWriteAllowed(address, length); }
    [[nodiscard]] std::span<const chip::GuardProbe> GuardProbes() const override;

    [[nodiscard]] Result Read(uint32_t address, uint8_t *out, uint32_t length) override;
    // The flash's ID (software ID mode, read in the manager's bank, where A19 is 0); the geometry is the datasheet's.
    [[nodiscard]] Result QueryChip(chip::Geometry *geometry) override;
    [[nodiscard]] Result EraseSector(uint32_t address) override;
    // Whole 64 KiB blocks are erased as blocks, the rest sector by sector.
    [[nodiscard]] Result EraseRange(uint32_t address, uint32_t length) override;
    [[nodiscard]] Result Program(uint32_t address, const uint8_t *data, uint32_t length) override;

private:
    // Selects the bank holding address, and returns the window offset of address in it and how much of the bank is left.
    uint32_t SelectFor(uint32_t address, uint32_t *left);
    void Restore();
    void Command(uint8_t command);
    [[nodiscard]] bool WaitReady(uint32_t windowOffset, uint32_t limitMilliseconds);
    [[nodiscard]] Result Erase(uint32_t address, uint32_t size, uint8_t command);

    uint8_t current_ = chip::SLOT_BOOT;  // the slot last selected (the register cannot be read back)
    uint8_t selected_ = chip::SLOT_BOOT; // the slot an operation selected meanwhile
};

}  // namespace omos::aladdin
