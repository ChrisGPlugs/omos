// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host unit tests for the chip drivers and the settings format, against the simulated Xenium (sim_xenium.hpp) and the
// simulated 1 MB Aladdin (sim_aladdin.hpp); the EEPROM library's are in test_eeprom.cpp. No test framework (test.hpp):
// each TEST is a function, CHECK counts failures, main prints RESULT: PASSED or FAILED.

#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

#include "../../src/settings/settings.hpp"
#include "../../src/aladdin/aladdin.hpp"
#include "../../src/install/install.hpp"
#include "sha256.hpp"
#include "test.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using test::checks;
using test::failures;
using test::Tests;

namespace {

// Settings writes on the Xenium are off in release builds (spec 4.3); the tests of the settings format turn them on.
void AllowSettings(xenium::Driver &d) { d.SetSettingsWrites(true); }
void AllowSettings(aladdin::Driver &) {}

using xenium::Result;

bool AnyOperationIn(const test::SimXenium &sim, uint32_t start, uint32_t end)
{
    for (const auto &op : sim.operations) {
        uint32_t s = op.address, e = op.address + 1;
        if (op.kind == 'E') {
            uint32_t size;
            test::SimXenium::SectorOf(op.address, &s, &size);
            e = s + size;
        }
        if (s < end && e > start)
            return true;
    }
    return false;
}

TEST(DetectsTheXeniumAndReadsItsStatus)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    CHECK(d.Detect());
    xenium::Status s = d.ReadStatus();
    CHECK(s.bank == 1 && !s.recoverySwitch);
    sim.recoverySwitchOn = true;
    CHECK(d.ReadStatus().recoverySwitch);
    d.SetLed(xenium::Led::BLUE);
    CHECK(sim.led == 4);
}

TEST(TakesTheSectorLayoutFromCfiTopBootReversed)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    xenium::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    CHECK(g.manufacturer == 0x01 && g.device == 0xC4);
    CHECK(g.size == 0x200000 && g.topBoot);
    CHECK(g.sectorCount == 35);
    CHECK(g.sectors[0].start == 0 && g.sectors[0].size == 0x10000);
    CHECK(g.sectors[30].start == 0x1E0000 && g.sectors[30].size == 0x10000);
    CHECK(g.sectors[31].start == 0x1F0000 && g.sectors[31].size == 0x8000);
    CHECK(g.sectors[32].start == 0x1F8000 && g.sectors[32].size == 0x2000);
    CHECK(g.sectors[33].start == 0x1FA000 && g.sectors[33].size == 0x2000);
    CHECK(g.sectors[34].start == 0x1FC000 && g.sectors[34].size == 0x4000);
    CHECK(sim.bank == 1);  // put back
}

TEST(GuardAllowsOnlyUserFlashAndTheSettingsSectors)
{
    CHECK(xenium::IsWriteAllowed(0, 0x100000));
    CHECK(xenium::IsWriteAllowed(0xFFFFF, 1));
    CHECK(!xenium::IsWriteAllowed(0xFFFFF, 2));
    CHECK(!xenium::IsWriteAllowed(0x100000, 1));
    CHECK(!xenium::IsWriteAllowed(0x180000, 0x40000));
    CHECK(!xenium::IsWriteAllowed(0x1C0000, 1));
    CHECK(!xenium::IsWriteAllowed(0x1F0000, 0x8000));
    CHECK(xenium::IsWriteAllowed(0x1F8000, 0x2000));
    CHECK(xenium::IsWriteAllowed(0x1FA000, 0x2000));
    CHECK(xenium::IsWriteAllowed(0x1FA000 + 0x1FFF, 1));
    CHECK(xenium::IsWriteAllowed(0x1F8000, 0x4000));   // slot A: both its sectors (the driver still erases them one by one)
    CHECK(xenium::IsWriteAllowed(0x1FC000, 0x4000));   // slot B
    CHECK(!xenium::IsWriteAllowed(0x1F7FFF, 2));
    CHECK(!xenium::IsWriteAllowed(0x1FBFFF, 2));       // across slots A and B
    CHECK(!xenium::IsWriteAllowed(0x1F8000, 0x8000));  // both slots at once
    CHECK(xenium::IsWriteAllowed(0x1FFFFF, 1));
    CHECK(!xenium::IsWriteAllowed(0x200000, 1));
    CHECK(!xenium::IsWriteAllowed(0, 0));
    CHECK(!xenium::IsWriteAllowed(0x10, 0xFFFFFFFF));  // wraps
    // Every byte of the protected part, alone, outside the settings sectors.
    int allowed = 0;
    for (uint32_t a = xenium::PROTECTED_START; a < xenium::PROTECTED_END; a++)
        allowed += xenium::IsWriteAllowed(a, 1) ? 1 : 0;
    CHECK(allowed == 2 * static_cast<int>(xenium::SETTINGS_SLOT_SIZE));
}

