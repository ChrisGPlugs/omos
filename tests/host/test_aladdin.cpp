// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The 1 MB Aladdin driver against the simulated chip (sim_aladdin.hpp), and chip detection: each driver takes its own chip
// and not the other (moved from test_main.cpp, 2026-12-22).

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/chip/chip.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "helpers.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using xenium::Result;
using omos::test::AllowSettings;

namespace {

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
