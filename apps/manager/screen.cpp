// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's screen (screen.hpp), built only from XODK's widgets (xodk::ui, MIT). The layout follows OXOS's Boot
// Manager's design (an information panel on the left, tabs on the right, hints at the bottom); no code of it is used.
// The palette is the one OMOS took from XODK Dash.

#include "screen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <xodk.hpp>

#include "../../src/pad_log/pad_log.hpp"
#include "logo.hpp"
#include "version.hpp"

namespace omos::screen {

namespace {

namespace ui = xodk::ui;
namespace canvas = xodk::graphics::canvas;
using Button = xodk::input::gamepad::Button;
using ui::Colour;
using ui::Rect;

constexpr float HEIGHT = 480;
constexpr float LOGO_WIDTH = 640;     // logo.hpp
constexpr float MARGIN = 20;           // the screen's edges
constexpr float GAP = 12;              // between the information panel and the tabs
constexpr float TOP = 108;             // under the logo
constexpr float HINTS_Y = HEIGHT - 32;
constexpr float BOTTOM = HINTS_Y - 10; // the panels' foot
constexpr float LINE_H = 13;           // a line of 8 x 8 text with its gap
constexpr float BANK_ROW_H = 29;       // a bank: two lines
constexpr float REPORT_LINE_H = 14;

struct State {
    bool open = false;
    ui::TabsState tabs;                 // the tabs' slide
    ui::ListState banks;                // the bank list's scroll and selection bar
    ui::ListState menu;                 // the tools and copy-target menus
    ui::ListState browse;               // the file browser
    ui::ScrollState report[REPORT_PAGES];  // the EEPROM and HARD DISK pages' scroll
};

State state;

// The palette OMOS took from XODK Dash (the OXOS greens).
const Colour GREEN = ui::MakeColour(0x8BE31F);
const Colour LIGHT_GREEN = ui::MakeColour(0xC9F58A);
const Colour PALE_GREEN = ui::MakeColour(0xF4FFE6);
const Colour DARK_GREEN = ui::MakeColour(0x3C7A0C);
const Colour TEXT = ui::MakeColour(0xE6F2DE);
const Colour DIM_TEXT = ui::MakeColour(0x8FA58A);
const Colour AMBER = ui::MakeColour(0xFFC23D);
const Colour RED = ui::MakeColour(0xFF6A5C);
const Colour GOLD = ui::MakeColour(0xF2C200);

ui::Theme OmosTheme()
{
    ui::Theme theme = ui::PlainTheme();
    theme.accent = GREEN;
    theme.accentLight = LIGHT_GREEN;
    theme.accentPale = PALE_GREEN;
    theme.accentDark = DARK_GREEN;
    theme.accentDeep = ui::MakeColour(0x10260A);
    theme.textOnAccent = ui::MakeColour(0x061204);
    theme.text = TEXT;
    theme.dimText = DIM_TEXT;
    theme.warning = AMBER;
    theme.error = RED;
    theme.panelTop = ui::MakeColour(0x0E1F10, 0.88f);
    theme.panelBottom = ui::MakeColour(0x040A05, 0.92f);
    theme.plateTop = ui::MakeColour(0x14301A);
    theme.plateBottom = ui::MakeColour(0x0A1A0E);
    theme.track = ui::MakeColour(0x0A1A0E);
    theme.headingPlate = ui::MakeColour(0x0A1A0E, 0.9f);
    theme.background = ui::Background::GRID;
    theme.backgroundTop = ui::MakeColour(0x081A0B);
    theme.backgroundBottom = ui::MakeColour(0x000000);
    theme.scanlines = true;
    theme.darkSides = true;
    theme.capitals = true;
    return theme;
}

std::string SizeText(uint64_t size)
{
    char text[24];
    if (size >= (1ull << 30))
        std::snprintf(text, sizeof(text), "%.1f GB", static_cast<double>(size) / (1ull << 30));
    else if (size >= 0x100000)
        std::snprintf(text, sizeof(text), "%u MB", static_cast<unsigned>(size >> 20));
    else
        std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>(size >> 10));
    return text;
}

Rect ScreenArea()
{
    return ui::GetScreenArea();
}

// The information panel's width: a quarter and a bit of the screen.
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

// A label and a value on one line of a panel.
void DrawFact(ui::Panel &panel, const char *label, const std::string &value, Colour colour = TEXT, float labelWidth = 56)
{
    ui::DrawText(panel.x, panel.y, label, DIM_TEXT);
    ui::DrawText(panel.x + labelWidth, panel.y, ui::ShortenToWidth(value, panel.width - labelWidth), colour);
    panel.y += LINE_H;
}

// --- The information panel

void DrawInfo(const View &view)
{
    ui::Panel panel = ui::DrawPanel(InfoArea());
    ui::DrawPanelHeading(panel, "CHIP INFO");
    char line[64];
    if (view.chipName.empty()) {
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "NO MODCHIP FOUND", ui::Lamp::FAILED,
                                 {{"ID PORTS: " + view.notFound, DIM_TEXT}, {"LOOKING AGAIN EACH SECOND", DIM_TEXT}});
    } else {
        std::snprintf(line, sizeof(line), "FLASH %02X/%02X%s", view.manufacturer, view.device, view.flashKnown ? "" : " UNKNOWN");
        std::string flash = line;
        if (view.aladdin) {
            panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, view.chipName, view.flashKnown ? ui::Lamp::ON : ui::Lamp::WAITING,
                                     {{flash, DIM_TEXT}});
        } else {
            std::snprintf(line, sizeof(line), "BANK %u", view.bankRegister);
            panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, view.chipName, view.flashKnown ? ui::Lamp::ON : ui::Lamp::WAITING,
                                     {{flash, DIM_TEXT}, {line, DIM_TEXT}, {view.recoverySwitch ? "RECOVERY ON" : "RECOVERY OFF", DIM_TEXT}});
        }
        bool defaults = view.settingsSource == "DEFAULTS", saving = view.settingsWritable && view.settingsSource != "NEWER";
        if (defaults)
            std::snprintf(line, sizeof(line), "DEFAULTS (NONE SAVED)");
        else if (view.settingsSource == "NEWER")
            std::snprintf(line, sizeof(line), "FROM A NEWER OMOS");
        else
            std::snprintf(line, sizeof(line), "SLOT %s, COPY %lu", view.settingsSource.c_str(), static_cast<unsigned long>(view.settingsGeneration));
        std::vector<ui::StatusLine> settingsLines = {{line, DIM_TEXT},
                                                     {saving ? "SAVING ON" : "SAVING OFF", saving ? DIM_TEXT : AMBER}};
        if (!view.backupLabel.empty())
            settingsLines.push_back({view.backupLabel, view.backupAlert ? AMBER : DIM_TEXT});
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "SETTINGS", defaults ? ui::Lamp::WAITING : ui::Lamp::ON, settingsLines);
        if (view.defaultSlot != 0)
            std::snprintf(line, sizeof(line), "SLOT %u AFTER %lu S", view.defaultSlot, static_cast<unsigned long>(view.timeoutSeconds));
        else
            std::snprintf(line, sizeof(line), "OFF");
        panel.y = ui::DrawStatus(panel.x, panel.y, panel.width, "AUTO-BOOT", view.defaultSlot != 0 ? ui::Lamp::ON : ui::Lamp::OFF, {{line, DIM_TEXT}});
    }

    ui::DrawPanelHeading(panel, "CONSOLE INFO");
    const facts::Console &console = view.console;
    if (console.memoryMb > 0) {
        std::snprintf(line, sizeof(line), "%d MB", console.memoryMb);
        DrawFact(panel, "MEMORY", line);
    }
    if (console.hasTemperatures) {
        std::snprintf(line, sizeof(line), "CPU %dC MB %dC", console.cpuTemperature, console.boardTemperature);
        DrawFact(panel, "TEMP", line);
    }
    DrawFact(panel, "AV", console.avPack);
    DrawFact(panel, "VIDEO", console.video);
    DrawFact(panel, "REGION", console.region);
    panel.y += 4;
    for (const facts::Console::Drive &drive : console.drives) {
        if (!drive.known || drive.totalBytes == 0)
            continue;
        char letter[2] = {drive.letter, 0};
        ui::DrawText(panel.x, panel.y, letter, DIM_TEXT);
        std::string free = SizeText(drive.freeBytes) + " FREE";
        float textWidth = ui::MeasureText(free);
        float used = 1.0f - static_cast<float>(static_cast<double>(drive.freeBytes) / static_cast<double>(drive.totalBytes));
        ui::DrawProgressBar(Rect{panel.x + 14, panel.y, panel.width - 14 - textWidth - 8, 8}, used, used > 0.95f);
        ui::DrawText(panel.x + panel.width - textWidth, panel.y, free, DIM_TEXT);
        panel.y += LINE_H;
    }
}