TEST(GuardHoldsAgainstEveryProtectedEraseAndProgram)
{
    test::SimXenium sim;
    for (uint32_t i = xenium::PROTECTED_START; i < xenium::PROTECTED_END; i++)
        sim.flash[i] = static_cast<uint8_t>(i * 7);
    auto before = sim.flash;
    xenium::Driver d(sim);
    xenium::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    int refused = 0;
    for (int i = 0; i < g.sectorCount; i++) {
        const auto &s = g.sectors[static_cast<size_t>(i)];
        if (s.start < xenium::PROTECTED_START || s.start >= xenium::SETTINGS_SLOT_A)  // the settings slots: 0x1F8000 up
            continue;
        CHECK(d.EraseSector(s.start) == Result::PROTECTED);
        CHECK(d.EraseSector(s.start + s.size - 1) == Result::PROTECTED);
        CHECK(d.EraseRange(s.start, s.size) == Result::PROTECTED);
        refused++;
    }
    CHECK(refused == 16);  // 15 sectors of 64 KiB (0x100000-0x1EFFFF) and the 32 KiB one at 0x1F0000
    uint8_t zeros[64] = {};
    for (uint32_t a = xenium::PROTECTED_START; a < xenium::PROTECTED_END; a += 0x1000) {
        if (a >= xenium::SETTINGS_SLOT_A)
            continue;
        CHECK(d.Program(a, zeros, sizeof(zeros)) == Result::PROTECTED);
    }
    // A range that starts in user flash and runs into the manager: refused before anything is erased.
    CHECK(d.EraseRange(0xF0000, 0x20000) == Result::PROTECTED);
    CHECK(d.Program(0xFFFE0, zeros, sizeof(zeros)) == Result::PROTECTED);  // its last 32 bytes are the manager's
    CHECK(sim.operations.empty());
    CHECK(std::memcmp(before.data(), sim.flash.data(), sim.flash.size()) == 0);
    CHECK(!AnyOperationIn(sim, xenium::PROTECTED_START, xenium::PROTECTED_END));
    CHECK(sim.bank == 1);
}

TEST(ErasesProgramsAndVerifiesAUserBank)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    std::vector<uint8_t> image(0x40000);
    for (size_t i = 0; i < image.size(); i++)
        image[i] = static_cast<uint8_t>(i ^ (i >> 8));
    const xenium::Slot *slot4 = xenium::FindSlot(4);
    std::memset(sim.flash.data() + slot4->offset, 0x00, slot4->size);  // used: must be erased first
    CHECK(d.Program(slot4->offset, image.data(), 16) == Result::NOT_ERASED);
    CHECK(d.EraseRange(slot4->offset, slot4->size) == Result::OK);
    bool erased = false;
    CHECK(d.IsErased(slot4->offset, slot4->size, &erased) == Result::OK && erased);
    CHECK(d.Program(slot4->offset, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
    CHECK(d.Verify(slot4->offset, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
    image[1234] ^= 1;
    uint32_t at = 0;
    CHECK(d.Verify(slot4->offset, image.data(), static_cast<uint32_t>(image.size()), &at) == Result::MISMATCH);
    CHECK(at == slot4->offset + 1234);
    CHECK(d.EraseRange(slot4->offset + 0x100, 0x10000) == Result::OUT_OF_RANGE);  // not whole sectors
    CHECK(!AnyOperationIn(sim, 0, slot4->offset) && !AnyOperationIn(sim, slot4->offset + slot4->size, xenium::FLASH_SIZE));
    CHECK(sim.bank == 1);
}

TEST(ReadsAcrossBankWindows)
{
    test::SimXenium sim;
    for (uint32_t i = 0; i < xenium::FLASH_SIZE; i++)
        sim.flash[i] = static_cast<uint8_t>((i * 31) >> 3);
    xenium::Driver d(sim);
    std::vector<uint8_t> out(0x20);
    for (uint32_t a : {0xFFFF0u, 0x17FFF0u, 0x1BFFF0u, 0x1FFFE0u}) {
        CHECK(d.Read(a, out.data(), 0x20) == Result::OK);
        CHECK(std::memcmp(out.data(), sim.flash.data() + a, 0x20) == 0);
    }
    CHECK(d.Read(0x1FFFF0, out.data(), 0x20) == Result::OUT_OF_RANGE);
    CHECK(d.SelectBank(7) == Result::OK);
    CHECK(d.Read(0, out.data(), 4) == Result::OK && sim.bank == 7);
}

TEST(SettingsEncodeAndDecode)
{
    test::SimXenium xsim;
    xenium::Driver xchip(xsim);
    settings::Settings s;
    s.sequence = 9;
    s.layout = xenium::LAYOUT_UPPER_512;
    s.defaultSlot = 8;
    s.timeoutSeconds = 7;
    settings::SetName(&s, 3, "Stock 5838");
    settings::SetName(&s, 8, "Evo\x01X");
    uint8_t rec[settings::RECORD_SIZE];
    settings::Encode(s, rec);
    settings::Settings back;
    CHECK(settings::Decode(rec, xchip, &back));
    CHECK(back.sequence == 9 && back.layout == xenium::LAYOUT_UPPER_512 && back.defaultSlot == 8 && back.timeoutSeconds == 7);
    CHECK(std::strcmp(settings::NameOf(back, 3), "Stock 5838") == 0);
    CHECK(std::strcmp(settings::NameOf(back, 8), "Evo?X") == 0);
    uint8_t sha[32];
    for (int i = 0; i < 32; i++)
        sha[i] = static_cast<uint8_t>(i + 1);
    const uint8_t *got = nullptr;
    CHECK(!settings::RecordedHash(back, 4, &got));
    settings::RecordHash(&s, 4, sha);
    settings::Encode(s, rec);
    CHECK(settings::Decode(rec, xchip, &back) && settings::RecordedHash(back, 4, &got) && std::memcmp(got, sha, 16) == 0);
    settings::RecordHash(&s, 4, nullptr);
    rec[100] ^= 1;
    CHECK(!settings::Decode(rec, xchip, &back));  // CRC
    s.defaultSlot = 5;                      // hidden by the layout (5 and 6 are slot 8 here)
    settings::Encode(s, rec);
    CHECK(!settings::Decode(rec, xchip, &back));
    s.defaultSlot = 0;
    s.layout = 0x05;
    settings::Encode(s, rec);
    CHECK(!settings::Decode(rec, xchip, &back));
    std::array<uint8_t, 4> slots{};
    CHECK(xchip.ListBanks(0, &slots) == 4 && slots[0] == 3 && slots[3] == 6);
    CHECK(xchip.ListBanks(xenium::LAYOUT_LOWER_512, &slots) == 3 && slots[0] == 7 && slots[1] == 5);
    CHECK(xchip.ListBanks(xenium::LAYOUT_ONE_MB, &slots) == 1 && slots[0] == 9);
}

TEST(SettingsKeepTwoCopiesAndSurviveADamagedOne)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    AllowSettings(d);
    settings::Loaded l;
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::DEFAULTS);
    CHECK(l.settings.defaultSlot == 0 && l.settings.layout == 0);

    settings::Settings s = l.settings;
    s.defaultSlot = 4;
    uint32_t where = 0;
    CHECK(settings::Save(d, s, &where) == Result::OK && where == xenium::SETTINGS_SLOT_A);
    s.defaultSlot = 5;
    CHECK(settings::Save(d, s, &where) == Result::OK && where == xenium::SETTINGS_SLOT_B);
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 5);
    CHECK(l.goodA && l.goodB && l.settings.sequence == 2);
    s.defaultSlot = 6;
    CHECK(settings::Save(d, s, &where) == Result::OK && where == xenium::SETTINGS_SLOT_A);

    // The newest copy (A) damaged inside its record: B, the older, is used.
    sim.flash[xenium::SETTINGS_SLOT_A + settings::ENVELOPE_PAYLOAD + 40] ^= 0x5A;
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 5);
    // The next save goes to A again (the slot without the good copy), and B stays.
    s.defaultSlot = 3;
    CHECK(settings::Save(d, s, &where) == Result::OK && where == xenium::SETTINGS_SLOT_A);
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_A && l.settings.defaultSlot == 3);
    // Both damaged: the defaults.
    std::memset(sim.flash.data() + xenium::SETTINGS_SLOT_A, 0xFF, 16);
    sim.flash[xenium::SETTINGS_SLOT_B + settings::ENVELOPE_PAYLOAD + 17] = 0x77;
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::DEFAULTS);
    // Settings writes stayed inside the two slots, and slot A was erased one 8 KiB sector at a time.
    CHECK(!AnyOperationIn(sim, 0, xenium::SETTINGS_SLOT_A));
    bool erasedA1 = false, erasedA2 = false;
    for (const auto &op : sim.operations) {
        erasedA1 = erasedA1 || (op.kind == 'E' && op.address == 0x1F8000);
        erasedA2 = erasedA2 || (op.kind == 'E' && op.address == 0x1FA000);
    }
    CHECK(erasedA1 && erasedA2);
}

