// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Placing images among the user banks (src/bankplan, docs/bank_sizes.md): every arrangement of the banks against every image size and set of
// removals, the plans carried out on the simulated chips, and a power cut in every step of a move, a join and a split.

#include <algorithm>
#include <functional>
#include <map>
#include <numeric>
#include <string>
#include <vector>

#include "../../src/bankplan/bankplan.hpp"
#include "../../src/bankplan/plan_text.hpp"
#include "../../src/install/install.hpp"
#include "helpers.hpp"
#include "sim_aladdin.hpp"
#include "test.hpp"

namespace {

using namespace omos;
using bank_change::Consent;
using bankplan::AutoBoot;
using bankplan::Holds;
using bankplan::Outcome;
using bankplan::Plan;
using bankplan::State;
using bankplan::Step;
using chip::Result;
using Slots = std::vector<uint8_t>;

constexpr uint32_t K256 = 0x40000, K512 = 0x80000, MB = 0x100000, USER_END = 0x100000;

bool Has(const Slots &slots, uint8_t slot) { return std::find(slots.begin(), slots.end(), slot) != slots.end(); }

// An image that programs few bytes, a run in each 16 KiB, different everywhere: halves or quarters mixed up show.
std::vector<uint8_t> Image(uint32_t size, uint8_t seed)
{
    std::vector<uint8_t> image(size, 0xFF);
    for (uint32_t at = 0; at < size; at += 0x4000) {
        image[at] = static_cast<uint8_t>(seed * 3 + at / 0x4000);
        image[at + 0x3001] = seed;
    }
    return image;
}

// A stand-in for SHA-256 that is quick under the sanitizers: any changed byte changes it.
bankplan::Sha256 QuickHash(const uint8_t *data, size_t size)
{
    uint64_t h = 1469598103934665603ull ^ size;
    for (size_t i = 0; i < size; i += 8) {
        uint64_t word = 0;
        std::memcpy(&word, data + i, 8);
        h = (h ^ word) * 1099511628211ull;
        h ^= h >> 29;
    }
    bankplan::Sha256 out{};
    for (size_t i = 0; i < out.size(); i++)
        out[i] = static_cast<uint8_t>((h >> (8 * (i % 8))) + i);
    return out;
}

std::string NameFor(uint8_t slot) { return "image " + std::to_string(slot); }

// A state from what each bank of layout holds, for the planner alone.
State StateOf(uint8_t layout, const std::vector<Holds> &holds)
{
    State state;
    state.settings.layout = layout;
    std::array<uint8_t, 4> slots{};
    test::SimXenium sim;
    xenium::Driver d(sim);
    int count = d.ListBanks(layout, &slots);
    for (int i = 0; i < count; i++) {
        const chip::Slot *s = d.FindSlot(slots[static_cast<size_t>(i)]);
        state.banks.push_back({s->id, s->offset, s->size, holds[static_cast<size_t>(i)]});
    }
    return state;
}

// The same on a simulated chip: the flash and the saved settings. autoBoot: the default bank, or 0.
template <typename Driver, typename Sim>
settings::Settings Place(Sim &sim, uint8_t layout, const std::vector<Holds> &holds, uint8_t autoBoot, uint8_t backupSeed = 0)
{
    Driver d(sim);
    test::AllowSettings(d);
    settings::Settings s;
    s.layout = layout;
    s.timeoutSeconds = 9;
    s.defaultSlot = autoBoot;
    std::array<uint8_t, 4> slots{};
    int count = d.ListBanks(layout, &slots);
    for (int i = 0; i < count; i++) {
        const chip::Slot *bank = d.FindSlot(slots[static_cast<size_t>(i)]);
        Holds h = holds[static_cast<size_t>(i)];
        if (h != Holds::EMPTY) {
            std::vector<uint8_t> image = Image(bank->size, bank->id);
            std::copy(image.begin(), image.end(), sim.flash.begin() + bank->offset);
            if (h == Holds::RECORDED) {
                settings::RecordHash(&s, bank->id, QuickHash(image.data(), image.size()).data());
                settings::SetName(&s, bank->id, NameFor(bank->id).c_str());
            }
        }
        const char *mark = h == Holds::NO_RECORD ? settings::NO_RECORD_MARK : h == Holds::FOUND ? settings::FOUND_MARK : nullptr;
        if (mark != nullptr)
            settings::RecordHash(&s, bank->id, reinterpret_cast<const uint8_t *>(mark));
        if (h == Holds::UNFINISHED)
            settings::MarkUnfinished(&s, bank->id);
    }
    CHECK(settings::Save(d, s) == Result::OK && settings::Save(d, s) == Result::OK);
    if (backupSeed != 0) {
        settings::Backup backup{};
        backup.fill(backupSeed);
        CHECK(settings::StoreBackup(d, backup, false) == Result::OK);
    }
    sim.operations.clear();
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK);
    return l.settings;
}

std::vector<uint8_t> LayoutSlots(uint8_t layout)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    std::array<uint8_t, 4> slots{};
    int count = d.ListBanks(layout, &slots);
    return {slots.begin(), slots.begin() + count};
}

