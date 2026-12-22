// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The EEPROM backup in the Xenium's settings envelope (OMOS EEPROM backup design v2, sections 3 and 6; settings addendum
// v0.2, 5.2, 5.3 and 6): stored only when asked, carried forward byte for byte, kept by a settings reset, removed in
// three checked steps, conflicts and leftovers reported, and a power cut at every flash write of a store, a removal and a
// save that carries a backup. The images are synthetic: patterns, not any console's EEPROM.

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/install/install.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using chip::Result;

namespace {

constexpr uint32_t A = xenium::SETTINGS_SLOT_A, B = xenium::SETTINGS_SLOT_B, SIZE = xenium::SETTINGS_SLOT_SIZE;

// A synthetic image: a pattern seeded by seed, so two seeds give two different images.
settings::Backup Fixture(uint8_t seed)
{
    settings::Backup image{};
    for (size_t i = 0; i < image.size(); i++)
        image[i] = static_cast<uint8_t>(i * 37 + seed * 101 + 11);
    return image;
}

std::vector<uint8_t> Envelope(uint32_t generation, uint8_t defaultSlot, const settings::Backup *backup, bool commit = true)
{
    settings::Settings s;
    s.defaultSlot = defaultSlot;
    std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
    settings::EncodeEnvelope(s, generation, slot.data(), true, backup);
    if (!commit)
        slot[settings::ENVELOPE_COMMIT] = 0xFF;
    return slot;
}

void Place(test::SimXenium &sim, uint32_t at, const std::vector<uint8_t> &slot)
{
    std::memcpy(sim.flash.data() + at, slot.data(), slot.size());
}

// True when any 16-byte run of image is somewhere in the settings slots: the privacy check after a removal.
bool AnywhereInSlots(const test::SimXenium &sim, const settings::Backup &image)
{
    for (uint32_t at : {A, B}) {
        auto begin = sim.flash.begin() + at, end = begin + SIZE;
        for (size_t run = 0; run + 16 <= image.size(); run += 16) {
            if (std::search(begin, end, image.begin() + static_cast<long>(run), image.begin() + static_cast<long>(run) + 16) != end)
                return true;
        }
    }
    return false;
}

// True when a log line holds a run of the image's bytes, raw or as hex.
bool InLog(const std::vector<std::string> &log, const settings::Backup &image)
{
    char hex[2 * 8 + 1];
    for (size_t i = 0; i < 8; i++)
        std::snprintf(hex + 2 * i, 3, "%02x", image[0x40 + i]);
    std::string raw(reinterpret_cast<const char *>(image.data()) + 0x40, 8);
    for (const std::string &line : log) {
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower.find(hex) != std::string::npos || line.find(raw) != std::string::npos)
            return true;
    }
    return false;
}

settings::Loaded LoadOf(xenium::Driver &d)
{
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK);
    return l;
}

}  // namespace

TEST(BackupEnvelopeRoundTripAndChecks)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    settings::Backup image = Fixture(1), out{};
    auto slot = Envelope(4, 3, &image);
    settings::Settings s;
    uint16_t flags = 0;
    CHECK(settings::DecodeEnvelope(slot.data(), d, &s, &flags, &out));
    CHECK((flags & settings::FLAG_EEPROM) && out == image && s.defaultSlot == 3);
    auto changed = slot;
    changed[settings::ENVELOPE_EEPROM + 100] ^= 0x01;  // one bit of the backup: its CRC no longer matches
    CHECK(!settings::DecodeEnvelope(changed.data(), d, &s));
    // A store from blank: the copy loads with the backup, and the settings it was given.
    d.SetSettingsWrites(true);
    bool unchanged = true;
    CHECK(settings::StoreBackup(d, image, false, &unchanged) == Result::OK && !unchanged);
    settings::Loaded l = LoadOf(d);
    CHECK(l.backup && l.backupImage == image && !l.backupConflict && !l.backupResidual && l.settings.sequence == 1);
}