// --- The tabs

void DrawBanks(ui::Panel &panel, const View &view)
{
    if (view.chipName.empty()) {
        ui::DrawPanelSection(panel, "BANKS");
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y + 60, "NO XENIUM OR ALADDIN FOUND", RED, 1.5f);
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y + 86, "THE CHIP INFO PANEL SAYS WHAT ITS PORTS READ", DIM_TEXT);
        return;
    }
    char right[24];
    std::snprintf(right, sizeof(right), "%zu", view.rows.size());
    ui::DrawPanelSection(panel, view.aladdin ? "ALADDIN BANKS" : "XENIUM BANKS", {}, right);
    float statusRoom = view.status.empty() ? 0 : LINE_H + 4;
    Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y - statusRoom};
    bool selecting = view.mode != Mode::COUNTDOWN;
    ui::ListView list = ui::BeginList(area, static_cast<int>(view.rows.size()), BANK_ROW_H, selecting ? view.selected : -1, state.banks);
    for (int i = 0; i < static_cast<int>(view.rows.size()); i++) {
        if (!ui::IsRowVisible(list, i))
            continue;
        const Row &row = view.rows[static_cast<size_t>(i)];
        Rect place = ui::ListRow(list, i);
        bool selected = selecting && i == view.selected;
        float x = place.x + 22, y = place.y + 3;
        float badgeRoom = row.isDefault ? ui::MeasureBadge("AUTO") + 8 : 0;
        char head[24];
        if (row.tsop)
            std::snprintf(head, sizeof(head), "SLOT 0");
        else
            std::snprintf(head, sizeof(head), "SLOT %u  %s", row.slot, SizeText(row.size).c_str());
        ui::DrawText(x, y, head, selected ? PALE_GREEN : LIGHT_GREEN);
        float nameX = x + ui::MeasureText("SLOT 9  256 KB") + 12;
        std::string name = row.tsop ? "CONSOLE FLASH (TSOP)" : !row.name.empty() ? row.name : row.found && row.scanned && !row.erased ? "FOUND, NO RECORD" : "(NO NAME)";
        {
            ui::AsWrittenScope asWritten;  // bank names stay as the owner typed them
            ui::DrawText(nameX, y, ui::ShortenToWidth(name, place.x + place.w - nameX - badgeRoom - 6),
                         row.name.empty() && !row.tsop ? DIM_TEXT : selected ? PALE_GREEN : TEXT);
        }
        if (row.isDefault)
            ui::DrawBadge(place.x + place.w - badgeRoom, y - 2, "AUTO", GOLD);
        std::string detail;
        Colour detailColour = DIM_TEXT;
        if (row.tsop) {
            detail = "THE CONSOLE'S OWN BIOS";
        } else if (!row.scanned) {
            detail = "READING...";
        } else if (row.unfinished) {
            detail = "NOT FINISHED: WRITE IT AGAIN OR ERASE IT";
            detailColour = AMBER;
        } else if (row.erased) {
            detail = "EMPTY";
        } else {
            detail = "USED  SHA-256 " + row.hash + (row.hashRecorded ? "  RECORDED" : "");
            detailColour = row.hashRecorded ? LIGHT_GREEN : DIM_TEXT;
        }
        ui::DrawText(x, y + LINE_H, ui::ShortenToWidth(detail, place.x + place.w - x - 4), detailColour);
    }
    ui::EndList(list);
    if (view.rows.size() == 1 && !view.rows[0].isDefault)  // only TSOP: after a settings reset
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y + BANK_ROW_H + 40, "PRESS START TO ADD A BIOS", DIM_TEXT);
    if (!view.status.empty())
        ui::DrawText(panel.x, panel.bottom - LINE_H + 2, ui::ShortenToWidth(view.status, panel.width), AMBER);
}

