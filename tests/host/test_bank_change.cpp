// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Changing a bank safely (src/bank_change, decision 62): the order of the saves and the flash work, what stops a change, and
// a power cut at every flash write cycle of a write and an erase of the auto-boot bank. And the settings of a newer OMOS,
// which this one neither reads nor overwrites.

#include <algorithm>
#include <array>
#include <vector>

#include "../../src/bank_change/bank_change.hpp"
#include "../../src/install/install.hpp"
#include "helpers.hpp"
#include "settings_010.hpp"
#include "sim_aladdin.hpp"
#include "test.hpp"

namespace {

using namespace omos;
using bank_change::Consent;
using chip::Result;

constexpr uint8_t SLOT = 3;  // on both chips a 256 KiB user bank

// An image that programs few bytes (the rest FF), so cutting at every write cycle stays quick: a run in each 16 KiB.
std::vector<uint8_t> Image(uint32_t size, uint8_t seed)
{
    std::vector<uint8_t> image(size, 0xFF);
    for (uint32_t at = 0; at < size; at += 0x4000) {
        for (uint32_t i = 0; i < 3; i++)
            image[at + i * 0x1000] = static_cast<uint8_t>(seed + at / 0x4000 + i);
    }
    return image;
}

std::array<uint8_t, 32> Hash(uint8_t seed)  // a stand-in for the SHA-256: the settings only store it
{
    std::array<uint8_t, 32> hash{};
    hash.fill(seed);
    return hash;
}

template <typename Sim, typename Driver>
void Prepare(Sim &sim, const std::vector<uint8_t> &old)
{
    Driver d(sim);
    test::AllowSettings(d);
    std::copy(old.begin(), old.end(), sim.flash.begin() + d.FindSlot(SLOT)->offset);
    settings::Settings s;
    s.defaultSlot = SLOT;
    settings::SetName(&s, SLOT, "old");
    settings::RecordHash(&s, SLOT, Hash(1).data());
    CHECK(settings::Save(d, s) == Result::OK && settings::Save(d, s) == Result::OK);  // both copies name it
    sim.operations.clear();
}

// The change as the manager makes it: image (empty: an erase) into SLOT.
template <typename Driver>
Result Change(Driver &d, const std::vector<uint8_t> &image)
{
    settings::Loaded l{};
    if (Result r = settings::Load(d, &l); r != Result::OK)
        return r;
    settings::Settings current = l.settings;
    bank_change::Begun begun;
    if (Result r = bank_change::Begin(d, &current, SLOT, Consent::ASK, &begun); r != Result::OK)
        return r;
    const chip::Slot *bank = d.FindSlot(SLOT);
    Result r = image.empty() ? d.EraseRange(bank->offset, bank->size) : bank_change::WriteImage(d, SLOT, image);
    if (r != Result::OK)
        return r;
    if (image.empty())
        bank_change::RecordErased(&current, SLOT);
    else
        bank_change::RecordWritten(&current, SLOT, "new", Hash(2).data(), begun);
    return settings::Save(d, current);
}

// A power cut at every write cycle of the change: the settings never call a bank good, and never auto-boot it, unless it
// holds the whole old or the whole new image.
template <typename Sim, typename Driver>
void CutEverywhere(bool erase)
{
    Sim base;
    std::vector<uint8_t> old, image;
    uint32_t offset, size;
    {
        Driver d(base);
        offset = d.FindSlot(SLOT)->offset;
        size = d.FindSlot(SLOT)->size;
    }
    old = Image(size, 0x10);
    if (!erase)
        image = Image(size, 0x60);
    std::vector<uint8_t> done = erase ? std::vector<uint8_t>(size, 0xFF) : image;
    Prepare<Sim, Driver>(base, old);
    long total;
    {
        Sim sim = base;
        long before = sim.flashWrites;
        Driver d(sim);
        test::AllowSettings(d);
        CHECK(Change(d, image) == Result::OK);
        total = sim.flashWrites - before;
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK && !settings::IsUnfinished(l.settings, SLOT));
        CHECK(l.settings.defaultSlot == (erase ? 0 : SLOT));
        CHECK(std::strcmp(settings::NameOf(l.settings, SLOT), erase ? "" : "new") == 0);
    }
    int oldSeen = 0, unfinished = 0, halfWritten = 0, newSeen = 0;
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
                static_cast<void>(Change(d, image));  // the console dies somewhere in here
            }
            sim.PowerCycle();
            Driver d(sim);
            test::AllowSettings(d);
            settings::Loaded l{};
            CHECK(settings::Load(d, &l) == Result::OK && l.source != settings::Source::DEFAULTS);
            bool isOld = std::equal(old.begin(), old.end(), sim.flash.begin() + offset);
            bool isNew = std::equal(done.begin(), done.end(), sim.flash.begin() + offset);
            bool marked = settings::IsUnfinished(l.settings, SLOT);
            const uint8_t *hash = nullptr;
            bool recorded = settings::RecordedHash(l.settings, SLOT, &hash);
            bool saysOld = recorded && hash[0] == 1 && l.settings.defaultSlot == SLOT;
            bool saysNew = erase ? !recorded && !marked && l.settings.defaultSlot == 0 : recorded && hash[0] == 2 && l.settings.defaultSlot == SLOT;
            bool right = marked ? l.settings.defaultSlot == 0 && !recorded : (saysOld && isOld) || (saysNew && isNew);
            if (!right)
                std::printf("  cut %ld of %ld (tear %d): bank old %d new %d, marked %d, default %u\n", cut, total, tear, isOld, isNew, marked,
                            l.settings.defaultSlot);
            CHECK(right);
            CHECK(isOld || isNew || marked);
            oldSeen += saysOld;
            unfinished += marked;
            halfWritten += !isOld && !isNew;
            newSeen += !marked && saysNew;
            // Nothing outside the bank and the settings changed.
            for (const auto &op : sim.operations) {
                bool inBank = op.address >= offset && op.address < offset + size;
                bool inSettings = false;
                for (uint32_t slot : d.SettingsSlots())
                    inSettings = inSettings || (op.address >= slot && op.address < slot + d.SettingsSlotSize());
                if (!inBank && !inSettings)
                    CHECK(false);
            }
            // Done again, it finishes.
            if (marked && (cut % 97 == 0 || cut > total - 4)) {
                CHECK(Change(d, image) == Result::OK && settings::Load(d, &l) == Result::OK && !settings::IsUnfinished(l.settings, SLOT));
                CHECK(std::equal(done.begin(), done.end(), sim.flash.begin() + offset));
            }
        }
    }
    CHECK(oldSeen > 0 && unfinished > 0 && halfWritten > 0 && newSeen > 0);
}