// Calls f with every arrangement: the layout, and each of kinds in every bank.
void EveryArrangement(const std::vector<Holds> &kinds, const std::function<void(uint8_t, const std::vector<Holds> &)> &f)
{
    for (uint8_t layout = 0; layout <= 4; layout++) {
        size_t banks = LayoutSlots(layout).size(), total = 1;
        for (size_t i = 0; i < banks; i++)
            total *= kinds.size();
        for (size_t n = 0; n < total; n++) {
            std::vector<Holds> holds;
            for (size_t i = 0, rest = n; i < banks; i++, rest /= kinds.size())
                holds.push_back(kinds[rest % kinds.size()]);
            f(layout, holds);
        }
    }
}

// Every set of images that can be given up.
std::vector<Slots> EveryRemoval(const State &state)
{
    Slots all = bankplan::Removable(state);
    std::vector<Slots> sets;
    for (unsigned mask = 0; mask < 1u << all.size(); mask++) {
        Slots set;
        for (size_t i = 0; i < all.size(); i++) {
            if (mask & (1u << i))
                set.push_back(all[i]);
        }
        sets.push_back(set);
    }
    return sets;
}

const std::vector<Holds> ALL_KINDS = {Holds::EMPTY, Holds::UNFINISHED, Holds::NO_RECORD, Holds::FOUND, Holds::LISTED, Holds::RECORDED};

// The least data without a record that any plan could erase, {found, no record} in 256 KiB units, worked out on quarters of the megabyte and
// apart from the planner; none: no plan is possible.
bool LeastUnrecorded(const State &state, uint32_t size, const Slots &removed, std::pair<int, int> *least)
{
    struct Quarter {
        const bankplan::Bank *bank;
        bool free;
    };
    std::array<Quarter, 4> q{};
    for (const bankplan::Bank &bank : state.banks) {
        for (uint32_t at = bank.offset; at < bank.offset + bank.size; at += K256)
            q[at / K256] = {&bank, bank.Free() || Has(removed, bank.slot)};
    }
    bool any = false;
    unsigned units = size / K256;
    auto consider = [&](unsigned first, int place) {
        std::vector<const bankplan::Bank *> gone;
        for (unsigned i = 0; i < 4; i++) {
            bool used = (i >= first && i < first + units) || static_cast<int>(i) == place;
            if (used && std::find(gone.begin(), gone.end(), q[i].bank) == gone.end())
                gone.push_back(q[i].bank);
        }
        std::pair<int, int> cost{};
        for (const bankplan::Bank *bank : gone) {
            cost.first += bank->holds == Holds::FOUND ? static_cast<int>(bank->size / K256) : 0;
            cost.second += bank->holds == Holds::NO_RECORD ? static_cast<int>(bank->size / K256) : 0;
        }
        if (!any || cost < *least)
            *least = cost;
        any = true;
    };
    for (unsigned first = 0; first < 4; first += units) {
        std::vector<unsigned> blocked;
        for (unsigned i = first; i < first + units; i++) {
            if (!q[i].free)
                blocked.push_back(i);
        }
        if (blocked.empty())
            consider(first, -1);
        else if (blocked.size() == 1 && q[blocked[0]].bank->size == K256 && q[blocked[0]].bank->holds == Holds::RECORDED) {
            for (unsigned i = 0; i < 4; i++) {
                if ((i < first || i >= first + units) && q[i].free && q[i].bank->size == K256)
                    consider(first, static_cast<int>(i));
            }
        }
    }
    return any;
}

Plan Make(const State &state, uint32_t size, const Slots &removed = {}, uint8_t replace = 0, uint8_t keep = 0)
{
    static test::SimXenium sim;
    static xenium::Driver d(sim);
    return bankplan::MakePlan(d, state, {size, removed, replace, keep});
}

struct Setup {
    uint8_t layout;
    std::vector<Holds> holds;
    uint8_t autoBoot;
    uint32_t size;
    Slots removed;
    uint8_t replace;
};

template <typename Sim, typename Driver>
bankplan::Report Carry(Sim &sim, const Setup &setup, Plan *made = nullptr, Consent consent = Consent::ASK)
{
    Driver d(sim);
    test::AllowSettings(d);
    settings::Loaded l{};
    bankplan::Report report;
    report.result = settings::Load(d, &l);
    State state;
    if (report.result == Result::OK)
        report.result = bankplan::ReadState(d, l.settings, &state);
    if (report.result != Result::OK)
        return report;
    Slots removed = setup.removed;
    std::erase_if(removed, [&](uint8_t slot) { return state.Find(slot) == nullptr; });  // done again after a cut: it may be gone
    uint8_t replace = state.Find(setup.replace) != nullptr ? setup.replace : 0;
    Plan plan = bankplan::MakePlan(d, state, {setup.size, removed, replace, 0});
    if (made != nullptr)
        *made = plan;
    if (!plan.Ready()) {
        report.result = Result::OUT_OF_RANGE;
        return report;
    }
    settings::Settings current = l.settings;
    bankplan::NewImage image{Image(setup.size, 0x70), "new"};
    report = bankplan::Run(d, &current, plan, &image, consent, QuickHash);
    if (report.result == Result::OK) {
        CHECK(report.step == Step::DONE && settings::Load(d, &l) == Result::OK);
        CHECK(l.settings.hashes == current.hashes && l.settings.names == current.names && l.settings.layout == current.layout &&
              l.settings.defaultSlot == current.defaultSlot);
    }
    return report;
}

