// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The Xenium driver (genuine Xenium ICE and OpenXenium-style boards): detection, status and recovery switch, LED, bank
// selection, reading flash through a bank's window, the flash chip's ID, CFI geometry and sector protection, sector erase,
// program and verify. Every access that changes the bank goes through a checked transaction.
//
// Sources (open only): OMOS's Xenium specification v0.1 (the project's own measurements on a genuine Xenium ICE, a Black
// ICE and an OpenXenium; "spec" below), OpenXenium's VHDL (github.com/Ryzee119/OpenXenium, Firmware/openxenium.vhd: the
// registers and the bank table) and the AMD Am29LV160M / Spansion S29AL016J data sheets. No XeniumOS or PrometheOS
// material.
//
// Registers (8-bit I/O ports):
//   0xEE write: LED, bits 0-2 = red, green, blue.      0xEE read: 0x55 on a Xenium (constant).
//   0xEF write: bits 0-3 bank (bits 4-6 the SPI header lines: always written 0, as no SPI device is supported).
//   0xEF read:  bits 0-3 bank, bit 7 recovery switch (0 = switch on); bits 4-6 are not a readback of the write.
// The flash (2 MiB) is seen through the LPC window at physical 0xFF000000: the bank register forces its top address lines,
// so a bank's bytes repeat through the window. Commands use byte-mode unlock cycles at window offsets 0xAAAA and 0x5555.
//
// OpenXenium-style boards drop the first 0xEE/0xEF access after a flash access whose address ends in 0x0-0xD (it reads
// 0xFF, a write is lost); a second consecutive access works (spec 2.3). So the driver reads a register three times and
// trusts the second and third only when they agree, and writes 0xEF only straight after such reads (spec 2.4).
//
// The hard guard and policy: nothing from 0x100000 to 0x1FFFFF (the manager, the boot bank and recovery) is erased or
// programmed outside the scope that owns it; 0x1C0000-0x1FFFFF (recovery, its data, the settings sectors and the EEPROM
// backup) is never written, but for the settings sectors, one slot at a time, unless OMOS_XENIUM_SETTINGS_WRITES is 0
// (decision 50 turned them on in every build).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "../chip/chip.hpp"

#ifndef OMOS_XENIUM_SETTINGS_WRITES
#define OMOS_XENIUM_SETTINGS_WRITES 1
#endif