TEST(SequenceNumbersSurviveTheWrap)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    AllowSettings(d);
    settings::Settings s;
    std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
    settings::EncodeEnvelope(s, 0xFFFFFFFF, slot.data());
    CHECK(d.EraseRange(xenium::SETTINGS_SLOT_A, xenium::SETTINGS_SLOT_SIZE) == Result::OK);
    CHECK(d.Program(xenium::SETTINGS_SLOT_A, slot.data(), settings::ENVELOPE_SIZE) == Result::OK);
    s.defaultSlot = 6;
    settings::EncodeEnvelope(s, 0, slot.data());
    CHECK(d.EraseRange(xenium::SETTINGS_SLOT_B, xenium::SETTINGS_SLOT_SIZE) == Result::OK);
    CHECK(d.Program(xenium::SETTINGS_SLOT_B, slot.data(), settings::ENVELOPE_SIZE) == Result::OK);
    settings::Loaded l;
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 6);
}

// --- The chip interface and detection

TEST(DetectsEachChipAndNotTheOther)
{
    test::SimXenium xsim;
    test::SimAladdin asim;
    xenium::Driver onXenium(xsim);
    aladdin::Driver aladdinOnXenium(xsim);
    aladdin::Driver onAladdin(asim);
    xenium::Driver xeniumOnAladdin(asim);
    CHECK(onXenium.Detect() && !aladdinOnXenium.Detect());
    CHECK(onAladdin.Detect() && !xeniumOnAladdin.Detect());
    std::unique_ptr<chip::Chip> found = chip::DetectChip(asim);
    CHECK(found != nullptr && found->Kind() == chip::Kind::ALADDIN_1MB);
    found = chip::DetectChip(xsim);
    CHECK(found != nullptr && found->Kind() == chip::Kind::XENIUM);
    // A disabled Aladdin (the console's own flash until power-off) answers neither.
    asim.disabled = true;
    char text[64] = {};
    CHECK(chip::DetectChip(asim, text, sizeof(text)) == nullptr);
    CHECK(std::strcmp(text, "0xEE READS 0xFF, 0xF70F READS 0xFF") == 0);
}

