// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The Xenium driver (xenium.hpp). The command sequences and status bits are the 29LV160 data sheets' (byte mode): unlock
// AA at 0x0AAA and 55 at 0x0555 (bank-relative: the low-address sequence the settings addendum v0.2 proved on hardware);
// 90 autoselect, 98 at 0xAA CFI query, A0 program, 80 + 30 sector erase, F0 reset; while busy, DQ7 reads the complement of
// the data's bit 7, DQ6 toggles, and DQ5 = 1 means the internal limit passed. The register transactions follow OMOS's
// Xenium specification v0.1, sections 2.3-2.7 and 4, and the addendum's driver contract (section 4): a write is done when
// DQ7 matches and two more reads give the expected data; a DQ5 error confirmed by a recheck is ended with F0 and the
// array checked; a write that does not finish in time leaves the flash's mode unknown, so the driver holds (FAULTED: no
// F0, no bank change, no restart) until the console is turned off.

#include "xenium.hpp"

namespace omos::xenium {

using std::size_t;

namespace {

constexpr uint32_t UNLOCK_1 = 0x0AAA, UNLOCK_2 = 0x0555;
constexpr uint8_t CMD_AUTOSELECT = 0x90, CMD_PROGRAM = 0xA0, CMD_ERASE = 0x80, CMD_SECTOR_ERASE = 0x30, CMD_RESET = 0xF0, CMD_CFI = 0x98;
constexpr uint32_t CFI_ADDRESS = 0xAA;
// CFI fields 10h-4Fh: byte mode puts field i at byte 2 i, so the query reads window bytes 0x20-0x9F.
constexpr uint32_t CFI_FIRST = 0x10, CFI_END = 0x50, QUERY_BASELINE = 2 * CFI_END;
constexpr uint32_t PROTECTION_STATUS = 4;  // autoselect: a sector's protection status at its start + 4 (byte mode)
// Data sheet limits with room to spare: a byte programs in at most 300 us, a sector erases in at most 15 s.
constexpr uint32_t PROGRAM_LIMIT_MS = 20, ERASE_LIMIT_MS = 30000;

// The 01 C4 part's sectors from address 0 up (spec 2.5), as runs of equal sectors.
struct Run {
    uint32_t count, size;
};
constexpr Run KNOWN_MAP[] = {{31, 0x10000}, {1, 0x8000}, {1, 0x2000}, {1, 0x2000}, {1, 0x4000}};

bool Overlaps(uint32_t a, uint32_t aLength, uint32_t b, uint32_t bLength)
{
    return a < b + bLength && b < a + aLength;
}

}  // namespace

const char *FirstReadName(FirstRead first)
{
    switch (first) {
    case FirstRead::UNKNOWN: return "UNKNOWN";
    case FirstRead::GOOD: return "GOOD";
    case FirstRead::STALE: return "STALE";
    }
    return "?";
}

const Slot *FindSlot(uint8_t id)
{
    for (const Slot &slot : SLOTS) {
        if (slot.id == id)
            return &slot;
    }
    return nullptr;
}

bool IsWriteAllowed(uint32_t address, uint32_t length)
{
    if (length == 0 || address >= FLASH_SIZE || length > FLASH_SIZE - address)
        return false;
    uint32_t end = address + length;
    if (end <= PROTECTED_START)
        return true;
    for (uint32_t slot : {SETTINGS_SLOT_A, SETTINGS_SLOT_B}) {
        if (address >= slot && end <= slot + SETTINGS_SLOT_SIZE)
            return true;
    }
    return false;
}

int Driver::ListBanks(uint8_t layout, std::array<uint8_t, 4> *slots) const
{
    int n = 0;
    if (layout == LAYOUT_ONE_MB) {
        (*slots)[n++] = 9;
        return n;
    }
    if (layout & LAYOUT_LOWER_512) {
        (*slots)[n++] = 7;
    } else {
        (*slots)[n++] = 3;
        (*slots)[n++] = 4;
    }
    if (layout & LAYOUT_UPPER_512) {
        (*slots)[n++] = 8;
    } else {
        (*slots)[n++] = 5;
        (*slots)[n++] = 6;
    }
    return n;
}

bool Driver::IsLayoutValid(uint8_t layout) const
{
    return layout == LAYOUT_ONE_MB || (layout & ~(LAYOUT_LOWER_512 | LAYOUT_UPPER_512)) == 0;
}

std::span<const chip::GuardProbe> Driver::GuardProbes() const
{
    // Erasing and programming the manager's bank, the boot bank and the recovery BIOS, the 32 KiB sector below the
    // settings, and a write that runs from it into settings slot A. None of them touches a settings slot (0x1F8000-0x1FFFFF):
    // the check must never be able to damage the settings it is meant to protect.
    static constexpr chip::GuardProbe PROBES[] = {
        {"erase manager bank 0x100000", 0x100000, true},
        {"program manager bank 0x17FFF0", 0x17FFF0, false},
        {"erase boot bank 0x180000", 0x180000, true},
        {"program boot bank 0x1BFFF0", 0x1BFFF0, false},
        {"erase recovery 0x1C0000", 0x1C0000, true},
        {"program recovery 0x1DFFF0", 0x1DFFF0, false},
        {"erase sector below the settings 0x1F0000", 0x1F0000, true},
        {"program into settings slot A 0x1F7FF8", 0x1F7FF8, false},
    };
    return PROBES;
}

// --- Registers

Driver::Triple Driver::In3(uint16_t port)
{
    Triple t;
    t.first = bus_.In(port);
    t.second = bus_.In(port);
    t.third = bus_.In(port);
    return t;
}

Result Driver::ReadState(uint8_t *bank, uint8_t *raw)
{
    Triple id = In3(PORT_LED);
    Triple status = In3(PORT_BANK);
    *raw = status.second;
    *bank = status.second & 0x0F;
    if (id.second != id.third || (status.second & STATUS_MASK) != (status.third & STATUS_MASK))
        return Result::UNSTABLE;
    if (id.second != XENIUM_ID)
        return Result::NO_XENIUM;
    if ((status.second & STATUS_SWITCH_OFF) == 0)
        return Result::RECOVERY_ACTIVE;
    if (*bank < 1 || *bank > SLOT_RECOVERY)
        return Result::INVALID_BANK;
    return Result::OK;
}

bool Driver::Detect()
{
    bus_.BeginExclusive();
    (void)bus_.Read(PRIME_OFFSET);  // a flash address ending in 2: an OpenXenium-style board drops the next port access
    Triple id = In3(PORT_LED);
    bus_.EndExclusive();
    if (id.second != XENIUM_ID || id.third != XENIUM_ID)
        return false;
    firstRead_ = id.first == XENIUM_ID ? FirstRead::GOOD : id.first == 0xFF ? FirstRead::STALE : FirstRead::UNKNOWN;
    return true;
}

Status Driver::ReadStatus()
{
    uint8_t bank = 0, raw = 0;
    bus_.BeginExclusive();
    Result r = ReadState(&bank, &raw);
    bus_.EndExclusive();
    bool known = r == Result::OK || r == Result::RECOVERY_ACTIVE || r == Result::INVALID_BANK;
    return Status{bank, known && (raw & STATUS_SWITCH_OFF) == 0, raw, r};
}

Result Driver::SetLed(Led colour)
{
    // Spec 4.1: the write straight after two good signature reads (the defect's rule applied to 0xEE: an extrapolation).
    bus_.BeginExclusive();
    Triple id = In3(PORT_LED);
    bool good = id.second == XENIUM_ID && id.third == XENIUM_ID;
    if (good)
        bus_.Out(PORT_LED, static_cast<uint8_t>(colour) & 0x07);
    bus_.EndExclusive();
    return good ? Result::OK : id.second != id.third ? Result::UNSTABLE : Result::NO_XENIUM;
}

Result Driver::Switch(uint8_t from, uint8_t to)
{
    bus_.BeginExclusive();
    (void)bus_.Read(PRIME_OFFSET);
    Triple before = In3(PORT_BANK);
    bool ready = (before.second & STATUS_MASK) == (before.third & STATUS_MASK) &&
                 (before.second & STATUS_MASK) == (STATUS_SWITCH_OFF | from);
    if (ready)
        bus_.Out(PORT_BANK, to);
    uint8_t bank = 0, raw = 0;
    Result r = ready ? ReadState(&bank, &raw) : Result::OK;
    bus_.EndExclusive();
    if (!ready)
        return (before.second & STATUS_MASK) != (before.third & STATUS_MASK) ? Result::UNSTABLE : Result::BANK_MISMATCH;
    if (r == Result::OK && bank != to)
        return Result::BANK_MISMATCH;
    return r == Result::INVALID_BANK ? Result::BANK_MISMATCH : r;
}

Result Driver::SelectBank(uint8_t id)
{
    if (faulted_)
        return Result::FAULTED;
    if (id < 1 || id > SLOT_RECOVERY)
        return Result::INVALID_BANK;
    uint8_t bank = 0, raw = 0;
    bus_.BeginExclusive();
    Result r = ReadState(&bank, &raw);
    bus_.EndExclusive();
    if (r != Result::OK)
        return r;
    return bank == id ? Result::OK : Switch(bank, id);
}

Result Driver::HandoffToTsop()
{
    if (faulted_)
        return Result::FAULTED;
    uint8_t bank = 0, raw = 0;
    bus_.BeginExclusive();
    Result r = ReadState(&bank, &raw);
    bool ready = false;
    Triple after{};
    if (r == Result::OK) {
        (void)bus_.Read(PRIME_OFFSET);
        Triple before = In3(PORT_BANK);
        ready = (before.second & STATUS_MASK) == (before.third & STATUS_MASK) && (before.second & STATUS_MASK) == (STATUS_SWITCH_OFF | bank);
        if (ready) {
            bus_.Out(PORT_BANK, SLOT_TSOP);
            after = In3(PORT_BANK);
        }
    }
    bus_.EndExclusive();
    if (r != Result::OK)
        return r;
    if (!ready)
        return Result::BANK_MISMATCH;
    // OpenXenium's VHDL keeps decoding the ports after the handoff: the register reads bank 0. A board that lets go of
    // the bus entirely would read 0xFF; either means the handoff happened (spec: bank 0 is not qualified on hardware).
    if (after.second == after.third && ((after.second & STATUS_MASK) == STATUS_SWITCH_OFF || after.second == 0xFF))
        return Result::OK;
    return Result::BANK_MISMATCH;
}

// --- Transactions

const Slot &Driver::WindowFor(uint32_t address)
{
    if (address < 0x100000)
        return SLOTS[8];  // slot 9: the user megabyte
    if (address < 0x180000)
        return SLOTS[1];  // slot 2
    if (address < 0x1C0000)
        return SLOTS[0];  // slot 1
    return SLOTS[9];      // slot 10
}

Result Driver::Fault(Result why)
{
    faulted_ = true;
    haveGeometry_ = false;
    return why;
}

Result Driver::Begin(Transaction *t)
{
    if (faulted_)
        return Result::FAULTED;
    uint8_t bank = 0, raw = 0;
    bus_.BeginExclusive();
    Result r = ReadState(&bank, &raw);
    bus_.EndExclusive();
    if (r != Result::OK)
        return r;
    t->original = t->current = bank;
    const Slot *slot = FindSlot(bank);
    t->fingerprintAddress = slot->offset + FINGERPRINT_OFFSET % slot->size;
    bus_.ReadBlock(FINGERPRINT_OFFSET, t->fingerprint.data(), FINGERPRINT_SIZE);
    t->fingerprintValid = true;
    return Result::OK;
}

Result Driver::Enter(Transaction *t, uint8_t bank)
{
    if (bank == t->current)
        return Result::OK;
    Result r = Switch(t->current, bank);
    if (r == Result::OK)
        t->current = bank;
    return r;
}

void Driver::NoteWrite(Transaction *t, uint32_t address, uint32_t length)
{
    if (Overlaps(address, length, t->fingerprintAddress, FINGERPRINT_SIZE))
        t->fingerprintValid = false;
}

Result Driver::Finish(Transaction *t, Result op)
{
    if (faulted_)  // the flash's mode is uncertain: no bank change (spec 2.4)
        return op == Result::OK ? Result::FAULTED : op;
    // Up to two guarded restores: the normal one and one emergency attempt, each from a freshly read valid state.
    for (int attempt = 0; attempt < 2; attempt++) {
        uint8_t bank = 0, raw = 0;
        bus_.BeginExclusive();
        Result r = ReadState(&bank, &raw);
        bus_.EndExclusive();
        if (r != Result::OK)
            return Fault(Result::RESTORE_FAILED);
        if (bank != t->original && Switch(bank, t->original) != Result::OK)
            continue;
        if (t->fingerprintValid) {
            std::array<uint8_t, FINGERPRINT_SIZE> now{};
            bus_.ReadBlock(FINGERPRINT_OFFSET, now.data(), FINGERPRINT_SIZE);
            if (now != t->fingerprint)
                return Fault(Result::RESTORE_FAILED);
        }
        t->current = t->original;
        return op;
    }
    return Fault(Result::RESTORE_FAILED);
}

Result Driver::Read(uint32_t address, uint8_t *out, uint32_t length)
{
    if (faulted_)
        return Result::FAULTED;
    if (address >= FLASH_SIZE || length > FLASH_SIZE - address)
        return Result::OUT_OF_RANGE;
    Transaction t;
    if (Result r = Begin(&t); r != Result::OK)
        return r;
    Result r = Result::OK;
    while (length != 0) {
        const Slot &slot = WindowFor(address);
        uint32_t within = address - slot.offset;
        uint32_t n = slot.size - within < length ? slot.size - within : length;
        if (r = Enter(&t, slot.id); r != Result::OK)
            break;
        bus_.ReadBlock(within, out, n);
        address += n;
        out += n;
        length -= n;
    }
    return Finish(&t, r);
}

// --- Commands

void Driver::Unlock(uint8_t command)
{
    bus_.Write(UNLOCK_1, 0xAA);
    bus_.Write(UNLOCK_2, 0x55);
    bus_.Write(UNLOCK_1, command);
}

Result Driver::ExitToArray(uint32_t offset, const uint8_t *baseline, uint32_t length)
{
    bus_.Write(0, CMD_RESET);
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < length; i++) {
            if (bus_.Read(offset + i) != baseline[i])
                return Fault(Result::MODE_UNCERTAIN);
        }
    }
    return Result::OK;
}

