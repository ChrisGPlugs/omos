// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "layout.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "../pad_log/pad_log.hpp"

namespace omos {
extern const char VERSION[];  // build/generated/version.cpp of each title
}

namespace omos::layout {

namespace {

namespace ui = xodk::ui;
namespace gamepad = xodk::input::gamepad;
using Button = gamepad::Button;
using ui::Colour;
using ui::Rect;

constexpr float HEIGHT = 480;
constexpr float MARGIN = 20;
constexpr float GAP = 12;
constexpr float TITLE_Y = 26;
constexpr float TOP = 72;               // under the title
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float BOTTOM = HINTS_Y - 10;  // the panels' foot
constexpr float LINE_H = 13;
constexpr float CHOICE_H = 20;
constexpr float TEMPERATURE_SECONDS = 3;

Rect ScreenArea()
{
    return ui::GetScreenArea();
}

float InfoWidth()
{
    return ScreenArea().w > 700 ? 236 : 196;
}

Rect InfoArea()
{
    return Rect{MARGIN, TOP, InfoWidth(), BOTTOM - TOP};
}

Rect TabsArea()
{
    float x = MARGIN + InfoWidth() + GAP;
    return Rect{x, TOP, ScreenArea().w - MARGIN - x, BOTTOM - TOP};
}

std::string SizeText(uint64_t size)
{
    char text[24];
    if (size >= (1ull << 30))
        std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(size) / (1ull << 30));
    else
        std::snprintf(text, sizeof(text), "%u MB", static_cast<unsigned>(size >> 20));
    return text;
}

void DrawFact(ui::Panel &panel, const char *label, const std::string &value)
{
    constexpr float LABEL = 56;
    const ui::Theme &theme = ui::GetTheme();
    ui::DrawText(panel.x, panel.y, label, theme.dimText);
    ui::DrawText(panel.x + LABEL, panel.y, ui::ShortenToWidth(value, panel.width - LABEL), theme.text);
    panel.y += LINE_H;
}

}  // namespace

ToolScreen::ToolScreen(std::string title, std::vector<std::string> tabs) : title_(std::move(title))
{
    for (std::string &label : tabs)
        tabs_.push_back(Tab{std::move(label), {}, {}, true});
    if (tabs_.empty())
        tabs_.push_back(Tab{"STEPS", {}, {}, true});
}

void ToolScreen::SetInfo(std::string heading, std::vector<InfoItem> items)
{
    infoHeading_ = std::move(heading);
    info_ = std::move(items);
}

void ToolScreen::SetConsole(const facts::Console &console)
{
    console_ = console;
    haveConsole_ = true;
    temperaturesAt_ = ui::GetTime();
}

void ToolScreen::AddLine(int tab, const char *text)
{
    if (tab < 0 || tab >= static_cast<int>(tabs_.size()))
        return;
    // "\n" starts a new line, as ui::Screen's Print.
    std::string all = text;
    for (size_t at = 0; at <= all.size();) {
        size_t end = all.find('\n', at);
        tabs_[static_cast<size_t>(tab)].lines.push_back(all.substr(at, end == std::string::npos ? std::string::npos : end - at));
        if (end == std::string::npos)
            break;
        at = end + 1;
    }
}

void ToolScreen::Print(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    AddLine(0, line);
    Show();
}

void ToolScreen::PrintTo(int tab, const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    AddLine(tab, line);
    Show();
}

void ToolScreen::Clear(int tab)
{
    if (tab >= 0 && tab < static_cast<int>(tabs_.size())) {
        tabs_[static_cast<size_t>(tab)].lines.clear();
        tabs_[static_cast<size_t>(tab)].scroll = ui::ScrollState{};
        tabs_[static_cast<size_t>(tab)].follow = true;
    }
}

void ToolScreen::ShowTab(int tab)
{
    if (tab >= 0 && tab < static_cast<int>(tabs_.size()))
        shown_ = tab;
}