const char *SlotText(SlotState state)
{
    switch (state) {
    case SlotState::GOOD: return "GOOD OMOS COPY";
    case SlotState::ERASED: return "ERASED";
    case SlotState::FOREIGN: return "ANOTHER FIRMWARE'S DATA";
    case SlotState::NEWER: return "FROM A NEWER OMOS";
    default: return "OMOS, NOT GOOD";
    }
}

Colour SlotColour(SlotState state)
{
    return state == SlotState::GOOD ? LIGHT_GREEN : state == SlotState::ERASED ? DIM_TEXT : AMBER;
}

void DrawSettings(ui::Panel &panel, const View &view)
{
    constexpr float LABEL = 150;
    if (view.chipName.empty()) {
        ui::DrawPanelSection(panel, "SETTINGS");
        ui::DrawText(panel.x, panel.y, "THE SETTINGS ARE IN THE MODCHIP: NONE FOUND", DIM_TEXT);
        return;
    }
    char line[64];
    ui::DrawPanelSection(panel, "STORED SETTINGS");
    if (view.settingsSource == "DEFAULTS")
        DrawFact(panel, "COPY IN USE", "NONE: DEFAULTS", AMBER, LABEL);
    else if (view.settingsSource == "NEWER")
        DrawFact(panel, "COPY IN USE", "NONE: A NEWER OMOS'S ARE KEPT", AMBER, LABEL);
    else {
        std::snprintf(line, sizeof(line), "SLOT %s, COPY %lu", view.settingsSource.c_str(), static_cast<unsigned long>(view.settingsGeneration));
        DrawFact(panel, "COPY IN USE", line, TEXT, LABEL);
    }
    if (view.defaultSlot != 0)
        std::snprintf(line, sizeof(line), "SLOT %u", view.defaultSlot);
    else
        std::snprintf(line, sizeof(line), "OFF");
    DrawFact(panel, "AUTO-BOOT", line, TEXT, LABEL);
    std::snprintf(line, sizeof(line), "%lu S", static_cast<unsigned long>(view.timeoutSeconds));
    DrawFact(panel, "COUNTDOWN", line, TEXT, LABEL);
    std::snprintf(line, sizeof(line), "%d", view.namedBanks);
    DrawFact(panel, "BANKS NAMED", line, TEXT, LABEL);
    DrawFact(panel, "WEB SERVER", view.webServer ? "ON" : "OFF", TEXT, LABEL);
    panel.y += 8;
    ui::DrawPanelSection(panel, "IN THE MODCHIP");
    if (view.settingsSlotsKnown) {
        DrawFact(panel, "SLOT A", SlotText(view.slotA), SlotColour(view.slotA), LABEL);
        DrawFact(panel, "SLOT B", SlotText(view.slotB), SlotColour(view.slotB), LABEL);
        if (view.sameGeneration)
            DrawFact(panel, "", "SAME GENERATION: SLOT A USED", AMBER, LABEL);
    } else {
        DrawFact(panel, "RECORD", view.aladdin ? "TWO 4 KB SECTORS" : "-", DIM_TEXT, LABEL);
    }
    DrawFact(panel, "SAVING", view.settingsWritable ? "ON" : "OFF IN THIS BUILD", view.settingsWritable ? TEXT : AMBER, LABEL);
    panel.y += 8;
    ui::DrawText(panel.x, panel.y, ui::ShortenToWidth("AUTO-BOOT AND NAMES ARE SET IN THE BANKS TAB", panel.width), DIM_TEXT);
}