// --- The 1 MB Aladdin

TEST(AladdinReadsTheFlashIdInTheManagerBankAndPutsTheBankBack)
{
    test::SimAladdin sim;
    aladdin::Driver d(sim);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK && g.manufacturer == 0xBF && g.device == 0x5B && g.sectorCount == 256 && g.size == 0x100000);
    // The power-on bank (the pads') until a write: the driver selected the manager's bank to read the ID, then the boot bank.
    CHECK(sim.registerControl && sim.Bank() == 1);
    CHECK(!sim.ioWrites.empty() && sim.ioWrites.front().second == aladdin::VALUE_MANAGER && sim.ioWrites.back().second == aladdin::VALUE_BOOT);
    for (auto &w : sim.ioWrites)
        CHECK(w.first == aladdin::PORT_CONTROL && (w.second & 0x04) != 0);  // never the disable bit
}

TEST(AladdinGuardAllowsOnlyTheUserBankAndTheSettingsSectors)
{
    CHECK(aladdin::IsWriteAllowed(0x080000, 0x40000));
    CHECK(aladdin::IsWriteAllowed(0x07E000, 0x1000) && aladdin::IsWriteAllowed(0x07F000, 0x1000));
    CHECK(!aladdin::IsWriteAllowed(0x07E000, 0x2000));  // across both copies
    CHECK(!aladdin::IsWriteAllowed(0x07DFFF, 2));
    CHECK(!aladdin::IsWriteAllowed(0x000000, 1) && !aladdin::IsWriteAllowed(0x07D000, 0x1000));
    CHECK(!aladdin::IsWriteAllowed(0x0BFFFF, 2) && !aladdin::IsWriteAllowed(0x0C0000, 1) && !aladdin::IsWriteAllowed(0x0FFFFF, 1));
    CHECK(!aladdin::IsWriteAllowed(0x080000, 0) && !aladdin::IsWriteAllowed(0x100000, 1) && !aladdin::IsWriteAllowed(0xFFFFFFFF, 2));

    test::SimAladdin sim;
    aladdin::Driver d(sim);
    const uint8_t zeros[16] = {};
    for (const chip::GuardProbe &probe : d.GuardProbes()) {
        Result r = probe.erase ? d.EraseSector(probe.address) : d.Program(probe.address, zeros, sizeof(zeros));
        CHECK(r == Result::PROTECTED);
    }
    CHECK(d.EraseRange(0x000000, 0x80000) == Result::PROTECTED);
    CHECK(d.EraseRange(0x0C0000, 0x40000) == Result::PROTECTED);
    CHECK(sim.operations.empty());
}

