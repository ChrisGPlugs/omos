// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// What OMOS needs from a modchip, whichever it is: the bus it is reached through (port I/O and the LPC flash window),
// its banks, and its flash (read, identify, erase, program, verify) behind a hard guard. The guard's scope says what it
// lets through: the manager's (the user banks and OMOS's settings sectors), the flash tool's install (OMOS's own regions
// only: the boot bank and the manager's space) or its settings reset (the settings sectors only); everything else, the
// Xenium's recovery area included, is refused in every scope. The Xenium (src/xenium) and the 1 MB Aladdin (src/aladdin)
// implement it; DetectChip finds the one fitted.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <span>

namespace omos::chip {

// The hardware, so the drivers run on the console and against simulated chips in host tests.
class Bus {
public:
    virtual ~Bus() = default;
    virtual uint8_t In(uint16_t port) = 0;
    virtual void Out(uint16_t port, uint8_t value) = 0;
    virtual uint8_t Read(uint32_t windowOffset) = 0;  // a byte of the LPC flash window (0 to WINDOW_SIZE - 1)
    virtual void Write(uint32_t windowOffset, uint8_t value) = 0;
    virtual void ReadBlock(uint32_t windowOffset, uint8_t *out, uint32_t length);  // default: Read byte by byte
    virtual uint32_t Milliseconds() = 0;  // a clock for the chip's time limits
    // Around a short run of accesses that nothing else may come between (the Xenium's triple register reads and the write
    // they qualify): the console masks interrupts. Not nested. Default: nothing.
    virtual void BeginExclusive() {}
    virtual void EndExclusive() {}
};

// The part of the LPC window the drivers use: the largest bank, 1 MiB.
constexpr uint32_t WINDOW_SIZE = 0x100000;

enum class Result : uint8_t {
    OK,
    NO_XENIUM,          // 0xEE does not read 0x55
    PROTECTED,          // the hard guard refused the range
    OUT_OF_RANGE,       // outside the flash, or not whole sectors
    NOT_ERASED,         // programming would have to set bits to 1: erase first
    TIMEOUT,            // the chip did not finish within its datasheet limit (the Xenium driver then holds: FAULTED)
    MISMATCH,           // verify found a difference
    NO_CFI,             // the chip gave no CFI table, or a geometry the driver does not take
    PROTECTED_BY_CHIP,  // the flash itself refused the write (its write-protect pins): the data did not change
    UNKNOWN_FLASH,      // the flash's ID is not the one the chip is built with
    // The Xenium's checked transactions (spec v0.1 2.4, 4.1):
    UNSTABLE,           // a register's second and third reads differed
    RECOVERY_ACTIVE,    // the recovery switch is on: no normal flash operation
    INVALID_BANK,       // the bank register holds a bank the driver does not use, or one was asked for
    BANK_MISMATCH,      // the bank register did not read back the bank that was selected
    BAD_GEOMETRY,       // the flash's CFI contradicts what its ID says it is
    UNKNOWN_PROTECTION, // the flash's sector protection status could not be read as 00 or 01
    MODE_UNCERTAIN,     // the flash did not come back to reading its data after a command
    NOT_QUALIFIED,      // OMOS's policy keeps this write off until it is qualified on hardware
    UNSUPPORTED,        // the chip cannot do this (yet)
    RESTORE_FAILED,     // the bank the operation started on could not be put back: the driver stops
    FAULTED,            // an earlier failure stopped the driver: nothing more reaches the flash until a restart
    FLASH_ERROR,        // the flash reported a failed erase or program (DQ5, confirmed): it was reset to its data
    FOREIGN_DATA,       // a settings slot holds another firmware's data: not overwritten without the owner's yes
    // The EEPROM backup in the settings (OMOS EEPROM backup design v2):
    BACKUP_CONFLICT,    // both settings copies have the same generation and different backups: only a removal ends it
    BACKUP_DIFFERS,     // a different backup is stored: replaced only with the owner's second yes
    NOT_USABLE,         // the image to store is blank or all zero
    NEWER_SETTINGS,     // the settings were written by a newer OMOS, in a format this one does not read: not overwritten
};
[[nodiscard]] const char *ResultName(Result result);

// The LED's colours (where the chip has one).
enum class Led : uint8_t { OFF = 0, RED = 1, GREEN = 2, AMBER = 3, BLUE = 4, PURPLE = 5, TEAL = 6, WHITE = 7 };

// A bank: OMOS's slot id, where it starts in the flash, its size. Slot 0 is the console's own flash (the TSOP), and
// user banks are slots 3 to 9 (the settings keep a name and a hash for each).
struct Slot {
    uint8_t id;
    uint32_t offset;
    uint32_t size;
};
constexpr uint8_t SLOT_TSOP = 0, SLOT_BOOT = 1, SLOT_MANAGER = 2;
[[nodiscard]] constexpr bool IsSettingsSlot(uint8_t id) { return id >= 3 && id <= 9; }

struct Status {
    uint8_t bank;         // the bank as the chip reports it (or as the driver last set it, where it cannot be read)
    bool recoverySwitch;  // a recovery switch is on (Xenium)
    uint8_t raw;          // the register as read
    Result result = Result::OK;  // whether the register read as a valid state (bank and raw are as read either way)
};

struct Sector {
    uint32_t start;
    uint32_t size;
};
// What the flash says about itself: its ID, and its erase sectors (from CFI, or the datasheet when it has none).
struct Geometry {
    uint8_t manufacturer = 0;
    uint8_t device = 0;
    uint32_t size = 0;      // bytes
    bool topBoot = false;   // the small sectors are at the top of the flash
    bool known = false;     // the ID is one the driver has a sector map for (the map is that one, not CFI's guess)
    bool cfi = false;       // the flash gave a CFI table and it agrees with the known map
    int sectorCount = 0;
    std::array<Sector, 300> sectors{};  // from address 0 up
};

// What the hard guard lets erase and program touch (Chip::SetWriteScope).
enum class WriteScope : uint8_t {
    BANKS,     // the user banks and the settings sectors: the manager (the default)
    INSTALL,   // OMOS's own regions (Chip::OwnedRegions): the flash tool installing or updating OMOS
    SETTINGS,  // the settings sectors only: the flash tool resetting the settings
};
[[nodiscard]] const char *WriteScopeName(WriteScope scope);

// A part of the flash OMOS owns: what an install writes, and nothing else.
struct Region {
    const char *name;  // "boot bank", "manager"
    uint32_t offset;
    uint32_t size;
};

// One write the guard check tries, which the guard must refuse.
struct GuardProbe {
    const char *what;
    uint32_t address;
    bool erase;  // else a 16-byte program
};

enum class Kind : uint8_t { XENIUM, ALADDIN_1MB };

class Chip {
public:
    explicit Chip(Bus &bus) : bus_(bus) {}
    virtual ~Chip() = default;
    Chip(const Chip &) = delete;
    Chip &operator=(const Chip &) = delete;

