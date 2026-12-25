// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// A bank plan in words (plan_text.hpp).

#include "plan_text.hpp"

namespace omos::bankplan {

namespace {

std::string Quoted(const std::string &name) { return "\"" + name + "\""; }

std::string Slot(uint8_t slot) { return "SLOT " + std::to_string(slot); }

std::string NameOf(const State &state, uint8_t slot)
{
    std::string name = settings::NameOf(state.settings, slot);
    const Bank *bank = state.Find(slot);
    if (!name.empty())
        return Quoted(name);
    return bank != nullptr && bank->holds == Holds::FOUND ? "(FOUND, NO RECORD)" : "(NO NAME)";
}

std::string List(const std::vector<uint8_t> &slots, const std::function<std::string(uint8_t)> &label)
{
    std::string text;
    for (uint8_t slot : slots)
        text += (text.empty() ? "" : ", ") + label(slot);
    return text;
}

}  // namespace

std::string SizeText(uint64_t size)
{
    if (size >= 0x100000 && size % 0x100000 == 0)
        return std::to_string(size >> 20) + " MB";
    if (size >= 0x400 && size % 0x400 == 0)
        return std::to_string(size >> 10) + " KB";
    return std::to_string(size) + " BYTES";
}

std::string BankLabel(const State &state, uint8_t slot)
{
    return NameOf(state, slot) + " (" + Slot(slot) + ")";
}

Text Describe(const State &state, const Plan &plan, Purpose purpose, const std::string &name, uint32_t size, uint8_t from)
{
    Text text;
    auto label = [&](uint8_t slot) { return BankLabel(state, slot); };
    std::string sized = " (" + SizeText(size) + ")?";
    switch (purpose) {
    case Purpose::ADD: text.question = "ADD " + Quoted(name) + sized; break;
    case Purpose::REPLACE: text.question = "REPLACE " + label(from) + " WITH " + Quoted(name) + sized; break;
    case Purpose::COPY: text.question = "COPY " + label(from) + "?"; break;
    case Purpose::ERASE: text.question = "ERASE " + label(from) + sized; break;
    }
    std::vector<std::string> steps;
    auto add = [&](const std::string &line) { steps.push_back(line); };
    if (!plan.lost.empty())
        add((purpose == Purpose::ERASE ? "ERASE " : "REMOVE ") + List(plan.lost, label));
    if (plan.moveFrom != 0)
        add("MOVE " + NameOf(state, plan.moveFrom) + " FROM " + Slot(plan.moveFrom) + " TO " + Slot(plan.moveTo) +
            (plan.autoBoot == AutoBoot::MOVES ? ". AUTO-BOOT MOVES WITH IT" : ""));
    if (plan.target != 0)
        add("WRITE " + (purpose == Purpose::COPY ? std::string("THE COPY") : Quoted(name)) + " INTO " + Slot(plan.target));
    for (size_t i = 0; i < steps.size(); i++)
        text.lines.push_back(steps.size() == 1 ? steps[i] : std::to_string(i + 1) + "  " + steps[i]);
    if (!plan.unrecorded.empty())
        text.lines.push_back("THIS SPACE HOLDS DATA OMOS HAS NO RECORD OF; IT WILL BE ERASED: " + List(plan.unrecorded, Slot));
    for (uint8_t slot : plan.found)
        text.lines.push_back(Slot(slot) + " (FOUND, NO RECORD) WILL BE ERASED.");
    if (!plan.lost.empty())
        text.lines.push_back(plan.lost.size() == 1 ? "1 IMAGE IS LOST." : std::to_string(plan.lost.size()) + " IMAGES ARE LOST.");
    else if (plan.unrecorded.empty() && plan.found.empty())
        text.lines.push_back("NOTHING IS LOST.");
    if (plan.autoBoot == AutoBoot::OFF)
        text.lines.push_back("AUTO-BOOT WAS ON " + label(state.settings.defaultSlot) + ": IT IS TURNED OFF.");
    else if (plan.autoBoot == AutoBoot::TO_NEW)
        text.lines.push_back("AUTO-BOOT MOVES TO THE NEW IMAGE.");
    if (purpose == Purpose::ERASE)
        text.yes = "YES, ERASE IT";
    else if (!plan.lost.empty())
        text.yes = plan.lost.size() == 1 ? "YES, REMOVE IT AND WRITE" : "YES, REMOVE THEM AND WRITE";
    else
        text.yes = plan.unrecorded.empty() && plan.found.empty() ? "YES, DO IT" : "YES, ERASE IT AND WRITE";
    return text;
}

std::string WhyNot(const State &state, const Plan &plan)
{
    if (plan.outcome == Outcome::NEED_ROOM)
        return "PICK " + SizeText(plan.missing) + " MORE";
    if (plan.outcome != Outcome::MAY_BE_HALF)
        return "";
    std::string which = List(plan.blockers, [&](uint8_t slot) { return Slot(slot) + " " + NameOf(state, slot); });
    return which + " MAY BE HALF OF A LARGER IMAGE, SO OMOS DOES NOT MOVE IT. PICK WHAT TO REMOVE.";
}

}  // namespace omos::bankplan