TEST(AladdinErasesProgramsAndVerifiesTheUserBank)
{
    test::SimAladdin sim;
    aladdin::Driver d(sim);
    for (uint32_t i = 0; i < 0x40000; i++)
        sim.flash[0x80000 + i] = static_cast<uint8_t>(i * 7);
    sim.flash[0xC0000] = 0x12;
    CHECK(d.EraseRange(0x80000, 0x40000) == Result::OK);
    bool erased = false;
    CHECK(d.IsErased(0x80000, 0x40000, &erased) == Result::OK && erased);
    int blocks = 0;
    for (auto &op : sim.operations) {
        CHECK(op.address >= 0x80000 && op.address + op.size <= 0xC0000);
        blocks += op.kind == 'B';
    }
    CHECK(blocks == 4 && sim.operations.size() == 4);  // whole 64 KiB blocks
    std::vector<uint8_t> image(0x40000);
    for (size_t i = 0; i < image.size(); i++)
        image[i] = static_cast<uint8_t>((i * 13) ^ (i >> 9));
    CHECK(d.Program(0x80000, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
    uint32_t at = 0;
    CHECK(d.Verify(0x80000, image.data(), static_cast<uint32_t>(image.size()), &at) == Result::OK);
    CHECK(d.Program(0x80000, std::vector<uint8_t>(16, 0xFF).data(), 16) == Result::NOT_ERASED || image[0] == 0xFF);
    CHECK(sim.flash[0xC0000] == 0x12);
    for (auto &op : sim.operations)
        CHECK(op.address >= 0x80000 && op.address < 0xC0000);
    CHECK(sim.Bank() == 1);  // back on the boot bank (where the manager starts)
}

TEST(AladdinReadsAcrossItsBanks)
{
    test::SimAladdin sim;
    aladdin::Driver d(sim);
    for (uint32_t i = 0; i < 0x100000; i++)
        sim.flash[i] = static_cast<uint8_t>(i ^ (i >> 8) ^ (i >> 16));
    std::vector<uint8_t> out(0x100000);
    CHECK(d.Read(0, out.data(), 0x100000) == Result::OK);
    bool same = true;
    for (uint32_t i = 0; i < 0x100000; i++)
        same = same && out[i] == sim.flash[i];
    CHECK(same);
    CHECK(d.Read(0x7FFF8, out.data(), 0x10) == Result::OK && std::memcmp(out.data(), &sim.flash[0x7FFF8], 0x10) == 0);
    CHECK(d.Read(0xFFFF0, out.data(), 0x20) == Result::OUT_OF_RANGE);
    CHECK(sim.Bank() == 1);
    CHECK(d.SelectBank(aladdin::SLOT_USER) == Result::OK);
    CHECK(d.Read(0, out.data(), 4) == Result::OK && sim.Bank() == 3);
    CHECK(d.HandoffToTsop() == Result::OK);
    CHECK(sim.disabled);
}

TEST(AladdinReportsWritesItsFlashRefused)
{
    test::SimAladdin sim;
    aladdin::Driver d(sim);
    sim.wp = false;  // WP# low: every block but the top one refuses
    uint8_t data[4] = {1, 2, 3, 4};
    CHECK(d.Program(0x80000, data, 4) == Result::PROTECTED_BY_CHIP);
    sim.flash[0x81000] = 0;
    CHECK(d.EraseSector(0x81000) == Result::PROTECTED_BY_CHIP);
    CHECK(sim.flash[0x80000] == 0xFF && sim.flash[0x81000] == 0);
    settings::Settings s;
    CHECK(settings::Save(d, s) == Result::PROTECTED_BY_CHIP);
    CHECK(sim.Bank() == 1);
}

TEST(AladdinSettingsUseItsSectorsAndItsOneBank)
{
    test::SimAladdin sim;
    aladdin::Driver d(sim);
    settings::Loaded l;
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::DEFAULTS);
    settings::Settings s = l.settings;
    s.defaultSlot = aladdin::SLOT_USER;
    settings::SetName(&s, aladdin::SLOT_USER, "Stock");
    uint32_t where = 0;
    CHECK(settings::Save(d, s, &where) == Result::OK && where == aladdin::SETTINGS_SECTOR_A);
    CHECK(settings::Save(d, s, &where) == Result::OK && where == aladdin::SETTINGS_SECTOR_B);
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 3);
    CHECK(std::strcmp(settings::NameOf(l.settings, 3), "Stock") == 0);
    for (auto &op : sim.operations)
        CHECK(op.address >= aladdin::SETTINGS_SECTOR_A && op.address < aladdin::SETTINGS_SECTOR_B + 0x1000);
    // A Xenium layout or a default bank the Aladdin does not have is not accepted.
    uint8_t rec[settings::RECORD_SIZE];
    settings::Settings bad = s;
    bad.layout = xenium::LAYOUT_UPPER_512;
    settings::Encode(bad, rec);
    settings::Settings back;
    CHECK(!settings::Decode(rec, d, &back));
    bad = s;
    bad.defaultSlot = 4;
    settings::Encode(bad, rec);
    CHECK(!settings::Decode(rec, d, &back));
    settings::Encode(s, rec);
    CHECK(settings::Decode(rec, d, &back));
    std::array<uint8_t, 4> slots{};
    CHECK(d.ListBanks(0, &slots) == 1 && slots[0] == 3);
}

}  // namespace

// --decode FILE: the record in FILE as the manager reads it (tests/host/Makefile's cross-check with tools/omos_settings.py).
// A record (RECORD_SIZE bytes) or a Xenium envelope (ENVELOPE_SIZE bytes): its fields, as check_settings_format.py expects.
int DecodeFile(const char *path)
{
    std::vector<uint8_t> data(settings::ENVELOPE_SIZE + 1);
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return 2;
    size_t n = std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (n != settings::RECORD_SIZE && n != settings::ENVELOPE_SIZE)
        return 2;
    settings::Settings s;
    test::SimXenium sim;
    xenium::Driver chip(sim);
    uint16_t flags = 0;
    bool envelope = n == settings::ENVELOPE_SIZE;
    if (!(envelope ? settings::DecodeEnvelope(data.data(), chip, &s, &flags) : settings::Decode(data.data(), chip, &s))) {
        std::printf("invalid\n");
        return 1;
    }
    std::printf("sequence=%u layout=%u default=%u timeout=%u", s.sequence, s.layout, s.defaultSlot, s.timeoutSeconds);
    if (envelope)
        std::printf(" flags=%u", flags);
    for (uint8_t slot = 3; slot <= 9; slot++) {
        const uint8_t *h = nullptr;
        std::printf(" name%u=%s", slot, settings::NameOf(s, slot));
        if (settings::RecordedHash(s, slot, &h))
            std::printf(" hash%u=%02x%02x", slot, h[0], h[15]);
    }
    std::printf("\n");
    return 0;
}

