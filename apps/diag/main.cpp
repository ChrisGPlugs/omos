// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The OMOS diagnostic: what the modchip itself says, to tell boards apart (an OpenXenium-style board from a genuine Xenium)
// and to see what the flash reports. Runs from any dashboard, XeniumOS's included; nothing needs installing. Read only: it
// never erases or programs. On a Xenium every bank change goes through the driver's checked selection (OMOS's Xenium
// spec v0.1, 2.4) and the bank it found is put back. The report, on screen and in omos_diag.log beside the tool (or
// E:\omos_diag.log), holds no flash contents: ports, IDs, CFI, protection statuses and results only.

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include <xodk.hpp>

#include "../../src/chip/chip.hpp"
#include "../../src/console/console.hpp"
#include "../../src/files/files.hpp"
#include "../../src/facts/facts.hpp"
#include "../../src/install/install.hpp"
#include "../../src/layout/layout.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/tool/tool.hpp"
#include "../../src/xenium/xenium.hpp"

namespace omos {
extern const char VERSION[];
}

namespace {

namespace ui = xodk::ui;
using namespace omos;
using tool::Log;
using tool::Notice;

layout::ToolScreen *screen = nullptr;  // the report's screen, once open

// The report's tabs: the board (and the run's own lines), the Xenium's banks, its flash, and OMOS's state on the chip.
enum Tab : int { TAB_BOARD, TAB_BANKS, TAB_FLASH, TAB_OMOS };

// A line of the report: its tab on the screen, and the log.
void Report(int tab, const char *format, ...) __attribute__((format(printf, 2, 3)));
void Report(int tab, const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    Log("%s", line);
    if (screen != nullptr)
        screen->PrintTo(tab, "%s", line);
}

// --- The Xenium

// The ports with each bank 1-10 selected through the checked selection, then the bank found put back. Bank 0 (the
// console's own flash until power-off) and 11-15 (not in the table) are never selected.
void ReportBanks(xenium::Driver &x)
{
    chip::Status found = x.ReadStatus();
    Report(TAB_BANKS, "BANK REGISTER: 0x%02X (BANK %u, %s)", found.raw, found.bank, chip::ResultName(found.result));
    if (found.result != chip::Result::OK)
        return;
    for (uint8_t bank = 1; bank <= xenium::SLOT_RECOVERY; bank++) {
        chip::Result r = x.SelectBank(bank);
        chip::Status now = x.ReadStatus();
        Report(TAB_BANKS, "  BANK %2u: %s, REGISTER 0x%02X", bank, chip::ResultName(r), now.raw);
        if (r != chip::Result::OK)
            break;
    }
    chip::Result back = x.SelectBank(found.bank);
    Report(TAB_BANKS, "  BANK %u PUT BACK: %s", found.bank, chip::ResultName(back));
}

void ReportFlash(xenium::Driver &x)
{
    chip::Geometry geometry;
    chip::Result r = x.QueryChip(&geometry);
    Report(TAB_FLASH, "FLASH ID: %02X %02X (%s)%s", geometry.manufacturer, geometry.device, chip::ResultName(r),
           geometry.known ? (geometry.cfi ? ", KNOWN MAP, CFI AGREES" : ", KNOWN MAP, CFI DOES NOT") : "");
    const auto &cfi = x.RawCfi();
    for (uint32_t row = 0x10; row < cfi.size(); row += 16)
        Report(TAB_FLASH, "CFI %02X: %s", static_cast<unsigned>(row), tool::Hex(cfi.data() + row, 16).c_str());
    if (r != chip::Result::OK)
        return;
    Report(TAB_FLASH, "MAP: %d SECTORS, SMALL ONES AT THE TOP (FROM THE ID'S TABLE)", geometry.sectorCount);
    // Each sector's protection status, as runs of alike sectors on screen and one line per sector in the log. Only the
    // upper sectors were measured on hardware (spec 2.7); the rest are what the flash says here.
    int start = 0;
    std::string runStatus;
    for (int i = 0; i <= geometry.sectorCount; i++) {
        std::string status;
        if (i < geometry.sectorCount) {
            const chip::Sector &s = geometry.sectors[static_cast<size_t>(i)];
            uint8_t value = 0xFF;
            chip::Result pr = x.QueryProtection(s.start, &value);
            status = pr != chip::Result::OK ? std::string("UNKNOWN (") + chip::ResultName(pr) + ")" : value ? "PROTECTED" : "NOT PROTECTED";
            Log("sector 0x%06lx %3lu KB: %s", static_cast<unsigned long>(s.start), static_cast<unsigned long>(s.size / 1024), status.c_str());
        }
        if (i == 0) {
            runStatus = status;
            continue;
        }
        if (i == geometry.sectorCount || status != runStatus) {
            const chip::Sector &first = geometry.sectors[static_cast<size_t>(start)];
            const chip::Sector &last = geometry.sectors[static_cast<size_t>(i - 1)];
            Report(TAB_FLASH, "SECTORS 0x%06lX-0x%06lX (%d): %s", static_cast<unsigned long>(first.start),
                   static_cast<unsigned long>(last.start + last.size - 1), i - start, runStatus.c_str());
            start = i;
            runStatus = status;
        }
    }
}

// --- OMOS

void ReportOmos(chip::Chip &chip)
{
    std::string installed = install::InstalledVersion(chip);
    Report(TAB_OMOS, "OMOS ON THE CHIP: %s", installed.empty() ? "NONE" : installed.c_str());
    settings::Loaded loaded;
    if (settings::Load(chip, &loaded) == chip::Result::OK)
    {
        // Each slot: a good OMOS copy, erased, OMOS's but not good (damaged or uncommitted), or another firmware's data
        // (reported, never read out: it may hold an EEPROM backup).
        auto state = [&](bool good, settings::Contents contents, bool foreign) {
            return good ? "GOOD OMOS COPY" : contents == settings::Contents::ERASED ? "ERASED" : foreign ? "ANOTHER FIRMWARE'S DATA" : "OMOS, NOT GOOD";
        };
        Report(TAB_OMOS, "SETTINGS A 0x%06lX (%lu KB): %s", static_cast<unsigned long>(chip.SettingsSlots()[0]),
               static_cast<unsigned long>(chip.SettingsSlotSize() / 1024), state(loaded.goodA, loaded.contentsA, loaded.foreignA));
        Report(TAB_OMOS, "SETTINGS B 0x%06lX (%lu KB): %s", static_cast<unsigned long>(chip.SettingsSlots()[1]),
               static_cast<unsigned long>(chip.SettingsSlotSize() / 1024), state(loaded.goodB, loaded.contentsB, loaded.foreignB));
        Report(TAB_OMOS, "SETTINGS WRITES: %s", chip.SettingsWritable() ? "ON" : "OFF IN THIS BUILD");
    }
}

}  // namespace