// A copy a newer OMOS wrote, whole: version 2 of the envelope, or version 3 of the record.
template <typename Sim, typename Driver>
void PlaceNewer(Sim &sim, int which, bool newEnvelope, bool damaged = false, uint8_t layout = 0, uint8_t unfinished = 0, uint8_t backupSeed = 0, uint32_t generation = 50)
{
    Driver d(sim);
    uint32_t at = d.SettingsSlots()[static_cast<size_t>(which)];
    settings::Settings s;
    s.layout = layout;
    if (unfinished != 0)
        settings::MarkUnfinished(&s, unfinished);
    std::vector<uint8_t> slot(d.SettingsSlotSize(), 0xFF);
    uint8_t *record = slot.data();
    if (d.SettingsEnvelope()) {
        settings::Backup backup{};
        backup.fill(backupSeed);
        settings::EncodeEnvelope(s, generation, slot.data(), true, backupSeed != 0 ? &backup : nullptr);
        record = slot.data() + settings::ENVELOPE_PAYLOAD;
    } else {
        settings::Encode(s, slot.data());
    }
    auto put32 = [](uint8_t *p, uint32_t v) {
        for (int i = 0; i < 4; i++)
            p[i] = static_cast<uint8_t>(v >> (8 * i));
    };
    if (newEnvelope) {
        slot[4] = 2;
        slot[0x18] = 0x77;  // a field this version does not have
    } else {
        record[4] = 3;
        std::copy_n("0.3.0", 5, record + 20);  // the OMOS that wrote it
        put32(record + 12, settings::Crc32(record + 16, settings::RECORD_SIZE - 16));
        if (d.SettingsEnvelope())
            put32(slot.data() + 0x10, settings::Crc32(record, settings::RECORD_SIZE));
    }
    if (d.SettingsEnvelope())
        put32(slot.data() + 0x3C, settings::Crc32(slot.data(), 0x3C));
    if (damaged)
        (newEnvelope ? slot[0x20] : record[30]) ^= 1;
    std::copy(slot.begin(), slot.end(), sim.flash.begin() + at);
}