bool Holding(const std::vector<uint8_t> &flash, uint32_t offset, const std::vector<uint8_t> &image)
{
    return std::equal(image.begin(), image.end(), flash.begin() + offset);
}

template <typename Sim>
std::vector<uint8_t> FlashOf(const Sim &sim) { return {sim.flash.begin(), sim.flash.end()}; }

// What must be true of a chip after a finished or cut-off plan: each bank shown is empty, marked, or exactly the image its record names;
// auto-boot is off or on a whole image. *where gets the bank of each image by the seed it was made from (0x70: the new one).
template <typename Sim, typename Driver>
void CheckWhole(Sim &sim, const Setup &setup, std::map<int, uint8_t> *where, settings::Settings *out)
{
    Driver d(sim);
    settings::Loaded l{};
    CHECK(settings::Load(d, &l) == Result::OK && l.source != settings::Source::DEFAULTS);
    State state;
    CHECK(bankplan::ReadState(d, l.settings, &state) == Result::OK);
    std::vector<uint8_t> flash = FlashOf(sim);
    where->clear();
    for (const bankplan::Bank &bank : state.banks) {
        std::string name = settings::NameOf(l.settings, bank.slot);
        if (bank.holds == Holds::RECORDED) {
            const uint8_t *hash = nullptr;
            CHECK(settings::RecordedHash(l.settings, bank.slot, &hash));
            bankplan::Sha256 real = QuickHash(flash.data() + bank.offset, bank.size);
            CHECK(std::memcmp(hash, real.data(), settings::RECORDED_HASH_BYTES) == 0);
            int seed = flash[bank.offset + 0x3001];
            CHECK(where->count(seed) == 0);  // never listed twice
            (*where)[seed] = bank.slot;
            CHECK(name == (seed == 0x70 ? "new" : NameFor(static_cast<uint8_t>(seed))));
        } else {
            CHECK(name.empty());
        }
    }
    uint8_t autoBoot = l.settings.defaultSlot;
    CHECK(autoBoot == 0 || (state.Find(autoBoot) != nullptr && state.Find(autoBoot)->holds == Holds::RECORDED));
    CHECK(l.settings.timeoutSeconds == 9);
    // Slots that are not shown hold nothing, so an old name cannot come back.
    for (uint8_t slot = 3; slot <= 9; slot++) {
        const uint8_t *hash = nullptr;
        if (!d.IsShown(l.settings.layout, slot))
            CHECK(*settings::NameOf(l.settings, slot) == 0 && !settings::RecordedHash(l.settings, slot, &hash));
    }
    static_cast<void>(setup);
    *out = l.settings;
}

// The flash work stayed in the banks the plan names and in the settings.
template <typename Sim, typename Driver>
void CheckRange(Sim &sim, const Plan &plan)
{
    Driver d(sim);
    Slots touched = plan.changed;
    if (plan.moveTo != 0)
        touched.push_back(plan.moveTo);
    bool good = true;
    for (const auto &op : sim.operations) {
        bool allowed = false;
        for (uint8_t slot : touched) {
            const chip::Slot *s = d.FindSlot(slot);
            allowed = allowed || (op.address >= s->offset && op.address < s->offset + s->size);
        }
        for (uint32_t slot : d.SettingsSlots())
            allowed = allowed || (op.address >= slot && op.address < slot + d.SettingsSlotSize());
        good = good && allowed;
    }
    CHECK(good);
}