int main()
{
    xodk::input::usb::Start();
    xodk::console::memory_units::Start();
    if (!ui::Open(ui::PlainTheme()))
        return 1;
    files::Start();
    tool::OpenLog("omos_diag.log", "OMOS_DIAG", "OMOS diagnostic", omos::VERSION);
    layout::ToolScreen view("OMOS DIAGNOSTIC", {"BOARD", "BANKS", "FLASH", "OMOS"});
    view.SetInfo("DIAGNOSTIC", {{"READ ONLY", ui::Lamp::ON, {"NOTHING IS WRITTEN"}}});
    view.SetConsole(facts::Read());
    screen = &view;
    console::ConsoleBus bus;
    if (!bus.Open()) {
        Report(TAB_BOARD, "THE FLASH WINDOW COULD NOT BE MAPPED");
        Notice(view, "THE CHIP CANNOT BE REACHED", "THE KERNEL DID NOT MAP THE FLASH WINDOW.", true);
        tool::Leave();
    }
    Report(TAB_BOARD, "OMOS DIAGNOSTIC %s: READ ONLY", omos::VERSION);
    chip::Identity identity = chip::Identify(bus);
    Report(TAB_BOARD, "BOARD: %s%s%s", identity.name.empty() ? "NONE FOUND" : identity.name.c_str(), identity.variant.empty() ? "" : ", ",
           identity.variant.c_str());
    if (!identity.flash.empty())
        Report(TAB_BOARD, "FLASH: %s", identity.flash.c_str());
    for (size_t at = 0; at < identity.report.size();) {
        size_t end = identity.report.find('\n', at);
        Report(TAB_BOARD, "%s", identity.report.substr(at, end == std::string::npos ? std::string::npos : end - at).c_str());
        at = end == std::string::npos ? identity.report.size() : end + 1;
    }
    if (!identity.refusal.empty())
        Report(TAB_BOARD, "NOT TAKEN: %s", identity.refusal.c_str());
    std::vector<layout::InfoItem> info;
    if (identity.chip != nullptr)
        info.push_back({identity.name, ui::Lamp::ON, {identity.variant.empty() ? identity.flash : identity.variant, identity.flash}});
    else
        info.push_back({identity.name.empty() ? "NO CHIP FOUND" : identity.name, ui::Lamp::FAILED, {identity.refusal.empty() ? "NOT TAKEN" : identity.refusal}, true});
    if (info.back().lines.size() == 2 && info.back().lines[0] == info.back().lines[1])
        info.back().lines.pop_back();
    info.push_back({"READ ONLY", ui::Lamp::ON, {"NOTHING IS WRITTEN"}});
    view.SetInfo("BOARD INFO", info);
    if (identity.chip != nullptr) {
        chip::Chip &chip = *identity.chip;
        if (chip.Kind() == chip::Kind::XENIUM) {
            auto &x = static_cast<xenium::Driver &>(chip);
            ReportBanks(x);
            ReportFlash(x);
        } else {
            Report(TAB_FLASH, "CFI AND SECTOR PROTECTION: NOT READ (THE ALADDIN'S SST49LF080A HAS NEITHER)");
        }
        ReportOmos(chip);
        if (chip.Faulted()) {
            Report(TAB_BOARD, "THE DRIVER STOPPED AFTER A FAILED CHECK: TURN THE CONSOLE OFF AND ON BEFORE ANYTHING ELSE");
            info.push_back({"DRIVER STOPPED", ui::Lamp::FAILED, {"TURN THE CONSOLE OFF"}, true});
            view.SetInfo("BOARD INFO", info);
        }
    }
    Report(TAB_BOARD, "READ-ONLY REPORT DONE");
    view.PrintTo(TAB_BOARD, "THE LOG: %s", tool::LogPath().empty() ? "NOT WRITTEN" : tool::LogPath().c_str());
    view.PrintTo(TAB_BOARD, "LT AND RT SHOW THE REST OF THE REPORT. A RETURNS TO THE DASHBOARD.");
    Log("READY");
    view.WaitForButton({xodk::input::gamepad::Button::A}, {{ui::GamepadGlyph(xodk::input::gamepad::Button::A), "DONE"}});
    tool::Leave();
}