bool Driver::ArrayStable(uint32_t a, uint32_t b)
{
    uint8_t a1 = bus_.Read(a), b1 = bus_.Read(b), a2 = bus_.Read(a), b2 = bus_.Read(b);
    return a1 == a2 && b1 == b2;
}

Result Driver::QueryChip(Geometry *geometry)
{
    if (faulted_)
        return Result::FAULTED;
    Transaction t;
    if (Result r = Begin(&t); r != Result::OK)
        return r;
    // Bank 1 (spec 4.2); bank 10 when bank 1's own bytes would read as the ID.
    std::array<uint8_t, QUERY_BASELINE> baseline{};
    std::array<uint8_t, 4> id1{}, id2{};
    std::array<uint8_t, CFI_END> cfi{};
    Result r = Result::OK;
    bool distinct = false;
    for (uint8_t bank : {SLOT_BOOT, SLOT_RECOVERY}) {
        if (r = Enter(&t, bank); r != Result::OK)
            break;
        bus_.Write(0, CMD_RESET);  // the data sheets' reset: the flash reads its data (no write is in progress here)
        bus_.ReadBlock(0, baseline.data(), QUERY_BASELINE);
        if (!(baseline[0] == FLASH_MANUFACTURER && baseline[2] == FLASH_DEVICE)) {
            distinct = true;
            break;
        }
    }
    if (r == Result::OK && distinct) {
        Unlock(CMD_AUTOSELECT);
        for (auto *id : {&id1, &id2}) {
            for (uint32_t i = 0; i < 4; i++)
                (*id)[i] = bus_.Read(i);
        }
        r = ExitToArray(0, baseline.data(), QUERY_BASELINE);
        if (r == Result::OK) {
            bus_.Write(CFI_ADDRESS, CMD_CFI);
            for (uint32_t i = CFI_FIRST; i < CFI_END; i++)
                cfi[i] = bus_.Read(2 * i);
            r = ExitToArray(0, baseline.data(), QUERY_BASELINE);
        }
    }
    r = Finish(&t, r);
    if (r != Result::OK)
        return r;
    rawCfi_ = cfi;

    Geometry g{};
    g.manufacturer = id1[0];
    g.device = id1[2];
    if (geometry)
        *geometry = g;
    if (!distinct || id1 != id2)
        return Result::UNKNOWN_FLASH;  // no ID that the data itself could not have given, or two reads that differ
    if (g.manufacturer != FLASH_MANUFACTURER || g.device != FLASH_DEVICE)
        return Result::UNKNOWN_FLASH;

    // The known part: its map, from the table.
    g.known = true;
    g.topBoot = true;
    g.size = FLASH_SIZE;
    uint32_t at = 0;
    for (const Run &run : KNOWN_MAP) {
        for (uint32_t k = 0; k < run.count; k++) {
            g.sectors[static_cast<size_t>(g.sectorCount++)] = Sector{at, run.size};
            at += run.size;
        }
    }
    if (geometry)
        *geometry = g;

    // CFI must agree with it (spec 2.5): QRY, the AMD command set, its primary table at 40h, 2^21 bytes, four regions
    // that are the map's runs in either order (the observed order is small to large), and a boot flag at 4Fh of 00 (AMD:
    // undefined) or 03 (top boot). No table at all: the ID alone, reads only.
    auto word = [&cfi](uint32_t i) { return static_cast<uint32_t>(cfi[i]) | (static_cast<uint32_t>(cfi[i + 1]) << 8); };
    if (cfi[0x10] != 'Q' || cfi[0x11] != 'R' || cfi[0x12] != 'Y')
        return Result::NO_CFI;
    bool agrees = word(0x13) == 0x0002 && word(0x15) == 0x0040 && cfi[0x27] == 21 && cfi[0x2C] == 4;
    if (agrees) {
        // Each descriptor: blocks - 1, then size / 256. The map's runs merged by size: 31 x 64K, 1 x 32K, 2 x 8K, 1 x 16K.
        struct Want {
            uint32_t size, count;
            bool seen;
        } want[] = {{0x10000, 31, false}, {0x8000, 1, false}, {0x2000, 2, false}, {0x4000, 1, false}};
        uint64_t total = 0;
        for (uint32_t d = 0; d < 4 && agrees; d++) {
            uint32_t blocks = word(0x2D + 4 * d) + 1, size = word(0x2F + 4 * d) * 256;
            total += static_cast<uint64_t>(blocks) * size;
            bool matched = false;
            for (Want &w : want) {
                if (!w.seen && w.size == size && w.count == blocks) {
                    w.seen = matched = true;
                    break;
                }
            }
            agrees = matched;
        }
        agrees = agrees && total == FLASH_SIZE;
        // The primary table: "PRI", version 1.x, and the boot flag.
        agrees = agrees && cfi[0x40] == 'P' && cfi[0x41] == 'R' && cfi[0x42] == 'I' && cfi[0x43] == '1' && (cfi[0x4F] == 0x00 || cfi[0x4F] == 0x03);
    }
    if (!agrees)
        return Result::BAD_GEOMETRY;
    g.cfi = true;
    geometry_ = g;
    haveGeometry_ = true;
    if (geometry)
        *geometry = g;
    return Result::OK;
}