void ToolScreen::DrawInfo() const
{
    const ui::Theme &theme = ui::GetTheme();
    ui::Panel panel = ui::DrawPanel(InfoArea());
    if (!infoHeading_.empty())
        ui::DrawPanelHeading(panel, infoHeading_);
    for (const InfoItem &item : info_) {
        std::vector<ui::StatusLine> lines;
        for (const std::string &line : item.lines) {
            for (std::string &part : ui::WrapToWidth(line, panel.width - 26))  // the lamp's room on the left
                lines.push_back({std::move(part), item.warning ? theme.warning : theme.dimText});
        }
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, item.name, item.lamp, lines);
    }
    if (!haveConsole_)
        return;
    ui::DrawPanelHeading(panel, "CONSOLE INFO");
    char line[64];
    if (console_.memoryMb > 0) {
        std::snprintf(line, sizeof(line), "%d MB", console_.memoryMb);
        DrawFact(panel, "MEMORY", line);
    }
    if (console_.hasTemperatures) {
        std::snprintf(line, sizeof(line), "CPU %dC MB %dC", console_.cpuTemperature, console_.boardTemperature);
        DrawFact(panel, "TEMP", line);
    }
    DrawFact(panel, "AV", console_.avPack);
    DrawFact(panel, "VIDEO", console_.video);
    DrawFact(panel, "REGION", console_.region);
    panel.y += 4;
    for (const facts::Console::Drive &drive : console_.drives) {
        if (!drive.known || drive.totalBytes == 0 || panel.y + LINE_H > panel.bottom)
            continue;
        char letter[2] = {drive.letter, 0};
        ui::DrawText(panel.x, panel.y, letter, theme.dimText);
        std::string free = SizeText(drive.freeBytes) + " FREE";
        float textWidth = ui::MeasureText(free);
        float used = 1.0f - static_cast<float>(static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes));
        ui::DrawProgressBar(Rect{panel.x + 14, panel.y, panel.width - 14 - textWidth - 8, 8}, used, used > 0.95f);
        ui::DrawText(panel.x + panel.width - textWidth, panel.y, free, theme.dimText);
        panel.y += LINE_H;
    }
}

void ToolScreen::DrawTabs() const
{
    const ui::Theme &theme = ui::GetTheme();
    std::vector<std::string> labels;
    for (const Tab &tab : tabs_)
        labels.push_back(tab.label);
    ui::Panel panel = ui::DrawTabs(TabsArea(), labels, shown_, tabsState_);
    ui::ClipScope clip(panel.rect);
    ui::OffsetScope slide(ui::GetTabSlide(tabsState_), 0);
    Tab &tab = tabs_[static_cast<size_t>(shown_)];
    // Choose's list takes the foot of the first tab.
    bool choosing = shown_ == 0 && chooseSelected_ >= 0;
    float listHeight = 0;
    if (choosing) {
        float wanted = ui::SECTION_HEIGHT + 4 + CHOICE_H * static_cast<float>(chooseItems_.size());
        listHeight = std::min(wanted, (panel.bottom - panel.y) * 0.6f);
    }
    Rect page{panel.x, panel.y, panel.width, panel.bottom - panel.y - listHeight - (choosing ? 8 : 0)};
    std::vector<std::string> wrapped;
    for (const std::string &line : tab.lines) {
        if (line.empty()) {
            wrapped.emplace_back();
            continue;
        }
        for (std::string &part : ui::WrapToWidth(line, page.w - 12))
            wrapped.push_back(std::move(part));
    }
    if (tab.follow)
        tab.scroll.target = 1e9f;  // BeginScroll keeps it inside the content: the last line in view
    ui::ScrollView scroll = ui::BeginScroll(page, LINE_H * static_cast<float>(wrapped.size()), tab.scroll);
    float y = scroll.content.y;
    for (const std::string &line : wrapped) {
        ui::DrawText(scroll.content.x, y, line, theme.text);
        y += LINE_H;
    }
    ui::EndScroll(scroll);
    if (!choosing)
        return;
    ui::Panel list = panel;
    list.y = panel.bottom - listHeight;
    ui::DrawPanelSection(list, chooseTitle_);
    Rect area{list.x, list.y, list.width, panel.bottom - list.y};
    ui::ListView view = ui::BeginList(area, static_cast<int>(chooseItems_.size()), CHOICE_H, chooseSelected_, chooseList_);
    for (int i = 0; i < static_cast<int>(chooseItems_.size()); i++) {
        if (!ui::IsRowVisible(view, i))
            continue;
        Rect row = ui::ListRow(view, i);
        ui::DrawText(row.x + 24, row.y + (CHOICE_H - 8) / 2, ui::ShortenToWidth(chooseItems_[static_cast<size_t>(i)], row.w - 32),
                     i == chooseSelected_ ? theme.accentPale : theme.text);
    }
    ui::EndList(view);
}

void ToolScreen::DrawHints(const std::vector<ui::Hint> &hints) const
{
    std::string version = std::string("OMOS ") + omos::VERSION;
    ui::DrawText(ScreenArea().w - MARGIN - ui::MeasureText(version), HINTS_Y + 5, version, ui::FadeColour(ui::GetTheme().accent, 0.7f));
    std::vector<ui::Hint> all;
    if (tabs_.size() > 1)
        all.push_back(ui::GetTabsHint());
    all.insert(all.end(), hints.begin(), hints.end());
    ui::DrawHints(MARGIN + 10, HINTS_Y, all);
}

