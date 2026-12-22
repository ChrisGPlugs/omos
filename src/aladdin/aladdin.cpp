// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The 1 MB Aladdin driver (aladdin.hpp). The flash's command sequences and status bits are the SST49LF080A
// datasheet's (DS20005086B, table 11 and "Write Operation Status Detection"): AA at 5555 and 55 at 2AAA (A15-A0), then
// A0 and the byte to program, 90 software ID entry, or 80, AA, 55 and 30 at a 4 KiB sector or 50 at a 64 KiB block;
// F0 leaves the ID mode. While the chip works, D6 toggles from read to read; two reads that agree mean it finished.

#include "aladdin.hpp"

namespace omos::aladdin {

namespace {

constexpr uint32_t UNLOCK_1 = 0x5555, UNLOCK_2 = 0x2AAA;
constexpr uint8_t CMD_PROGRAM = 0xA0, CMD_ERASE = 0x80, CMD_SECTOR_ERASE = 0x30, CMD_BLOCK_ERASE = 0x50, CMD_ID = 0x90, CMD_ID_EXIT = 0xF0;
// Datasheet maximums with room to spare: a byte programs in at most 20 us, a sector or a block erases in at most 25 ms.
constexpr uint32_t PROGRAM_LIMIT_MS = 20, ERASE_LIMIT_MS = 1000;
constexpr uint32_t USER_START = 0x080000, USER_END = 0x0C0000;

}  // namespace

uint8_t ValueFor(uint8_t id)
{
    switch (id) {
    case chip::SLOT_TSOP: return VALUE_CONSOLE_FLASH;
    case chip::SLOT_MANAGER: return VALUE_MANAGER;
    case SLOT_USER: return VALUE_USER;
    default: return VALUE_BOOT;
    }
}

bool IsWriteAllowed(uint32_t address, uint32_t length)
{
    if (length == 0 || address >= FLASH_SIZE || length > FLASH_SIZE - address)
        return false;
    uint32_t end = address + length;
    if (address >= USER_START && end <= USER_END)
        return true;
    for (uint32_t sector : {SETTINGS_SECTOR_A, SETTINGS_SECTOR_B}) {
        if (address >= sector && end <= sector + SETTINGS_SECTOR_SIZE)
            return true;
    }
    return false;
}

bool Driver::Detect()
{
    return bus_.In(PORT_CONTROL) == ID_1MB;
}

chip::Status Driver::ReadStatus()
{
    return chip::Status{current_, false, bus_.In(PORT_CONTROL)};
}

Result Driver::SelectBank(uint8_t id)
{
    bus_.Out(PORT_CONTROL, ValueFor(id));
    current_ = id;
    selected_ = id;
    return Result::OK;
}

int Driver::ListBanks(uint8_t, std::array<uint8_t, 4> *slots) const
{
    (*slots)[0] = SLOT_USER;
    return 1;
}

std::span<const chip::GuardProbe> Driver::GuardProbes() const
{
    // The manager's bank below the settings, the boot bank, a settings write that runs into the next sector, and a user
    // bank write that runs into the boot bank.
    static constexpr chip::GuardProbe PROBES[] = {
        {"erase manager bank 0x000000", 0x000000, true},
        {"program manager bank 0x07DFF0", 0x07DFF0, false},
        {"erase boot bank 0x0C0000", 0x0C0000, true},
        {"program boot bank 0x0FFFF0", 0x0FFFF0, false},
        {"program across settings end 0x07EFF8", 0x07EFF8, false},
        {"program across user bank end 0x0BFFF8", 0x0BFFF8, false},
    };
    return PROBES;
}

uint32_t Driver::SelectFor(uint32_t address, uint32_t *left)
{
    uint8_t slot = address < USER_START ? chip::SLOT_MANAGER : address < USER_END ? SLOT_USER : chip::SLOT_BOOT;
    if (slot != selected_) {
        bus_.Out(PORT_CONTROL, ValueFor(slot));
        selected_ = slot;
    }
    const Slot *bank = FindSlot(slot);
    *left = bank->offset + bank->size - address;
    return address - bank->offset;
}

void Driver::Restore()
{
    if (selected_ != current_) {
        bus_.Out(PORT_CONTROL, ValueFor(current_));
        selected_ = current_;
    }
}

Result Driver::Read(uint32_t address, uint8_t *out, uint32_t length)
{
    if (address >= FLASH_SIZE || length > FLASH_SIZE - address)
        return Result::OUT_OF_RANGE;
    while (length != 0) {
        uint32_t left = 0;
        uint32_t within = SelectFor(address, &left);
        uint32_t n = left < length ? left : length;
        bus_.ReadBlock(within, out, n);
        address += n;
        out += n;
        length -= n;
    }
    Restore();
    return Result::OK;
}

void Driver::Command(uint8_t command)
{
    bus_.Write(UNLOCK_1, 0xAA);
    bus_.Write(UNLOCK_2, 0x55);
    bus_.Write(UNLOCK_1, command);
}

bool Driver::WaitReady(uint32_t windowOffset, uint32_t limitMilliseconds)
{
    uint32_t start = bus_.Milliseconds();
    for (;;) {
        uint8_t first = bus_.Read(windowOffset);
        uint8_t second = bus_.Read(windowOffset);
        if (((first ^ second) & 0x40) == 0 && ((second ^ bus_.Read(windowOffset)) & 0x40) == 0)
            return true;  // D6 no longer toggles (read once more, as the datasheet advises)
        if (bus_.Milliseconds() - start > limitMilliseconds)
            return false;
    }
}

Result Driver::QueryChip(chip::Geometry *geometry)
{
    chip::Geometry g{};
    uint32_t left = 0;
    SelectFor(0, &left);  // the IDs read at A19-A1 = 0: only the 512 KiB bank has A19 = 0
    bus_.Write(0, CMD_ID_EXIT);
    Command(CMD_ID);
    g.manufacturer = bus_.Read(0);
    g.device = bus_.Read(1);
    bus_.Write(0, CMD_ID_EXIT);
    Restore();
    g.size = FLASH_SIZE;
    for (uint32_t at = 0; at < FLASH_SIZE; at += SECTOR_SIZE)
        g.sectors[static_cast<size_t>(g.sectorCount++)] = chip::Sector{at, SECTOR_SIZE};
    if (geometry)
        *geometry = g;
    return g.manufacturer == FLASH_MANUFACTURER && g.device == FLASH_DEVICE ? Result::OK : Result::UNKNOWN_FLASH;
}

Result Driver::Erase(uint32_t address, uint32_t size, uint8_t command)
{
    if (!IsWriteAllowed(address, size))
        return Result::PROTECTED;
    uint32_t left = 0;
    uint32_t within = SelectFor(address, &left);
    Command(CMD_ERASE);
    bus_.Write(UNLOCK_1, 0xAA);
    bus_.Write(UNLOCK_2, 0x55);
    bus_.Write(within, command);
    bool ready = WaitReady(within, ERASE_LIMIT_MS);
    Restore();
    bool erased = false;
    if (Result r = IsErased(address, size, &erased); r != Result::OK)
        return r;
    if (erased)
        return Result::OK;
    return ready ? Result::PROTECTED_BY_CHIP : Result::TIMEOUT;
}

Result Driver::EraseSector(uint32_t address)
{
    if (address >= FLASH_SIZE)
        return Result::OUT_OF_RANGE;
    return Erase(address & ~(SECTOR_SIZE - 1), SECTOR_SIZE, CMD_SECTOR_ERASE);
}

Result Driver::EraseRange(uint32_t address, uint32_t length)
{
    if (!IsWriteAllowed(address, length))
        return address >= FLASH_SIZE || length == 0 || length > FLASH_SIZE - address ? Result::OUT_OF_RANGE : Result::PROTECTED;
    if (address % SECTOR_SIZE != 0 || length % SECTOR_SIZE != 0)
        return Result::OUT_OF_RANGE;
    for (uint32_t at = address; at < address + length;) {
        bool block = at % BLOCK_SIZE == 0 && address + length - at >= BLOCK_SIZE;
        uint32_t size = block ? BLOCK_SIZE : SECTOR_SIZE;
        if (Result r = Erase(at, size, block ? CMD_BLOCK_ERASE : CMD_SECTOR_ERASE); r != Result::OK)
            return r;
        at += size;
    }
    return Result::OK;
}

Result Driver::Program(uint32_t address, const uint8_t *data, uint32_t length)
{
    if (!IsWriteAllowed(address, length))
        return address >= FLASH_SIZE || length == 0 || length > FLASH_SIZE - address ? Result::OUT_OF_RANGE : Result::PROTECTED;
    Result result = Result::OK;
    for (uint32_t i = 0; i < length && result == Result::OK; i++) {
        uint32_t left = 0;
        uint32_t within = SelectFor(address + i, &left);
        uint8_t value = data[i];
        uint8_t now = bus_.Read(within);
        if (now == value)
            continue;
        if ((now & value) != value) {  // a bit would have to go from 0 to 1
            result = Result::NOT_ERASED;
            break;
        }
        Command(CMD_PROGRAM);
        bus_.Write(within, value);
        bool ready = WaitReady(within, PROGRAM_LIMIT_MS);
        uint8_t got = bus_.Read(within);
        if (got != value)
            result = !ready ? Result::TIMEOUT : got == now ? Result::PROTECTED_BY_CHIP : Result::MISMATCH;
    }
    Restore();
    return result;
}

}  // namespace omos::aladdin