Result Driver::EnsureWritableGeometry()
{
    if (haveGeometry_)
        return Result::OK;
    return QueryChip(nullptr);
}

const Sector *Driver::SectorOf(uint32_t address) const
{
    for (int i = 0; i < geometry_.sectorCount; i++) {
        const Sector &s = geometry_.sectors[static_cast<size_t>(i)];
        if (address >= s.start && address - s.start < s.size)
            return &s;
    }
    return nullptr;
}

Result Driver::QueryProtection(uint32_t sectorStart, uint8_t *status)
{
    if (faulted_)
        return Result::FAULTED;
    if (Result r = EnsureWritableGeometry(); r != Result::OK)
        return r;
    const Sector *sector = SectorOf(sectorStart);
    if (sector == nullptr || sector->start != sectorStart)
        return Result::OUT_OF_RANGE;
    const Slot &slot = WindowFor(sectorStart);  // bank 10 for the recovery area's sectors (spec 4.2)
    uint32_t within = sectorStart - slot.offset;
    Transaction t;
    if (Result r = Begin(&t); r != Result::OK)
        return r;
    std::array<uint8_t, 4> idBase{}, id{};
    std::array<uint8_t, 8> statusBase{};
    uint8_t s1 = 0, s2 = 0;
    Result r = Enter(&t, slot.id);
    if (r == Result::OK) {
        bus_.ReadBlock(0, idBase.data(), 4);
        bus_.ReadBlock(within, statusBase.data(), 8);
        Unlock(CMD_AUTOSELECT);
        for (uint32_t i = 0; i < 4; i++)
            id[i] = bus_.Read(i);
        s1 = bus_.Read(within + PROTECTION_STATUS);
        s2 = bus_.Read(within + PROTECTION_STATUS);
        r = ExitToArray(0, idBase.data(), 4);
        if (r == Result::OK)
            r = ExitToArray(within, statusBase.data(), 8);
    }
    if (r = Finish(&t, r); r != Result::OK)
        return r;
    bool idSeen = id[0] == FLASH_MANUFACTURER && id[2] == FLASH_DEVICE && !(idBase[0] == FLASH_MANUFACTURER && idBase[2] == FLASH_DEVICE);
    if (!idSeen || s1 != s2 || s1 > 1)
        return Result::UNKNOWN_PROTECTION;
    *status = s1;
    return Result::OK;
}