// The power cut in every step of setup's plan, lost and torn. kept: the seeds of images that must be listed, whole, at every point;
// booting: the image that boots by itself throughout, or 0. early: images that are lost in the end but not by a cut in the first two steps.
template <typename Sim, typename Driver>
void CutPlan(const Setup &setup, const std::vector<int> &kept, int booting, const std::vector<int> &early = {}, bool everyCycle = false)
{
    Sim base;
    settings::Settings start = Place<Driver>(base, setup.layout, setup.holds, setup.autoBoot, Driver(base).SettingsEnvelope() ? 0x5A : 0);
    Plan plan;
    std::map<int, uint8_t> where;
    settings::Settings after;
    long total = 0;
    std::vector<Sim> finished;
    {
        Sim sim = base;
        long before = sim.flashWrites;
        bankplan::Report report = Carry<Sim, Driver>(sim, setup, &plan);
        CHECK(plan.Ready() && report.result == Result::OK);
        total = sim.flashWrites - before;
        CheckRange<Sim, Driver>(sim, plan);
        CheckWhole<Sim, Driver>(sim, setup, &where, &after);
        CHECK(where.count(0x70) == 1 && where[0x70] == plan.target && after.layout == plan.layout);
    }
    std::map<int, int> stepsSeen;
    int again = 0;
    for (bool tear : {false, true}) {
        for (long cut = 1; cut <= total + 1; cut++) {
            // Every fifth cycle (5 shares no factor with a program's 4 cycles or an erase's 6), or each one where everyCycle asks for
            // it; the tests of single saves and bank writes cut at every cycle anyway.
            bool inside = cut > 32 && cut <= total + 1 - 32;
            if (!test::CutPointSelected(cut, total + 1) || (inside && cut % 5 != 0 && !(everyCycle && !test::sampled)))
                continue;
            Sim sim = base;
            sim.writesUntilCut = cut;
            sim.tearAtCut = tear;
            Step stopped = Carry<Sim, Driver>(sim, setup).step;
            stepsSeen[static_cast<int>(stopped)]++;
            CheckRange<Sim, Driver>(sim, plan);
            sim.PowerCycle();
            int failed = test::failures;
            CheckWhole<Sim, Driver>(sim, setup, &where, &after);
            for (int seed : kept)
                CHECK(where.count(seed) == 1);
            if (stopped == Step::FIRST_SAVE || stopped == Step::MOVE) {
                for (int seed : early)
                    CHECK(where.count(seed) == 1);
            }
            if (booting != 0)
                CHECK(after.defaultSlot != 0 && after.defaultSlot == where[booting]);
            else if (after.defaultSlot != 0)  // off, or still on the old image, or on the new one that replaced it
                CHECK(where.count(0x70) != 0 ? after.defaultSlot == where[0x70] && setup.replace != 0 : after.defaultSlot == start.defaultSlot);
            {
                Driver d(sim);
                settings::Loaded l{};
                CHECK(settings::Load(d, &l) == Result::OK && !l.backupConflict);
                if (d.SettingsEnvelope())
                    CHECK(l.backup && l.backupImage[0] == 0x5A && l.backupImage[255] == 0x5A);
            }
            // Adding the same file again finishes the job.
            if (where.count(0x70) == 0 && (cut % 85 == 0 || cut > total - 2)) {
                Setup rest = setup;
                std::erase_if(rest.removed, [&](uint8_t slot) { return where.count(slot) == 0; });
                CHECK((Carry<Sim, Driver>(sim, rest).result == Result::OK));
                CheckWhole<Sim, Driver>(sim, setup, &where, &after);
                CHECK(where.count(0x70) == 1);
                for (int seed : kept)
                    CHECK(where.count(seed) == 1);
                again++;
            }
            if (failed != test::failures) {
                std::printf("  cut %ld of %ld (tear %d), in step %s\n", cut, total, tear, bankplan::StepName(stopped));
                return;
            }
        }
    }
    CHECK(again > 0);
    for (Step step : {Step::FIRST_SAVE, Step::WRITE, Step::LAST_SAVE, Step::DONE})
        CHECK(stepsSeen[static_cast<int>(step)] > 0);
    if (plan.moveFrom != 0)
        CHECK(stepsSeen[static_cast<int>(Step::MOVE)] > 0 && stepsSeen[static_cast<int>(Step::SWITCH)] > 0);
}

constexpr Holds E = Holds::EMPTY, U = Holds::UNFINISHED, N = Holds::NO_RECORD, F = Holds::FOUND, L = Holds::LISTED, R = Holds::RECORDED;

}  // namespace

// Every arrangement, image size and set of removals.
TEST(PlansForEveryArrangement)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    long plans = 0, ready = 0, moves = 0;
    EveryArrangement(ALL_KINDS, [&](uint8_t layout, const std::vector<Holds> &holds) {
        State state = StateOf(layout, holds);
        for (uint32_t size : {K256, K512, MB}) {
            for (const Slots &removed : EveryRemoval(state)) {
                Plan plan = Make(state, size, removed);
                plans++;
                std::pair<int, int> least{};
                bool possible = LeastUnrecorded(state, size, removed, &least);
                uint32_t free = 0;
                bool allRecorded = true;
                for (const bankplan::Bank &bank : state.banks) {
                    free += bank.Free() || Has(removed, bank.slot) ? bank.size : 0;
                    allRecorded = allRecorded && bank.holds != L;
                }
                bool good = plan.Ready() == possible;
                if (!plan.Ready()) {
                    good = good && (free < size ? plan.outcome == Outcome::NEED_ROOM && plan.missing == size - free
                                                : plan.outcome == Outcome::MAY_BE_HALF && !plan.blockers.empty() && !allRecorded);
                    for (uint8_t slot : plan.blockers)
                        good = good && state.Find(slot)->holds == L;
                } else {
                    ready++;
                    moves += plan.moveFrom != 0;
                    const chip::Slot *target = d.FindSlot(plan.target);
                    good = good && target->size == size && target->offset + target->size <= USER_END;
                    if (plan.moveFrom != 0)
                        good = good && state.Find(plan.moveFrom)->holds == R && state.Find(plan.moveTo)->size == state.Find(plan.moveFrom)->size &&
                               size == K512 && d.IsShown(plan.layout, plan.moveTo) && !Has(plan.changed, plan.moveTo);
                    good = good && d.IsLayoutValid(plan.layout) && d.IsShown(plan.layout, plan.target);
                    int found = 0, unrecorded = 0;
                    for (const bankplan::Bank &bank : state.banks) {
                        bool over = bank.offset < target->offset + target->size && target->offset < bank.offset + bank.size;
                        bool touched = over || Has(removed, bank.slot) || bank.slot == plan.moveTo;
                        good = good && touched == (Has(plan.changed, bank.slot) || bank.slot == plan.moveTo);
                        good = good && (touched || d.IsShown(plan.layout, bank.slot));                       // the others stay as they are
                        good = good && Has(plan.lost, bank.slot) == Has(removed, bank.slot);                 // every loss is named
                        good = good && (!touched || bank.Free() || Has(removed, bank.slot) || bank.slot == plan.moveFrom);
                        good = good && Has(plan.found, bank.slot) == (touched && bank.holds == F);           // and all data without a record
                        good = good && Has(plan.unrecorded, bank.slot) == (touched && bank.holds == N);
                        found += touched && bank.holds == F ? static_cast<int>(bank.size / K256) : 0;
                        unrecorded += touched && bank.holds == N ? static_cast<int>(bank.size / K256) : 0;
                    }
                    good = good && std::pair(found, unrecorded) == least;  // erased only when nothing else fits
                }
                CHECK(good);
                if (!good) {
                    std::printf("  layout %u, size %#x, %zu removed: outcome %d target %u move %u to %u\n", layout, size, removed.size(),
                                static_cast<int>(plan.outcome), plan.target, plan.moveFrom, plan.moveTo);
                    for (Holds h : holds)
                        std::printf("  holds %d\n", static_cast<int>(h));
                    return;
                }
            }
        }
    });
    CHECK(plans > 5000 && ready > 1000 && moves > 100);
}