TEST(BackupIsStoredOnlyAsAskedAndReplacedOnlyWithTheSecondYes)
{
    test::SimXenium sim;
    Place(sim, B, Envelope(6, 4, nullptr));
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    settings::Backup one = Fixture(1), two = Fixture(2), blank{}, zero{};
    blank.fill(0xFF);
    zero.fill(0x00);
    long before = sim.flashWrites;
    CHECK(settings::StoreBackup(d, blank, true) == Result::NOT_USABLE);
    CHECK(settings::StoreBackup(d, zero, true) == Result::NOT_USABLE);
    CHECK(sim.flashWrites == before);
    uint32_t written = 0;
    CHECK(settings::StoreBackup(d, one, false, nullptr, &written) == Result::OK && written == A);  // the slot without the newest copy
    settings::Loaded l = LoadOf(d);
    CHECK(l.backup && l.backupImage == one && l.settings.defaultSlot == 4 && l.settings.sequence == 7);  // the settings kept
    // The same image again: nothing written.
    before = sim.flashWrites;
    bool unchanged = false;
    CHECK(settings::StoreBackup(d, one, false, &unchanged) == Result::OK && unchanged && sim.flashWrites == before);
    // A different image: refused without the second yes, stored with it.
    CHECK(settings::StoreBackup(d, two, false) == Result::BACKUP_DIFFERS && sim.flashWrites == before);
    CHECK(settings::StoreBackup(d, two, true, &unchanged) == Result::OK && !unchanged);
    l = LoadOf(d);
    CHECK(l.backup && l.backupImage == two && l.settings.sequence == 8);
    // Settings writes off (a build with OMOS_SETTINGS_WRITES=0): refused like any save.
    xenium::Driver off(sim);
    off.SetSettingsWrites(false);
    CHECK(settings::StoreBackup(off, one, true) != Result::OK);
    // No envelope, no backup: the 1 MB Aladdin (owner, answer 7).
    test::SimAladdin asim;
    aladdin::Driver a(asim);
    CHECK(settings::StoreBackup(a, one, true) == Result::UNSUPPORTED);
    CHECK(settings::RemoveBackup(a) == Result::UNSUPPORTED);
}

TEST(BackupIsCarriedForwardByEverySaveAndKeptByAReset)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    settings::Backup image = Fixture(3);
    CHECK(settings::StoreBackup(d, image, false) == Result::OK);
    for (uint8_t n = 0; n < 6; n++) {
        settings::Settings s = LoadOf(d).settings;
        s.defaultSlot = static_cast<uint8_t>(3 + n % 4);
        s.timeoutSeconds = n;
        CHECK(settings::Save(d, s) == Result::OK);
        settings::Loaded l = LoadOf(d);
        CHECK(l.backup && l.backupImage == image && l.settings.timeoutSeconds == n && !l.backupResidual);
    }
    // A settings reset keeps the backup (owner, answer 5), and logs none of its bytes.
    std::vector<std::string> log;
    CHECK(install::ResetSettings(d, [&](const std::string &line) { log.push_back(line); }) == Result::OK);
    settings::Loaded l = LoadOf(d);
    CHECK(l.backup && l.backupImage == image && l.settings.defaultSlot == 0 && l.settings.timeoutSeconds == settings::DEFAULT_TIMEOUT);
    CHECK(!log.empty() && !InLog(log, image));
}