namespace omos::xenium {

// The chip interface's types, under the names this driver has always used.
using chip::Bus;
using chip::Geometry;
using chip::Led;
using chip::Result;
using chip::ResultName;
using chip::Sector;
using chip::Slot;
using chip::Status;

constexpr uint8_t PORT_LED = 0xEE;   // write: LED; read: the Xenium's ID
constexpr uint8_t PORT_BANK = 0xEF;  // write: bank (and the SPI header lines); read: status
constexpr uint8_t XENIUM_ID = 0x55;
constexpr uint8_t STATUS_MASK = 0x8F, STATUS_SWITCH_OFF = 0x80;  // 0xEF read: recovery switch (1 = off) and bank
constexpr uint32_t FLASH_SIZE = 0x200000;
constexpr uint32_t WINDOW_SIZE = chip::WINDOW_SIZE;  // the largest bank: the part of the LPC window the driver uses
// The ordinary flash byte read before a bank change (spec 2.4: the tested sequence), and the bytes that check a bank is
// back as it was after an operation.
constexpr uint32_t PRIME_OFFSET = 0x10002, FINGERPRINT_OFFSET = 0x10000, FINGERPRINT_SIZE = 32;

// The bank register's slots (OpenXenium's VHDL bank table, spec 2.1). 0 hands the boot to the console's own flash (TSOP)
// until the next power-off; 11-15 are not used.
constexpr uint8_t SLOT_TSOP = 0, SLOT_BOOT = 1, SLOT_MANAGER = 2, SLOT_RECOVERY = 10;
constexpr std::array<Slot, 10> SLOTS = {{
    {1, 0x180000, 0x40000},   // boot bank (power-on): OXOS FLASHBOOT=1
    {2, 0x100000, 0x80000},   // OMOS's manager title
    {3, 0x000000, 0x40000},   // user banks, 256 KiB
    {4, 0x040000, 0x40000},
    {5, 0x080000, 0x40000},
    {6, 0x0C0000, 0x40000},
    {7, 0x000000, 0x80000},   // user banks, 512 KiB
    {8, 0x080000, 0x80000},
    {9, 0x000000, 0x100000},  // the user bank of 1 MiB
    {10, 0x1C0000, 0x40000},  // recovery (the switch forces it at power-on)
}};
// The slot with this id, or nullptr.
[[nodiscard]] const Slot *FindSlot(uint8_t id);
[[nodiscard]] constexpr bool IsUserSlot(uint8_t id) { return id >= 3 && id <= 9; }

// How the settings' layout splits the user megabyte (0x000000-0x0FFFFF): each half is two 256 KiB banks or one 512 KiB
// bank, or the whole megabyte is one bank.
enum Layout : uint8_t {
    LAYOUT_LOWER_512 = 0x01,  // 0x000000-0x07FFFF is slot 7, not slots 3 and 4
    LAYOUT_UPPER_512 = 0x02,  // 0x080000-0x0FFFFF is slot 8, not slots 5 and 6
    LAYOUT_ONE_MB = 0x04,     // the whole megabyte is slot 9 (alone)
};

// The protected part of the flash, and OMOS's two settings slots inside it (settings addendum v0.2, 2): slot A the two
// 8 KiB sectors 0x1F8000 and 0x1FA000 (always erased one by one), slot B the 16 KiB top sector 0x1FC000. The sectors
// were qualified on a genuine Xenium ICE and a Black ICE; the envelope written into them is not yet (writes are off in
// release builds).
constexpr uint32_t PROTECTED_START = 0x100000, PROTECTED_END = 0x200000;
constexpr uint32_t SETTINGS_SLOT_A = 0x1F8000, SETTINGS_SLOT_B = 0x1FC000, SETTINGS_SLOT_SIZE = 0x4000;

// OMOS's own regions (an install's scope): the manager's bank and the boot bank. Never the recovery bank above them.
constexpr std::array<chip::Region, 2> OWNED = {{
    {"manager", 0x100000, 0x80000},
    {"boot bank", 0x180000, 0x40000},
}};

// The flash every tested board carries (spec 2.5): ID 01 C4, 2 MiB, top boot. Its sector map, from address 0 up: 31 of
// 64 KiB, then 32, 8, 8 and 16 KiB. The map comes from this table, never from CFI's boot flag.
constexpr uint8_t FLASH_MANUFACTURER = 0x01, FLASH_DEVICE = 0xC4;
// The sector starts whose protection status was measured (spec 2.7).
constexpr std::array<uint32_t, 11> MEASURED_SECTORS = {0x180000, 0x190000, 0x1A0000, 0x1B0000, 0x1C0000, 0x1D0000,
                                                       0x1E0000, 0x1F0000, 0x1F8000, 0x1FA000, 0x1FC000};

// The manager's guard (WriteScope::BANKS): whether [address, address + length) may be erased or programmed: inside the
// flash, and outside the protected part unless wholly inside one settings sector (which the qualification policy then
// also has to allow).
[[nodiscard]] bool IsWriteAllowed(uint32_t address, uint32_t length);

// What the first 0xEE read answered after a flash read at an address ending in 2, at detection.
enum class FirstRead : uint8_t {
    UNKNOWN,  // not detected yet, or neither pattern
    GOOD,     // 0x55 at once: as the genuine Xenium ICE
    STALE,    // 0xFF, then 0x55: the OpenXenium-style defect (spec 2.3)
};
[[nodiscard]] const char *FirstReadName(FirstRead first);

class Driver final : public chip::Chip {
public:
    explicit Driver(Bus &bus) : Chip(bus) {}

    [[nodiscard]] const char *Name() const override { return "XENIUM"; }
    [[nodiscard]] chip::Kind Kind() const override { return chip::Kind::XENIUM; }
    // 0xEE reads 0x55 twice in a row after a priming read (a first 0xFF is the stale-nibble defect, not "no chip").
    [[nodiscard]] bool Detect() override;
    [[nodiscard]] Status ReadStatus() override;
    Result SetLed(Led colour) override;
    // Selects slot id (1-10), checked by reading it back.
    [[nodiscard]] Result SelectBank(uint8_t id) override;
    // Bank 0, checked as far as the board still answers. Not qualified on hardware (spec 2.1, 4.1).
    [[nodiscard]] Result HandoffToTsop() override;
    [[nodiscard]] bool Faulted() const override { return faulted_; }

    [[nodiscard]] std::span<const Slot> Slots() const override { return SLOTS; }
    [[nodiscard]] bool IsUserSlot(uint8_t id) const override { return xenium::IsUserSlot(id); }
    int ListBanks(uint8_t layout, std::array<uint8_t, 4> *slots) const override;
    [[nodiscard]] bool IsLayoutValid(uint8_t layout) const override;

    [[nodiscard]] uint32_t FlashSize() const override { return FLASH_SIZE; }
    [[nodiscard]] std::array<uint32_t, 2> SettingsSlots() const override { return {SETTINGS_SLOT_A, SETTINGS_SLOT_B}; }
    [[nodiscard]] uint32_t SettingsSlotSize() const override { return SETTINGS_SLOT_SIZE; }
    [[nodiscard]] bool SettingsEnvelope() const override { return true; }
    [[nodiscard]] bool SettingsWritable() const override { return settingsWrites_; }
    [[nodiscard]] uint32_t ManagerAddress() const override { return 0x100000; }
    [[nodiscard]] std::span<const chip::Region> OwnedRegions() const override { return OWNED; }
    [[nodiscard]] bool IsBankWriteAllowed(uint32_t address, uint32_t length) const override { return xenium::IsWriteAllowed(address, length); }
    [[nodiscard]] std::span<const chip::GuardProbe> GuardProbes() const override;

