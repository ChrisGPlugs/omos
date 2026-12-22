// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The screen of OMOS's XODK UI tools (the flash tool and the diagnostic), laid out as the manager's: the tool's name at
// the top, an information panel on the left (the tool's own facts, then the console's), tabs on the right (LT and RT),
// and the buttons' hints along the bottom. Each tool keeps its own theme. The methods are those of XODK's ui::Screen
// that the tools used (Print, Clear, Choose, Notify, Ask, Wait, Draw), so their flow stays as it was: Print writes to
// the first tab (the tool's steps), PrintTo to any tab, Choose shows its list in the first tab, and while a list or
// WaitForButton is up LT and RT look at the other tabs. Dialogs stand over everything.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <xodk.hpp>

#include "../facts/facts.hpp"

namespace omos::layout {

// A block of the information panel: a lamp, a name and lines under them.
struct InfoItem {
    std::string name;
    xodk::ui::Lamp lamp = xodk::ui::Lamp::OFF;
    std::vector<std::string> lines;
    bool warning = false;  // the lines in the warning colour
};

class ToolScreen {
public:
    // title: the tool's name at the top ("OMOS FLASH TOOL"); tabs: the tabs' labels, the first one the tool's steps.
    ToolScreen(std::string title, std::vector<std::string> tabs);

    // The panel's own heading and blocks ("CHIP INFO"), drawn above the console's facts.
    void SetInfo(std::string heading, std::vector<InfoItem> items);
    // The console's facts (facts::Read), drawn under the tool's own; temperatures are read again every few seconds.
    void SetConsole(const facts::Console &console);

    // A line (printf's format) on the first tab; PrintTo on tab. A long line wraps. Each shows the screen for a frame.
    void Print(const char *format, ...) __attribute__((format(printf, 2, 3)));
    void PrintTo(int tab, const char *format, ...) __attribute__((format(printf, 3, 4)));
    // Removes every line of the first tab (or of tab).
    void Clear(int tab = 0);
    // The tab shown (the first one, the steps, unless the user moved).
    void ShowTab(int tab);

    // Draws the whole screen without starting or ending a frame (for a dialog over it).
    void Draw() const;
    // Shows the screen for one frame.
    void Show() const;

    // Dialogs over the screen, as ui::Ask, ui::Notify and ui::Wait.
    [[nodiscard]] bool Ask(const xodk::ui::Dialog &dialog) const;
    void Notify(const xodk::ui::Dialog &dialog) const;
    bool Wait(const xodk::ui::Dialog &dialog, const std::function<bool(xodk::ui::Dialog &)> &step) const;

    // A choice from items, as a list at the foot of the first tab under title: UP and DOWN move (a fresh press wraps),
    // A chooses, B cancels (-1). The first item is selected first. LT and RT look at the other tabs meanwhile.
    [[nodiscard]] int Choose(const std::string &title, const std::vector<std::string> &items);

    // Shows the screen until one of buttons is pressed, with hints naming them, LT and RT moving between the tabs.
    xodk::input::gamepad::Button WaitForButton(const std::vector<xodk::input::gamepad::Button> &buttons, const std::vector<xodk::ui::Hint> &hints);

private:
    struct Tab {
        std::string label;
        std::vector<std::string> lines;
        xodk::ui::ScrollState scroll;
        bool follow = true;  // the page keeps its last line in view until the user scrolls up
    };
    void AddLine(int tab, const char *text);
    // Takes a press for the tabs and the page's scroll; true when it was theirs.
    bool PressTabs(xodk::input::gamepad::Button button);
    void DrawInfo() const;
    void DrawTabs() const;
    void DrawHints(const std::vector<xodk::ui::Hint> &hints) const;
    void Frame(const std::vector<xodk::ui::Hint> &hints) const;

    std::string title_;
    mutable std::vector<Tab> tabs_;
    int shown_ = 0;
    mutable xodk::ui::TabsState tabsState_;
    std::string infoHeading_;
    std::vector<InfoItem> info_;
    mutable facts::Console console_;
    bool haveConsole_ = false;
    mutable float temperaturesAt_ = 0;
    // Choose's list while it is up.
    std::string chooseTitle_;
    std::vector<std::string> chooseItems_;
    int chooseSelected_ = -1;
    mutable xodk::ui::ListState chooseList_;
};

}  // namespace omos::layout