// Each scope's guard, on every sector of a chip: what an erase may touch, and that nothing else changes.
template <typename Sim, typename Driver>
void CheckScopes(const char *chipName)
{
    Sim sim;
    for (size_t i = 0; i < sim.flash.size(); i++)
        sim.flash[i] = static_cast<uint8_t>(i * 13 + 1);
    Driver d(sim);
    AllowSettings(d);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    auto inOwned = [&](uint32_t start, uint32_t size) {
        for (const chip::Region &r : d.OwnedRegions()) {
            if (start >= r.offset && start + size <= r.offset + r.size)
                return true;
        }
        return false;
    };
    auto inSettings = [&](uint32_t start, uint32_t size) {
        for (uint32_t sector : d.SettingsSlots()) {
            if (start >= sector && start + size <= sector + d.SettingsSlotSize())
                return true;
        }
        return false;
    };
    for (chip::WriteScope scope : {chip::WriteScope::INSTALL, chip::WriteScope::SETTINGS}) {
        d.SetWriteScope(scope);
        auto before = sim.flash;
        for (int i = 0; i < g.sectorCount; i++) {
            const auto &sector = g.sectors[static_cast<size_t>(i)];
            bool expected = scope == chip::WriteScope::INSTALL ? inOwned(sector.start, sector.size) : inSettings(sector.start, sector.size);
            Result r = d.EraseSector(sector.start);
            if ((r == Result::OK) != expected)
                std::printf("  %s %s: sector %#x erase %s\n", chipName, chip::WriteScopeName(scope), sector.start, chip::ResultName(r));
            CHECK((r == Result::OK) == expected);
        }
        for (uint32_t a = 0; a < sim.flash.size(); a++) {
            bool writable = scope == chip::WriteScope::INSTALL ? inOwned(a, 1) : inSettings(a, 1);
            if (!writable && sim.flash[a] != before[a]) {
                CHECK(!"a byte outside the scope changed");
                break;
            }
        }
        // A program that runs from an owned region into the next part of the flash is refused whole.
        for (const chip::Region &r : d.OwnedRegions()) {
            uint8_t zeros[32] = {};
            CHECK(d.Program(r.offset + r.size - 16, zeros, sizeof(zeros)) == Result::PROTECTED || r.offset + r.size >= d.FlashSize());
        }
    }
    d.SetWriteScope(chip::WriteScope::BANKS);
    CHECK(d.GetWriteScope() == chip::WriteScope::BANKS);
}

TEST(InstallScopeWritesOnlyOmosRegions)
{
    CheckScopes<test::SimXenium, xenium::Driver>("xenium");
    CheckScopes<test::SimAladdin, aladdin::Driver>("aladdin");
    // The recovery bank and the sectors below the settings slots are in no scope; the install scope never reaches a slot.
    test::SimXenium sim;
    xenium::Driver d(sim);
    for (chip::WriteScope scope : {chip::WriteScope::BANKS, chip::WriteScope::INSTALL, chip::WriteScope::SETTINGS}) {
        d.SetWriteScope(scope);
        CHECK(!d.IsWriteAllowed(0x1C0000, 0x10000) && !d.IsWriteAllowed(0x1F0000, 0x8000));
        CHECK(scope != chip::WriteScope::INSTALL || !d.IsWriteAllowed(0x1FC000, 0x4000));
    }
    // The install scope never reaches a user bank or the settings.
    d.SetWriteScope(chip::WriteScope::INSTALL);
    CHECK(!d.IsWriteAllowed(0, 0x1000) && !d.IsWriteAllowed(0x1F8000, 0x2000) && d.IsWriteAllowed(0x100000, 0x80000) && d.IsWriteAllowed(0x180000, 0x40000));
    CHECK(!d.IsWriteAllowed(0x100000, 0xC0000));  // across both regions at once: no
}

// The flash tool's install (src/install) on a simulated chip: an image built like the packer's, and its manifest.
template <size_t N>
struct InstallCase {
    std::vector<uint8_t> image;
    install::Manifest manifest;
    install::Digest sha256File{};
};

install::Digest HostHash(const uint8_t *data, size_t length)
{
    return test::Sha256(data, length);
}

template <size_t N>
InstallCase<N> MakeInstallCase(chip::Chip &chip, const char *version, uint8_t seed)
{
    InstallCase<N> c;
    c.image.assign(N, 0xFF);
    for (const chip::Region &r : chip.OwnedRegions()) {
        for (uint32_t i = 0; i < r.size; i++)
            c.image[r.offset + i] = static_cast<uint8_t>((i * 31 + seed) ^ (i >> 9));
    }
    // The manager's header: 'OMOS' and the version at 48.
    uint8_t *header = c.image.data() + chip.ManagerAddress();
    std::memcpy(header, "OMOS", 4);
    std::memset(header + 48, 0, 16);
    std::memcpy(header + 48, version, std::strlen(version));
    c.manifest.formatVersion = install::MANIFEST_FORMAT_VERSION;
    c.manifest.chip = install::ChipKey(chip.Kind());
    c.manifest.imageSize = N;
    c.manifest.omosVersion = version;
    c.manifest.settingsFormat = settings::VERSION;
    for (const chip::Region &r : chip.OwnedRegions())
        c.manifest.owned.push_back({r.name, r.offset, r.size, HostHash(c.image.data() + r.offset, r.size)});
    for (uint32_t sector : chip.SettingsSlots())
        c.manifest.neverWrite.push_back({"settings", sector, chip.SettingsSlotSize()});
    c.manifest.imageSha256 = HostHash(c.image.data(), c.image.size());
    c.sha256File = c.manifest.imageSha256;
    return c;
}