template <typename Sim, typename Driver>
void NewerSettingsAreKept(bool newEnvelope)
{
    for (int which : {0, 1}) {
        Sim sim;
        Prepare<Sim, Driver>(sim, Image(0x40000, 0x10));
        PlaceNewer<Sim, Driver>(sim, which, newEnvelope);
        auto before = sim.flash;
        Driver d(sim);
        test::AllowSettings(d);
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK && (which == 0 ? l.newerA : l.newerB) == (newEnvelope ? 2 : 3) && (which == 0 ? l.newerB : l.newerA) == 0);
        CHECK(l.settings.defaultSlot == SLOT);  // the older copy is still read,
        CHECK(settings::Usable(l).defaultSlot == 0 && *settings::NameOf(settings::Usable(l), SLOT) == 0);  // but not used: it may be out of date
        CHECK(std::string(l.newerWriter.data()) == (newEnvelope ? "" : "0.3.0"));
        CHECK(settings::Save(d, l.settings) == Result::NEWER_SETTINGS);
        CHECK(settings::Save(d, l.settings, nullptr, true) == Result::NEWER_SETTINGS);  // the foreign-data yes is not this one
        CHECK(Change(d, Image(0x40000, 0x60)) == Result::NEWER_SETTINGS);                // and the bank is not touched
        if (d.SettingsEnvelope()) {
            settings::Backup backup{};
            backup[0] = 1;
            CHECK(settings::StoreBackup(d, backup, true) == Result::NEWER_SETTINGS);
            CHECK(settings::RemoveBackup(d) == Result::NEWER_SETTINGS);
        }
        CHECK(install::ResetSettings(d, [](const std::string &) {}) == Result::NEWER_SETTINGS);
        CHECK(sim.flash == before);
        CHECK(install::StoredSettingsFormat(d) == (newEnvelope ? 2 : 3));
        // The owner's yes to a reset.
        CHECK(install::ResetSettings(d, [](const std::string &) {}, false, true) == Result::OK);
        CHECK(settings::Load(d, &l) == Result::OK && l.newerA == 0 && l.newerB == 0 && l.settings.defaultSlot == 0);
        CHECK(std::equal(before.begin(), before.begin() + d.SettingsSlots()[0], sim.flash.begin()) &&  // nothing but the settings changed
              std::equal(before.begin() + d.SettingsSlots()[1] + d.SettingsSlotSize(), before.end(), sim.flash.begin() + d.SettingsSlots()[1] + d.SettingsSlotSize()));
        CHECK(settings::Save(d, l.settings) == Result::OK);
        // A damaged one is not whole: an ordinary bad copy, which a save replaces.
        Sim torn;
        Prepare<Sim, Driver>(torn, Image(0x40000, 0x10));
        PlaceNewer<Sim, Driver>(torn, which, newEnvelope, true);
        Driver td(torn);
        test::AllowSettings(td);
        CHECK(settings::Load(td, &l) == Result::OK && l.newerA == 0 && l.newerB == 0);
        CHECK(settings::Save(td, l.settings) == Result::OK);
    }
}

}  // namespace

// PROTECTED (decision 62): a bank being changed never looks whole after a power cut, and never boots by itself.
TEST(BankWriteSurvivesAPowerCutAtEveryWriteXenium) { CutEverywhere<test::SimXenium, xenium::Driver>(false); }
TEST(BankWriteSurvivesAPowerCutAtEveryWriteAladdin) { CutEverywhere<test::SimAladdin, aladdin::Driver>(false); }
TEST(BankEraseSurvivesAPowerCutAtEveryWriteXenium) { CutEverywhere<test::SimXenium, xenium::Driver>(true); }
TEST(BankEraseSurvivesAPowerCutAtEveryWriteAladdin) { CutEverywhere<test::SimAladdin, aladdin::Driver>(true); }

