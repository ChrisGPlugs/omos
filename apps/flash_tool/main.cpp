// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The OMOS flash tool: installs or updates OMOS on the chip from an image packed by tools/omos_pack.py, started from any
// dashboard or file manager. It identifies the chip, finds the images for it, checks the chosen one against its
// SHA-256 and manifest, shows what will change and asks, writes only the sectors of OMOS's own regions that differ
// (src/install, in the hard guard's install scope), reads them back, selects OMOS's boot bank and offers a restart.
// Every step goes to omos_flash.log beside the tool (E:\omos_flash.log when its folder cannot be written) and to the
// debug output.

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <xodk.hpp>

#include "../../src/chip/chip.hpp"
#include "../../src/console/console.hpp"
#include "../../src/eeprom/eeprom.hpp"
#include "../../src/files/files.hpp"
#include "../../src/facts/facts.hpp"
#include "../../src/install/install.hpp"
#include "../../src/layout/layout.hpp"
#include "../../src/pad_log/pad_log.hpp"
#include "../../src/secure/secure.hpp"
#include "../../src/settings/settings.hpp"
#include "images.hpp"

namespace omos {
extern const char VERSION[];
}

namespace {

namespace ui = xodk::ui;
namespace gamepad = xodk::input::gamepad;
namespace hash = xodk::crypto::hash;
using namespace omos;

constexpr char LOG_NAME[] = "omos_flash.log";
constexpr char LOG_FALLBACK[] = "E:\\omos_flash.log";
constexpr float PROGRESS_INTERVAL = 0.1f;  // seconds between progress frames

FILE *logFile = nullptr;          // the log, or null when neither place could be written
std::string logPath;              // where it is

// --- The log

// A line to the log file and the debug output ("OMOS_FLASH: " first, for the tests that read the serial port).
void Log(const char *format, ...) __attribute__((format(printf, 1, 2)));
void Log(const char *format, ...)
{
    char line[512];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    std::printf("OMOS_FLASH: %s\n", line);
    if (logFile != nullptr) {
        std::fprintf(logFile, "%s\n", line);
        std::fflush(logFile);
    }
}

void LogLine(const std::string &line)
{
    Log("%s", line.c_str());
}

void OpenLog()
{
    std::string beside = std::string("D:\\") + LOG_NAME;
    logFile = std::fopen(beside.c_str(), "a");
    logPath = beside;
    if (logFile == nullptr) {
        logFile = std::fopen(LOG_FALLBACK, "a");
        logPath = LOG_FALLBACK;
    }
    if (logFile == nullptr)
        logPath.clear();
    char image[256] = {};
    Log("---- OMOS flash tool %s, run from %s; log %s", omos::VERSION, xodk::title::GetImagePath(image, sizeof(image)) ? image : "?",
        logPath.empty() ? "not written (no writable folder)" : logPath.c_str());
}

// --- The screen

std::string Hex(const install::Digest &digest, size_t bytes)
{
    std::string text;
    char pair[3];
    for (size_t i = 0; i < bytes; i++) {
        std::snprintf(pair, sizeof(pair), "%02x", digest[i]);
        text += pair;
    }
    return text;
}

install::Digest Sha256(const uint8_t *data, size_t length)
{
    hash::SHA256Digest digest = hash::HashBytesSHA256(std::span<const std::byte>(reinterpret_cast<const std::byte *>(data), length));
    install::Digest out{};
    for (size_t i = 0; i < out.size(); i++)
        out[i] = static_cast<uint8_t>(digest[i]);
    return out;
}

std::string Kilobytes(uint32_t bytes)
{
    char text[24];
    std::snprintf(text, sizeof(text), "%u KB", static_cast<unsigned>(bytes / 1024));
    return text;
}

// Draws a WAIT dialog with progress over the screen from inside a long step: at once when the phase, the region or the sector changes, else at
// most every PROGRESS_INTERVAL seconds.
class ProgressDialog {
public:
    ProgressDialog(layout::ToolScreen &screen, std::string title) : screen_(screen)
    {
        dialog_.kind = ui::DialogKind::WAIT;
        dialog_.title = std::move(title);
    }