bool OnlyOwnedChanged(const chip::Chip &chip, const uint8_t *before, const uint8_t *after, size_t size)
{
    for (size_t a = 0; a < size; a++) {
        bool owned = false;
        for (const chip::Region &r : chip.OwnedRegions())
            owned = owned || (a >= r.offset && a < r.offset + r.size);
        if (!owned && before[a] != after[a]) {
            std::printf("  byte %#zx outside OMOS's regions changed\n", a);
            return false;
        }
    }
    return true;
}

template <typename Sim, typename Driver, size_t N>
void CheckInstall(const char *name)
{
    Sim sim;
    for (size_t i = 0; i < N; i++)
        sim.flash[i] = static_cast<uint8_t>(i * 7 + 3);  // user banks, settings, a foreign boot bank: all must survive
    Driver d(sim);
    AllowSettings(d);
    std::vector<std::string> log;
    auto keep = [&](const std::string &line) {
        log.push_back(line);
    };
    CHECK(install::InstalledVersion(d).empty());  // no OMOS header yet
    auto first = MakeInstallCase<N>(d, "0.0.9", 1);
    CHECK(install::CheckImage(d, first.manifest, first.image, &first.sha256File, HostHash).empty());
    install::Plan plan;
    auto before = sim.flash;
    CHECK(install::MakePlan(d, first.manifest, first.image, &plan, nullptr) == Result::OK);
    CHECK(plan.changedBytes == plan.regionBytes);
    install::Outcome out = install::Apply(d, first.manifest, first.image, plan, HostHash, nullptr, keep);
    if (out.result != Result::OK)
        std::printf("  %s: %s\n", name, out.message.c_str());
    CHECK(out.result == Result::OK);
    CHECK(OnlyOwnedChanged(d, before.data(), sim.flash.data(), N));
    CHECK(d.GetWriteScope() == chip::WriteScope::BANKS);
    CHECK(install::InstalledVersion(d) == "0.0.9");

    // The same image again: nothing differs, nothing is written.
    sim.operations.clear();
    CHECK(install::MakePlan(d, first.manifest, first.image, &plan, nullptr) == Result::OK);
    CHECK(plan.changedBytes == 0);
    out = install::Apply(d, first.manifest, first.image, plan, HostHash, nullptr, keep);
    CHECK(out.result == Result::OK && out.sectorsWritten == 0 && sim.operations.empty());

    // An update that changes one sector of the manager writes that sector only.
    auto second = MakeInstallCase<N>(d, "0.0.9", 1);
    uint32_t changed = d.ManagerAddress() + 0x20000;
    second.image[changed] ^= 0x5A;
    second.manifest.owned[0].sha256 = HostHash(second.image.data() + second.manifest.owned[0].offset, second.manifest.owned[0].size);
    second.manifest.imageSha256 = second.sha256File = HostHash(second.image.data(), N);
    CHECK(install::CheckImage(d, second.manifest, second.image, &second.sha256File, HostHash).empty());
    CHECK(install::MakePlan(d, second.manifest, second.image, &plan, nullptr) == Result::OK);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    uint32_t sectorSize = 0;
    for (int i = 0; i < g.sectorCount; i++) {
        const auto &sector = g.sectors[static_cast<size_t>(i)];
        if (changed >= sector.start && changed < sector.start + sector.size)
            sectorSize = sector.size;
    }
    CHECK(plan.changedBytes == sectorSize);
    before = sim.flash;
    out = install::Apply(d, second.manifest, second.image, plan, HostHash, nullptr, keep);
    CHECK(out.result == Result::OK && out.sectorsWritten == 1);
    CHECK(OnlyOwnedChanged(d, before.data(), sim.flash.data(), N));

    // Refusals: damaged image, missing .sha256, wrong manifest, another chip's image, a region the chip does not give OMOS.
    auto damaged = second;
    damaged.image[0x1234 + d.ManagerAddress()] ^= 1;
    CHECK(install::CheckImage(d, damaged.manifest, damaged.image, &damaged.sha256File, HostHash).find("damaged") != std::string::npos);
    CHECK(!install::CheckImage(d, second.manifest, second.image, nullptr, HostHash).empty());
    auto otherChip = second;
    otherChip.manifest.chip = d.Kind() == chip::Kind::XENIUM ? "aladdin1mb" : "xenium";
    CHECK(install::CheckImage(d, otherChip.manifest, otherChip.image, &otherChip.sha256File, HostHash).find("chip") != std::string::npos);
    auto wider = second;
    wider.manifest.owned[0].size += 0x1000;
    CHECK(!install::CheckImage(d, wider.manifest, wider.image, &wider.sha256File, HostHash).empty());
    auto badRegion = second;
    badRegion.manifest.owned[1].sha256[0] ^= 1;
    CHECK(install::CheckImage(d, badRegion.manifest, badRegion.image, &badRegion.sha256File, HostHash).find("region") != std::string::npos);
    auto noSettings = second;
    noSettings.manifest.neverWrite.clear();
    CHECK(!install::CheckImage(d, noSettings.manifest, noSettings.image, &noSettings.sha256File, HostHash).empty());

    // A sector that will not erase: the install stops there, names it, and leaves the scope as it was.
    auto third = MakeInstallCase<N>(d, "0.1.0", 9);
    uint32_t stuck = third.manifest.owned[0].offset + 0x10000;
    // On the Xenium a sector the chip reports failing (DQ5): a worn sector that never finishes holds the driver instead.
    if constexpr (requires { sim.failSector; })
        sim.failSector = stuck;
    else
        sim.stuckSector = stuck;
    log.clear();
    CHECK(install::MakePlan(d, third.manifest, third.image, &plan, nullptr) == Result::OK);
    out = install::Apply(d, third.manifest, third.image, plan, HostHash, nullptr, keep);
    CHECK(out.result != Result::OK && out.failedAddress == stuck);
    char where[16];
    std::snprintf(where, sizeof(where), "%#08x", stuck);
    CHECK(!log.empty() && log.back().find(where) != std::string::npos);
    CHECK(d.GetWriteScope() == chip::WriteScope::BANKS);
    if constexpr (requires { sim.failSector; })
        sim.failSector = UINT32_MAX;
    else
        sim.stuckSector = UINT32_MAX;

    // Settings: the format on the chip, and a reset that erases the settings sectors only. (The test image's bytes fill the
    // Xenium's slots, as another firmware's data would: the owner's yes is given.)
    settings::Settings fresh;
    CHECK(settings::Save(d, fresh, nullptr, true) == Result::OK);
    CHECK(install::StoredSettingsFormat(d) == settings::VERSION);
    before = sim.flash;
    CHECK(install::ResetSettings(d, keep, true) == Result::OK);
    CHECK(install::StoredSettingsFormat(d) == (d.SettingsEnvelope() ? settings::VERSION : 0));  // Xenium: a defaults copy
    for (size_t a = 0; a < N; a++) {
        bool inSettings = false;
        for (uint32_t sector : d.SettingsSlots())
            inSettings = inSettings || (a >= sector && a < sector + d.SettingsSlotSize());
        if (!inSettings && before[a] != sim.flash[a]) {
            CHECK(!"a settings reset changed a byte outside the settings");
            break;
        }
    }
    CHECK(d.GetWriteScope() == chip::WriteScope::BANKS);
}