// The bar keeps moving through a bank's erase, write and check: no phase goes further than 64 KiB without a word, or backwards.
TEST(ABankWriteKeepsItsProgressMoving)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    chip::Geometry geometry;
    CHECK(d.QueryChip(&geometry) == Result::OK);
    const chip::Slot *bank = d.FindSlot(SLOT);
    std::vector<uint8_t> image(bank->size, 0x5A);
    std::vector<std::string> phases;
    uint32_t last = 0;
    CHECK(bank_change::WriteImage(d, SLOT, image, [&](const char *step, uint32_t done, uint32_t total) {
        if (phases.empty() || phases.back() != step) {
            phases.push_back(step);
            last = 0;
        }
        CHECK(total == bank->size && done >= last && done - last <= 0x10000);
        last = done;
    }) == Result::OK);
    CHECK(phases == (std::vector<std::string>{"ERASING", "WRITING", "CHECKING"}));
    CHECK(last == bank->size);
}

// PROTECTED (decision 63): settings a newer OMOS wrote are never overwritten without the owner's yes to a reset.
TEST(NewerSettingsAreNeverOverwritten)
{
    NewerSettingsAreKept<test::SimXenium, xenium::Driver>(true);
    NewerSettingsAreKept<test::SimXenium, xenium::Driver>(false);
    NewerSettingsAreKept<test::SimAladdin, aladdin::Driver>(false);
}

// The bank layout and the unfinished marks of a newer OMOS's settings are used, so its larger banks are not shown in pieces and a bank it left
// unfinished is not booted.
TEST(NewerSettingsGiveTheirLayoutAndMarks)
{
    for (bool newEnvelope : {false, true}) {
        test::SimXenium sim;
        Prepare<test::SimXenium, xenium::Driver>(sim, Image(0x40000, 0x10));
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, 1, newEnvelope, false, 2, 8);
        xenium::Driver d(sim);
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK && l.newerB == (newEnvelope ? 2 : 3) && l.newerLayoutKnown);
        settings::Settings s = settings::Usable(l);
        CHECK(s.layout == 2 && settings::IsUnfinished(s, 8) && !settings::IsUnfinished(s, 3));
    }
}

// The reset of a newer OMOS's settings, the power cut at the flash write cycles, lost and torn: the newer settings are there, or settings that
// name no auto-boot bank and hold the newer copy's backup when it can be read, else none. The older copy beside them, out of date, never takes over.
template <typename Sim, typename Driver>
void NewerResetWithPowerCuts(int which, bool newEnvelope, uint8_t backupSeed = 0)
{
    Sim base;
    Prepare<Sim, Driver>(base, Image(0x40000, 0x10));
    {
        Driver d(base);
        test::AllowSettings(d);
        if (d.SettingsEnvelope()) {
            settings::Backup backup{};
            backup.fill(0x5A);
            CHECK(settings::StoreBackup(d, backup, false) == Result::OK);
            settings::Loaded l{};
            CHECK(settings::Load(d, &l) == Result::OK && settings::Save(d, l.settings) == Result::OK);  // in both copies
        }
    }
    PlaceNewer<Sim, Driver>(base, which, newEnvelope, false, 0, 0, backupSeed);
    auto reset = [](Sim &sim) {
        Driver d(sim);
        test::AllowSettings(d);
        return install::ResetSettings(d, [](const std::string &) {}, false, true);
    };
    long total = 0;
    {
        Sim sim = base;
        long before = sim.flashWrites;
        CHECK(reset(sim) == Result::OK);
        total = sim.flashWrites - before;
    }
    int newer = 0, defaults = 0;
    for (bool tear : {false, true}) {
        for (long cut = 1; cut <= total + 1; cut++) {
            if (!test::CutPointSelected(cut, total + 1))
                continue;
            Sim sim = base;
            sim.writesUntilCut = cut;
            sim.tearAtCut = tear;
            static_cast<void>(reset(sim));
            sim.PowerCycle();
            Driver d(sim);
            settings::Loaded l{};
            CHECK(settings::Load(d, &l) == Result::OK && (l.Newer() || (l.settings.defaultSlot == 0 && l.backup == (backupSeed != 0) && !l.backupConflict)));
            // A newer copy's readable backup is there at every point; the older copy's (0x5A) never comes back.
            if (backupSeed != 0)
                CHECK((l.Newer() ? l.newerBackup == settings::NewerBackup::READABLE && l.newerBackupImage[7] == backupSeed : l.backupImage[7] == backupSeed));
            CHECK(cut <= total || !l.Newer());
            newer += l.Newer();
            defaults += !l.Newer();
        }
    }
    CHECK(newer > 0 && defaults > 0);
}