// The console report (src/report), read only: label and value columns, scrolled with UP and DOWN.
void DrawReport(ui::Panel &panel, const View &view, int page)
{
    bool actions = page == REPORT_EEPROM && !view.eepromActions.empty();  // the EEPROM tab's X actions write
    ui::DrawPanelSection(panel, page == REPORT_EEPROM ? "EEPROM" : "HARD DISK", actions ? "" : " READ ONLY");
    const std::vector<report::Line> &lines = view.reportPages[page];
    if (lines.empty()) {
        ui::DrawText(panel.x, panel.y, "READING...", DIM_TEXT);
        return;
    }
    Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y};
    ui::ScrollView scroll = ui::BeginScroll(area, REPORT_LINE_H * static_cast<float>(lines.size()), state.report[page]);
    float labelWidth = std::min(208.0f, scroll.content.w * 0.45f);
    float valueX = scroll.content.x + labelWidth;
    float y = scroll.content.y;
    for (const report::Line &line : lines) {
        if (line.tone == report::Tone::HEADING) {
            ui::DrawText(scroll.content.x, y + 2, ui::ShortenToWidth(line.label, scroll.content.w), GREEN);
        } else {
            Colour colour = line.tone == report::Tone::GOOD ? LIGHT_GREEN : line.tone == report::Tone::WARN ? AMBER
                          : line.tone == report::Tone::DIM  ? DIM_TEXT    : TEXT;
            ui::DrawText(scroll.content.x + 8, y + 2, ui::ShortenToWidth(line.label, labelWidth - 12), DIM_TEXT);
            ui::DrawText(valueX, y + 2, ui::ShortenToWidth(line.value, scroll.content.x + scroll.content.w - valueX), colour);
        }
        y += REPORT_LINE_H;
    }
    ui::EndScroll(scroll);
}

// The name, and the credits for the projects in this build: OXOS and XODK always, and the chip's own (OpenXenium's VHDL for
// the Xenium, the Aladdin-Lattice CPLD for the Aladdin). The built-in font has no accents: the logo carries the fadas.
void DrawAbout(ui::Panel &panel, const View &view)
{
    auto line = [&](Colour colour, const std::string &text) {
        for (const std::string &part : ui::WrapToWidth(text, panel.width)) {
            ui::DrawText(panel.x, panel.y, part, colour);
            panel.y += LINE_H;
        }
    };
    ui::DrawPanelSection(panel, "ABOUT OMOS", {}, std::string("VERSION ") + VERSION);
    line(TEXT, "OMOS = OPEN MODCHIP OS, POWERED BY OXOS.");
    line(DIM_TEXT, "OMOS IS IRISH (GAEILGE) FOR HOMAGE, TRIBUTE, DEEP RESPECT.");
    panel.y += 6;
    ui::DrawPanelSection(panel, "CREDITS");
    line(TEXT, "OXOS AND XODK (KOOSCODE): THE KERNEL AND THE SDK");
    line(DIM_TEXT, "  GITHUB.COM/KOOSCODE/OXOS  GITHUB.COM/KOOSCODE/XODK");
    line(DIM_TEXT, "  OMOS ADDS A FLASH BOOT PATH TO THE KERNEL (FLASHBOOT)");
    if (view.aladdin) {
        line(TEXT, "ALADDIN-LATTICE CPLD (BENNYDIAMOND, TEAM RESURGENT)");
        line(DIM_TEXT, "  GITHUB.COM/TEAM-RESURGENT/ALADDIN-LATTICE");
        line(DIM_TEXT, "  OMOS RUNS ON ITS STOCK 1MB CPLD, UNCHANGED");
    } else {
        line(TEXT, "OPENXENIUM (RYZEE119): THE XENIUM'S OPEN CPLD");
        line(DIM_TEXT, "  GITHUB.COM/RYZEE119/OPENXENIUM");
        line(DIM_TEXT, "  OMOS DRIVES ITS REGISTERS AND BANKS, UNCHANGED");
    }
    panel.y += 6;
    line(DIM_TEXT, "SCREEN BUILT WITH XODK'S WIDGETS, LAID OUT AFTER OXOS'S BOOT MANAGER. OMOS IS LICENSED GPL-2.0-OR-LATER.");
}