// The question names every bank whose data goes, and says what happens to auto-boot (docs/bank_sizes.md section 2).
TEST(PlanTextNamesWhatItTouches)
{
    EveryArrangement(ALL_KINDS, [&](uint8_t layout, const std::vector<Holds> &holds) {
        State state = StateOf(layout, holds);
        Slots images = bankplan::Removable(state);
        if (!images.empty())
            state.settings.defaultSlot = images[holds.size() % images.size()];
        for (uint32_t size : {K256, K512, MB}) {
            for (const Slots &removed : EveryRemoval(state)) {
                Plan plan = Make(state, size, removed);
                if (!plan.Ready()) {
                    CHECK(bankplan::WhyNot(state, plan).find("PICK") != std::string::npos);
                    continue;
                }
                bankplan::Text text = bankplan::Describe(state, plan, bankplan::Purpose::ADD, "new", size, 0);
                std::string all;
                for (const std::string &line : text.lines)
                    all += line + "\n";
                bool good = all.find("INTO SLOT " + std::to_string(plan.target)) != std::string::npos;
                bool loses = false;
                for (const bankplan::Bank &bank : state.banks) {
                    bool touched = Has(plan.changed, bank.slot) || bank.slot == plan.moveTo;
                    bool dataGone = touched && bank.slot != plan.moveFrom && bank.holds != E && bank.holds != U;
                    loses = loses || dataGone;
                    if (dataGone || bank.slot == plan.moveFrom)
                        good = good && all.find("SLOT " + std::to_string(bank.slot)) != std::string::npos;
                }
                good = good && loses == (all.find("NOTHING IS LOST") == std::string::npos);
                good = good && (plan.autoBoot == AutoBoot::OFF) == (all.find("IT IS TURNED OFF") != std::string::npos);
                good = good && (plan.autoBoot == AutoBoot::MOVES) == (all.find("AUTO-BOOT MOVES WITH IT") != std::string::npos);
                CHECK(good);
            }
        }
    });
    State state = StateOf(0, {E, R, L, F});
    settings::SetName(&state.settings, 4, "Blue");
    state.settings.defaultSlot = 4;
    bankplan::Text text = bankplan::Describe(state, Make(state, K512, {5}), bankplan::Purpose::ADD, "Bios 512", K512, 0);
    CHECK(text.question == "ADD \"Bios 512\" (512 KB)?" && text.yes == "YES, REMOVE IT AND WRITE");
    CHECK(text.lines[0] == "1  REMOVE (NO NAME) (SLOT 5)" && text.lines[1] == "2  MOVE \"Blue\" FROM SLOT 4 TO SLOT 5. AUTO-BOOT MOVES WITH IT" &&
          text.lines[2] == "3  WRITE \"Bios 512\" INTO SLOT 7");
    CHECK(bankplan::SizeText(300 * 1024) == "300 KB" && bankplan::SizeText(MB) == "1 MB" && bankplan::SizeText(307) == "307 BYTES");
}