// PROTECTED (decision 63)
TEST(NewerSettingsResetSurvivesAPowerCut)
{
    for (int which : {0, 1}) {
        NewerResetWithPowerCuts<test::SimXenium, xenium::Driver>(which, true);
        NewerResetWithPowerCuts<test::SimXenium, xenium::Driver>(which, false);
        NewerResetWithPowerCuts<test::SimXenium, xenium::Driver>(which, false, 0x33);
        NewerResetWithPowerCuts<test::SimAladdin, aladdin::Driver>(which, false);
    }
}

// Newer copies in both slots: the newest one's fields and backup count, and a reset keeps that backup. A backup that cannot be read is UNKNOWN.
TEST(TheNewestNewerCopyCounts)
{
    using settings::NewerBackup;
    for (int newest : {0, 1}) {
        test::SimXenium sim;
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, newest, false, false, 2, 0, 0x33, 60);
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, 1 - newest, false, false, 1, 0, 0x44, 59);
        xenium::Driver d(sim);
        test::AllowSettings(d);
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK && l.newerA == 3 && l.newerB == 3 && l.newestIsA == (newest == 0));
        CHECK(l.newerLayout == 2 && l.newerBackup == NewerBackup::READABLE && l.newerBackupImage[0] == 0x33);
        CHECK(install::ResetSettings(d, [](const std::string &) {}, false, true) == Result::OK);
        CHECK(settings::Load(d, &l) == Result::OK && !l.Newer() && l.backup && l.backupImage[0] == 0x33 && !l.backupResidual);
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, newest, true, false, 0, 0, 0x33, 70);
        CHECK(settings::Load(d, &l) == Result::OK && l.newerBackup == NewerBackup::UNKNOWN);
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, newest, false, false, 0, 0, 0x33, 70);
        sim.flash[d.SettingsSlots()[static_cast<size_t>(newest)] + settings::ENVELOPE_EEPROM] ^= 1;
        CHECK(settings::Load(d, &l) == Result::OK && l.newerBackup == NewerBackup::UNKNOWN);
        PlaceNewer<test::SimXenium, xenium::Driver>(sim, newest, false, false, 0, 0, 0, 70);
        CHECK(settings::Load(d, &l) == Result::OK && l.newerBackup == NewerBackup::NONE);
    }
}

// PROTECTED (decision 63): 0.1.0's settings, byte for byte: every bank, name, recorded hash and the auto-boot bank are there, and a save keeps them.
TEST(SettingsOf010KeepEveryBank)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    test::AllowSettings(d);
    std::vector<uint8_t> slot(settings::ENVELOPE_SIZE, 0xFF);
    std::copy(std::begin(test::ENVELOPE_010_HEADER), std::end(test::ENVELOPE_010_HEADER), slot.begin());
    std::copy(std::begin(test::RECORD_010_XENIUM), std::end(test::RECORD_010_XENIUM), slot.begin() + settings::ENVELOPE_PAYLOAD);
    slot[settings::ENVELOPE_COMMIT] = 0;
    std::copy(slot.begin(), slot.end(), sim.flash.begin() + d.SettingsSlots()[0]);
    settings::Loaded l{};
    for (int saved = 0; saved < 2; saved++) {
        CHECK(settings::Load(d, &l) == Result::OK && !l.Newer() && l.source != settings::Source::DEFAULTS);
        settings::Settings s = settings::Usable(l);
        CHECK(s.sequence == 7u + static_cast<uint32_t>(saved) && s.layout == 2 && s.defaultSlot == 4 && s.timeoutSeconds == 9);
        CHECK(std::string(settings::NameOf(s, 3)) == "Red OXOS" && std::string(settings::NameOf(s, 4)) == "Blue OXOS" && std::string(settings::NameOf(s, 8)) == "Big 512");
        const uint8_t *hash = nullptr;
        CHECK(settings::RecordedHash(s, 3, &hash) && std::equal(hash, hash + 16, test::RECORD_010_XENIUM + 256));
        CHECK(!settings::RecordedHash(s, 4, &hash) && !settings::IsUnfinished(s, 4) && settings::RecordedHash(s, 8, &hash));
        std::array<uint8_t, 4> shown{};
        CHECK(d.ListBanks(s.layout, &shown) == 3);
        CHECK(settings::Save(d, s) == Result::OK);
    }
    test::SimAladdin aladdinSim;
    aladdin::Driver a(aladdinSim);
    std::copy(std::begin(test::RECORD_010_ALADDIN), std::end(test::RECORD_010_ALADDIN), aladdinSim.flash.begin() + a.SettingsSlots()[0]);
    CHECK(settings::Load(a, &l) == Result::OK && l.source == settings::Source::COPY_A && l.settings.defaultSlot == 3 &&
          std::string(settings::NameOf(l.settings, 3)) == "Red OXOS");
}