void DrawNetwork(ui::Panel &panel, const View &view)
{
    ui::DrawPanelSection(panel, "NETWORK");
    for (const report::Line &line : view.networkLines) {
        if (line.tone == report::Tone::HEADING) {
            panel.y += 8;
            ui::DrawPanelSection(panel, line.label);
            continue;
        }
        Colour colour = line.tone == report::Tone::GOOD ? LIGHT_GREEN : line.tone == report::Tone::WARN ? AMBER : line.tone == report::Tone::DIM ? DIM_TEXT : TEXT;
        if (line.label.empty()) {
            for (const std::string &part : ui::WrapToWidth(line.value, panel.width)) {
                ui::DrawText(panel.x, panel.y, part, colour);
                panel.y += LINE_H;
            }
        } else {
            DrawFact(panel, line.label.c_str(), line.value, colour, 120);
        }
    }
}

void DrawTabs(const View &view)
{
    ui::Panel panel = ui::DrawTabs(TabsArea(), {"BANKS", "SETTINGS", "EEPROM", "HDD", "NETWORK", "ABOUT"}, view.tab, state.tabs);
    ui::ClipScope clip(panel.rect);
    ui::OffsetScope slide(ui::GetTabSlide(state.tabs), 0);
    switch (view.tab) {
    case TAB_BANKS: DrawBanks(panel, view); break;
    case TAB_SETTINGS: DrawSettings(panel, view); break;
    case TAB_EEPROM: DrawReport(panel, view, REPORT_EEPROM); break;
    case TAB_DISK: DrawReport(panel, view, REPORT_DISK); break;
    case TAB_NETWORK: DrawNetwork(panel, view); break;
    default: DrawAbout(panel, view); break;
    }
}

// --- Boxes over the tabs

// A box centred over the tabs, width by height (no wider than the tabs' area), with the area under it dimmed.
ui::Panel DrawBox(float width, float height)
{
    Rect tabs = TabsArea();
    ui::FillDown(Rect{0, 0, ScreenArea().w, HEIGHT}, ui::MakeColour(0x000000, 0.45f), ui::MakeColour(0x000000, 0.45f));
    width = std::min(width, ScreenArea().w - 2 * MARGIN);
    Rect box{std::max(MARGIN, tabs.x + (tabs.w - width) / 2), tabs.y + (tabs.h - height) / 2, width, height};
    if (box.x + box.w > ScreenArea().w - MARGIN)
        box.x = ScreenArea().w - MARGIN - box.w;
    return ui::DrawPanel(box, 16);
}

void DrawMenuBox(const std::string &title, const std::vector<std::string> &items, int selected)
{
    constexpr float ROW = 24;
    ui::Panel panel = DrawBox(400, 70 + ROW * static_cast<float>(items.size()));
    ui::DrawPanelHeading(panel, title);
    Rect area{panel.x, panel.y, panel.width, ROW * static_cast<float>(items.size())};
    ui::ListView list = ui::BeginList(area, static_cast<int>(items.size()), ROW, selected, state.menu);
    for (int i = 0; i < static_cast<int>(items.size()); i++) {
        Rect row = ui::ListRow(list, i);
        ui::DrawText(row.x + 24, row.y + (ROW - 8) / 2, items[static_cast<size_t>(i)], i == selected ? PALE_GREEN : TEXT);
    }
    ui::EndList(list);
}

void DrawBrowser(const View &view)
{
    constexpr float ROW = 22;
    ui::Panel panel = DrawBox(600, 290);
    ui::DrawPanelHeading(panel, view.browseTitle);
    {
        ui::AsWrittenScope asWritten;
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y, ui::ShortenToWidth(view.browsePlace, panel.width), DIM_TEXT);
    }
    panel.y += LINE_H + 4;
    std::vector<std::string> note = view.browseNote.empty() ? std::vector<std::string>{} : ui::WrapToWidth(view.browseNote, panel.width);
    float noteRoom = LINE_H * static_cast<float>(note.size());
    Rect area{panel.x, panel.y, panel.width, panel.bottom - panel.y - noteRoom - 4};
    ui::ListView list = ui::BeginList(area, static_cast<int>(view.browseRows.size()), ROW, view.browseSelected, state.browse);
    for (int i = 0; i < static_cast<int>(view.browseRows.size()); i++) {
        if (!ui::IsRowVisible(list, i))
            continue;
        const BrowseRow &row = view.browseRows[static_cast<size_t>(i)];
        Rect place = ui::ListRow(list, i);
        bool selected = i == view.browseSelected;
        float detailWidth = ui::MeasureText(row.detail);
        float y = place.y + (ROW - 8) / 2;
        if (row.folder)
            ui::DrawFolderIcon(place.x + 20, y - 1, selected ? PALE_GREEN : GREEN);
        else
            ui::DrawFileIcon(place.x + 20, y - 1, row.fits ? LIGHT_GREEN : DIM_TEXT);
        {
            ui::AsWrittenScope asWritten;  // file and folder names as they are on the disk
            ui::DrawText(place.x + 36, y, ui::ShortenToWidth(row.label, place.w - 52 - detailWidth),
                         selected ? PALE_GREEN : row.folder || row.fits ? TEXT : DIM_TEXT);
        }
        ui::DrawText(place.x + place.w - 8 - detailWidth, y, row.detail, row.fits ? LIGHT_GREEN : DIM_TEXT);
    }
    ui::EndList(list);
    float y = panel.bottom - noteRoom;
    for (const std::string &part : note) {
        ui::DrawCentredText(panel.x + panel.width / 2, y, part, AMBER);
        y += LINE_H;
    }
}

