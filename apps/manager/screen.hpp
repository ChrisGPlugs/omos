// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's screen, drawn with XODK's widgets (xodk::ui) in OMOS's green theme, laid out after OXOS's Boot Manager:
// the ómós logo, an information panel on the left (the chip, the settings, the console), tabs on the right (BANKS,
// SETTINGS, EEPROM, HARD DISK, ABOUT), and the buttons' hints along the bottom. Boxes over the tabs for the tools,
// questions, the keyboard, work in progress and the auto-boot countdown.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../../src/report/report.hpp"
#include "../../src/facts/facts.hpp"

namespace omos::screen {

enum class Mode : uint8_t {
    LIST,         // the tabs, nothing over them
    COUNTDOWN,    // the default bank boots unless a button is pressed
    TOOLS,        // add a BIOS, replace, copy, erase, verify, check the guard
    BROWSE,       // the BIOS file, on the hard disk or a memory unit
    PICK,         // the images to remove when there is not enough room
    EEPROM_MENU,  // the EEPROM tab's actions (X)
    CONFIRM,      // a question: A yes, B no
    CHOICE,       // a question with its answers in a list: the first, the safe one, is selected first
    NOTICE,       // a result: A closes it
    KEYBOARD,     // a bank's name, or a text of the network's settings
    NET_MENU,     // the network's settings (X on the SETTINGS and NETWORK tabs)
    WORKING,      // an operation running, with its progress
    BOOTING,
};

// The tabs, in their order on screen.
enum Tab : int { TAB_BANKS, TAB_SETTINGS, TAB_EEPROM, TAB_DISK, TAB_NETWORK, TAB_ABOUT, TAB_COUNT };

// The console report's pages (the EEPROM and HARD DISK tabs).
enum ReportPage : int { REPORT_EEPROM, REPORT_DISK, REPORT_PAGES };

struct Row {
    uint8_t slot = 0;
    uint32_t offset = 0, size = 0;
    std::string name;
    bool scanned = false, erased = false;
    std::string hash;        // the first 4 bytes of its SHA-256, in hex
    bool isDefault = false;
    bool unfinished = false;   // its last change did not finish: not to be booted
    bool found = false;        // the settings were missing: nothing is known of what it holds (decision 65)
    bool hashRecorded = false;
    bool tsop = false;       // the console's own flash (slot 0)
};

enum Tool : int { TOOL_ADD, TOOL_REPLACE, TOOL_COPY, TOOL_ERASE, TOOL_VERIFY, TOOL_GUARD };

// The EEPROM tab's actions (OMOS EEPROM backup design v2, 3.1-3.3): only those that apply are offered.
enum EepromAction : int { EEPROM_STORE, EEPROM_RESTORE, EEPROM_REMOVE, EEPROM_FINISH_REMOVAL, EEPROM_REMOVE_BOTH, EEPROM_TO_DISK };

// A line of the file browser.
struct BrowseRow {
    std::string label;   // a drive, a unit, a folder or a file
    std::string detail;  // a file's size, or "FOLDER"
    bool folder = false;
    bool fits = false;   // a file of a bank's size
};

// An image in the list of those to remove.
struct PickRow {
    uint8_t slot = 0;
    uint32_t size = 0;
    std::string name;
    bool isDefault = false;
    bool picked = false;
};

constexpr int KEY_ROWS = 6, KEY_COLUMNS = 13;
// The keyboard's keys, row by row; the last row's keys are SPACE, DELETE, DONE.
[[nodiscard]] char KeyAt(int row, int column);

// What a settings slot holds, as the SETTINGS tab shows it.
enum class SlotState : uint8_t { GOOD, ERASED, FOREIGN, NEWER, BAD };

struct View {
    Mode mode = Mode::LIST;
    int tab = TAB_BANKS;
    std::vector<Row> rows;
    int selected = 0;
    // The chip (the information panel).
    std::string chipName;    // the chip found ("XENIUM", "ALADDIN 1MB"); empty when none answered
    std::string notFound;    // what the chips' ID ports read while none answered
    bool aladdin = false;    // the 1 MB Aladdin (else the Xenium)
    bool flashKnown = false; // the flash's ID is the one the chip is built with
    uint8_t bankRegister = 0;
    bool recoverySwitch = false;
    uint8_t manufacturer = 0, device = 0;
    int sectors = 0;
    // The settings (the information panel and the SETTINGS tab).
    std::string settingsSource;   // "A", "B" or "DEFAULTS"
    uint32_t settingsGeneration = 0;
    uint8_t defaultSlot = 0;      // the auto-boot bank, 0 for none
    uint32_t timeoutSeconds = 0;
    int namedBanks = 0;
    bool settingsWritable = false;
    bool settingsSlotsKnown = false;  // the slots' states below were read (the Xenium's envelope; not the Aladdin's)
    SlotState slotA = SlotState::ERASED, slotB = SlotState::ERASED;
    bool sameGeneration = false;
    std::string backupLabel;      // the EEPROM backup in the modchip, for the panel: "NONE", "STORED"...
    bool backupAlert = false;     // shown in amber (not usable, removal not finished, conflict)
    // The console (the information panel).
    facts::Console console;
    std::string status;      // the last result, under the bank list
    // COUNTDOWN
    std::string countdownName;
    float countdownLeft = 0, countdownTotal = 10;
    // TOOLS
    std::vector<int> tools;  // the tools menu's entries (Tool values) for the selected row
    int tool = 0;
    // PICK
    std::string pickTitle, pickNote;  // the image there is no room for; how much is still needed
    std::vector<PickRow> picks;
    int pick = 0;
    bool pickReady = false;           // enough is picked: START shows the plan
    // BROWSE
    std::string browseTitle;          // "ADD A BIOS: A 256 KB, 512 KB OR 1 MB FILE"
    std::string browsePlace;          // where the list is: "E:\BIOS"
    std::vector<BrowseRow> browseRows;
    int browseSelected = 0;
    std::string browseNote;           // why the place could not be listed, or that it is empty
    // EEPROM_MENU
    std::vector<int> eepromActions;  // EepromAction values
    int eepromAction = 0;
    // CONFIRM and NOTICE
    std::string question, detail;
    std::string confirmLabel = "YES";  // CONFIRM: the A answer's name ("STORE", "REMOVE"...)
    bool warning = false;              // CONFIRM: in the warning dialog (red), for what may lock the hard disk
    bool good = true;        // a NOTICE in the accent, else amber
    // CHOICE (with question and detail)
    std::vector<std::string> lines;    // shown one under the other: a plan's steps and what is lost
    std::vector<std::string> answers;
    int answer = 0;
    std::string backLabel = "NO";      // what B does, for the hints
    // KEYBOARD
    std::string editTitle, editText, editHint;  // editHint: what an empty text stands for
    int keyRow = 0, keyColumn = 0;
    // WORKING and BOOTING
    std::string workTitle, workStep;
    float workFraction = 0;
    // The NETWORK tab: its lines, and the menu's entries
    std::vector<report::Line> networkLines;
    bool webServer = false;            // on in the settings
    std::vector<std::string> netItems;
    int netItem = 0;
    // The EEPROM and HARD DISK tabs: read when one of them is first shown, dropped when the BANKS tab is shown again.
    bool reportRead = false;
    std::vector<report::Line> reportPages[REPORT_PAGES];
};

[[nodiscard]] bool Open();
void Close();
void Draw(const View &view);
// Scrolls a report page (REPORT_EEPROM or REPORT_DISK) by lines (down when positive).
void ScrollReport(int page, int lines);
// Puts the report's pages back at their tops (a new read).
void ResetReportScroll();
// A tool's name, as the tools menu shows it.
const char *ToolName(int tool);
// An EEPROM action's name, as its menu shows it.
const char *EepromActionName(int action);

}  // namespace omos::screen
