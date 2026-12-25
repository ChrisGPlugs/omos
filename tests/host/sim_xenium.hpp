// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// A simulated Xenium for the host tests, written from OMOS's Xenium specification v0.1 and the 29LV160 data sheets, not
// from the driver or xemu's device: the bank register and LED (OpenXenium's VHDL bank table), and a 01 C4 top-boot flash in
// byte mode (unlock cycles decoded on the low address bits, autoselect with sector protection status, CFI query, program
// clearing bits, sector erase, protected sectors refusing both). Profiles:
//   CLEAN        ports always answer; the Spansion CFI table (4Fh = 03); nothing protected (xemu's default device).
//   GENUINE_ICE  ports always answer; the AMD CFI table (4Fh = 00); sectors 1C0000 and 1D0000 protected (spec 2.7).
//   LEGACY_OX    the stale nibble: an 0xEE/0xEF access after a flash access at an address ending in 0x0-0xD is refused
//                (reads 0xFF, a write is lost), spec 2.3; the Spansion table; nothing protected.
// Faults on top of a profile let the tests reach every refusal. Every chip operation is logged, so a test can prove nothing
// reached an address it must not.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>

#include "../../src/xenium/xenium.hpp"

namespace omos::test {

class SimXenium : public xenium::Bus {
public:
    enum class Profile { CLEAN, GENUINE_ICE, LEGACY_OX };
    struct Operation {
        char kind;         // 'P' program, 'E' erase sector
        uint32_t address;  // chip address (an erase: the sector's start)
    };
    struct Event {
        char kind;  // 'I' port read, 'O' port write, 'R' flash read, 'W' flash write
        uint32_t address;
        uint8_t value;
        bool accepted;  // a port access the board took
        bool exclusive;
    };

    explicit SimXenium(Profile p = Profile::CLEAN) : profile(p)
    {
        BuildCfi();
    }

    // --- Bus

    uint8_t In(uint16_t port) override
    {
        uint8_t value = 0xFF;
        bool accepted = true;
        if (port == xenium::PORT_LED || port == xenium::PORT_BANK) {
            accepted = TakePort(port);
            if (accepted)
                value = port == xenium::PORT_LED ? IdValue() : StatusValue();
        }
        Log('I', port, value, accepted);
        return value;
    }

    void Out(uint16_t port, uint8_t value) override
    {
        bool accepted = true;
        if (port == xenium::PORT_LED || port == xenium::PORT_BANK) {
            accepted = TakePort(port);
            if (accepted && port == xenium::PORT_BANK) {
                int n = bankWriteCount++;
                for (int drop : dropBankWrites)
                    accepted = accepted && drop != n;
                if (dropOuts > 0) {
                    dropOuts--;
                    accepted = false;
                }
            }
            if (accepted && port == xenium::PORT_BANK && forceBankOnOut >= 0) {
                value = static_cast<uint8_t>(forceBankOnOut);
                forceBankOnOut = -1;
            }
            if (accepted && port == xenium::PORT_LED)
                led = value & 7;
            if (accepted && port == xenium::PORT_BANK)
                SetBank(value & 0x0F);
            if (port == xenium::PORT_BANK && exclusiveDepth == 0)
                bankWritesOutsideExclusive++;
        }
        ioWrites.push_back({port, value});
        Log('O', port, value, accepted);
    }

    uint8_t Read(uint32_t offset) override
    {
        nibble = offset & 0x0F;
        if (mode == Mode::READ && !trace && bank != 0)
            return flash.data()[ChipAddress(offset)];
        uint8_t value = ReadFlash(offset);
        Log('R', offset, value, true);
        return value;
    }

    // The same bytes and state as Read one by one; quick while the flash gives its data and nothing is traced.
    void ReadBlock(uint32_t offset, uint8_t *out, uint32_t length) override
    {
        if (trace || Released() || mode != Mode::READ || length == 0 || offset % window.size + length > window.size) {
            Bus::ReadBlock(offset, out, length);
            return;
        }
        std::memcpy(out, flash.data() + ChipAddress(offset), length);
        nibble = (offset + length - 1) & 0x0F;
    }