void DrawKeyboard(const View &view)
{
    ui::Panel panel = DrawBox(480, 262);
    ui::DrawPanelHeading(panel, view.editTitle);
    ui::TextBoxState box;
    box.text = view.editText;
    box.caret = view.editText.size();
    {
        ui::AsWrittenScope asWritten;
        ui::DrawTextBox(Rect{panel.x, panel.y, panel.width, 26}, box, true, view.editHint);
    }
    panel.y += 34;
    float keyW = panel.width / KEY_COLUMNS;
    for (int row = 0; row < KEY_ROWS; row++) {
        float y = panel.y + 25 * static_cast<float>(row);
        if (row == KEY_ROWS - 1) {
            const char *labels[] = {"SPACE", "DELETE", "DONE"};
            float w = panel.width / 3;
            for (int k = 0; k < 3; k++)
                ui::DrawBoxButton(Rect{panel.x + w * static_cast<float>(k) + 2, y, w - 4, 21}, labels[k], view.keyRow == row && view.keyColumn / 5 == k,
                                  ui::BoxButtonOptions{.textScale = 1});
            continue;
        }
        for (int column = 0; column < KEY_COLUMNS; column++) {
            char label[2] = {KeyAt(row, column), 0};
            ui::AsWrittenScope asWritten;  // the small letters stay small
            ui::DrawBoxButton(Rect{panel.x + keyW * static_cast<float>(column) + 2, y, keyW - 4, 21}, label,
                              view.keyRow == row && view.keyColumn == column, ui::BoxButtonOptions{.textScale = 1});
        }
    }
}

// CHOICE: the question, what it means (one text, or a plan's lines), and its answers.
void DrawChoice(const View &view)
{
    constexpr float ROW = 24, WIDTH = 580, INDENT = 24;
    struct Part {
        std::string text;
        float indent;
    };
    std::vector<Part> parts;
    for (const std::string &line : ui::WrapToWidth(view.detail, WIDTH - 48))
        parts.push_back({line, 0});
    for (const std::string &line : view.lines) {  // a step's next lines stand under its text, not its number
        bool step = line.size() > 3 && line[0] >= '0' && line[0] <= '9' && line[1] == ' ';
        bool first = true;
        for (const std::string &part : ui::WrapToWidth(line, WIDTH - 48 - INDENT)) {
            parts.push_back({part, first || !step ? 0 : INDENT});
            first = false;
        }
    }
    if (view.detail.empty() && !parts.empty() && parts.front().text.empty())
        parts.erase(parts.begin());
    float listHeight = ROW * static_cast<float>(view.answers.size());
    std::vector<std::string> title = ui::WrapToWidth(view.question, WIDTH - 48);
    ui::Panel panel = DrawBox(WIDTH, 82 + LINE_H * static_cast<float>(parts.size() + (title.size() > 1 ? title.size() - 1 : 0)) + listHeight);
    ui::DrawPanelHeading(panel, title.empty() ? "" : title[0]);
    for (size_t i = 1; i < title.size(); i++) {
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y - 6, title[i], GREEN);
        panel.y += LINE_H;
    }
    for (const Part &part : parts) {
        ui::DrawText(panel.x + part.indent, panel.y, part.text, TEXT);
        panel.y += LINE_H;
    }
    panel.y += 10;
    ui::ListView list = ui::BeginList(Rect{panel.x, panel.y, panel.width, listHeight}, static_cast<int>(view.answers.size()), ROW, view.answer, state.menu);
    for (int i = 0; i < static_cast<int>(view.answers.size()); i++) {
        Rect row = ui::ListRow(list, i);
        ui::DrawText(row.x + 24, row.y + (ROW - 8) / 2, view.answers[static_cast<size_t>(i)], i == view.answer ? PALE_GREEN : TEXT);
    }
    ui::EndList(list);
}