    // "XENIUM", "ALADDIN 1MB": for the screen and the log.
    [[nodiscard]] virtual const char *Name() const = 0;
    [[nodiscard]] virtual chip::Kind Kind() const = 0;
    // Whether this chip answers on the bus.
    [[nodiscard]] virtual bool Detect() = 0;
    [[nodiscard]] virtual Status ReadStatus() = 0;
    // Cosmetic: a failure changes nothing else.
    virtual Result SetLed(Led colour) = 0;
    // Selects slot id (one of Slots(), not 0) to boot at the next restart, and checks that the chip took it.
    [[nodiscard]] virtual Result SelectBank(uint8_t id) = 0;
    // Hands the boot to the console's own flash (slot 0) until power-off. The flash window is gone after it: only a restart
    // follows.
    [[nodiscard]] virtual Result HandoffToTsop() = 0;
    // Whether an earlier failure stopped the driver (Result::FAULTED from then on): the caller must not restart on its own.
    [[nodiscard]] virtual bool Faulted() const { return false; }

    // The banks: every slot the chip has, and which of them the settings' layout shows to the user.
    [[nodiscard]] virtual std::span<const Slot> Slots() const = 0;
    [[nodiscard]] const Slot *FindSlot(uint8_t id) const;
    [[nodiscard]] virtual bool IsUserSlot(uint8_t id) const = 0;
    // The user banks layout shows, in flash order, and their count.
    virtual int ListBanks(uint8_t layout, std::array<uint8_t, 4> *slots) const = 0;
    [[nodiscard]] virtual bool IsLayoutValid(uint8_t layout) const = 0;
    [[nodiscard]] bool IsShown(uint8_t layout, uint8_t slot) const;
    // Whether the bank register survives the SMC's power cycle (the Xenium keeps it; the Aladdin's CPLD loses it with the
    // power and boots its power-on bank).
    [[nodiscard]] virtual bool KeepsBankOverPowerCycle() const { return true; }

