// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The Xenium's settings envelope (docs/settings_format.md; settings addendum v0.2, sections 5 and 6): its rules, which copy
// a load takes, another firmware's data, the reset, and a power cut at every flash write of a save.

#include <array>
#include <cstring>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/install/install.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "helpers.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using chip::Result;

namespace {

constexpr uint32_t A = xenium::SETTINGS_SLOT_A, B = xenium::SETTINGS_SLOT_B, SIZE = xenium::SETTINGS_SLOT_SIZE;

std::vector<uint8_t> Envelope(uint32_t generation, uint8_t defaultSlot = 0, bool otherSlotOmos = true)
{
    settings::Settings s;
    s.defaultSlot = defaultSlot;
    std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
    settings::EncodeEnvelope(s, generation, slot.data(), otherSlotOmos);
    return slot;
}

void Place(test::SimXenium &sim, uint32_t at, const std::vector<uint8_t> &slot)
{
    std::memcpy(sim.flash.data() + at, slot.data(), slot.size());
}

// The header CRC put right after a test changed a header byte (so the check under test is the one that fails).
void FixHeader(std::vector<uint8_t> &slot)
{
    uint32_t crc = settings::Crc32(slot.data(), 0x3C);
    for (int i = 0; i < 4; i++)
        slot[0x3C + static_cast<size_t>(i)] = static_cast<uint8_t>(crc >> (8 * i));
}

void Put16(std::vector<uint8_t> &slot, size_t at, uint16_t v)
{
    slot[at] = static_cast<uint8_t>(v);
    slot[at + 1] = static_cast<uint8_t>(v >> 8);
}

}  // namespace

TEST(EnvelopeKeepsEveryRule)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    settings::Settings out;
    auto good = Envelope(7, 4);
    CHECK(settings::DecodeEnvelope(good.data(), d, &out) && out.sequence == 7 && out.defaultSlot == 4);
    auto bad = [&](auto change, bool fixHeader) {
        auto slot = good;
        change(slot);
        if (fixHeader)
            FixHeader(slot);
        return !settings::DecodeEnvelope(slot.data(), d, &out);
    };
    CHECK(bad([](auto &s) { s[settings::ENVELOPE_COMMIT] = 0xFF; }, false));   // not committed
    CHECK(bad([](auto &s) { s[settings::ENVELOPE_COMMIT] = 0x10; }, false));   // torn commit
    CHECK(bad([](auto &s) { s[0] ^= 1; }, true));                              // magic
    CHECK(bad([](auto &s) { Put16(s, 4, 2); }, true));                          // a later envelope version
    CHECK(bad([](auto &s) { Put16(s, 6, 128); }, true));                        // header length
    CHECK(bad([](auto &s) { s[0x08] ^= 1; }, false));                          // header CRC
    CHECK(bad([](auto &s) { Put16(s, 0x0C, 0); }, true));                       // payload length 0
    CHECK(bad([](auto &s) { Put16(s, 0x0C, settings::RECORD_SIZE + 1); }, true));  // payload length
    CHECK(bad([](auto &s) { s[settings::ENVELOPE_PAYLOAD + 20] ^= 1; }, false));  // payload CRC
    CHECK(bad([](auto &s) { Put16(s, 0x0E, 0x0004); }, true));                  // an unknown flag
    CHECK(bad([](auto &s) { s[0x20] = 0; }, true));                            // header reserved bytes
    CHECK(bad([](auto &s) { s[settings::ENVELOPE_PAYLOAD + settings::RECORD_SIZE + 5] = 0; }, false));  // payload padding
    CHECK(bad([](auto &s) { s[settings::ENVELOPE_EEPROM + 9] = 0; }, false));  // EEPROM area not blank while absent
    CHECK(bad([](auto &s) { s[0x14] = 0; }, true));                            // EEPROM CRC set while absent
    CHECK(bad([](auto &s) { Put16(s, 0x0E, settings::FLAG_EEPROM); }, true));  // present, but its CRC does not match
    CHECK(bad([](auto &s) { s[0x3F00 + 77] = 0; }, false));                   // the reserved bytes before the commit
}