// The rules of docs/bank_sizes.md section 2 and 3, one by one.
TEST(PlansFollowTheRules)
{
    Plan p = Make(StateOf(0, {E, E, E, R}), K256);
    CHECK(p.target == 5 && p.lost.empty() && !p.needsSettings);  // whole pairs stay free
    p = Make(StateOf(0, {E, E, E, E}), K256);
    CHECK(p.target == 3);
    p = Make(StateOf(0, {E, E, E, E}), K512);
    CHECK(p.target == 7 && p.layout == 1 && p.needsSettings && p.changed == Slots({3, 4}));
    p = Make(StateOf(0, {R, E, E, U}), K512);
    CHECK(p.target == 8 && p.layout == 2 && p.moveFrom == 0);
    p = Make(StateOf(0, {E, E, E, E}), MB);
    CHECK(p.target == 9 && p.layout == 4);
    p = Make(StateOf(4, {E}), K256);
    CHECK(p.target == 3 && p.layout == 0);  // a free large bank counts as its parts
    p = Make(StateOf(4, {E}), K512);
    CHECK(p.target == 7 && p.layout == 1);
    CHECK(Make(StateOf(0, {E, E, E, E}), 0x4B000).outcome == Outcome::BAD_SIZE);
    // One move, of the recorded image that frees bank 7; auto-boot moves with it.
    State state = StateOf(0, {E, R, R, E});
    p = Make(state, K512);
    CHECK(p.target == 7 && p.moveFrom == 4 && p.moveTo == 6 && p.layout == 1 && p.lost.empty() && p.changed == Slots({3, 4}));
    state.settings.defaultSlot = 4;
    p = Make(state, K512);
    CHECK(p.target == 7 && p.moveFrom == 4 && p.moveTo == 6 && p.autoBoot == AutoBoot::MOVES && p.layout == 1);
    state = StateOf(0, {E, R, L, E});
    state.settings.defaultSlot = 4;
    p = Make(state, K512);
    CHECK(p.moveFrom == 4 && p.autoBoot == AutoBoot::MOVES);  // the other one may be half of a larger image
    p = Make(StateOf(0, {E, L, L, E}), K512);
    CHECK(p.outcome == Outcome::MAY_BE_HALF && p.blockers == Slots({4, 5}));
    p = Make(StateOf(0, {E, R, R, R}), K512);
    CHECK(p.outcome == Outcome::NEED_ROOM && p.missing == K256);
    // Data without a record goes last, and is named; found banks after it.
    p = Make(StateOf(0, {N, N, E, R}), K256);
    CHECK(p.target == 5 && p.unrecorded.empty());
    p = Make(StateOf(0, {F, N, R, R}), K256);
    CHECK(p.target == 4 && p.unrecorded == Slots({4}) && p.found.empty());
    p = Make(StateOf(0, {F, R, R, R}), K256);
    CHECK(p.target == 3 && p.found == Slots({3}));
    p = Make(StateOf(0, {N, N, N, N}), K512);
    CHECK(p.target == 7 && p.unrecorded == Slots({3, 4}));
    // Replacing one image: the same size stays in its bank; another is placed, and auto-boot goes to the new image.
    state = StateOf(0, {R, E, R, R});
    state.settings.defaultSlot = 5;
    p = Make(state, K256, {5}, 5);
    CHECK(p.target == 5 && p.autoBoot == AutoBoot::TO_NEW && !p.needsSettings && p.lost == Slots({5}));
    p = Make(state, K512, {5}, 5);
    CHECK(p.target == 8 && p.moveFrom == 6 && p.moveTo == 4 && p.autoBoot == AutoBoot::TO_NEW);  // into the bank that was free from the start
    state = StateOf(0, {R, R, R, R});
    state.settings.defaultSlot = 3;
    p = Make(state, K512, {3, 6});
    CHECK(p.moveFrom != 0 && p.autoBoot == AutoBoot::OFF && p.lost == Slots({3, 6}));
    // A split: the rest of a removed image is left empty.
    p = Make(StateOf(4, {R}), K256, {9});
    CHECK(p.target == 3 && p.layout == 0 && p.changed == Slots({9}) && p.lost == Slots({9}));
    // COPY never takes its own source, whatever is known of it.
    CHECK(Make(StateOf(0, {F, R, R, R}), K256, {}, 0, 3).outcome == Outcome::NEED_ROOM);
    CHECK(Make(StateOf(0, {F, F, R, R}), K256, {}, 0, 3).target == 4);
    // One choice only: no list.
    test::SimXenium sim;
    xenium::Driver d(sim);
    Slots all;
    CHECK(bankplan::OnlyChoice(d, StateOf(0, {R, E, L, R}), {MB, {}, 0, 0}, &all) && all == Slots({3, 5, 6}));
    CHECK(bankplan::OnlyChoice(d, StateOf(4, {R}), {K256, {}, 0, 0}, &all) && all == Slots({9}));
    CHECK(!bankplan::OnlyChoice(d, StateOf(0, {R, R, R, R}), {K256, {}, 0, 0}, &all));
    test::SimAladdin aladdinSim;
    aladdin::Driver a(aladdinSim);
    State one;
    CHECK(bankplan::ReadState(a, settings::Settings{}, &one) == Result::OK && one.banks.size() == 1);
    CHECK(bankplan::MakePlan(a, one, {K256, {}, 0, 0}).target == 3 && bankplan::MakePlan(a, one, {K512, {}, 0, 0}).outcome == Outcome::BAD_SIZE);
}