    // The flash, by address from 0 to FlashSize() - 1.
    [[nodiscard]] virtual uint32_t FlashSize() const = 0;
    // OMOS's two settings slots (one copy each: whole erase sectors, one or more) and their size.
    [[nodiscard]] virtual std::array<uint32_t, 2> SettingsSlots() const = 0;
    [[nodiscard]] virtual uint32_t SettingsSlotSize() const = 0;
    // Whether the slots hold the versioned settings envelope (docs/settings_format.md; the Xenium) or the bare record
    // at the start of each slot (the Aladdin).
    [[nodiscard]] virtual bool SettingsEnvelope() const { return false; }
    // Whether this build may write the settings slots (the Xenium refuses until they are qualified on hardware).
    [[nodiscard]] virtual bool SettingsWritable() const { return true; }
    // Where the manager's OMOS header is (the guard check reads its magic after trying to write over it).
    [[nodiscard]] virtual uint32_t ManagerAddress() const = 0;
    // OMOS's own regions on this chip, from flash address 0 up: the only places an install writes.
    [[nodiscard]] virtual std::span<const Region> OwnedRegions() const = 0;
    // The hard guard's scope (BANKS until changed); the flash tool widens it for an install and puts it back.
    void SetWriteScope(WriteScope scope) { scope_ = scope; }
    [[nodiscard]] WriteScope GetWriteScope() const { return scope_; }
    // The hard guard: whether [address, address + length) may be erased or programmed in the current scope.
    [[nodiscard]] bool IsWriteAllowed(uint32_t address, uint32_t length) const;
    // The manager's scope (BANKS): the chip's user banks and settings sectors.
    [[nodiscard]] virtual bool IsBankWriteAllowed(uint32_t address, uint32_t length) const = 0;
    // The writes the manager's guard check tries.
    [[nodiscard]] virtual std::span<const GuardProbe> GuardProbes() const = 0;

    // Reads flash bytes [address, address + length) through the banks; the bank is put back after.
    [[nodiscard]] virtual Result Read(uint32_t address, uint8_t *out, uint32_t length) = 0;
    // The flash's ID and geometry (kept for EraseSector and EraseRange).
    [[nodiscard]] virtual Result QueryChip(Geometry *geometry) = 0;
    // Erases the sector holding address.
    [[nodiscard]] virtual Result EraseSector(uint32_t address) = 0;
    // Erases [address, address + length), which must be whole sectors.
    [[nodiscard]] virtual Result EraseRange(uint32_t address, uint32_t length) = 0;
    // Programs bytes that need only 1 -> 0 changes (bytes already right are skipped).
    [[nodiscard]] virtual Result Program(uint32_t address, const uint8_t *data, uint32_t length) = 0;
    // Compares the flash with data; *firstDifference (when not null) gets the first differing address.
    [[nodiscard]] Result Verify(uint32_t address, const uint8_t *data, uint32_t length, uint32_t *firstDifference = nullptr);
    // Whether [address, address + length) reads as erased (all 0xFF).
    [[nodiscard]] Result IsErased(uint32_t address, uint32_t length, bool *erased);

protected:
    Bus &bus_;

private:
    WriteScope scope_ = WriteScope::BANKS;  // what the guard lets through now
};

// The chip fitted: the Xenium if 0xEE reads its ID, else the 1 MB Aladdin if 0xF70F reads its ID; nullptr when
// neither answers. *found (when not null) says what was read, for the screen: "0xEE READS 0xFF, 0xF70F READS 0x69".
[[nodiscard]] std::unique_ptr<Chip> DetectChip(Bus &bus, char *found = nullptr, unsigned foundSize = 0);

// What the flash tool learns of the chip before it writes anything: the driver when the chip is one OMOS installs on,
// what it is ("XENIUM", "ALADDIN 1 MB") and its flash, or why it is refused (with what the ports and flash read).
struct Identity {
    std::unique_ptr<Chip> chip;  // null when refused
    std::string name;            // "XENIUM", "ALADDIN 1 MB"
    std::string variant;         // what more is known of the build ("OPENXENIUM OR GENUINE", "")
    std::string flash;           // "SST49LF080A (BF 5B)", "AMD 29LV160 TOP BOOT (01 C4)"
    std::string refusal;         // why the chip is not taken, with what was read; "" when it is
    std::string report;          // what the driver learned, one fact per line (Xenium: ports, ID, map, protection)
};

// Identifies the chip fitted, more strictly than DetectChip: the Xenium by its ports and its flash's CFI geometry, the
// Aladdin by its CPLD's ID and its flash's ID, so a 2 MB Aladdin is refused by either (SST49LF160C, or the CPLD's 0x69).
[[nodiscard]] Identity Identify(Bus &bus);

}  // namespace omos::chip