    // Loading: the phase alone.
    void Update(const char *phase, uint32_t done, uint32_t total)
    {
        Show(phase, "", done, total);
    }

    // Comparing and writing: the phase and the region, and which sector of how many. A change also goes to the debug output, for the tests.
    void Update(const install::Step &step)
    {
        std::string where = step.region;
        std::transform(where.begin(), where.end(), where.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (step.sectors != 0)
            where += ": SECTOR " + std::to_string(step.sector) + " OF " + std::to_string(step.sectors);
        if (Show(step.phase, where, step.done, step.total))
            std::printf("OMOS_FLASH: progress: %s %s %lu/%lu\n", step.phase, where.c_str(), static_cast<unsigned long>(step.done),
                        static_cast<unsigned long>(step.total));
    }

private:
    // True when it drew.
    bool Show(const char *phase, const std::string &where, uint32_t done, uint32_t total)
    {
        float now = ui::GetTime();
        if (now - lastShown_ < PROGRESS_INTERVAL && done != total && dialog_.body == phase && dialog_.detail == where)
            return false;
        lastShown_ = now;
        dialog_.body = phase;
        dialog_.detail = where;
        dialog_.progress = total == 0 ? 1.0f : static_cast<float>(done) / static_cast<float>(total);
        ui::BeginFrame();
        screen_.Draw();
        ui::DrawDialog(ui::GetScreenArea(), dialog_);
        ui::EndFrame();
        return true;
    }

    layout::ToolScreen &screen_;
    ui::Dialog dialog_;
    float lastShown_ = -1;
};

void Notice(layout::ToolScreen &screen, const std::string &title, const std::string &detail, bool problem)
{
    ui::Dialog dialog;
    dialog.kind = ui::DialogKind::NOTICE;
    dialog.title = title;
    if (problem)
        dialog.alert = detail;
    else
        dialog.detail = detail;
    screen.Notify(dialog);
}

// A question whose first answer (the one under the cursor) is the safe one: choosing it, or B, gives false.
bool Confirm(layout::ToolScreen &screen, const std::string &title, const std::string &no, const std::string &yes)
{
    int choice = screen.Choose(title, {no, yes});
    return choice == 1;
}

// --- Finishing

[[noreturn]] void Leave()
{
    Log("leaving for the dashboard");
    if (logFile != nullptr)
        std::fclose(logFile);
    pad_log::Off();
    xodk::title::ReturnToCaller();
}

// The driver stopped (a write the flash did not finish: addendum v0.2, 4.6): no more flash access, no bank change, no
// restart and no return to the dashboard. The notice comes back whenever it is closed. Does not return.
[[noreturn]] void Halt(layout::ToolScreen &screen, const std::string &why)
{
    Log("driver stopped: %s; holding until the console is turned off", why.c_str());
    if (logFile != nullptr)
        std::fflush(logFile);
    for (;;)
        Notice(screen, "THE FLASH DRIVER STOPPED",
               why + "\nA FLASH WRITE DID NOT FINISH. TURN THE CONSOLE OFF AT ITS POWER BUTTON; DO NOT RESTART IT FROM HERE.", true);
}

// Selects OMOS's boot bank and offers the restart. Does not return.
[[noreturn]] void Finish(layout::ToolScreen &screen, chip::Chip &chip)
{
    if (chip.Faulted())
        Halt(screen, chip::ResultName(chip::Result::FAULTED));
    if (chip::Result r = chip.SelectBank(chip::SLOT_BOOT); r != chip::Result::OK) {
        Log("bank register NOT set to slot %u: %s", static_cast<unsigned>(chip::SLOT_BOOT), chip::ResultName(r));
        Notice(screen, "OMOS'S BOOT BANK WAS NOT SELECTED", std::string(chip::ResultName(r)) + "\nNOTHING RESTARTS: TURN THE CONSOLE OFF YOURSELF.", true);
        Leave();
    }
    Log("bank register set to slot %u (OMOS's boot bank)", static_cast<unsigned>(chip::SLOT_BOOT));
    screen.Print("OMOS'S BOOT BANK IS SELECTED.");
    screen.Print("A RESTART KEEPS IT: THE CONSOLE STARTS OMOS.");
    if (chip.Kind() == chip::Kind::XENIUM)
        screen.Print("POWER OFF AND ON ALSO STARTS OMOS, UNLESS THE XENIUM'S RECOVERY SWITCH IS ON.");
    else
        screen.Print("POWER OFF AND ON STARTS THE BANK THE ALADDIN'S PADS CHOOSE (OMOS'S, WITH H0 AND BT OPEN).");
    int choice = screen.Choose("RESTART INTO OMOS?", {"RESTART NOW", "POWER OFF AND ON", "BACK TO THE DASHBOARD"});
    if (choice == 0 || choice == 1) {
        Log("restart: %s", choice == 0 ? "reset" : "power cycle");
        if (logFile != nullptr)
            std::fclose(logFile);
        pad_log::Off();
        chip::Result r = console::BootSlot(chip, chip::SLOT_BOOT, choice == 0 ? console::Restart::RESET : console::Restart::POWER_CYCLE);
        Log("restart refused: %s", chip::ResultName(r));
        Notice(screen, "NOT RESTARTING", std::string(chip::ResultName(r)) + "\nTURN THE CONSOLE OFF YOURSELF.", true);
    }
    Leave();
}

// --- Installing

// What happened to one image the user chose.
enum class Outcome : uint8_t { REFUSED, CANCELLED, WRITTEN, NOTHING_TO_WRITE, FAILED };

Outcome Install(layout::ToolScreen &screen, chip::Chip &chip, const images::Found &found, const std::string &installed)
{
    Log("image: %s in %s", found.name.c_str(), found.where.c_str());
    images::Loaded loaded;
    std::string error;
    {
        ProgressDialog progress(screen, "READING THE IMAGE");
        progress.Update("READING", 0, 1);
        if (!images::Load(found, &loaded, &error)) {
            Log("refused: %s", error.c_str());
            Notice(screen, "THIS IMAGE CANNOT BE USED", error + "\nNOTHING WAS WRITTEN.", true);
            return Outcome::REFUSED;
        }
        progress.Update("CHECKING", 1, 1);
    }
    error = install::CheckImage(chip, loaded.manifest, loaded.image, loaded.haveSha256 ? &loaded.sha256 : nullptr, Sha256);
    if (!error.empty()) {
        Log("refused: %s", error.c_str());
        Notice(screen, "THIS IMAGE CANNOT BE USED", error + "\nNOTHING WAS WRITTEN.", true);
        return Outcome::REFUSED;
    }
    Log("checks passed: image sha256 %s, OMOS %s, settings format %u", Hex(loaded.sha256, 32).c_str(), loaded.manifest.omosVersion.c_str(),
        static_cast<unsigned>(loaded.manifest.settingsFormat));
    install::Plan plan;
    {
        ProgressDialog progress(screen, "COMPARING WITH THE CHIP");
        chip::Result r = install::MakePlan(chip, loaded.manifest, loaded.image, &plan, [&](const install::Step &step) {
            progress.Update(step);
        });
        if (r != chip::Result::OK) {
            Log("reading the chip failed: %s", chip::ResultName(r));
            Notice(screen, "THE CHIP COULD NOT BE READ", chip::ResultName(r), true);
            return Outcome::FAILED;
        }
    }
    Log("plan: %u of %u bytes differ", static_cast<unsigned>(plan.changedBytes), static_cast<unsigned>(plan.regionBytes));
    for (const install::OwnedRegion &region : loaded.manifest.owned) {
        uint32_t changed = 0;
        for (const install::SectorPlan &sector : plan.sectors) {
            if (sector.differs && sector.start >= region.offset && sector.start < region.offset + region.size)
                changed += sector.size;
        }
        Log("  %s: %#08x, %s, %s to write", region.name.c_str(), static_cast<unsigned>(region.offset), Kilobytes(region.size).c_str(),
            Kilobytes(changed).c_str());
    }
    uint16_t storedSettings = install::StoredSettingsFormat(chip);
    bool breaking = storedSettings > loaded.manifest.settingsFormat;  // an older format is read
    if (plan.changedBytes == 0 && !breaking) {
        Log("nothing to write: OMOS %s is already on the chip", loaded.manifest.omosVersion.c_str());
        Notice(screen, "NOTHING TO WRITE", "OMOS " + loaded.manifest.omosVersion + " IS ALREADY ON THE CHIP, BYTE FOR BYTE.", false);
        return Outcome::NOTHING_TO_WRITE;
    }

    // What will change, and the questions.
    screen.Clear();
    screen.Print("CHIP: %s", chip.Name());
    screen.Print("OMOS ON THE CHIP: %s   IMAGE: %s", installed.empty() ? "NONE" : installed.c_str(), loaded.manifest.omosVersion.c_str());
    for (const install::OwnedRegion &region : loaded.manifest.owned) {
        uint32_t changed = 0;
        for (const install::SectorPlan &sector : plan.sectors) {
            if (sector.differs && sector.start >= region.offset && sector.start < region.offset + region.size)
                changed += sector.size;
        }
        screen.Print("  %s (%s): %s CHANGE", region.name.c_str(), Kilobytes(region.size).c_str(), Kilobytes(changed).c_str());
    }
    screen.Print("USER BANKS AND SETTINGS ARE NOT WRITTEN.");
    bool known = !installed.empty() && installed != "unknown";
    if (known && install::CompareVersions(loaded.manifest.omosVersion, installed) < 0) {
        Log("warning: downgrade from %s to %s", installed.c_str(), loaded.manifest.omosVersion.c_str());
        screen.Print("WARNING: %s IS OLDER THAN THE OMOS ON THE CHIP (%s).", loaded.manifest.omosVersion.c_str(), installed.c_str());
    }
    bool resetSettings = false;
    if (breaking) {
        Log("warning: the settings on the chip are format %u, this OMOS reads format %u", static_cast<unsigned>(storedSettings),
            static_cast<unsigned>(loaded.manifest.settingsFormat));
        screen.Print("WARNING: THIS OMOS READS SETTINGS FORMAT %u; THE CHIP HOLDS FORMAT %u.", static_cast<unsigned>(loaded.manifest.settingsFormat),
                     static_cast<unsigned>(storedSettings));
        settings::Loaded newer{};
        if (storedSettings > settings::VERSION) {
            static_cast<void>(settings::Load(chip, &newer));
            screen.Print("%s%s WROTE THEM.", newer.newerWriter[0] ? "OMOS " : "A NEWER OMOS", newer.newerWriter.data());
            screen.Print("KEPT: BANKS STILL BOOT, BUT THIS OMOS CANNOT CHANGE SETTINGS OR BANKS, AND AUTO-BOOT IS OFF.");
        } else {
            screen.Print("KEPT, THEY MAY NOT BE READ. RESET, OMOS STARTS FROM ITS DEFAULTS.");
        }
        screen.Print("A RESET LOSES THE BANK NAMES, AUTO-BOOT AND ALL OTHER SETTINGS. EVERY BANK EXCEPT TSOP LEAVES THE LIST. ITS SPACE WILL BE REUSED FOR NEW "
                     "IMAGES; NOTHING IS ERASED UNTIL THEN.");
        if (newer.newerBackup == settings::NewerBackup::UNKNOWN)
            screen.Print("AN EEPROM BACKUP IN THEM CANNOT BE READ BY THIS OMOS AND IS LOST: SAVE THE EEPROM TO THE HARD DISK FIRST (OMOS, EEPROM TAB).");
        else if (newer.newerBackup == settings::NewerBackup::READABLE)
            screen.Print("THE EEPROM BACKUP STORED IN THEM IS KEPT.");
        if (Confirm(screen, "RESET THE SETTINGS?", "NO, KEEP THE SETTINGS", "YES, RESET THEM")) {
            resetSettings = Confirm(screen, "SURE? NAMES, AUTO-BOOT AND ALL SETTINGS ARE LOST.", "NO, KEEP THEM", "YES, ERASE THE SETTINGS");
        }
        Log("settings: %s", resetSettings ? "to be reset (confirmed twice)" : "kept");
    }
    // Another firmware's data where OMOS keeps its settings (a Xenium's top 32 KiB): OMOS never reads or imports it, and
    // replaces it only with the owner's yes (settings addendum 5.1). Cancel is the safe answer. A build that does not store
    // settings yet leaves it alone.
    bool replaceForeign = false;
    if (chip.SettingsEnvelope() && install::ForeignSettingsData(chip)) {
        Log("settings slots: another firmware's data (not read, not imported)");
        screen.Print("THE TOP 32 KB OF THE FLASH HOLDS ANOTHER FIRMWARE'S DATA: MAYBE ITS SETTINGS AND AN EEPROM BACKUP.");
        if (chip.SettingsWritable()) {
            screen.Print("OMOS REPLACES IT WITH ITS OWN SETTINGS (THE DEFAULTS) AND DOES NOT IMPORT IT.");
            if (!Confirm(screen, "REPLACE THE OTHER FIRMWARE'S DATA?", "NO, CANCEL", "YES, REPLACE IT")) {
                Log("cancelled: nothing written (the other firmware's data kept)");
                return Outcome::CANCELLED;
            }
            replaceForeign = true;
            Log("settings slots: the owner agreed to replace the other firmware's data");
        } else {
            screen.Print("THIS BUILD LEAVES IT AS IT IS: SETTINGS SAVING IS OFF IN IT.");
            Log("settings slots: left as they are (settings writes off in this build)");
        }
    }
    // The EEPROM backup in OMOS's settings (OMOS EEPROM backup design v2, section 4). Writing OMOS never touches the
    // settings slots, so a kept backup stays byte for byte; a removal runs after the write (design 3.3). Cancel is the
    // first answer of every question. Its bytes are never shown or logged.
    bool removeBackup = false;
    if (chip.SettingsEnvelope() && !replaceForeign) {
        settings::Loaded stored{};
        if (settings::Load(chip, &stored) == chip::Result::OK && !stored.Newer()) {  // a newer OMOS's: its backup is not this one's to remove
            bool writable = chip.SettingsWritable();
            std::vector<std::string> answers = {"NO, CANCEL"};
            std::string title;
            if (stored.backupConflict) {
                Log("eeprom backup in the settings: two conflicting backups");
                screen.Print("THE SETTINGS HOLD TWO CONFLICTING EEPROM BACKUPS. OMOS DOES NOT PICK ONE.");
                title = "TWO CONFLICTING EEPROM BACKUPS";
                answers.push_back(writable ? "REMOVE BOTH, THEN WRITE OMOS" : "LEAVE THEM, WRITE OMOS");
            } else if (stored.backup) {
                eeprom::Image image;
                std::memcpy(image.data(), stored.backupImage.data(), image.size());
                bool usable = eeprom::Validate(image).Usable();
                secure::Wipe(image.data(), image.size());
                secure::Wipe(stored.backupImage.data(), stored.backupImage.size());
                Log("eeprom backup in the settings: present, %s", usable ? "usable" : "not usable");
                if (usable) {
                    screen.Print("THE SETTINGS HOLD AN EEPROM BACKUP OF A CONSOLE. WRITING OMOS KEEPS IT AS IT IS.");
                    title = "KEEP THE EEPROM BACKUP?";
                    answers.push_back("KEEP THE BACKUP, WRITE OMOS");
                    if (writable)
                        answers.push_back("REMOVE THE BACKUP, WRITE OMOS");
                } else {
                    screen.Print("THE SETTINGS HOLD EEPROM BACKUP DATA THAT IS NOT A USABLE EEPROM.");
                    title = "UNVERIFIABLE BACKUP DATA";
                    answers.push_back(writable ? "ERASE IT, THEN WRITE OMOS" : "LEAVE IT, WRITE OMOS");
                }
            } else if (stored.backupResidual) {
                Log("eeprom backup in the settings: old backup data left (an unfinished removal)");
                screen.Print("OLD EEPROM BACKUP DATA IS LEFT IN THE SETTINGS: A REMOVAL DID NOT FINISH. IT IS NOT USED.");
                title = "OLD BACKUP DATA LEFT";
                if (writable)
                    answers.push_back("FINISH THE REMOVAL, WRITE OMOS");
                answers.push_back("LEAVE IT, WRITE OMOS");
            }
            if (!title.empty()) {
                int answer = screen.Choose(title, answers);
                const std::string chosen = answer > 0 ? answers[static_cast<size_t>(answer)] : answers[0];
                Log("eeprom backup: %s", chosen.c_str());
                if (answer <= 0) {
                    Log("cancelled: nothing written");
                    return Outcome::CANCELLED;
                }
                removeBackup = chosen.rfind("LEAVE", 0) != 0 && chosen.rfind("KEEP", 0) != 0;
            }
        }
    }
    std::string question = (known && install::CompareVersions(loaded.manifest.omosVersion, installed) < 0 ? "DOWNGRADE TO OMOS " : "WRITE OMOS ") +
                           loaded.manifest.omosVersion + "? (" + Kilobytes(plan.changedBytes) + ")";
    if (!Confirm(screen, question, "NO, CANCEL", "YES, WRITE IT")) {
        Log("cancelled: nothing written");
        return Outcome::CANCELLED;
    }

    // The write.
    install::Outcome result;
    {
        ProgressDialog progress(screen, "WRITING OMOS: DO NOT POWER OFF");
        Log("writing");
        result = install::Apply(chip, loaded.manifest, loaded.image, plan, Sha256, [&](const install::Step &step) {
            progress.Update(step);
        }, LogLine);
    }
    if (result.result != chip::Result::OK) {
        Log("FAILED: %s", result.message.c_str());
        if (chip.Faulted())
            Halt(screen, result.message);
        Notice(screen, "WRITING FAILED",
               result.message + "\nOMOS ON THE CHIP MAY BE INCOMPLETE. DO NOT RESTART: TRY AGAIN, OR WRITE THE IMAGE ANOTHER WAY." +
                   (logPath.empty() ? std::string() : "\nTHE LOG: " + logPath),
               true);
        return Outcome::FAILED;
    }
    if (removeBackup) {
        settings::Removal removal;
        chip::Result r = settings::RemoveBackup(chip, &removal);
        Log("eeprom backup: remove %s (saved %s, slots erased %d)", chip::ResultName(r), removal.saved ? "yes" : "no", removal.erased);
        if (r != chip::Result::OK && chip.Faulted())
            Halt(screen, std::string("EEPROM BACKUP REMOVAL: ") + chip::ResultName(r));
        if (r != chip::Result::OK)
            Notice(screen, "BACKUP REMOVAL NOT FINISHED", std::string(chip::ResultName(r)) + "\nOMOS'S MANAGER CAN FINISH IT (EEPROM TAB).", true);
    }
    if (resetSettings || replaceForeign) {
        // Slot A first (the defaults), then B erased only after A verified.
        chip::Result r = install::ResetSettings(chip, LogLine, replaceForeign, resetSettings,
                                                 resetSettings ? settings::Banks::TSOP_ONLY : settings::Banks::FOUND);
        if (r != chip::Result::OK && chip.Faulted())
            Halt(screen, std::string("SETTINGS RESET: ") + chip::ResultName(r));
        if (r != chip::Result::OK)
            Notice(screen, "THE SETTINGS WERE NOT RESET", chip::ResultName(r), true);
    }
    Log("OMOS %s written: %u sectors, every region checked", loaded.manifest.omosVersion.c_str(), static_cast<unsigned>(result.sectorsWritten));
    Notice(screen, "OMOS " + loaded.manifest.omosVersion + " IS ON THE CHIP", "EVERY REGION READ BACK AND MATCHED THE MANIFEST.", false);
    return Outcome::WRITTEN;
}

// The information panel and the CHIP tab: the chip, OMOS on it, and its settings slots (what each holds; never their
// contents).
void ShowChip(layout::ToolScreen &screen, const chip::Identity &identity, const std::string &installed)
{
    chip::Chip &chip = *identity.chip;
    std::string version = installed.empty() ? "NONE" : installed == "unknown" ? "NOT RECORDED" : installed;
    std::vector<layout::InfoItem> info;
    info.push_back({identity.name, ui::Lamp::ON, {identity.variant.empty() ? identity.flash : identity.variant}});
    if (!identity.variant.empty())
        info.back().lines.push_back(identity.flash);
    info.push_back({"OMOS ON THE CHIP", installed.empty() ? ui::Lamp::OFF : ui::Lamp::ON, {version}});
    info.push_back({"SETTINGS", chip.SettingsWritable() ? ui::Lamp::ON : ui::Lamp::WAITING,
                    {chip.SettingsWritable() ? "SAVING ON (TEST BUILD)" : "SAVING OFF"}, !chip.SettingsWritable()});
    screen.SetInfo("CHIP INFO", info);

    constexpr int TAB_CHIP = 1;
    screen.Clear(TAB_CHIP);
    screen.PrintTo(TAB_CHIP, "CHIP: %s%s%s", identity.name.c_str(), identity.variant.empty() ? "" : ", ", identity.variant.c_str());
    screen.PrintTo(TAB_CHIP, "FLASH: %s", identity.flash.c_str());
    screen.PrintTo(TAB_CHIP, "OMOS ON THE CHIP: %s", version.c_str());
    settings::Loaded loaded;
    if (settings::Load(chip, &loaded) == chip::Result::OK) {
        auto state = [](bool good, settings::Contents contents, bool foreign, bool newer) {
            return good ? "GOOD OMOS COPY" : newer ? "FROM A NEWER OMOS" : contents == settings::Contents::ERASED ? "ERASED" : foreign ? "ANOTHER FIRMWARE'S DATA" : "OMOS, NOT GOOD";
        };
        screen.PrintTo(TAB_CHIP, "SETTINGS A 0x%06lX: %s", static_cast<unsigned long>(chip.SettingsSlots()[0]), state(loaded.goodA, loaded.contentsA, loaded.foreignA, loaded.newerA != 0));
        screen.PrintTo(TAB_CHIP, "SETTINGS B 0x%06lX: %s", static_cast<unsigned long>(chip.SettingsSlots()[1]), state(loaded.goodB, loaded.contentsB, loaded.foreignB, loaded.newerB != 0));
        if (chip.SettingsEnvelope()) {
            screen.PrintTo(TAB_CHIP, "EEPROM BACKUP: %s", loaded.backupConflict ? "TWO CONFLICTING BACKUPS" : loaded.backup ? "STORED"
                                                         : loaded.backupResidual ? "REMOVAL NOT FINISHED" : "NONE");
            secure::Wipe(loaded.backupImage.data(), loaded.backupImage.size());
        }
    }
    screen.PrintTo(TAB_CHIP, "SETTINGS SAVING: %s", chip.SettingsWritable() ? "ON" : "OFF IN THIS BUILD");
    screen.ShowTab(0);
}

// The ABOUT tab: what the tool writes and what it never touches.
void WriteAbout(layout::ToolScreen &screen)
{
    constexpr int TAB_ABOUT = 2;
    screen.PrintTo(TAB_ABOUT, "THE OMOS FLASH TOOL %s INSTALLS OR UPDATES OMOS ON A XENIUM OR A 1 MB ALADDIN.", omos::VERSION);
    screen.PrintTo(TAB_ABOUT, "");
    screen.PrintTo(TAB_ABOUT, "IT CHECKS THE IMAGE'S SHA-256 AND MANIFEST, SHOWS WHAT WILL CHANGE AND ASKS FIRST.");
    screen.PrintTo(TAB_ABOUT, "IT WRITES ONLY OMOS'S OWN REGIONS (THE MANAGER AND THE BOOT BANK), AND ONLY THE SECTORS THAT DIFFER, THEN READS THEM BACK.");
    screen.PrintTo(TAB_ABOUT, "USER BANKS AND THE RECOVERY BANK ARE NEVER WRITTEN. THE SETTINGS ARE WRITTEN ONLY WITH YOUR YES.");
    screen.PrintTo(TAB_ABOUT, "");
    screen.PrintTo(TAB_ABOUT, "EVERY STEP GOES TO OMOS_FLASH.LOG BESIDE THE TOOL. OMOS IS LICENSED GPL-2.0-OR-LATER.");
    screen.ShowTab(0);
}

ui::Theme FlashTheme()
{
    ui::Theme theme = ui::PlainTheme();
    return theme;
}

}  // namespace

int main()
{
    xodk::input::usb::Start();
    xodk::console::memory_units::Start();  // before the first walk of the hubs, which ui::Open makes
    if (!ui::Open(FlashTheme()))
        return 1;
    files::Start();
    OpenLog();
    layout::ToolScreen screen("OMOS FLASH TOOL", {"INSTALL", "CHIP", "ABOUT"});
    screen.SetConsole(facts::Read());
    WriteAbout(screen);
    screen.Print("OMOS FLASH TOOL %s", omos::VERSION);

    console::ConsoleBus bus;
    if (!bus.Open()) {
        Log("the flash window could not be mapped");
        Notice(screen, "THE CHIP CANNOT BE REACHED", "THE KERNEL DID NOT MAP THE FLASH WINDOW.", true);
        Leave();
    }
    chip::Identity identity = chip::Identify(bus);
    if (identity.chip == nullptr)
        screen.SetInfo("CHIP INFO", {{identity.name.empty() ? "NO CHIP FOUND" : identity.name, ui::Lamp::FAILED, {identity.refusal}, true}});
    Log("chip: %s %s; flash %s%s%s", identity.name.c_str(), identity.variant.c_str(), identity.flash.c_str(), identity.refusal.empty() ? "" : "; refused: ",
        identity.refusal.c_str());
    if (identity.chip == nullptr) {
        screen.Print("CHIP: %s", identity.refusal.c_str());
        Notice(screen, "NO CHIP OMOS INSTALLS ON", identity.refusal + "\nNOTHING WAS WRITTEN.", true);
        Leave();
    }
    chip::Chip &chip = *identity.chip;
    screen.Print("CHIP: %s%s%s", identity.name.c_str(), identity.variant.empty() ? "" : " (", identity.variant.empty() ? "" : (identity.variant + ")").c_str());
    screen.Print("FLASH: %s", identity.flash.c_str());
    std::string installed = install::InstalledVersion(chip);
    screen.Print("OMOS ON THE CHIP: %s", installed.empty() ? "NONE" : installed == "unknown" ? "YES, VERSION NOT RECORDED (0.0.8 OR OLDER)" : installed.c_str());
    Log("OMOS on the chip: %s", installed.empty() ? "none" : installed.c_str());
    ShowChip(screen, identity, installed);
    Log("READY");

    for (;;) {
        std::string looked;
        std::vector<images::Found> found = images::Find(install::ChipKey(chip.Kind()), &looked);
        Log("%u images found (looked in %s)", static_cast<unsigned>(found.size()), looked.c_str());
        if (found.empty()) {
            Notice(screen, "NO OMOS IMAGES FOR THIS CHIP", "LOOKED IN " + looked + " FOR " + install::ChipKey(chip.Kind()) + " IMAGES.", true);
            Leave();
        }
        std::vector<std::string> items;
        for (const images::Found &image : found) {
            std::string item = "OMOS " + (image.version.empty() ? std::string("?") : image.version) + (image.newest ? " (NEWEST)" : "") + "  " + image.where;
            if (!image.hasSha256 || !image.hasManifest)
                item += !image.hasManifest ? "  NO MANIFEST" : "  NO .SHA256";
            items.push_back(item);
            Log("  offered: %s", item.c_str());
        }
        items.push_back("QUIT");
        int choice = screen.Choose("WHICH OMOS?", items);
        if (choice < 0 || choice == static_cast<int>(found.size()))
            Leave();
        Outcome outcome = Install(screen, chip, found[static_cast<size_t>(choice)], installed);
        if (outcome == Outcome::WRITTEN || outcome == Outcome::NOTHING_TO_WRITE) {
            ShowChip(screen, identity, install::InstalledVersion(chip));  // the panel and CHIP tab show the OMOS just written
            Finish(screen, chip);
        }
        if (outcome == Outcome::FAILED) {
            installed = install::InstalledVersion(chip);
            if (!Confirm(screen, "TRY ANOTHER IMAGE?", "NO, QUIT", "YES"))
                Leave();
        }
        screen.Clear();
        screen.Print("CHIP: %s   OMOS ON THE CHIP: %s", identity.name.c_str(), installed.empty() ? "NONE" : installed.c_str());
        ShowChip(screen, identity, installed);
    }
}
