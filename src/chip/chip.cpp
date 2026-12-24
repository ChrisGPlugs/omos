// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The parts of the chip interface (chip.hpp) every chip shares.

#include "chip.hpp"

namespace omos::chip {

void Bus::ReadBlock(uint32_t windowOffset, uint8_t *out, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++)
        out[i] = Read(windowOffset + i);
}

const char *ResultName(Result result)
{
    switch (result) {
    case Result::OK: return "OK";
    case Result::NO_XENIUM: return "NO XENIUM";
    case Result::PROTECTED: return "PROTECTED";
    case Result::OUT_OF_RANGE: return "OUT OF RANGE";
    case Result::NOT_ERASED: return "NOT ERASED";
    case Result::TIMEOUT: return "TIMEOUT";
    case Result::MISMATCH: return "MISMATCH";
    case Result::NO_CFI: return "NO CFI";
    case Result::PROTECTED_BY_CHIP: return "PROTECTED BY THE CHIP";
    case Result::UNKNOWN_FLASH: return "UNKNOWN FLASH";
    case Result::UNSTABLE: return "UNSTABLE REGISTER";
    case Result::RECOVERY_ACTIVE: return "RECOVERY SWITCH ON";
    case Result::INVALID_BANK: return "INVALID BANK";
    case Result::BANK_MISMATCH: return "BANK NOT TAKEN";
    case Result::BAD_GEOMETRY: return "CONTRADICTORY GEOMETRY";
    case Result::UNKNOWN_PROTECTION: return "UNKNOWN PROTECTION";
    case Result::MODE_UNCERTAIN: return "FLASH MODE UNCERTAIN";
    case Result::NOT_QUALIFIED: return "NOT QUALIFIED ON HARDWARE";
    case Result::UNSUPPORTED: return "NOT SUPPORTED";
    case Result::RESTORE_FAILED: return "BANK NOT RESTORED";
    case Result::FAULTED: return "DRIVER STOPPED";
    case Result::FLASH_ERROR: return "THE FLASH REPORTED A FAILED WRITE";
    case Result::FOREIGN_DATA: return "ANOTHER FIRMWARE'S DATA IS THERE";
    case Result::BACKUP_CONFLICT: return "TWO CONFLICTING EEPROM BACKUPS";
    case Result::BACKUP_DIFFERS: return "A DIFFERENT EEPROM BACKUP IS STORED";
    case Result::NOT_USABLE: return "NOT A USABLE EEPROM";
    case Result::NEWER_SETTINGS: return "SETTINGS FROM A NEWER OMOS";
    }
    return "?";
}

const char *WriteScopeName(WriteScope scope)
{
    switch (scope) {
    case WriteScope::BANKS: return "BANKS";
    case WriteScope::INSTALL: return "INSTALL";
    case WriteScope::SETTINGS: return "SETTINGS";
    }
    return "?";
}

bool Chip::IsWriteAllowed(uint32_t address, uint32_t length) const
{
    if (length == 0 || address >= FlashSize() || length > FlashSize() - address)
        return false;
    uint32_t end = address + length;
    switch (scope_) {
    case WriteScope::BANKS:
        return IsBankWriteAllowed(address, length);
    case WriteScope::INSTALL:
        // Wholly inside one of OMOS's own regions.
        for (const Region &region : OwnedRegions()) {
            if (address >= region.offset && end <= region.offset + region.size)
                return true;
        }
        return false;
    case WriteScope::SETTINGS:
        // Wholly inside one settings sector.
        for (uint32_t sector : SettingsSlots()) {
            if (address >= sector && end <= sector + SettingsSlotSize())
                return true;
        }
        return false;
    }
    return false;
}

const Slot *Chip::FindSlot(uint8_t id) const
{
    for (const Slot &slot : Slots()) {
        if (slot.id == id)
            return &slot;
    }
    return nullptr;
}

bool Chip::IsShown(uint8_t layout, uint8_t slot) const
{
    std::array<uint8_t, 4> slots{};
    int count = ListBanks(layout, &slots);
    for (int i = 0; i < count; i++) {
        if (slots[static_cast<size_t>(i)] == slot)
            return true;
    }
    return false;
}

Result Chip::Verify(uint32_t address, const uint8_t *data, uint32_t length, uint32_t *firstDifference)
{
    if (address >= FlashSize() || length > FlashSize() - address)
        return Result::OUT_OF_RANGE;
    std::array<uint8_t, 4096> chunk{};
    for (uint32_t done = 0; done < length;) {
        uint32_t n = length - done < chunk.size() ? length - done : static_cast<uint32_t>(chunk.size());
        if (Result r = Read(address + done, chunk.data(), n); r != Result::OK)
            return r;
        for (uint32_t k = 0; k < n; k++) {
            if (chunk[k] != data[done + k]) {
                if (firstDifference)
                    *firstDifference = address + done + k;
                return Result::MISMATCH;
            }
        }
        done += n;
    }
    return Result::OK;
}

Result Chip::IsErased(uint32_t address, uint32_t length, bool *erased)
{
    if (address >= FlashSize() || length > FlashSize() - address)
        return Result::OUT_OF_RANGE;
    std::array<uint8_t, 4096> chunk{};
    *erased = true;
    for (uint32_t done = 0; done < length;) {
        uint32_t n = length - done < chunk.size() ? length - done : static_cast<uint32_t>(chunk.size());
        if (Result r = Read(address + done, chunk.data(), n); r != Result::OK)
            return r;
        for (uint32_t k = 0; k < n; k++) {
            if (chunk[k] != 0xFF) {
                *erased = false;
                return Result::OK;
            }
        }
        done += n;
    }
    return Result::OK;
}

}  // namespace omos::chip