    [[nodiscard]] Result Read(uint32_t address, uint8_t *out, uint32_t length) override;
    // The chip's ID (read twice) and its sector map (the known table, checked against CFI). NO_CFI: the ID is known but the
    // flash gave no CFI (reads only); BAD_GEOMETRY: CFI contradicts the ID; UNKNOWN_FLASH: another flash (reads only).
    [[nodiscard]] Result QueryChip(Geometry *geometry) override;
    [[nodiscard]] Result EraseSector(uint32_t address) override;
    [[nodiscard]] Result EraseRange(uint32_t address, uint32_t length) override;
    // Programs bytes that need only 1 -> 0 changes (bytes already right are skipped); refused whole, before any write, when
    // one would need a 0 -> 1 change.
    [[nodiscard]] Result Program(uint32_t address, const uint8_t *data, uint32_t length) override;

    // The flash's own protection status of the sector starting at sectorStart (autoselect, sector + 4): 0 unprotected,
    // 1 protected. Only what the flash reports: never a permission to write (spec 2.7).
    [[nodiscard]] Result QueryProtection(uint32_t sectorStart, uint8_t *status);
    [[nodiscard]] FirstRead FirstReadPattern() const { return firstRead_; }
    // CFI fields 00h-4Fh as the last QueryChip read them (10h-4Fh; zeros before a query), for reports.
    [[nodiscard]] const std::array<uint8_t, 0x50> &RawCfi() const { return rawCfi_; }
    // Whether the candidate settings sectors may be written (OMOS_XENIUM_SETTINGS_WRITES; the host tests switch it).
    void SetSettingsWrites(bool on) { settingsWrites_ = on; }
    [[nodiscard]] bool SettingsWrites() const { return settingsWrites_; }

private:
    struct Triple {
        uint8_t first, second, third;
    };
    // An operation on another bank: the bank it started on and a fingerprint of that bank, put back and checked by Finish.
    struct Transaction {
        uint8_t original = 0;
        uint8_t current = 0;
        bool fingerprintValid = false;
        uint32_t fingerprintAddress = 0;  // flash address of the fingerprint's first byte
        std::array<uint8_t, FINGERPRINT_SIZE> fingerprint{};
    };

    // The slot whose window reaches address, and the window offset of address in it.
    static const Slot &WindowFor(uint32_t address);
    Triple In3(uint16_t port);
    // Stable 0xEE and 0xEF (inside an exclusive run): the bank (1-10) with the switch off, or why not.
    [[nodiscard]] Result ReadState(uint8_t *bank, uint8_t *raw);
    // The guarded bank change (spec 2.4): from must be the bank the register holds.
    [[nodiscard]] Result Switch(uint8_t from, uint8_t to);
    [[nodiscard]] Result Begin(Transaction *t);
    [[nodiscard]] Result Enter(Transaction *t, uint8_t bank);
    // Puts the original bank back and checks it; returns op unless that fails (RESTORE_FAILED, and the driver stops).
    [[nodiscard]] Result Finish(Transaction *t, Result op);
    // Marks the fingerprint stale when [address, address + length) covers it (the operation wrote the original bank).
    static void NoteWrite(Transaction *t, uint32_t address, uint32_t length);
    Result Fault(Result why);
    // Back to reading data after a command: F0, then the baseline bytes must read as before (twice).
    [[nodiscard]] Result ExitToArray(uint32_t offset, const uint8_t *baseline, uint32_t length);
    // After a program or erase: reads a and b twice each; equal pairs mean the flash is not toggling status bits.
    [[nodiscard]] bool ArrayStable(uint32_t a, uint32_t b);
    void Unlock(uint8_t command);
    [[nodiscard]] Result WaitProgrammed(uint32_t windowOffset, uint8_t value);
    [[nodiscard]] Result WaitErased(uint32_t windowOffset);
    // The known map and CFI (fields 10h-4Fh) are both good: writes may use the map.
    [[nodiscard]] Result EnsureWritableGeometry();
    [[nodiscard]] Result CheckPolicy(uint32_t address, uint32_t length) const;
    [[nodiscard]] Result CheckSectorsUnprotected(uint32_t address, uint32_t length);
    [[nodiscard]] const Sector *SectorOf(uint32_t address) const;

    Geometry geometry_{};
    bool haveGeometry_ = false;
    bool faulted_ = false;
    bool settingsWrites_ = OMOS_XENIUM_SETTINGS_WRITES != 0;
    FirstRead firstRead_ = FirstRead::UNKNOWN;
    std::array<uint8_t, 0x50> rawCfi_{};  // the last query's CFI fields
};

}  // namespace omos::xenium