// --- Erase and program

Result Driver::CheckPolicy(uint32_t address, uint32_t length) const
{
    if (!IsWriteAllowed(address, length))  // the scope's hard guard (Chip::IsWriteAllowed)
        return address >= FLASH_SIZE || length == 0 || length > FLASH_SIZE - address ? Result::OUT_OF_RANGE : Result::PROTECTED;
    if (!settingsWrites_) {
        for (uint32_t slot : {SETTINGS_SLOT_A, SETTINGS_SLOT_B}) {
            if (Overlaps(address, length, slot, SETTINGS_SLOT_SIZE))
                return Result::NOT_QUALIFIED;
        }
    }
    return Result::OK;
}

Result Driver::CheckSectorsUnprotected(uint32_t address, uint32_t length)
{
    for (uint32_t at = address; at < address + length;) {
        const Sector *s = SectorOf(at);
        if (s == nullptr)
            return Result::OUT_OF_RANGE;
        uint8_t status = 0xFF;
        if (Result r = QueryProtection(s->start, &status); r != Result::OK)
            return r;
        if (status != 0)
            return Result::PROTECTED_BY_CHIP;
        at = s->start + s->size;
    }
    return Result::OK;
}

Result Driver::WaitProgrammed(uint32_t windowOffset, uint8_t value)
{
    uint32_t start = bus_.Milliseconds();
    for (;;) {
        uint8_t got = bus_.Read(windowOffset);
        bool dq7 = ((got ^ value) & 0x80) == 0;
        // DQ7 alone is not enough when the old data shares bit 7 with the new: two exact reads must follow.
        if (dq7 && bus_.Read(windowOffset) == value && bus_.Read(windowOffset) == value)
            return Result::OK;
        if (!dq7 && (got & 0x20) != 0) {  // DQ5: the chip's limit passed; DQ7 read again decides
            uint8_t again = bus_.Read(windowOffset);
            if (((again ^ value) & 0x80) == 0 && bus_.Read(windowOffset) == value && bus_.Read(windowOffset) == value)
                return Result::OK;
            return Result::FLASH_ERROR;
        }
        if (bus_.Milliseconds() - start > PROGRAM_LIMIT_MS)
            return Result::TIMEOUT;
    }
}

