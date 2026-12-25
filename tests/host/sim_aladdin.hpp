// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// A simulated 1 MB Aladdin for the host tests: the CPLD's control register and bank map (Aladdin-Lattice's
// 1MB_LPCmod_OSSupport VHDL: docs/aladdin.md) and an SST49LF080A as its datasheet describes it (AA/55 unlock cycles on
// A15-A0, A0 byte program, 90 software ID, 80 AA 55 then 30 sector or 50 block erase, F0 exit; WP# and TBL# pins),
// written independently of xemu's device. Every finished program and erase is logged, so a test can prove nothing reached
// protected flash.
#pragma once

#include <array>
#include <algorithm>
#include <cstdint>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"

namespace omos::test {

class SimAladdin : public chip::Bus {
public:
    struct Operation {
        char kind;         // 'P' program, 'S' sector erase, 'B' block erase
        uint32_t address;  // flash address (an erase: its start)
        uint32_t size;
    };

    SimAladdin() { flash.fill(0xFF); }

    uint8_t In(uint16_t port) override
    {
        if (!disabled && port >= 0xF700 && port <= 0xF71F)
            return cpldId;
        return 0xFF;  // the CPLD answers every I/O read with the flash's pulled-up data lines
    }

    void Out(uint16_t port, uint8_t value) override
    {
        ioWrites.push_back({port, value});
        if (disabled || (port != 0xF70F && port != 0xF71F))
            return;
        bankSelect = value & 3;
        disabled = (value & 4) == 0;
        registerControl = true;
    }

    uint8_t Read(uint32_t offset) override
    {
        uint32_t address = Address(offset);
        if (idMode)
            return (address & 0xFFFFE) != 0 ? 0xFF : (address & 1) ? flashDevice : 0xBF;
        return flash[address];
    }

    // The same bytes as Read one by one, quick while the flash gives its data.
    void ReadBlock(uint32_t offset, uint8_t *out, uint32_t length) override
    {
        if (idMode || length == 0 || Address(offset + length - 1) != Address(offset) + length - 1) {
            Bus::ReadBlock(offset, out, length);
            return;
        }
        std::copy_n(flash.begin() + Address(offset), length, out);
    }

    void Write(uint32_t offset, uint8_t value) override
    {
        flashWrites++;
        if (!powered)
            return;  // after a power cut nothing reaches the flash
        if (writesUntilCut > 0 && --writesUntilCut == 0) {
            powered = false;
            if (!tearAtCut)
                return;  // the cut write is lost
            tearing = true;  // the cut write lands half done
        }
        WriteFlash(offset, value);
        tearing = false;
    }

    // The console is turned off and on: the flash back at its data, the CPLD at its power-on bank, power back.
    void PowerCycle()
    {
        powered = true;
        writesUntilCut = -1;
        idMode = programNext = eraseArmed = false;
        cycle = 1;
        registerControl = disabled = false;
        bankSelect = 3;
    }

    void WriteFlash(uint32_t offset, uint8_t value)
    {
        uint32_t address = Address(offset);
        uint32_t command = address & 0xFFFF;
        if (programNext) {
            programNext = false;
            if (Writable(address)) {
                flash[address] &= tearing ? static_cast<uint8_t>(value | 0xF0) : value;
                operations.push_back({'P', address, 1});
            }
            return;
        }
        if (value == 0xF0 && cycle != 3) {
            idMode = false;
            cycle = 1;
            eraseArmed = false;
            return;
        }
        switch (cycle) {
        case 1:
        case 4: cycle = command == 0x5555 && value == 0xAA ? cycle + 1 : 1; break;
        case 2:
        case 5: cycle = command == 0x2AAA && value == 0x55 ? cycle + 1 : 1; break;
        case 3:
            cycle = 1;
            if (command != 0x5555)
                break;
            if (value == 0xA0)
                programNext = true;
            else if (value == 0x90)
                idMode = true;
            else if (value == 0xF0)
                idMode = false;
            else if (value == 0x80) {
                eraseArmed = true;
                cycle = 4;
            }
            break;
        case 6:
            cycle = 1;
            if (eraseArmed && (value == 0x30 || value == 0x50)) {
                uint32_t size = value == 0x30 ? 0x1000 : 0x10000;
                uint32_t start = address & ~(size - 1);
                if (Writable(start) && !(stuckSector >= start && stuckSector < start + size)) {
                    std::fill(flash.begin() + start, flash.begin() + start + (tearing ? size / 2 : size), 0xFF);
                    operations.push_back({value == 0x30 ? 'S' : 'B', start, size});
                }
            }
            eraseArmed = false;
            break;
        default: cycle = 1; break;
        }
        if (cycle == 1)
            eraseArmed = false;  // a sequence broken off (or finished) disarms the erase
    }

    uint32_t Milliseconds() override { return clock += 1; }

    // The flash address a window offset reaches through the bank (A19 and A18 from the CPLD).
    uint32_t Address(uint32_t offset) const
    {
        bool passA18 = registerControl ? (bankSelect & 2) == 0 : padH0;
        bool a19 = registerControl ? (bankSelect & 2) != 0 : !padH0;
        bool a18 = registerControl ? (bankSelect & 1) != 0 : !padBt;
        if (passA18)
            return offset & 0x7FFFF;
        return (a19 ? 0x80000u : 0) | (a18 ? 0x40000u : 0) | (offset & 0x3FFFF);
    }

    bool Writable(uint32_t address) const { return address >= 0xF0000 ? tbl : wp; }

    // The slot the window shows now: 1 boot, 2 manager, 3 user.
    int Bank() const
    {
        uint32_t base = Address(0);
        return base == 0 ? 2 : base == 0x80000 ? 3 : base == 0xC0000 ? 1 : -1;
    }

    std::array<uint8_t, 0x100000> flash{};
    std::vector<Operation> operations;
    std::vector<std::pair<uint16_t, uint8_t>> ioWrites;
    bool registerControl = false, disabled = false, padH0 = false, padBt = false;
    uint8_t bankSelect = 3;
    bool wp = true, tbl = true;  // the pins high: writes allowed
    uint8_t cpldId = 0x11, flashDevice = 0x5B;  // the 1 MB build: CPLD 0x11, SST49LF080A (0x4C would be the 2 MB SST49LF160C)
    long flashWrites = 0;        // flash write cycles seen
    long writesUntilCut = -1;    // > 0: the power goes at this flash write cycle (counted from 1)
    bool tearAtCut = false;      // the cut write lands half done (an erase: its first half; a program: its low four bits)
    bool powered = true;
    uint32_t stuckSector = UINT32_MAX;  // a worn sector: an erase that covers it leaves its block as it was (for the tests)

private:
    bool tearing = false;  // the write being applied is the cut one
    bool idMode = false, programNext = false, eraseArmed = false;
    int cycle = 1;
    uint32_t clock = 0;
};

}  // namespace omos::test