TEST(BackupConflictIsReportedAndOnlyARemovalEndsIt)
{
    settings::Backup one = Fixture(4), two = Fixture(5);
    struct Case {
        const settings::Backup *a, *b;
    } cases[] = {{&one, &two}, {&one, nullptr}, {nullptr, &two}};
    for (const Case &c : cases) {
        test::SimXenium sim;
        Place(sim, A, Envelope(9, 3, c.a));
        Place(sim, B, Envelope(9, 3, c.b));
        xenium::Driver d(sim);
        d.SetSettingsWrites(true);
        settings::Loaded l = LoadOf(d);
        CHECK(l.sameGeneration && l.backupConflict);
        long before = sim.flashWrites;
        CHECK(settings::Save(d, l.settings) == Result::BACKUP_CONFLICT);
        CHECK(settings::StoreBackup(d, one, true) == Result::BACKUP_CONFLICT);
        CHECK(sim.flashWrites == before);  // neither picks one silently
        settings::Removal removal;
        CHECK(settings::RemoveBackup(d, &removal) == Result::OK && removal.saved && removal.erased == 1);
        l = LoadOf(d);
        CHECK(!l.backup && !l.backupConflict && !l.backupResidual && l.settings.defaultSlot == 3);
        CHECK(!AnywhereInSlots(sim, one) && !AnywhereInSlots(sim, two));
    }
    // The same backup in both: no conflict.
    test::SimXenium sim;
    Place(sim, A, Envelope(9, 3, &one));
    Place(sim, B, Envelope(9, 3, &one));
    xenium::Driver d(sim);
    CHECK(!LoadOf(d).backupConflict);
}

TEST(BackupRemovalTakesThreeCheckedSteps)
{
    test::SimXenium sim;
    Place(sim, A, Envelope(2, 5, nullptr));
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    settings::Backup image = Fixture(6);
    settings::Removal removal;
    long before = sim.flashWrites;
    CHECK(settings::RemoveBackup(d, &removal) == Result::OK && removal.nothingToRemove && sim.flashWrites == before);
    CHECK(settings::StoreBackup(d, image, false) == Result::OK);                     // into B, generation 3
    CHECK(settings::Save(d, LoadOf(d).settings) == Result::OK);                      // carried into A, generation 4
    CHECK(AnywhereInSlots(sim, image));
    CHECK(settings::RemoveBackup(d, &removal) == Result::OK && removal.saved && removal.written == B && removal.erased == 1);
    settings::Loaded l = LoadOf(d);
    CHECK(!l.backup && !l.backupResidual && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 5);
    CHECK(l.contentsA == settings::Contents::ERASED);  // the old slot stays erased (owner, answer 3)
    CHECK(!AnywhereInSlots(sim, image));
    // The next save goes to the erased slot as usual, without a backup.
    CHECK(settings::Save(d, l.settings) == Result::OK);
    CHECK(!LoadOf(d).backup);
}

TEST(BackupLeftoversAreReportedNeverTakenBackAndRemoved)
{
    settings::Backup image = Fixture(7);
    struct Case {
        const char *what;
        std::vector<uint8_t> a, b;
        bool residual;
    } cases[] = {
        // Removal step 1 done, step 2 not: the newest copy has none, the older one still has it.
        {"older copy keeps it", Envelope(4, 3, &image), Envelope(5, 3, nullptr), true},
        // A store cut before its commit: the bytes are there, uncommitted.
        {"store not committed", Envelope(4, 3, nullptr), Envelope(5, 3, &image, false), true},
        // Only an uncommitted copy with a backup: no settings at all, the bytes still there.
        {"no good copy", std::vector<uint8_t>(SIZE, 0xFF), Envelope(5, 3, &image, false), true},
        {"none anywhere", Envelope(4, 3, nullptr), Envelope(5, 3, nullptr), false},
    };
    for (const Case &c : cases) {
        test::SimXenium sim;
        Place(sim, A, c.a);
        Place(sim, B, c.b);
        xenium::Driver d(sim);
        d.SetSettingsWrites(true);
        settings::Loaded l = LoadOf(d);
        if (l.backup || l.backupResidual != c.residual)
            std::printf("  case %s: backup %d residual %d\n", c.what, l.backup, l.backupResidual);
        CHECK(!l.backup && l.backupResidual == c.residual);  // never taken back
        settings::Removal removal;
        CHECK(settings::RemoveBackup(d, &removal) == Result::OK && !removal.saved && removal.nothingToRemove == !c.residual);
        l = LoadOf(d);
        CHECK(!l.backup && !l.backupResidual && !AnywhereInSlots(sim, image));
    }
    // Another firmware's data with bytes where OMOS keeps its backup: not OMOS's, not a leftover, never erased.
    test::SimXenium sim;
    for (uint32_t i = 0; i < SIZE; i++)
        sim.flash[A + i] = static_cast<uint8_t>(i * 13 + 1);
    Place(sim, B, Envelope(5, 3, nullptr));
    sim.flash[B + 0x0E] = 0;  // B does not declare A OMOS's
    sim.flash[B + 0x0F] = 0;
    {
        std::vector<uint8_t> slot(sim.flash.begin() + B, sim.flash.begin() + B + SIZE);
        uint32_t crc = settings::Crc32(slot.data(), 0x3C);
        for (int i = 0; i < 4; i++)
            sim.flash[B + 0x3C + static_cast<uint32_t>(i)] = static_cast<uint8_t>(crc >> (8 * i));
    }
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    settings::Loaded l = LoadOf(d);
    CHECK(l.foreignA && !l.backupResidual);
    settings::Removal removal;
    CHECK(settings::RemoveBackup(d, &removal) == Result::OK && removal.nothingToRemove);
}