// Plans carried out from every arrangement of empty, listed, recorded and unrecorded banks.
TEST(PlansCarriedOut)
{
    int count = 0;
    EveryArrangement({E, N, R}, [&](uint8_t layout, const std::vector<Holds> &holds) {
        State state = StateOf(layout, holds);
        Slots images = bankplan::Removable(state);
        for (uint32_t size : {K256, K512, MB}) {
            Slots removed;
            while (!Make(state, size, removed).Ready())
                removed.push_back(images[removed.size()]);
            test::SimXenium sim;
            uint8_t autoBoot = images.empty() ? 0 : images[static_cast<size_t>(count) % images.size()];
            Setup setup{layout, holds, autoBoot, size, removed, 0};
            settings::Settings old = Place<xenium::Driver>(sim, layout, holds, autoBoot);
            Plan plan;
            CHECK((Carry<test::SimXenium, xenium::Driver>(sim, setup, &plan).result == Result::OK));
            std::map<int, uint8_t> where;
            settings::Settings after;
            CheckWhole<test::SimXenium, xenium::Driver>(sim, setup, &where, &after);
            CheckRange<test::SimXenium, xenium::Driver>(sim, plan);
            CHECK(where.size() == images.size() - removed.size() + 1 && where[0x70] == plan.target);
            for (uint8_t slot : images) {
                if (!Has(removed, slot))
                    CHECK(where[slot] == (slot == plan.moveFrom ? plan.moveTo : slot));
            }
            CHECK(after.defaultSlot == (autoBoot == 0 || Has(removed, autoBoot) ? 0 : where[autoBoot]));
            CHECK(after.layout == plan.layout);
            static_cast<void>(old);
            count++;
        }
    });
    CHECK(count > 300);
}

// PROTECTED (docs/bank_sizes.md section 4): a power cut in any of the six steps of a move. The moved image is listed once, whole, with its own
// name, hash and auto-boot; adding the file again finishes the job.
TEST(MoveSurvivesAPowerCutWithAutoBootOnTheMovedImage)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {E, R, L, E}, 4, K512, {}, 0}, {4}, 4, {}, true);
}
TEST(MoveSurvivesAPowerCutWithAutoBootOnAnotherImage)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {E, R, R, E}, 4, K512, {}, 0}, {4, 5}, 4);
}
TEST(MoveSurvivesAPowerCutWithAutoBootOff)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {E, R, R, E}, 0, K512, {}, 0}, {4, 5}, 0);
}
// PROTECTED: an image is replaced by a larger one, with a move: auto-boot is on a whole image or off.
TEST(ReplaceWithAMoveSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {R, E, R, R}, 5, K512, {5}, 5}, {3, 6}, 0);
}
TEST(ReplaceInPlaceSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {R, R, R, R}, 5, K256, {5}, 5}, {3, 4, 6}, 0);
    CutPlan<test::SimAladdin, aladdin::Driver>({0, {R}, 3, K256, {3}, 3}, {}, 0);
}
// PROTECTED: joining and splitting banks: every bank shown is whole, empty or marked.
TEST(JoinOfTwoSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {R, R, R, R}, 5, K512, {3, 4}, 0}, {5, 6}, 5);
}
TEST(JoinOfFourSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {R, E, R, R}, 5, MB, {3, 5, 6}, 0}, {}, 0);
}
TEST(SplitOfAMegabyteSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({4, {R}, 9, K256, {9}, 0}, {}, 0);
}
TEST(SplitOfAHalfSurvivesAPowerCut)
{
    CutPlan<test::SimXenium, xenium::Driver>({3, {R, R}, 8, K256, {7}, 0}, {8}, 8);
}
// PROTECTED: with a bank free from the start, the images to be removed are still there after a cut in the first two steps.
TEST(RemovalsAreAsLateAsPossible)
{
    CutPlan<test::SimXenium, xenium::Driver>({0, {R, R, R, E}, 4, K512, {3}, 0}, {4, 5}, 4, {3});
}

