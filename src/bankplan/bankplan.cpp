// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Planning and carrying out a change of the user banks (bankplan.hpp).

#include "bankplan.hpp"

#include <algorithm>
#include <cstring>

namespace omos::bankplan {

namespace {

bool Has(const std::vector<uint8_t> &slots, uint8_t slot)
{
    return std::find(slots.begin(), slots.end(), slot) != slots.end();
}

template <typename A, typename B>
bool Overlap(const A &a, const B &b)
{
    return a.offset < b.offset + b.size && b.offset < a.offset + a.size;
}

// What a candidate costs, compared from the first field on: the smaller is the better.
using Cost = std::array<uint32_t, 8>;

uint32_t SmallestBank(const chip::Chip &chip)
{
    uint32_t smallest = UINT32_MAX;
    for (const chip::Slot &s : chip.Slots()) {
        if (chip.IsUserSlot(s.id))
            smallest = std::min(smallest, s.size);
    }
    return smallest;
}

// The layout that shows every slot of wanted, with the most banks (what is left over becomes the smallest banks).
uint8_t LayoutShowing(const chip::Chip &chip, const std::vector<uint8_t> &wanted, uint8_t fallback)
{
    int most = 0;
    uint8_t best = fallback;
    for (uint8_t layout = 0; layout < 8; layout++) {
        if (!chip.IsLayoutValid(layout))
            continue;
        std::array<uint8_t, 4> slots{};
        int count = chip.ListBanks(layout, &slots);
        bool all = std::all_of(wanted.begin(), wanted.end(), [&](uint8_t slot) { return chip.IsShown(layout, slot); });
        if (all && count > most) {
            most = count;
            best = layout;
        }
    }
    return best;
}

// Whether the other half of target's pair is in use, so that target's own space could not serve a larger image anyway.
bool NeighbourUsed(const State &state, const chip::Slot &target, const std::vector<uint8_t> &removed)
{
    uint32_t base = state.banks.front().offset;
    chip::Slot neighbour{0, base + ((target.offset - base) ^ target.size), target.size};
    for (const Bank &bank : state.banks) {
        if (Overlap(bank, neighbour) && !Overlap(bank, target))
            return !Has(removed, bank.slot) && (!bank.Free() || bank.holds == Holds::FOUND);
    }
    return false;
}

AutoBoot AutoBootAfter(const State &state, const Plan &plan, uint8_t replace)
{
    uint8_t slot = state.settings.defaultSlot;
    if (slot == 0)
        return AutoBoot::NONE;
    if (slot == plan.moveFrom)
        return AutoBoot::MOVES;
    if (slot == replace)
        return AutoBoot::TO_NEW;
    return Has(plan.changed, slot) || slot == plan.moveTo ? AutoBoot::OFF : AutoBoot::KEPT;
}

}  // namespace

const Bank *State::Find(uint8_t slot) const
{
    for (const Bank &bank : banks) {
        if (bank.slot == slot)
            return &bank;
    }
    return nullptr;
}

Holds HoldsOf(const settings::Settings &settings, uint8_t slot, bool erased)
{
    if (settings::IsUnfinished(settings, slot))  // also when it reads FF: its erase may not have finished
        return Holds::UNFINISHED;
    if (erased)
        return Holds::EMPTY;
    if (settings::HasNoRecord(settings, slot))
        return Holds::NO_RECORD;
    if (settings::IsFound(settings, slot))
        return Holds::FOUND;
    const uint8_t *hash = nullptr;
    return settings::RecordedHash(settings, slot, &hash) ? Holds::RECORDED : Holds::LISTED;
}

chip::Result ReadState(chip::Chip &chip, const settings::Settings &settings, State *state)
{
    state->settings = settings;
    state->banks.clear();
    std::array<uint8_t, 4> slots{};
    int count = chip.ListBanks(settings.layout, &slots);
    for (int i = 0; i < count; i++) {
        const chip::Slot *s = chip.FindSlot(slots[static_cast<size_t>(i)]);
        bool erased = false;
        if (chip::Result r = chip.IsErased(s->offset, s->size, &erased); r != chip::Result::OK)
            return r;
        state->banks.push_back({s->id, s->offset, s->size, HoldsOf(settings, s->id, erased)});
    }
    return chip::Result::OK;
}

Plan MakePlan(const chip::Chip &chip, const State &state, const Request &request)
{
    const uint32_t unit = SmallestBank(chip);
    const std::vector<uint8_t> &removed = request.removed;
    const Bank *replaced = request.replace != 0 ? state.Find(request.replace) : nullptr;
    auto usable = [&](const Bank &bank) { return bank.slot != request.keep && (bank.Free() || Has(removed, bank.slot)); };
    Plan plan, best;
    Cost bestCost{};
    bool sized = false;
    for (const chip::Slot &target : chip.Slots()) {
        if (!chip.IsUserSlot(target.id) || target.size != request.size)
            continue;
        sized = true;
        if (replaced != nullptr && replaced->size == request.size && target.id != request.replace)
            continue;
        std::vector<const Bank *> inTheWay;
        for (const Bank &bank : state.banks) {
            if (Overlap(bank, target) && !usable(bank))
                inTheWay.push_back(&bank);
        }
        // The banks to try as the place of the one image in the way; none needed when there is none.
        std::vector<const Bank *> places;
        if (inTheWay.empty()) {
            places.push_back(nullptr);
        } else if (inTheWay.size() == 1 && inTheWay[0]->size < target.size && inTheWay[0]->slot != request.keep) {
            for (const Bank &bank : state.banks) {
                if (bank.size == inTheWay[0]->size && !Overlap(bank, target) && usable(bank))
                    places.push_back(&bank);
            }
            if (!places.empty() && inTheWay[0]->holds != Holds::RECORDED) {
                plan.blockers.push_back(inTheWay[0]->slot);
                places.clear();
            }
        }
        for (const Bank *place : places) {
            Plan candidate;
            candidate.outcome = Outcome::READY;
            candidate.target = target.id;
            if (place != nullptr) {
                candidate.moveFrom = inTheWay[0]->slot;
                candidate.moveTo = place->slot;
            }
            std::vector<uint8_t> shown = {target.id};
            uint32_t foundUnits = 0, unrecordedUnits = 0;
            for (const Bank &bank : state.banks) {
                bool gone = Has(removed, bank.slot) && bank.holds != Holds::EMPTY, isPlace = &bank == place;
                bool changes = gone || Overlap(bank, target);
                if (changes && !isPlace)
                    candidate.changed.push_back(bank.slot);
                if (!changes || isPlace)
                    shown.push_back(bank.slot);
                if (gone && bank.holds != Holds::UNFINISHED) {
                    candidate.lost.push_back(bank.slot);
                } else if (changes || isPlace) {
                    if (bank.holds == Holds::FOUND) {
                        candidate.found.push_back(bank.slot);
                        foundUnits += bank.size / unit;
                    } else if (bank.holds == Holds::NO_RECORD) {
                        candidate.unrecorded.push_back(bank.slot);
                        unrecordedUnits += bank.size / unit;
                    }
                }
            }
            candidate.layout = LayoutShowing(chip, shown, state.settings.layout);
            candidate.autoBoot = AutoBootAfter(state, candidate, request.replace);
            candidate.needsSettings = candidate.moveFrom != 0 || candidate.layout != state.settings.layout || candidate.changed.size() != 1;
            Cost cost = {foundUnits,
                         unrecordedUnits,
                         place != nullptr,
                         place != nullptr && Has(removed, place->slot),
                         place != nullptr && candidate.autoBoot == AutoBoot::MOVES,
                         target.size == unit && !NeighbourUsed(state, target, removed),
                         target.id,
                         place != nullptr ? place->slot : 0u};
            if (!best.Ready() || cost < bestCost) {
                best = candidate;
                bestCost = cost;
            }
        }
    }
    if (best.Ready())
        return best;
    if (!sized) {
        plan.outcome = Outcome::BAD_SIZE;
        return plan;
    }
    uint32_t free = 0;
    for (const Bank &bank : state.banks)
        free += usable(bank) ? bank.size : 0;
    plan.outcome = free < request.size ? Outcome::NEED_ROOM : Outcome::MAY_BE_HALF;
    plan.missing = free < request.size ? request.size - free : 0;
    if (plan.outcome == Outcome::NEED_ROOM)
        plan.blockers.clear();
    return plan;
}

Plan MakeErasePlan(const State &state, uint8_t slot)
{
    Plan plan;
    if (state.Find(slot) == nullptr)
        return plan;
    plan.outcome = Outcome::READY;
    plan.changed = {slot};
    plan.lost = {slot};
    plan.layout = state.settings.layout;
    plan.autoBoot = AutoBootAfter(state, plan, 0);
    return plan;
}

std::vector<uint8_t> Removable(const State &state)
{
    std::vector<uint8_t> slots;
    for (const Bank &bank : state.banks) {
        if (!bank.Free())
            slots.push_back(bank.slot);
    }
    return slots;
}

bool OnlyChoice(const chip::Chip &chip, const State &state, const Request &request, std::vector<uint8_t> *removed)
{
    std::vector<uint8_t> all = Removable(state);
    Request every = request;
    every.removed = all;
    if (all.empty() || !MakePlan(chip, state, every).Ready())
        return false;
    for (uint8_t keep : all) {
        if (keep == request.replace)
            continue;
        Request without = every;
        std::erase(without.removed, keep);
        if (MakePlan(chip, state, without).Ready())
            return false;
    }
    *removed = all;
    return true;
}

const char *StepName(Step step)
{
    switch (step) {
    case Step::CHECK: return "check";
    case Step::FIRST_SAVE: return "first save";
    case Step::MOVE: return "move";
    case Step::SWITCH: return "switch";
    case Step::ERASE: return "erase";
    case Step::WRITE: return "write";
    case Step::LAST_SAVE: return "last save";
    case Step::DONE: return "done";
    }
    return "?";
}

namespace {

constexpr uint32_t CHUNK = 0x4000;

// The banks of plan.changed erased, but for the target's own bytes (WriteImage erases those) and what already was empty.
chip::Result EraseAround(chip::Chip &chip, const State &before, const Plan &plan, const bank_change::Progress &progress)
{
    const chip::Slot *target = plan.target != 0 ? chip.FindSlot(plan.target) : nullptr;
    for (uint8_t slot : plan.changed) {
        const Bank *bank = before.Find(slot);
        if (bank->holds == Holds::EMPTY && target != nullptr)
            continue;
        uint32_t end = bank->offset + bank->size;
        std::array<std::pair<uint32_t, uint32_t>, 2> parts = {{{bank->offset, end}, {end, end}}};
        if (target != nullptr && Overlap(*bank, *target))
            parts = {{{bank->offset, std::max(bank->offset, target->offset)}, {std::min(end, target->offset + target->size), end}}};
        for (auto [from, to] : parts) {
            if (from >= to)
                continue;
            if (progress)
                progress("ERASING", 0, to - from);
            if (chip::Result r = chip.EraseRange(from, to - from); r != chip::Result::OK)
                return r;
            bool erased = false;
            if (chip::Result r = chip.IsErased(from, to - from, &erased); r != chip::Result::OK)
                return r;
            if (!erased)
                return chip::Result::MISMATCH;
        }
    }
    return chip::Result::OK;
}

// The settings after the plan: *s holds its marks.
void RecordDone(const chip::Chip &chip, settings::Settings *s, const Plan &plan, const NewImage *image, const Sha256 &sha256)
{
    uint8_t before = s->layout;
    s->layout = plan.layout;
    for (uint8_t slot = 3; slot <= 9; slot++) {
        // Slots no longer shown, those that appear and those the plan changed: nothing is known of them but that they are empty.
        if (!chip.IsShown(plan.layout, slot) || !chip.IsShown(before, slot) || Has(plan.changed, slot))
            bank_change::RecordErased(s, slot);
    }
    if (image != nullptr) {
        settings::RecordHash(s, plan.target, sha256.data());
        settings::SetName(s, plan.target, image->name.c_str());
        if (plan.autoBoot == AutoBoot::TO_NEW)
            s->defaultSlot = plan.target;
    }
}

}  // namespace

Report Run(chip::Chip &chip, settings::Settings *current, const Plan &plan, const NewImage *image, bank_change::Consent consent,
           const HashFunction &hash, const Progress &progress)
{
    Report report;
    auto stop = [&](Step step, chip::Result why) {
        report.step = step;
        report.result = why;
        return report;
    };
    auto during = [&](Step step) -> bank_change::Progress {
        if (!progress)
            return nullptr;
        return [&progress, step](const char *what, uint32_t done, uint32_t total) { progress(step, what, done, total); };
    };
    bool replaceForeign = consent == bank_change::Consent::REPLACE;
    // Everything that can be found out without writing.
    State before;
    if (!plan.Ready() || (image != nullptr) != (plan.target != 0))
        return stop(Step::CHECK, chip::Result::OUT_OF_RANGE);
    if (chip::Result r = ReadState(chip, *current, &before); r != chip::Result::OK)
        return stop(Step::CHECK, r);
    for (uint8_t slot : plan.changed) {
        if (before.Find(slot) == nullptr)  // the settings are not the ones the plan was made from
            return stop(Step::CHECK, chip::Result::OUT_OF_RANGE);
    }
    if (image != nullptr) {
        const chip::Slot *target = chip.FindSlot(plan.target);
        if (target == nullptr || image->bytes.size() != target->size)
            return stop(Step::CHECK, chip::Result::OUT_OF_RANGE);
        report.sha256 = hash(image->bytes.data(), image->bytes.size());
    }
    std::vector<uint8_t> moving;
    if (plan.moveFrom != 0) {
        const Bank *from = before.Find(plan.moveFrom), *to = before.Find(plan.moveTo);
        const uint8_t *recorded = nullptr;
        if (from == nullptr || to == nullptr || from->size != to->size || !settings::RecordedHash(*current, plan.moveFrom, &recorded))
            return stop(Step::CHECK, chip::Result::OUT_OF_RANGE);
        moving.resize(from->size);
        for (uint32_t done = 0; done < from->size; done += CHUNK) {
            if (chip::Result r = chip.Read(from->offset + done, moving.data() + done, CHUNK); r != chip::Result::OK)
                return stop(Step::CHECK, r);
            if (progress)
                progress(Step::CHECK, "READING", done + CHUNK, from->size);
        }
        Sha256 found = hash(moving.data(), moving.size());
        if (std::memcmp(found.data(), recorded, settings::RECORDED_HASH_BYTES) != 0) {
            report.sourceDamaged = true;
            return stop(Step::CHECK, chip::Result::MISMATCH);
        }
    }
    // 1. The first save marks what the next flash work touches: the moved image's new place, or everything when nothing moves.
    settings::Settings now = *current;
    std::vector<uint8_t> first = plan.moveFrom != 0 ? std::vector<uint8_t>{plan.moveTo} : plan.changed;
    if (plan.needsSettings && consent == bank_change::Consent::WITHOUT_MARK)
        return stop(Step::FIRST_SAVE, chip::Result::FOREIGN_DATA);
    if (chip::Result r = bank_change::Begin(chip, &now, first, consent, &report.begun); r != chip::Result::OK)
        return stop(Step::FIRST_SAVE, r);
    if (!report.begun.marked && plan.needsSettings)
        return stop(Step::FIRST_SAVE, report.begun.save);
    *current = now;
    if (plan.moveFrom != 0) {
        // 2. The copy, compared byte for byte.
        if (chip::Result r = bank_change::WriteImage(chip, plan.moveTo, moving, during(Step::MOVE)); r != chip::Result::OK)
            return stop(Step::MOVE, r);
        // 3. The switch, one save: the image is in its new place with all that belongs to it, and the rest is marked.
        settings::Settings switched = now;
        settings::SetName(&switched, plan.moveTo, settings::NameOf(now, plan.moveFrom));
        switched.hashes[plan.moveTo - 3u] = now.hashes[plan.moveFrom - 3u];
        if (switched.defaultSlot == plan.moveFrom)
            switched.defaultSlot = plan.moveTo;
        bank_change::Mark(&switched, plan.changed);
        if (chip::Result r = settings::Save(chip, switched, nullptr, replaceForeign); r != chip::Result::OK)
            return stop(Step::SWITCH, r);
        settings::Loaded stored{};
        if (chip::Result r = settings::Load(chip, &stored); r != chip::Result::OK)
            return stop(Step::SWITCH, r);
        now = *current = stored.settings;
        report.moved = true;
    }
    // Without a mark a failure from here on leaves a bank whose recorded hash is wrong: it is forgotten, as far as this start goes.
    auto broken = [&](Step step, chip::Result why) {
        if (!report.begun.marked) {
            for (uint8_t slot : plan.changed)
                settings::RecordHash(current, slot, nullptr);
        }
        return stop(step, why);
    };
    // 4. and 5. The erase, then the new image, compared byte for byte.
    if (chip::Result r = EraseAround(chip, before, plan, during(Step::ERASE)); r != chip::Result::OK)
        return broken(Step::ERASE, r);
    if (image != nullptr) {
        if (chip::Result r = bank_change::WriteImage(chip, plan.target, image->bytes, during(Step::WRITE)); r != chip::Result::OK)
            return broken(Step::WRITE, r);
    }
    // 6. The last save: the new layout, the new image's name and hash, no marks.
    RecordDone(chip, &now, plan, image, report.sha256);
    *current = now;
    if (consent == bank_change::Consent::WITHOUT_MARK) {
        report.unsaved = true;
        return stop(Step::DONE, chip::Result::FOREIGN_DATA);
    }
    if (chip::Result r = settings::Save(chip, now, nullptr, replaceForeign); r != chip::Result::OK) {
        report.unsaved = true;
        return stop(report.begun.marked ? Step::LAST_SAVE : Step::DONE, r);
    }
    settings::Loaded stored{};
    if (chip::Result r = settings::Load(chip, &stored); r != chip::Result::OK)
        return stop(Step::LAST_SAVE, r);
    *current = stored.settings;
    return stop(Step::DONE, chip::Result::OK);
}

}  // namespace omos::bankplan