Result Driver::WaitErased(uint32_t windowOffset)
{
    uint32_t start = bus_.Milliseconds();
    for (;;) {
        uint8_t got = bus_.Read(windowOffset);
        if (got == 0xFF && bus_.Read(windowOffset) == 0xFF)  // two FF reads
            return Result::OK;
        if ((got & 0x80) == 0 && (got & 0x20) != 0) {  // still busy and DQ5 set: DQ7 read again decides
            if (bus_.Read(windowOffset) == 0xFF && bus_.Read(windowOffset) == 0xFF)
                return Result::OK;
            return Result::FLASH_ERROR;
        }
        if (bus_.Milliseconds() - start > ERASE_LIMIT_MS)
            return Result::TIMEOUT;
    }
}

Result Driver::EraseSector(uint32_t address)
{
    if (faulted_)
        return Result::FAULTED;
    if (address >= FLASH_SIZE)
        return Result::OUT_OF_RANGE;
    if (Result r = EnsureWritableGeometry(); r != Result::OK)
        return r;
    const Sector *sector = SectorOf(address);
    if (sector == nullptr)
        return Result::OUT_OF_RANGE;
    if (Result r = CheckPolicy(sector->start, sector->size); r != Result::OK)  // on the whole sector
        return r;
    if (Result r = CheckSectorsUnprotected(sector->start, sector->size); r != Result::OK)
        return r;
    const Slot &slot = WindowFor(sector->start);
    uint32_t within = sector->start - slot.offset;
    // A byte of the window outside the sector, to see the flash is back to reading data.
    uint32_t other = within == 0 ? sector->size : 0;
    Transaction t;
    if (Result r = Begin(&t); r != Result::OK)
        return r;
    Result r = Enter(&t, slot.id);
    if (r == Result::OK) {
        uint8_t reference = bus_.Read(other);
        Unlock(CMD_ERASE);
        bus_.Write(UNLOCK_1, 0xAA);
        bus_.Write(UNLOCK_2, 0x55);
        bus_.Write(within, CMD_SECTOR_ERASE);
        NoteWrite(&t, sector->start, sector->size);
        r = WaitErased(within);
        if (r == Result::TIMEOUT)
            return Finish(&t, Fault(Result::TIMEOUT));  // mode unknown: hold, no F0 and no bank change
        if (r == Result::FLASH_ERROR)
            bus_.Write(0, CMD_RESET);  // a confirmed DQ5 error: the data sheets' way back to the array
        if (!ArrayStable(within, other) || bus_.Read(other) != reference) {
            r = Fault(Result::MODE_UNCERTAIN);
        } else if (r == Result::OK) {
            std::array<uint8_t, 4096> chunk{};
            for (uint32_t done = 0; done < sector->size && r == Result::OK; done += static_cast<uint32_t>(chunk.size())) {
                bus_.ReadBlock(within + done, chunk.data(), static_cast<uint32_t>(chunk.size()));
                for (uint8_t b : chunk) {
                    if (b != 0xFF) {
                        r = Result::MISMATCH;
                        break;
                    }
                }
            }
        }
    }
    return Finish(&t, r);
}