TEST(EnvelopeLoadTakesTheNewestGoodCopyAndWritesNothing)
{
    struct Case {
        const char *what;
        long genA, genB;  // -1 erased, -2 another firmware's data
        settings::Source want;
        bool same;
    } cases[] = {
        {"blank", -1, -1, settings::Source::DEFAULTS, false},
        {"A only", 3, -1, settings::Source::COPY_A, false},
        {"B only", -1, 3, settings::Source::COPY_B, false},
        {"B newer", 3, 4, settings::Source::COPY_B, false},
        {"A newer", 9, 4, settings::Source::COPY_A, false},
        {"same generation: A", 5, 5, settings::Source::COPY_A, true},
        {"wrap: 0 is newer than FFFFFFFF", 0xFFFFFFFF, 0, settings::Source::COPY_B, false},
        {"foreign B", 2, -2, settings::Source::COPY_A, false},
    };
    for (const Case &c : cases) {
        test::SimXenium sim;
        for (auto [at, gen] : {std::pair{A, c.genA}, std::pair{B, c.genB}}) {
            if (gen >= 0)
                Place(sim, at, Envelope(static_cast<uint32_t>(gen), at == A ? 3 : 4, false));
            else if (gen == -2)
                for (uint32_t i = 0; i < 2102; i++)
                    sim.flash[at + i * 7 % SIZE] = static_cast<uint8_t>(i);
        }
        xenium::Driver d(sim);
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK);
        if (l.source != c.want || l.sameGeneration != c.same)
            std::printf("  case %s: source %d same %d\n", c.what, static_cast<int>(l.source), l.sameGeneration);
        CHECK(l.source == c.want && l.sameGeneration == c.same);
        CHECK(sim.flashWrites == 0);  // a load never writes
        CHECK(c.genB != -2 || (l.contentsB == settings::Contents::FOREIGN && l.foreignB));
        CHECK(c.genA != -1 || l.contentsA == settings::Contents::ERASED);
    }
}

TEST(EnvelopeSaveNeverOverwritesAnotherFirmwaresDataUnasked)
{
    test::SimXenium sim;
    Place(sim, A, Envelope(1, 0, false));  // written before the owner said anything about B
    for (uint32_t i = 0; i < SIZE; i += 3)
        sim.flash[B + i] = static_cast<uint8_t>(i);  // B: someone else's settings and EEPROM backup
    auto before = sim.flash;
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    settings::Settings s;
    s.defaultSlot = 5;
    CHECK(settings::Save(d, s) == Result::FOREIGN_DATA && sim.flash == before && sim.operations.empty());
    CHECK(install::ForeignSettingsData(d));
    uint32_t where = 0;
    CHECK(settings::Save(d, s, &where, true) == Result::OK && where == B);
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.defaultSlot == 5);
    CHECK(!install::ForeignSettingsData(d));
    // A copy that declares the other slot OMOS's makes that slot's torn contents OMOS's to overwrite.
    test::SimXenium torn;
    Place(torn, A, Envelope(4, 0, true));
    for (uint32_t i = 0; i < 0x2000; i++)
        torn.flash[B + 0x2000 + i] = static_cast<uint8_t>(i * 13);  // half an erase left over
    xenium::Driver td(torn);
    td.SetSettingsWrites(true);
    CHECK(!install::ForeignSettingsData(td) && settings::Save(td, s) == Result::OK);
    // The Aladdin keeps its own rules: no envelope, no foreign-data check.
    test::SimAladdin asim;
    aladdin::Driver ad(asim);
    CHECK(!install::ForeignSettingsData(ad));
}

TEST(EnvelopeWritesAreRefusedWhenTurnedOff)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    CHECK(d.SettingsWritable());  // every build writes them (decision 50)
    d.SetSettingsWrites(false);   // a build with OMOS_SETTINGS_WRITES=0
    settings::Settings s;
    CHECK(!d.SettingsWritable());
    CHECK(settings::Save(d, s) == Result::NOT_QUALIFIED && sim.operations.empty());
}

TEST(EnvelopeResetWritesTheDefaultsBeforeErasingTheOldCopy)
{
    test::SimXenium sim;
    Place(sim, A, Envelope(5, 3));
    Place(sim, B, Envelope(4, 4));
    xenium::Driver d(sim);
    d.SetSettingsWrites(true);
    std::vector<std::string> log;
    CHECK(install::ResetSettings(d, [&](const std::string &line) { log.push_back(line); }) == Result::OK);
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK && l.source == settings::Source::COPY_B && l.settings.sequence == 6);
    CHECK(l.settings.defaultSlot == 0 && l.contentsA == settings::Contents::ERASED);
    // The defaults went to B before A was erased.
    size_t lastProgramB = 0, firstEraseA = SIZE_MAX;
    for (size_t i = 0; i < sim.operations.size(); i++) {
        const auto &op = sim.operations[i];
        if (op.kind == 'P' && op.address >= B)
            lastProgramB = i;
        if (op.kind == 'E' && op.address >= A && op.address < B && firstEraseA == SIZE_MAX)
            firstEraseA = i;
    }
    CHECK(firstEraseA != SIZE_MAX && lastProgramB < firstEraseA);
    // Another firmware's data in the slot the defaults would go to: refused unless the owner agreed.
    test::SimXenium other;
    Place(other, A, Envelope(5, 0, false));
    for (uint32_t i = 0; i < 100; i++)
        other.flash[B + i] = 0x42;
    xenium::Driver od(other);
    od.SetSettingsWrites(true);
    CHECK(install::ResetSettings(od, [](const std::string &) {}) == Result::FOREIGN_DATA);
    CHECK(install::ResetSettings(od, [](const std::string &) {}, true) == Result::OK);
}

