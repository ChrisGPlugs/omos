// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The flash tool's install (src/install) on both simulated chips: each write scope's guard, writing only what differs in
// OMOS's regions, and which chips the tool installs on (moved from test_main.cpp, 2026-12-22).

#include <array>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/chip/chip.hpp"
#include "../../src/install/install.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "helpers.hpp"
#include "sha256.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using xenium::Result;
using omos::test::AllowSettings;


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

// The progress of a write: every sector counted once, in order; the bytes never go down, and reach the end of the write and of the reading back.
void CheckSteps(const std::vector<install::Step> &steps, const install::Plan &plan)
{
    uint32_t sector = 0, written = 0, readBack = 0;
    size_t erasing = 0;
    for (const install::Step &step : steps) {
        CHECK(step.region[0] != 0 && step.done <= step.total);
        if (std::string(step.phase) == "READING BACK") {
            CHECK(written == plan.changedBytes && step.total == plan.regionBytes && step.done > readBack);
            readBack = step.done;
            continue;
        }
        CHECK(readBack == 0 && step.total == plan.changedBytes && step.done >= written);
        CHECK(step.sectors == plan.sectors.size() && (step.sector == sector || step.sector == sector + 1));
        erasing += std::string(step.phase) == "ERASING";
        sector = step.sector;
        written = step.done;
    }
    CHECK(sector == plan.sectors.size() && erasing == plan.sectors.size());
    CHECK(written == plan.changedBytes && readBack == plan.regionBytes);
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
    std::vector<install::Step> steps;
    auto watch = [&](const install::Step &step) {
        steps.push_back(step);
    };
    install::Outcome out = install::Apply(d, first.manifest, first.image, plan, HostHash, watch, keep);
    CheckSteps(steps, plan);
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

    // Settings: the format on the chip, and a reset that writes the settings slots only. (The test image's bytes fill the
    // Xenium's slots, as another firmware's data would: the owner's yes is given.)
    settings::Settings fresh;
    CHECK(settings::Save(d, fresh, nullptr, true) == Result::OK);
    CHECK(install::StoredSettingsFormat(d) == settings::VERSION);
    before = sim.flash;
    CHECK(install::ResetSettings(d, keep, true) == Result::OK);
    CHECK(install::StoredSettingsFormat(d) == settings::VERSION);  // a defaults copy, with the banks marked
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