Result Driver::EraseRange(uint32_t address, uint32_t length)
{
    if (faulted_)
        return Result::FAULTED;
    if (Result r = CheckPolicy(address, length); r != Result::OK)
        return r;
    if (Result r = EnsureWritableGeometry(); r != Result::OK)
        return r;
    // Whole sectors only: the range must start and end on sector boundaries.
    const Sector *first = SectorOf(address);
    const Sector *last = SectorOf(address + length - 1);
    if (first == nullptr || last == nullptr || first->start != address || last->start + last->size != address + length)
        return Result::OUT_OF_RANGE;
    for (uint32_t at = address; at < address + length;) {
        const Sector *s = SectorOf(at);
        if (Result r = EraseSector(at); r != Result::OK)
            return r;
        at = s->start + s->size;
    }
    return Result::OK;
}

Result Driver::Program(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (faulted_)
        return Result::FAULTED;
    if (Result r = CheckPolicy(address, length); r != Result::OK)
        return r;
    if (Result r = EnsureWritableGeometry(); r != Result::OK)
        return r;
    if (Result r = CheckSectorsUnprotected(address, length); r != Result::OK)
        return r;
    Transaction t;
    if (Result r = Begin(&t); r != Result::OK)
        return r;
    Result r = Result::OK;
    // First every byte is checked (no write at all when one needs a 0 -> 1 change), then programmed, then verified.
    for (int pass = 0; pass < 3 && r == Result::OK; pass++) {
        for (uint32_t i = 0; i < length && r == Result::OK;) {
            const Slot &slot = WindowFor(address + i);
            uint32_t within = address + i - slot.offset;
            uint32_t n = slot.size - within < length - i ? slot.size - within : length - i;
            if (r = Enter(&t, slot.id); r != Result::OK)
                break;
            for (uint32_t k = 0; k < n && r == Result::OK; k++) {
                uint8_t value = data[i + k];
                uint8_t now = bus_.Read(within + k);
                if (pass == 0) {
                    if (bus_.Read(within + k) != now)  // the old data, read twice: nothing written yet
                        r = Result::UNSTABLE;
                    else if ((now & value) != value)
                        r = Result::NOT_ERASED;
                } else if (pass == 1) {
                    if (now == value)
                        continue;
                    Unlock(CMD_PROGRAM);
                    bus_.Write(within + k, value);
                    NoteWrite(&t, address + i + k, 1);
                    r = WaitProgrammed(within + k, value);
                    if (r == Result::TIMEOUT) {
                        r = Fault(Result::TIMEOUT);  // mode unknown: hold, no F0 and no bank change
                    } else if (r != Result::OK) {
                        bus_.Write(0, CMD_RESET);  // a confirmed DQ5 error: the data sheets' way back to the array
                        uint32_t other = within + k == 0 ? 1 : 0;
                        if (!ArrayStable(within + k, other))
                            r = Fault(Result::MODE_UNCERTAIN);
                    }
                } else if (now != value) {
                    r = Result::MISMATCH;
                }
            }
            i += n;
        }
    }
    return Finish(&t, r);
}

}  // namespace omos::xenium