TEST(GuardProbesNeverTouchTheSettings)
{
    // The Xenium's probes stay out of its slots. (The Aladdin's own probe 0x07EFF8 starts in its settings sector A and is
    // refused for running into B; the Aladdin is left as it is.)
    test::SimXenium xsim;
    test::SimAladdin asim;
    xenium::Driver x(xsim);
    aladdin::Driver a(asim);
    for (const chip::GuardProbe &p : a.GuardProbes())
        CHECK(!a.IsWriteAllowed(p.address, p.erase ? 1 : 16));
    for (chip::Chip *c : {static_cast<chip::Chip *>(&x)}) {
        for (const chip::GuardProbe &p : c->GuardProbes()) {
            uint32_t length = p.erase ? 1 : 16;
            for (uint32_t slot : c->SettingsSlots())
                CHECK(p.address + length <= slot || p.address >= slot + c->SettingsSlotSize() || (!p.erase && p.address < slot));
            CHECK(!c->IsWriteAllowed(p.address, length));
        }
    }
}

// Addendum 6: a power cut at each flash write cycle of a save (the cut write lost, and again torn: half an erase, half a
// byte's bits), then a power cycle. The load must give the old copy or the new one, never anything else; the slot not
// written must keep every byte; and the next save must work.
TEST(EnvelopeSaveSurvivesAPowerCutAtEveryWrite)
{
    for (bool activeA : {true, false}) {  // A active: the save goes to B (one 16 KiB erase); else to A (two 8 KiB erases)
        test::SimXenium base;
        Place(base, activeA ? A : B, Envelope(10, 3));
        if (!activeA)
            Place(base, A, Envelope(9, 5));
        settings::Settings next;
        next.defaultSlot = 4;
        // How many write cycles a whole save takes.
        long total = 0;
        {
            test::SimXenium sim = base;
            xenium::Driver d(sim);
            d.SetSettingsWrites(true);
            CHECK(settings::Save(d, next) == Result::OK);
            total = sim.flashWrites;
        }
        CHECK(total > 100);
        int oldSeen = 0, newSeen = 0;
        for (bool tear : {false, true}) {
            for (long cut = 1; cut <= total + 1; cut++) {  // total + 1: the save finishes before the power goes
                if (!test::CutPointSelected(cut, total + 1))
                    continue;
                test::SimXenium sim = base;
                sim.writesUntilCut = cut;
                sim.tearAtCut = tear;
                {
                    xenium::Driver d(sim);
                    d.SetSettingsWrites(true);
                    static_cast<void>(settings::Save(d, next));  // the console dies somewhere in here
                }
                sim.PowerCycle();
                xenium::Driver d(sim);
                d.SetSettingsWrites(true);
                settings::Loaded l{};
                CHECK(settings::Load(d, &l) == Result::OK);
                bool old = l.settings.sequence == 10 && l.settings.defaultSlot == 3;
                bool fresh = l.settings.sequence == 11 && l.settings.defaultSlot == 4;
                if (!old && !fresh)
                    std::printf("  cut %ld (tear %d, active %c): generation %lu default %u source %d\n", cut, tear, activeA ? 'A' : 'B',
                                static_cast<unsigned long>(l.settings.sequence), l.settings.defaultSlot, static_cast<int>(l.source));
                CHECK(old || fresh);
                oldSeen += old;
                newSeen += fresh;
                uint32_t keep = activeA ? A : B;
                CHECK(std::memcmp(sim.flash.data() + keep, base.flash.data() + keep, SIZE) == 0);
                // The next save works, and becomes the newest copy.
                settings::Settings after;
                after.defaultSlot = 6;
                CHECK(settings::Save(d, after) == Result::OK);
                CHECK(settings::Load(d, &l) == Result::OK && l.settings.defaultSlot == 6);
                std::vector<uint8_t> outside(sim.flash.begin(), sim.flash.begin() + A);
                CHECK(std::equal(outside.begin(), outside.end(), base.flash.begin()));
            }
        }
        CHECK(oldSeen > 0 && newSeen > 0);
    }
}

// --- The settings record and its two copies (moved from test_main.cpp, 2026-12-22)

using omos::test::AllowSettings;
using omos::test::AnyOperationIn;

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