namespace {

// Runs op on a copy of base with the power cut at every flash write cycle (lost, then torn), power-cycles, and calls
// check with the driver after the power came back. Returns how many cycles a whole op takes.
template <typename Op, typename Check>
long CutEverywhere(const test::SimXenium &base, Op op, Check check)
{
    long total = 0;
    {
        test::SimXenium sim = base;
        xenium::Driver d(sim);
        d.SetSettingsWrites(true);
        CHECK(op(d) == Result::OK);
        total = sim.flashWrites;
    }
    CHECK(total > 100);
    for (bool tear : {false, true}) {
        for (long cut = 1; cut <= total + 1; cut++) {
            if (!test::CutPointSelected(cut, total + 1))
                continue;
            test::SimXenium sim = base;
            sim.writesUntilCut = cut;
            sim.tearAtCut = tear;
            {
                xenium::Driver d(sim);
                d.SetSettingsWrites(true);
                static_cast<void>(op(d));
            }
            sim.PowerCycle();
            xenium::Driver d(sim);
            d.SetSettingsWrites(true);
            check(sim, d, cut, tear);
            CHECK(std::equal(sim.flash.begin(), sim.flash.begin() + A, base.flash.begin()));  // nothing outside the slots
        }
    }
    return total;
}

}  // namespace

// Addendum 6 / design 6: a power cut at every write cycle of a store, from either slot active. After power-on the
// backup is the old state (none) or the new one (exactly the image), never a partial one; settings are unchanged; when
// none is shown and no leftover is reported, the image's bytes are nowhere; a removal then always clears the chip.
TEST(BackupStoreSurvivesAPowerCutAtEveryWrite)
{
    settings::Backup image = Fixture(8);
    for (bool activeA : {true, false}) {
        test::SimXenium base;
        Place(base, activeA ? A : B, Envelope(10, 3, nullptr));
        if (!activeA)
            Place(base, A, Envelope(9, 3, nullptr));
        int oldSeen = 0, newSeen = 0, leftSeen = 0;
        CutEverywhere(
            base, [&](xenium::Driver &d) { return settings::StoreBackup(d, image, false); },
            [&](test::SimXenium &sim, xenium::Driver &d, long cut, bool tear) {
                settings::Loaded l = LoadOf(d);
                bool old = !l.backup && l.settings.sequence == 10;
                bool fresh = l.backup && l.backupImage == image && l.settings.sequence == 11;
                if (!(old || fresh) || l.settings.defaultSlot != 3)
                    std::printf("  store cut %ld tear %d active %c: backup %d generation %lu\n", cut, tear, activeA ? 'A' : 'B', l.backup,
                                static_cast<unsigned long>(l.settings.sequence));
                CHECK((old || fresh) && l.settings.defaultSlot == 3);
                CHECK(fresh || l.backupResidual || !AnywhereInSlots(sim, image));
                oldSeen += old;
                newSeen += fresh;
                leftSeen += old && l.backupResidual;
                if (old) {  // the owner removes what was left, or nothing is there to remove
                    CHECK(settings::RemoveBackup(d) == Result::OK);
                    CHECK(!LoadOf(d).backupResidual && !AnywhereInSlots(sim, image));
                }
            });
        CHECK(oldSeen > 0 && newSeen > 0 && leftSeen > 0);
    }
}