    void Write(uint32_t offset, uint8_t value) override
    {
        nibble = offset & 0x0F;
        flashWrites++;
        Log('W', offset, value, true);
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

    // The console is turned off and on: the flash back at its data, the bank register at its power-on bank, power back.
    void PowerCycle()
    {
        powered = true;
        writesUntilCut = -1;
        mode = Mode::READ;
        cycle = 0;
        programNext = false;
        SetBank(1);
    }

    uint32_t Milliseconds() override { return clock++; }
    void BeginExclusive() override { exclusiveDepth++; exclusiveRuns++; }
    void EndExclusive() override { exclusiveDepth--; }

    // --- The flash's sector map (the part's, from its data sheet)

    static void SectorOf(uint32_t a, uint32_t *start, uint32_t *size)
    {
        if (a < 0x1F0000) { *start = a & ~0xFFFFu; *size = 0x10000; }
        else if (a < 0x1F8000) { *start = 0x1F0000; *size = 0x8000; }
        else if (a < 0x1FA000) { *start = 0x1F8000; *size = 0x2000; }
        else if (a < 0x1FC000) { *start = 0x1FA000; *size = 0x2000; }
        else { *start = 0x1FC000; *size = 0x4000; }
    }
    uint8_t ProtectionOf(uint32_t chipAddress) const
    {
        uint32_t start, size;
        SectorOf(chipAddress, &start, &size);
        if (auto it = protection.find(start); it != protection.end())
            return it->second;
        if (profile == Profile::GENUINE_ICE && (start == 0x1C0000 || start == 0x1D0000))
            return 1;
        return 0;
    }

    // --- State and faults

    Profile profile;
    std::vector<uint8_t> flash = std::vector<uint8_t>(xenium::FLASH_SIZE, 0xFF);  // on the heap: tests keep several
    std::vector<Operation> operations;
    std::vector<std::pair<uint16_t, uint8_t>> ioWrites;
    std::vector<Event> events;
    bool trace = false;                     // record events (off: large reads stay quick)
    uint32_t stuckSector = UINT32_MAX;      // a worn sector: its erase leaves it as it was, the flash back at its data at once
    uint32_t failSector = UINT32_MAX;       // a sector whose erase and programs fail as the chip reports it: DQ5 until F0
    uint32_t busySector = UINT32_MAX;       // a sector whose erase never finishes: busy status for ever, F0 ignored
    uint32_t commandMask = 0xFFF;           // the address bits a command cycle decodes (all: only the exact addresses work)
    int resets = 0, resetsWhileBusy = 0;    // F0 writes seen, and those sent while an erase was still busy
    uint32_t ignoredProgram = UINT32_MAX;
    long writesUntilCut = -1;               // > 0: the power goes at this flash write cycle (counted from 1)
    bool tearAtCut = false;                 // the cut write lands half done (an erase: half the sector; a program: half the bits)
    bool powered = true;   // a flash address whose program changes nothing, the flash back at its data at once
    uint8_t bank = 1, led = 1;
    bool recoverySwitchOn = false;
    bool idAllFF = false;                   // 0xEE reads 0xFF (no Xenium)
    bool unstable = false;                  // port reads alternate between the value and a corrupted one
    int dropOuts = 0;                       // this many bank writes are lost after the board takes them
    std::vector<int> dropBankWrites;        // these taken bank writes (counted from 0) are lost
    int bankWriteCount = 0;
    int forceBankOnOut = -1;                // the next bank write sets this bank instead
    bool ignoreReset = false;               // F0 does not bring the flash back to its data
    std::array<uint8_t, 2> id = {0x01, 0xC4};
    bool noCfi = false;                     // CFI query reads the data
    std::map<uint32_t, uint8_t> protection; // sector start -> status byte, over the profile's
    int flashWrites = 0;                    // every flash write cycle (commands included)
    int exclusiveDepth = 0, exclusiveRuns = 0, bankWritesOutsideExclusive = 0;
    uint8_t nibble = 0;                     // the last flash access's address bits 3-0 (the CPLD's stale latch)

    // Sets the bank register directly (a board left in this state).
    void SetBank(uint8_t b)
    {
        bank = b;
        if (xenium::FindSlot(b) != nullptr)
            window = *xenium::FindSlot(b);  // 11-15: the window keeps the last valid bank (OpenXenium's VHDL)
    }

    int CountEvents(char kind) const
    {
        int n = 0;
        for (const Event &e : events)
            n += e.kind == kind;
        return n;
    }

private:
    enum class Mode { READ, AUTOSELECT, CFI, FAILED, BUSY };  // FAILED: DQ5 error until F0; BUSY: never finishes

    bool TakePort(uint16_t port)
    {
        bool accepted = profile != Profile::LEGACY_OX || (nibble & 0x0E) == 0x0E;
        nibble = port & 0x0F;  // also when refused
        return accepted;
    }

    uint8_t IdValue()
    {
        uint8_t v = idAllFF ? 0xFF : xenium::XENIUM_ID;
        if (unstable && (unstableCount++ & 1))
            v ^= 0x01;
        return v;
    }

    uint8_t StatusValue()
    {
        uint8_t v = static_cast<uint8_t>((recoverySwitchOn ? 0 : 0x80) | bank);
        if (unstable && (unstableCount++ & 1))
            v ^= 0x02;
        return v;
    }


    bool Released() const { return bank == 0; }

    uint32_t ChipAddress(uint32_t offset) const
    {
        return window.offset + (offset & (window.size - 1));  // the banks' sizes are powers of two
    }

    uint8_t ReadFlash(uint32_t offset)
    {
        if (Released())
            return 0xFF;  // the console's own flash answers now
        uint32_t a = ChipAddress(offset);
        if (mode == Mode::CFI)
            return cfi[(offset >> 1) & 0xFF];
        if (mode == Mode::FAILED || mode == Mode::BUSY) {  // status: DQ7 the complement of the expected bit 7, DQ6 toggling
            toggle ^= 0x40;
            return static_cast<uint8_t>((~expected & 0x80) | toggle | (mode == Mode::FAILED ? 0x20 : 0));
        }
        if (mode == Mode::AUTOSELECT) {
            switch (a & 0xFF) {
            case 0: return id[0];
            case 2: return id[1];
            case 4: return ProtectionOf(a);
            default: return 0;
            }
        }
        return flash[a];
    }

    void WriteFlash(uint32_t offset, uint8_t value)
    {
        if (Released())
            return;
        uint32_t low = offset & commandMask;  // byte mode: A10..A-1 decide command cycles
        if (programNext) {  // the write after A0 is the data, whatever its value (0xF0 included)
            programNext = false;
            uint32_t a = ChipAddress(offset), start, size;
            SectorOf(a, &start, &size);
            if (start == failSector) {
                mode = Mode::FAILED;
                expected = value;
            } else if (ProtectionOf(a) == 0 && a != ignoredProgram) {
                flash[a] &= tearing ? static_cast<uint8_t>(value | 0xF0) : value;  // torn: only the low bits programmed
            }
            operations.push_back({'P', a});
            return;
        }
        if (value == 0xF0) {
            resets++;
            resetsWhileBusy += mode == Mode::BUSY;
            if (!ignoreReset && mode != Mode::BUSY)
                mode = Mode::READ;
            cycle = 0;
            return;
        }
        if (cycle == 0 && low == 0xAA && value == 0x98 && !noCfi) {
            mode = Mode::CFI;
            return;
        }
        switch (cycle) {
        case 0: cycle = (low == 0xAAA && value == 0xAA) ? 1 : 0; break;
        case 1: cycle = (low == 0x555 && value == 0x55) ? 2 : 0; break;
        case 2:
            cycle = 0;
            if (low == 0xAAA && value == 0x90)
                mode = Mode::AUTOSELECT;
            else if (low == 0xAAA && value == 0xA0 && mode == Mode::READ)
                programNext = true;
            else if (low == 0xAAA && value == 0x80 && mode == Mode::READ)
                cycle = 3;
            break;
        case 3: cycle = (low == 0xAAA && value == 0xAA) ? 4 : 0; break;
        case 4: cycle = (low == 0x555 && value == 0x55) ? 5 : 0; break;
        case 5:
            cycle = 0;
            if (value == 0x30) {
                uint32_t a = ChipAddress(offset), start, size;
                SectorOf(a, &start, &size);
                if (start == failSector || start == busySector) {
                    mode = start == failSector ? Mode::FAILED : Mode::BUSY;
                    expected = 0xFF;
                } else if (start != stuckSector && ProtectionOf(a) == 0) {
                    std::memset(flash.data() + start, 0xFF, tearing ? size / 2 : size);  // torn: half the sector erased
                }
                operations.push_back({'E', start});
            }
            break;
        }
    }

    void Log(char kind, uint32_t address, uint8_t value, bool accepted)
    {
        if (trace)
            events.push_back({kind, address, value, accepted, exclusiveDepth > 0});
    }

    // The observed CFI fields 10h-4Fh (spec 2.5), AMD for the genuine ICE, Spansion otherwise.
    void BuildCfi()
    {
        static constexpr uint8_t AMD[64] = {
            0x51, 0x52, 0x59, 0x02, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x36, 0x00, 0x00, 0x07,
            0x00, 0x0a, 0x00, 0x01, 0x00, 0x04, 0x00, 0x15, 0x02, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x40,
            0x00, 0x01, 0x00, 0x20, 0x00, 0x00, 0x00, 0x80, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
            0x50, 0x52, 0x49, 0x31, 0x33, 0x08, 0x02, 0x01, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        };
        static constexpr uint8_t SPANSION[64] = {
            0x51, 0x52, 0x59, 0x02, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x27, 0x36, 0x00, 0x00, 0x03,
            0x00, 0x09, 0x00, 0x05, 0x00, 0x04, 0x00, 0x15, 0x02, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x40,
            0x00, 0x01, 0x00, 0x20, 0x00, 0x00, 0x00, 0x80, 0x00, 0x1e, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
            0x50, 0x52, 0x49, 0x31, 0x33, 0x0c, 0x02, 0x01, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03,
        };
        cfi.fill(0);
        std::memcpy(cfi.data() + 0x10, profile == Profile::GENUINE_ICE ? AMD : SPANSION, 64);
    }

public:
    std::array<uint8_t, 256> cfi{};  // public: tests damage it

private:
    Mode mode = Mode::READ;
    int cycle = 0;
    bool programNext = false;
    bool tearing = false;  // the write being applied is the one the power cut tore
    uint8_t expected = 0xFF, toggle = 0;  // FAILED/BUSY status: the data being written, DQ6's last state
    uint32_t clock = 0;
    xenium::Slot window = *xenium::FindSlot(1);
    unsigned unstableCount = 0;
};

}  // namespace omos::test