void ToolScreen::Draw() const
{
    pad_log::Frame();
    if (haveConsole_ && ui::GetTime() - temperaturesAt_ >= TEMPERATURE_SECONDS) {
        temperaturesAt_ = ui::GetTime();
        facts::ReadTemperatures(&console_);
    }
    const ui::Theme &theme = ui::GetTheme();
    float scale = 2;
    ui::DrawGlowingText((ScreenArea().w - ui::MeasureText(title_, scale)) / 2, TITLE_Y, title_, theme.accentPale, ui::FadeColour(theme.accent, 0.6f), scale);
    DrawInfo();
    DrawTabs();
}

void ToolScreen::Frame(const std::vector<ui::Hint> &hints) const
{
    ui::BeginFrame();
    Draw();
    DrawHints(hints);
    ui::EndFrame();
}

void ToolScreen::Show() const
{
    Frame({});
}

bool ToolScreen::Ask(const ui::Dialog &dialog) const
{
    bool yes = ui::Ask(dialog, [this] { Draw(); });
    pad_log::Now();
    return yes;
}

void ToolScreen::Notify(const ui::Dialog &dialog) const
{
    ui::Notify(dialog, [this] { Draw(); });
    pad_log::Now();
}

bool ToolScreen::Wait(const ui::Dialog &dialog, const std::function<bool(ui::Dialog &)> &step) const
{
    bool done = ui::Wait(dialog, step, [this] { Draw(); });
    pad_log::Now();
    return done;
}

bool ToolScreen::PressTabs(Button button)
{
    if (button == Button::LEFT_TRIGGER || button == Button::RIGHT_TRIGGER) {
        shown_ = ui::PressTabs(shown_, static_cast<int>(tabs_.size()), button);
        return true;
    }
    // A page's scroll: UP and DOWN, except on the first tab while a list is up there (they move its selection).
    if (shown_ == 0 && chooseSelected_ >= 0)
        return false;
    Tab &tab = tabs_[static_cast<size_t>(shown_)];
    ui::Direction direction = ui::GetDirection(button);
    if (direction == ui::Direction::UP) {
        tab.follow = false;
        ui::ScrollBy(tab.scroll, -LINE_H * 3);
        return true;
    }
    if (direction == ui::Direction::DOWN) {
        ui::ScrollBy(tab.scroll, LINE_H * 3);
        return true;
    }
    return false;
}

int ToolScreen::Choose(const std::string &title, const std::vector<std::string> &items)
{
    if (items.empty())
        return -1;
    chooseTitle_ = title;
    chooseItems_ = items;
    chooseSelected_ = 0;
    chooseList_ = ui::ListState{};
    shown_ = 0;
    ui::MenuState menu;
    int result = -2;
    while (result == -2) {
        gamepad::ButtonEvent event;
        while (result == -2 && gamepad::NextButtonEvent(&event)) {
            pad_log::Taken(event);
            if (!event.pressed || PressTabs(event.button) || shown_ != 0)
                continue;
            switch (ui::PressMenu(menu, static_cast<int>(items.size()), event.button, event.repeat)) {
            case ui::MenuResult::CHOSEN: result = menu.selected; break;
            case ui::MenuResult::CANCELLED: result = -1; break;
            default: break;
            }
            chooseSelected_ = menu.selected;
        }
        std::vector<ui::Hint> hints;
        if (shown_ == 0) {
            hints.push_back({ui::GamepadGlyph(Button::A), "SELECT"});
            hints.push_back({ui::GamepadGlyph(Button::B), "BACK"});
        } else {
            hints.push_back({ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "SCROLL"});
        }
        Frame(hints);
    }
    chooseSelected_ = -1;
    chooseItems_.clear();
    return result;
}

Button ToolScreen::WaitForButton(const std::vector<Button> &buttons, const std::vector<ui::Hint> &hints)
{
    for (;;) {
        gamepad::ButtonEvent event;
        while (gamepad::NextButtonEvent(&event)) {
            pad_log::Taken(event);
            if (!event.pressed || event.repeat || PressTabs(event.button))
                continue;
            if (std::find(buttons.begin(), buttons.end(), event.button) != buttons.end())
                return event.button;
        }
        std::vector<ui::Hint> all = hints;
        all.push_back({ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "SCROLL"});
        Frame(all);
    }
}

}  // namespace omos::layout