// A power cut at every write cycle of a whole removal (step 1's save, step 2's erase). After power-on: the backup as it
// was (the cut came before step 1 committed), or none with the removal reported unfinished, or none and its bytes
// nowhere; never a different one. Running the removal again always finishes it.
TEST(BackupRemovalSurvivesAPowerCutAtEveryWrite)
{
    settings::Backup image = Fixture(9);
    for (bool activeA : {true, false}) {
        test::SimXenium base;
        Place(base, activeA ? A : B, Envelope(10, 4, &image));
        Place(base, activeA ? B : A, Envelope(9, 4, &image));  // the older copy carries it too, as after a later save
        int keptSeen = 0, unfinishedSeen = 0, doneSeen = 0;
        long total = CutEverywhere(
            base, [&](xenium::Driver &d) { return settings::RemoveBackup(d); },
            [&](test::SimXenium &sim, xenium::Driver &d, long cut, bool tear) {
                settings::Loaded l = LoadOf(d);
                bool kept = l.backup && l.backupImage == image;
                bool unfinished = !l.backup && l.backupResidual;
                bool done = !l.backup && !l.backupResidual && !AnywhereInSlots(sim, image);
                if (!(kept || unfinished || done) || l.settings.defaultSlot != 4)
                    std::printf("  removal cut %ld tear %d active %c: backup %d residual %d\n", cut, tear, activeA ? 'A' : 'B', l.backup,
                                l.backupResidual);
                CHECK((kept || unfinished || done) && l.settings.defaultSlot == 4);
                CHECK(!l.backupConflict);
                keptSeen += kept;
                unfinishedSeen += unfinished;
                doneSeen += done;
                CHECK(settings::RemoveBackup(d) == Result::OK);  // finish (or redo) the removal
                l = LoadOf(d);
                CHECK(!l.backup && !l.backupResidual && !AnywhereInSlots(sim, image) && l.settings.defaultSlot == 4);
            });
        CHECK(keptSeen > 0 && unfinishedSeen > 0 && doneSeen > 0);
        CHECK(total > 0);
    }
}

// A power cut at every write cycle of an ordinary save while a backup is stored: the old settings or the new, the
// backup the same bytes in both, never lost and never changed.
TEST(BackupCarriedThroughASaveSurvivesAPowerCutAtEveryWrite)
{
    settings::Backup image = Fixture(10);
    for (bool activeA : {true, false}) {
        test::SimXenium base;
        Place(base, activeA ? A : B, Envelope(10, 3, &image));
        if (!activeA)
            Place(base, A, Envelope(9, 5, &image));
        settings::Settings next;
        next.defaultSlot = 6;
        CutEverywhere(
            base, [&](xenium::Driver &d) { return settings::Save(d, next); },
            [&](test::SimXenium &, xenium::Driver &d, long cut, bool tear) {
                settings::Loaded l = LoadOf(d);
                bool old = l.settings.sequence == 10 && l.settings.defaultSlot == 3;
                bool fresh = l.settings.sequence == 11 && l.settings.defaultSlot == 6;
                if (!(old || fresh) || !l.backup || l.backupImage != image)
                    std::printf("  save cut %ld tear %d active %c: backup %d generation %lu\n", cut, tear, activeA ? 'A' : 'B', l.backup,
                                static_cast<unsigned long>(l.settings.sequence));
                CHECK((old || fresh) && l.backup && l.backupImage == image && !l.backupConflict);
            });
    }
}