// PICK: the images, a box to tick on each, and how much is still needed.
void DrawPicks(const View &view)
{
    constexpr float ROW = 24, WIDTH = 580;
    std::vector<std::string> note = ui::WrapToWidth(view.pickNote, WIDTH - 48);
    float listHeight = ROW * static_cast<float>(view.picks.size());
    ui::Panel panel = DrawBox(WIDTH, 100 + listHeight + LINE_H * static_cast<float>(note.size()));
    ui::DrawPanelHeading(panel, ui::ShortenToWidth(view.pickTitle, panel.width));
    ui::DrawText(panel.x, panel.y, "PICK THE IMAGES TO REMOVE. NOTHING IS CHANGED YET.", DIM_TEXT);
    panel.y += LINE_H + 8;
    ui::ListView list = ui::BeginList(Rect{panel.x, panel.y, panel.width, listHeight}, static_cast<int>(view.picks.size()), ROW, view.pick, state.menu);
    for (int i = 0; i < static_cast<int>(view.picks.size()); i++) {
        const PickRow &pick = view.picks[static_cast<size_t>(i)];
        Rect row = ui::ListRow(list, i);
        float y = row.y + (ROW - 8) / 2;
        Colour colour = i == view.pick ? PALE_GREEN : TEXT;
        char head[40];
        std::snprintf(head, sizeof(head), "%s SLOT %u  %s", pick.picked ? "[X]" : "[ ]", pick.slot, SizeText(pick.size).c_str());
        ui::DrawText(row.x + 24, y, head, pick.picked ? AMBER : colour);
        float nameX = row.x + 24 + ui::MeasureText("[X] SLOT 9  256 KB") + 12;
        float badgeRoom = pick.isDefault ? ui::MeasureBadge("AUTO") + 8 : 0;
        {
            ui::AsWrittenScope asWritten;
            ui::DrawText(nameX, y, ui::ShortenToWidth(pick.name.empty() ? "(NO NAME)" : pick.name, row.x + row.w - nameX - badgeRoom - 6), colour);
        }
        if (pick.isDefault)
            ui::DrawBadge(row.x + row.w - badgeRoom, y - 2, "AUTO", GOLD);
    }
    ui::EndList(list);
    panel.y += listHeight + 10;
    for (const std::string &line : note) {
        ui::DrawCentredText(panel.x + panel.width / 2, panel.y, line, view.pickReady ? LIGHT_GREEN : AMBER);
        panel.y += LINE_H;
    }
}

void DrawDialogOver(ui::Dialog dialog)
{
    ui::DrawDialog(ScreenArea(), dialog);
}

void DrawOverlay(const View &view)
{
    switch (view.mode) {
    case Mode::COUNTDOWN: {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::WAIT;
        dialog.title = "BOOTING " + view.countdownName;
        char body[48];
        std::snprintf(body, sizeof(body), "IN %d S", static_cast<int>(std::ceil(view.countdownLeft)));
        dialog.body = body;
        dialog.detail = "PRESS ANY BUTTON FOR THE BANK LIST";
        dialog.progress = std::clamp(view.countdownLeft / std::max(1.0f, view.countdownTotal), 0.0f, 1.0f);
        DrawDialogOver(dialog);
        break;
    }
    case Mode::TOOLS: {
        std::vector<std::string> items;
        for (int tool : view.tools)
            items.emplace_back(ToolName(tool));
        DrawMenuBox("BANK TOOLS", items, view.tool);
        break;
    }
    case Mode::EEPROM_MENU: {
        std::vector<std::string> items;
        for (int action : view.eepromActions)
            items.emplace_back(EepromActionName(action));
        DrawMenuBox("EEPROM BACKUP", items, view.eepromAction);
        break;
    }
    case Mode::NET_MENU: DrawMenuBox("NETWORK SETTINGS", view.netItems, view.netItem); break;
    case Mode::PICK: DrawPicks(view); break;
    case Mode::BROWSE: DrawBrowser(view); break;
    case Mode::CHOICE: DrawChoice(view); break;
    case Mode::CONFIRM:
    case Mode::NOTICE: {
        ui::Dialog dialog;
        dialog.kind = view.mode == Mode::CONFIRM ? ui::DialogKind::QUESTION : ui::DialogKind::NOTICE;
        dialog.title = view.question;
        dialog.detail = view.detail;
        if (view.mode == Mode::CONFIRM) {
            dialog.confirm = view.confirmLabel;
            if (view.warning)
                dialog.kind = ui::DialogKind::WARNING;
        }
        if (view.mode == Mode::NOTICE && !view.good) {
            // A problem: the warning dialog (red, with its sign), closed with A or B as every notice is.
            dialog.kind = ui::DialogKind::WARNING;
            dialog.canConfirm = false;
            dialog.cancel = "OK";
        }
        DrawDialogOver(dialog);
        break;
    }
    case Mode::KEYBOARD: DrawKeyboard(view); break;
    case Mode::WORKING:
    case Mode::BOOTING: {
        ui::Dialog dialog;
        dialog.kind = ui::DialogKind::WAIT;
        dialog.title = view.workTitle;
        dialog.detail = view.workStep;
        if (view.mode == Mode::BOOTING)
            dialog.sweep = true;
        else
            dialog.progress = std::clamp(view.workFraction, 0.0f, 1.0f);
        DrawDialogOver(dialog);
        break;
    }
    case Mode::LIST: break;
    }
}

// --- The hints

ui::ButtonGlyph Glyph(Button button)
{
    return ui::GamepadGlyph(button);
}

// The build's number, beside the logo: the hints along the bottom need their whole row.
void DrawVersion()
{
    std::string version = std::string("OMOS ") + VERSION;
    ui::DrawText(ScreenArea().w - MARGIN - ui::MeasureText(version), TOP - 14, version, ui::FadeColour(GREEN, 0.6f));
}