TEST(InstallWritesOnlyWhatDiffersInOmosRegions)
{
    CheckInstall<test::SimXenium, xenium::Driver, xenium::FLASH_SIZE>("xenium");
    CheckInstall<test::SimAladdin, aladdin::Driver, 0x100000>("aladdin");
    CHECK(install::CompareVersions("0.0.9", "0.0.10") < 0);
    CHECK(install::CompareVersions("0.1.0", "0.0.10") > 0);
    CHECK(install::CompareVersions("0.0.9", "0.0.9") == 0);
    CHECK(install::CompareVersions("unknown", "0.0.1") < 0);
    auto abc = test::Sha256(reinterpret_cast<const uint8_t *>("abc"), 3);
    CHECK(abc[0] == 0xba && abc[1] == 0x78 && abc[31] == 0xad);
}

TEST(IdentifyTakesOnlyChipsOmosInstallsOn)
{
    test::SimXenium xeniumSim;
    chip::Identity x = chip::Identify(xeniumSim);
    CHECK(x.chip != nullptr && x.name == "XENIUM" && x.refusal.empty());
    CHECK(x.flash.find("01 C4") != std::string::npos);
    test::SimAladdin aladdinSim;
    chip::Identity a = chip::Identify(aladdinSim);
    CHECK(a.chip != nullptr && a.name == "ALADDIN 1 MB" && a.flash.find("SST49LF080A") != std::string::npos);
    aladdinSim.flashDevice = 0x4C;  // a 2 MB SST49LF160C behind a CPLD that answers 0x11
    chip::Identity big = chip::Identify(aladdinSim);
    CHECK(big.chip == nullptr && big.refusal.find("2 MB") != std::string::npos);
    aladdinSim.flashDevice = 0x5B;
    aladdinSim.cpldId = 0x69;  // the 2 MB build's CPLD
    chip::Identity big2 = chip::Identify(aladdinSim);
    CHECK(big2.chip == nullptr && big2.refusal.find("2 MB") != std::string::npos && big2.refusal.find("0x69") != std::string::npos);
    aladdinSim.cpldId = 0x00;
    chip::Identity none = chip::Identify(aladdinSim);
    CHECK(none.chip == nullptr && none.refusal.find("0xF70F READS 0x00") != std::string::npos);
}

// Prints each chip's owned regions and settings sectors, one per line, for check_manifest_regions.py.
int PrintRegions()
{
    test::SimXenium xeniumSim;
    test::SimAladdin aladdinSim;
    xenium::Driver xeniumChip(xeniumSim);
    aladdin::Driver aladdinChip(aladdinSim);
    for (auto [name, chip] : {std::pair<const char *, chip::Chip *>{"xenium", &xeniumChip}, {"aladdin1mb", &aladdinChip}}) {
        for (const chip::Region &r : chip->OwnedRegions())
            std::printf("%s owned %s %#x %#x\n", name, r.name, r.offset, r.size);
        for (uint32_t sector : chip->SettingsSlots())
            std::printf("%s settings %#x %#x\n", name, sector, chip->SettingsSlotSize());
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--decode") == 0)
        return DecodeFile(argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "--regions") == 0)
        return PrintRegions();
    for (auto &[name, test] : Tests()) {
        int before = failures;
        test();
        std::printf("%s %s\n", failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d checks, %d failures\nRESULT: %s\n", checks, failures, failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