TEST(TheUnfinishedMarkIsNoHash)
{
    settings::Settings s;
    settings::MarkUnfinished(&s, 7);
    const uint8_t *hash = nullptr;
    CHECK(settings::IsUnfinished(s, 7) && !settings::RecordedHash(s, 7, &hash) && !settings::IsUnfinished(s, 6));
    test::SimXenium sim;
    xenium::Driver d(sim);
    uint8_t record[settings::RECORD_SIZE];
    settings::Encode(s, record);
    CHECK(std::memcmp(record + 256 + 4 * 16, "OMOS-UNFINISHED!", 16) == 0);
    settings::Settings back;
    CHECK(settings::Decode(record, d, &back) && settings::IsUnfinished(back, 7));
    settings::RecordHash(&back, 7, Hash(9).data());
    CHECK(!settings::IsUnfinished(back, 7) && settings::RecordedHash(back, 7, &hash));
    settings::MarkUnfinished(&s, 2);  // not a user bank: nothing happens
    CHECK(!settings::IsUnfinished(s, 2));
}

TEST(AChangeThatCannotSaveFirst)
{
    std::vector<uint8_t> image = Image(0x40000, 0x60);
    // Another firmware's data in the slot the save would use: asked first; kept, the change goes on without the mark, unless
    // the settings auto-boot the bank.
    for (bool autoBoot : {false, true}) {
        test::SimXenium sim;
        xenium::Driver d(sim);
        test::AllowSettings(d);
        settings::Settings s;
        s.defaultSlot = autoBoot ? SLOT : 5;
        std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
        settings::EncodeEnvelope(s, 7, slot.data(), false);
        std::copy(slot.begin(), slot.end(), sim.flash.begin() + xenium::SETTINGS_SLOT_A);
        std::fill_n(sim.flash.begin() + xenium::SETTINGS_SLOT_B, 100, uint8_t(0x42));
        auto before = sim.flash;
        bank_change::Begun begun;
        CHECK(bank_change::Begin(d, &s, SLOT, Consent::ASK, &begun) == Result::FOREIGN_DATA && !begun.marked);
        CHECK(bank_change::Begin(d, &s, SLOT, Consent::WITHOUT_MARK, &begun) == (autoBoot ? Result::FOREIGN_DATA : Result::OK));
        CHECK(!begun.marked && sim.flash == before && !settings::IsUnfinished(s, SLOT));
        CHECK(bank_change::Begin(d, &s, SLOT, Consent::REPLACE, &begun) == Result::OK && begun.marked && begun.autoBoot == autoBoot);
        CHECK(settings::IsUnfinished(s, SLOT) && s.defaultSlot == (autoBoot ? 0 : 5));
    }
    // A build that saves no settings: the same rule.
    for (bool autoBoot : {false, true}) {
        test::SimXenium sim;
        xenium::Driver d(sim);
        test::AllowSettings(d);
        settings::Settings s;
        s.defaultSlot = autoBoot ? SLOT : 0;
        CHECK(settings::Save(d, s) == Result::OK);
        d.SetSettingsWrites(false);
        bank_change::Begun begun;
        CHECK(bank_change::Begin(d, &s, SLOT, Consent::ASK, &begun) == (autoBoot ? Result::NOT_QUALIFIED : Result::OK) && !begun.marked);
    }
    // A settings sector that will not erase: the bank is not touched.
    test::SimXenium sim;
    Prepare<test::SimXenium, xenium::Driver>(sim, Image(0x40000, 0x10));
    sim.failSector = xenium::SETTINGS_SLOT_A;
    xenium::Driver d(sim);
    test::AllowSettings(d);
    CHECK(Change(d, image) != Result::OK);
    CHECK(!test::AnyOperationIn(sim, 0, 0x40000));
}
