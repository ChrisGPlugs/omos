// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// What the settings say about the banks when there is no record of them (decision 65, docs/bank_sizes.md section 6): a settings reset
// leaves only TSOP in the list, missing or damaged settings leave found banks, and older settings keep every bank.

#include <algorithm>
#include <vector>

#include "../../src/install/install.hpp"
#include "helpers.hpp"
#include "settings_010.hpp"
#include "sim_aladdin.hpp"
#include "test.hpp"

namespace {

using namespace omos;
using chip::Result;

const install::Log QUIET = [](const std::string &) {};

template <typename Driver>
std::vector<uint8_t> Shown(const Driver &d, const settings::Settings &s)
{
    std::array<uint8_t, 4> slots{};
    int count = d.ListBanks(s.layout, &slots);
    return {slots.begin(), slots.begin() + count};
}

// The flash with every byte outside the settings slots compared.
template <typename Sim, typename Driver>
bool OnlySettingsChanged(Driver &d, const Sim &before, const Sim &after)
{
    for (size_t at = 0; at < before.flash.size(); at++) {
        bool inSettings = false;
        for (uint32_t slot : d.SettingsSlots())
            inSettings = inSettings || (at >= slot && at < slot + d.SettingsSlotSize());
        if (!inSettings && before.flash[at] != after.flash[at])
            return false;
    }
    return true;
}

bool SameBanks(const settings::Settings &a, const settings::Settings &b)
{
    return a.layout == b.layout && a.defaultSlot == b.defaultSlot && a.timeoutSeconds == b.timeoutSeconds && a.names == b.names && a.hashes == b.hashes;
}

// Settings with two named banks, one of them recorded and booting by itself, and a backup where the chip keeps one; both slots used.
template <typename Sim, typename Driver>
settings::Settings Prepare(Sim &sim, uint8_t backupSeed)
{
    for (size_t at = 0; at < 0x40000; at += 0x1000)
        sim.flash[at] = 0x21;
    Driver d(sim);
    test::AllowSettings(d);
    settings::Settings s;
    s.defaultSlot = 3;
    s.timeoutSeconds = 11;
    settings::SetName(&s, 3, "Red");
    std::array<uint8_t, 32> hash{};
    hash.fill(0x31);
    settings::RecordHash(&s, 3, hash.data());
    CHECK(settings::Save(d, s) == Result::OK && settings::Save(d, s) == Result::OK);
    if (d.SettingsEnvelope() && backupSeed != 0) {
        settings::Backup backup{};
        backup.fill(backupSeed);
        CHECK(settings::StoreBackup(d, backup, false) == Result::OK);
    }
    sim.operations.clear();
    return s;
}

template <typename Sim, typename Driver>
void ResetWithPowerCuts(uint8_t backupSeed)
{
    Sim base;
    settings::Settings old = Prepare<Sim, Driver>(base, backupSeed);
    long total = 0;
    {
        Sim sim = base;
        long before = sim.flashWrites;
        Driver d(sim);
        test::AllowSettings(d);
        CHECK(install::ResetSettings(d, QUIET) == Result::OK);
        total = sim.flashWrites - before;
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK && l.source != settings::Source::DEFAULTS);
        for (uint8_t slot : Shown(d, l.settings)) {
            const uint8_t *hash = nullptr;
            CHECK(settings::HasNoRecord(l.settings, slot) && !settings::RecordedHash(l.settings, slot, &hash) && *settings::NameOf(l.settings, slot) == 0);
        }
        CHECK(l.settings.defaultSlot == 0 && l.settings.timeoutSeconds == settings::DEFAULT_TIMEOUT);
        CHECK(OnlySettingsChanged(d, base, sim));
        CHECK(settings::Save(d, l.settings) == Result::OK && settings::Load(d, &l) == Result::OK && settings::HasNoRecord(l.settings, 3));  // a save keeps the mark
    }
    int olds = 0, resets = 0;
    for (bool tear : {false, true}) {
        for (long cut = 1; cut <= total + 1; cut++) {
            if (!test::CutPointSelected(cut, total + 1))
                continue;
            Sim sim = base;
            sim.writesUntilCut = cut;
            sim.tearAtCut = tear;
            {
                Driver d(sim);
                test::AllowSettings(d);
                static_cast<void>(install::ResetSettings(d, QUIET));
            }
            sim.PowerCycle();
            Driver d(sim);
            settings::Loaded l{};
            CHECK(settings::Load(d, &l) == Result::OK);
            bool isOld = SameBanks(l.settings, old), isReset = SameBanks(l.settings, settings::Defaults(d, settings::Banks::TSOP_ONLY));
            CHECK(isOld || isReset);  // never found banks, never half of each
            CHECK(OnlySettingsChanged(d, base, sim));
            CHECK(!l.backupConflict && l.backup == (d.SettingsEnvelope() && backupSeed != 0));
            if (l.backup)
                CHECK(l.backupImage[0] == backupSeed && l.backupImage[255] == backupSeed);
            olds += isOld;
            resets += isReset;
        }
    }
    CHECK(olds > 0 && resets > 0);
}