// What stops a plan before anything is written.
TEST(PlansThatCannotSaveChangeNothing)
{
    Setup move{0, {E, R, R, E}, 0, K512, {}, 0}, one{0, {E, R, R, R}, 0, K256, {}, 0};
    auto prepare = [](test::SimXenium &sim, const Setup &setup) { Place<xenium::Driver>(sim, setup.layout, setup.holds, setup.autoBoot); };
    // Another firmware's data in the settings slot the save would use, kept: only a change of one bank may go on.
    for (const Setup &setup : {move, one}) {
        test::SimXenium sim;
        prepare(sim, setup);
        {
            xenium::Driver d(sim);
            settings::Loaded l{};
            CHECK(settings::Load(d, &l) == Result::OK);
            bool newestIsA = l.source == settings::Source::COPY_A;
            std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
            settings::EncodeEnvelope(l.settings, 9, slot.data(), false);
            uint32_t good = newestIsA ? xenium::SETTINGS_SLOT_A : xenium::SETTINGS_SLOT_B, other = newestIsA ? xenium::SETTINGS_SLOT_B : xenium::SETTINGS_SLOT_A;
            std::copy(slot.begin(), slot.end(), sim.flash.begin() + good);
            std::fill_n(sim.flash.begin() + other, 0x4000, uint8_t(0x42));
        }
        auto before = sim.flash;
        auto carry = [&](Consent consent) { return Carry<test::SimXenium, xenium::Driver>(sim, setup, nullptr, consent); };
        CHECK(carry(Consent::ASK).result == Result::FOREIGN_DATA && sim.flash == before && sim.operations.empty());
        bankplan::Report kept = carry(Consent::WITHOUT_MARK);
        CHECK(kept.result == Result::FOREIGN_DATA);
        if (setup.size == K512) {
            CHECK(kept.step == Step::FIRST_SAVE && sim.flash == before && sim.operations.empty());
            CHECK(carry(Consent::REPLACE).result == Result::OK);
        } else {
            CHECK(kept.step == Step::DONE && kept.unsaved && Holding(FlashOf(sim), 0, Image(K256, 0x70)));
        }
    }
    // Two conflicting EEPROM backups, and a build that saves no settings.
    test::SimXenium conflict;
    prepare(conflict, move);
    {
        xenium::Driver d(conflict);
        settings::Loaded l{};
        CHECK(settings::Load(d, &l) == Result::OK);
        for (int i = 0; i < 2; i++) {
            settings::Backup backup{};
            backup.fill(static_cast<uint8_t>(i + 1));
            std::vector<uint8_t> slot(settings::ENVELOPE_SIZE);
            settings::EncodeEnvelope(l.settings, 9, slot.data(), true, &backup);
            std::copy(slot.begin(), slot.end(), conflict.flash.begin() + d.SettingsSlots()[static_cast<size_t>(i)]);
        }
    }
    auto before = conflict.flash;
    CHECK((Carry<test::SimXenium, xenium::Driver>(conflict, move).result == Result::BACKUP_CONFLICT) && conflict.flash == before && conflict.operations.empty());
    test::SimXenium off;
    prepare(off, move);
    xenium::Driver d(off);
    settings::Loaded l{};
    State state;
    CHECK(settings::Load(d, &l) == Result::OK && bankplan::ReadState(d, l.settings, &state) == Result::OK);
    d.SetSettingsWrites(false);
    settings::Settings current = l.settings;
    bankplan::NewImage image{Image(K512, 0x70), "new"};
    CHECK(bankplan::Run(d, &current, Make(state, K512), &image, Consent::ASK, QuickHash).result == Result::NOT_QUALIFIED && off.operations.empty());
    CHECK(current.hashes == l.settings.hashes && current.layout == 0);
    // The image to move differs from its record: it is damaged, and stays where it is.
    d.SetSettingsWrites(true);
    off.flash[0x40000 + 0x123] = 0x00;
    bankplan::Report damaged = bankplan::Run(d, &current, Make(state, K512), &image, Consent::ASK, QuickHash);
    CHECK(damaged.sourceDamaged && damaged.step == Step::CHECK && off.operations.empty());
    // An image of another size than its bank, and settings that changed since the plan.
    image.bytes.resize(K256);
    off.flash[0x40000 + 0x123] = 0xFF;
    CHECK(bankplan::Run(d, &current, Make(state, K512), &image, Consent::ASK, QuickHash).result == Result::OUT_OF_RANGE);
    image.bytes = Image(K512, 0x70);
    current.layout = xenium::LAYOUT_ONE_MB;
    CHECK(bankplan::Run(d, &current, Make(state, K512), &image, Consent::ASK, QuickHash).result == Result::OUT_OF_RANGE && off.operations.empty());
}

// A flash that fails in the new place: the image that was to move is still where it was, and boots by itself.
TEST(AFailedMoveLeavesTheImage)
{
    test::SimXenium sim;
    Setup setup{0, {E, R, L, E}, 4, K512, {}, 0};
    Place<xenium::Driver>(sim, setup.layout, setup.holds, setup.autoBoot);
    sim.failSector = 0xD0000;
    bankplan::Report report = Carry<test::SimXenium, xenium::Driver>(sim, setup);
    CHECK(report.result != Result::OK && report.step == Step::MOVE && !report.moved);
    std::map<int, uint8_t> where;
    settings::Settings after;
    CheckWhole<test::SimXenium, xenium::Driver>(sim, setup, &where, &after);
    CHECK(where[4] == 4 && after.defaultSlot == 4 && settings::IsUnfinished(after, 6));
}

// Erasing a bank from its tools: only that bank, and auto-boot off when it pointed there.
TEST(ErasePlan)
{
    test::SimXenium sim;
    settings::Settings current = Place<xenium::Driver>(sim, 1, {R, R, F}, 7);
    xenium::Driver d(sim);
    test::AllowSettings(d);
    State state;
    CHECK(bankplan::ReadState(d, current, &state) == Result::OK);
    Plan plan = bankplan::MakeErasePlan(state, 7);
    CHECK(plan.Ready() && plan.autoBoot == AutoBoot::OFF && plan.lost == Slots({7}) && !plan.needsSettings);
    CHECK(bankplan::Run(d, &current, plan, nullptr, Consent::ASK, QuickHash).result == Result::OK);
    CheckRange<test::SimXenium, xenium::Driver>(sim, plan);
    CHECK(current.defaultSlot == 0 && current.layout == 1 && !settings::IsUnfinished(current, 7) && settings::IsFound(current, 6));
    CHECK(Holding(FlashOf(sim), 0, std::vector<uint8_t>(K512, 0xFF)) && Holding(FlashOf(sim), 0x80000, Image(K256, 5)));
    CHECK(!bankplan::MakeErasePlan(state, 9).Ready());
}