void DrawHints(const View &view)
{
    std::vector<ui::Hint> hints;
    switch (view.mode) {
    case Mode::LIST:
        hints.push_back(ui::GetTabsHint());
        if (view.tab == TAB_BANKS && !view.rows.empty()) {
            hints.push_back({Glyph(Button::A), "BOOT"});
            if (!view.rows[static_cast<size_t>(view.selected)].tsop) {
                hints.push_back({Glyph(Button::X), "RENAME"});
                hints.push_back({Glyph(Button::Y), "AUTO-BOOT"});
            }
            hints.push_back({Glyph(Button::START), "TOOLS"});
        } else if (view.tab == TAB_EEPROM || view.tab == TAB_DISK) {
            hints.push_back({ui::ArrowGlyph(ui::ButtonShape::UP_DOWN), "SCROLL"});
            hints.push_back({Glyph(Button::Y), "READ AGAIN"});
            if (view.tab == TAB_EEPROM && !view.eepromActions.empty())
                hints.push_back({Glyph(Button::X), "BACKUP"});
        } else if (view.tab == TAB_NETWORK || (view.tab == TAB_SETTINGS && !view.chipName.empty())) {
            hints.push_back({Glyph(Button::X), "NETWORK SETTINGS"});
        }
        hints.push_back({Glyph(Button::BACK), "POWER"});
        break;
    case Mode::EEPROM_MENU:
    case Mode::NET_MENU:
    case Mode::TOOLS:
        hints = {{Glyph(Button::A), "SELECT"}, {Glyph(Button::B), "BACK"}};
        break;
    case Mode::BROWSE:
        hints = {{Glyph(Button::A), "OPEN"}, {Glyph(Button::B), "UP"}, {Glyph(Button::BACK), "CANCEL"}};
        break;
    case Mode::CHOICE:
        hints = {{Glyph(Button::A), "SELECT"}, {Glyph(Button::B), view.backLabel.c_str()}};
        break;
    case Mode::PICK:
        hints = {{Glyph(Button::A), "PICK"}, {Glyph(Button::START), "GO ON"}, {Glyph(Button::B), "BACK"}};
        break;
    case Mode::KEYBOARD:
        hints = {{Glyph(Button::A), "TYPE"}, {Glyph(Button::B), "DELETE"}, {Glyph(Button::START), "SAVE"}, {Glyph(Button::BACK), "CANCEL"}};
        break;
    case Mode::COUNTDOWN:
        hints = {{Glyph(Button::A), "BANK LIST"}};
        break;
    default: break;  // the dialogs draw their own
    }
    ui::DrawHints(MARGIN + 10, HINTS_Y, hints);
}

}  // namespace

const char *ToolName(int tool)
{
    switch (tool) {
    case TOOL_ADD: return "ADD A BIOS";
    case TOOL_REPLACE: return "REPLACE THIS BIOS";
    case TOOL_COPY: return "COPY THIS BIOS";
    case TOOL_ERASE: return "ERASE THIS BANK";
    case TOOL_VERIFY: return "VERIFY AGAINST ITS RECORD";
    default: return "CHECK THE FLASH GUARD";
    }
}

const char *EepromActionName(int action)
{
    switch (action) {
    case EEPROM_STORE: return "BACK UP INTO THE MODCHIP";
    case EEPROM_RESTORE: return "RESTORE TO THIS CONSOLE";
    case EEPROM_REMOVE: return "REMOVE FROM THE MODCHIP";
    case EEPROM_FINISH_REMOVAL: return "FINISH THE REMOVAL";
    case EEPROM_REMOVE_BOTH: return "REMOVE BOTH BACKUPS";
    default: return "SAVE A COPY TO THE HARD DISK";
    }
}

char KeyAt(int row, int column)
{
    static const char *const ROWS[KEY_ROWS - 1] = {"ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "abcdefghijklm", "nopqrstuvwxyz", "0123456789-._"};
    if (row < 0 || row >= KEY_ROWS - 1 || column < 0 || column >= KEY_COLUMNS)
        return 0;
    return ROWS[row][column];
}

bool Open()
{
    if (!ui::Open(OmosTheme()))
        return false;
    state.open = true;
    logo::Open();
    return true;
}

void Close()
{
    ui::Close();
    state.open = false;
}

void ScrollReport(int page, int lines)
{
    if (page >= 0 && page < REPORT_PAGES)
        ui::ScrollBy(state.report[page], REPORT_LINE_H * static_cast<float>(lines));
}

void ResetReportScroll()
{
    for (ui::ScrollState &scroll : state.report)
        scroll = ui::ScrollState{};
}

void Draw(const View &view)
{
    if (!state.open)
        return;
    pad_log::Frame();
    ui::BeginFrame();
    logo::Draw((ScreenArea().w - LOGO_WIDTH) / 2, 2, view.mode == Mode::WORKING);
    DrawVersion();
    DrawInfo(view);
    DrawTabs(view);
    DrawOverlay(view);
    DrawHints(view);
    ui::EndFrame();
}

}  // namespace omos::screen