template <typename Sim, typename Driver>
void MissingSettingsLeaveFoundBanks(bool damaged)
{
    Sim sim;
    if (damaged) {
        Prepare<Sim, Driver>(sim, 0);
        Driver d(sim);
        for (uint32_t slot : d.SettingsSlots())
            sim.flash[slot + (d.SettingsEnvelope() ? settings::ENVELOPE_PAYLOAD : 0) + 40] ^= 0x01;  // in a name: its CRC is wrong
    }
    Driver d(sim);
    test::AllowSettings(d);
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::DEFAULTS);
    std::vector<uint8_t> shown = Shown(d, l.settings);
    CHECK(shown.size() == (d.SettingsEnvelope() ? 4u : 1u));
    for (int saves = 0; saves < 3; saves++) {
        const uint8_t *hash = nullptr;
        for (uint8_t slot : shown)
            CHECK(settings::IsFound(l.settings, slot) && !settings::HasNoRecord(l.settings, slot) && !settings::IsUnfinished(l.settings, slot) &&
                  !settings::RecordedHash(l.settings, slot, &hash));
        if (saves == 1 && d.SettingsEnvelope()) {  // storing a backup saves the settings too
            settings::Backup backup{};
            backup.fill(0x44);
            CHECK(settings::StoreBackup(d, backup, false) == Result::OK && settings::RemoveBackup(d) == Result::OK);
        } else {
            CHECK(settings::Save(d, l.settings) == Result::OK);
        }
        CHECK(settings::Load(d, &l) == Result::OK && l.source != settings::Source::DEFAULTS);
    }
    settings::Rename(&l.settings, 3, "");
    CHECK(settings::IsFound(l.settings, 3));
    settings::Rename(&l.settings, 3, "Mine");
    CHECK(!settings::IsFound(l.settings, 3) && std::string(settings::NameOf(l.settings, 3)) == "Mine");
}

}  // namespace

// PROTECTED (decision 65): a settings reset leaves only TSOP in the list, erases no bank, and keeps the EEPROM backup (decision 48); a power
// cut in it leaves the old settings or the reset.
TEST(ResetLeavesOnlyTsopXenium)
{
    ResetWithPowerCuts<test::SimXenium, xenium::Driver>(0);
    ResetWithPowerCuts<test::SimXenium, xenium::Driver>(0x5A);
}
TEST(ResetLeavesOnlyTsopAladdin) { ResetWithPowerCuts<test::SimAladdin, aladdin::Driver>(0); }

// PROTECTED (decision 65): with the settings missing or damaged every bank is listed as found, and stays so through later saves.
TEST(MissingSettingsLeaveEveryBankFound)
{
    for (bool damaged : {false, true}) {
        MissingSettingsLeaveFoundBanks<test::SimXenium, xenium::Driver>(damaged);
        MissingSettingsLeaveFoundBanks<test::SimAladdin, aladdin::Driver>(damaged);
    }
}

// PROTECTED (decision 65): 0.1.0's and 0.1.1's settings are records: no bank is read as left by a reset, or as found, whether it has a name or not.
TEST(OlderSettingsAreNeverReadAsAReset)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    settings::Settings s;
    CHECK(settings::Decode(test::RECORD_010_XENIUM, d, &s));
    settings::Settings unnamed{};  // what 0.1.1 writes in a reset: the defaults, without marks
    for (const settings::Settings &old : {s, unnamed}) {
        uint8_t record[settings::RECORD_SIZE];
        settings::Encode(old, record);
        settings::Settings back;
        CHECK(settings::Decode(record, d, &back) && SameBanks(back, old));
        for (uint8_t slot = 3; slot <= 9; slot++)
            CHECK(!settings::HasNoRecord(back, slot) && !settings::IsFound(back, slot));
    }
}

// Replacing another firmware's data is no reset the owner chose: the banks are found, not hidden.
TEST(ReplacingForeignDataLeavesFoundBanks)
{
    test::SimXenium sim;
    std::fill_n(sim.flash.begin() + xenium::SETTINGS_SLOT_A, 0x8000, uint8_t(0x42));
    xenium::Driver d(sim);
    test::AllowSettings(d);
    CHECK(install::ResetSettings(d, QUIET, true, false, settings::Banks::FOUND) == Result::OK);
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK && l.source != settings::Source::DEFAULTS && settings::IsFound(l.settings, 6));
}
