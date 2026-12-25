// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The OMOS bank manager: the title OXOS's FLASHBOOT kernel boots from the chip's manager bank (Xenium bank 2, or the 1 MB
// Aladdin's 512 KiB bank). It finds the chip (src/chip), lists its user banks (slot, size, name, empty or used, a short
// SHA-256), boots one (A: the chip selects it, then a restart), renames one (X, on an
// on-screen keyboard), makes one the default (Y), and opens the tools (the triggers): writing an image from a file on the
// hard disk or a memory unit (picked in a folder browser), copy, erase and verify, each behind a question, and a check
// that the flash guard refuses protected flash. With a default bank set it first counts down and
// boots it, unless a button is pressed or held. START shows the About box (the name and the credits for this chip).
//
// Every step is also printed ("OMOS: ..."), which a serial kernel puts on COM1 for the tests (tools/tests/xemu/).

#include <xodk.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "banks.hpp"
#include "../../src/console/console.hpp"
#include "../../src/eeprom/console/adapter.hpp"
#include "../../src/eeprom/service.hpp"
#include "../../src/files/files.hpp"
#include "../../src/hdd_security/console/adapter.hpp"
#include "../../src/install/install.hpp"
#include "../../src/report/report.hpp"
#include "../../src/facts/facts.hpp"
#include "screen.hpp"
#include "version.hpp"

namespace {

using namespace omos;
namespace gamepad = xodk::input::gamepad;
using Button = gamepad::Button;
using Clock = std::chrono::steady_clock;

console::ConsoleBus bus;               // port I/O and the flash window
std::unique_ptr<chip::Chip> device;    // the chip found (DetectChip), or empty
settings::Settings current;            // the settings in use (as last loaded or saved)
chip::Geometry geometry;               // the chip's ID and sectors
screen::View view;                     // what the screen shows
std::array<banks::BankState, 11> scans{};  // per slot: what the last scan found
Clock::time_point lastFrame;           // when a progress callback last drew
std::string browsePlace;               // where the file browser is (files.hpp)
std::vector<files::Item> browseItems;  // what it lists there
Clock::time_point lastSourceScan;      // when the list of drives and units was last made again
std::string lastSources;               // the drives and units it listed last, as logged

// --- The list

void BuildRows()
{
    view.rows.clear();
    std::array<uint8_t, 4> slots{};
    int count = device->ListBanks(current.layout, &slots);
    for (int i = 0; i < count; i++) {
        uint8_t slot = slots[static_cast<size_t>(i)];
        const chip::Slot *s = device->FindSlot(slot);
        screen::Row row;
        row.slot = slot;
        row.offset = s->offset;
        row.size = s->size;
        row.name = settings::NameOf(current, slot);
        row.isDefault = current.defaultSlot == slot;
        const uint8_t *recorded = nullptr;
        row.hashRecorded = settings::RecordedHash(current, slot, &recorded);
        row.unfinished = settings::IsUnfinished(current, slot);
        const banks::BankState &state = scans[slot];
        row.scanned = state.scanned;
        row.erased = state.erased;
        if (state.scanned) {
            char hex[9];
            banks::FormatHash(state.sha256.data(), 4, hex);
            row.hash = hex;
        }
        view.rows.push_back(row);
    }
    screen::Row tsop;
    tsop.tsop = true;
    tsop.scanned = true;
    view.rows.push_back(tsop);
    view.selected = std::clamp(view.selected, 0, static_cast<int>(view.rows.size()) - 1);
    view.defaultSlot = current.defaultSlot;
    view.timeoutSeconds = current.timeoutSeconds;
    view.namedBanks = 0;
    for (const screen::Row &row : view.rows)
        view.namedBanks += row.tsop || row.name.empty() ? 0 : 1;
}

const screen::Row &Selected()
{
    return view.rows[static_cast<size_t>(view.selected)];
}

// Scans the banks the list shows that were not scanned yet, one per call (so the screen keeps moving between banks).
bool ScanNext()
{
    for (const screen::Row &row : view.rows) {
        if (row.tsop || scans[row.slot].scanned)
            continue;
        chip::Result r = banks::Scan(*device, row.slot, &scans[row.slot], nullptr);
        char hex[17];
        banks::FormatHash(scans[row.slot].sha256.data(), 8, hex);
        std::printf("OMOS: bank %u: %s %s sha256 %s\n", row.slot, chip::ResultName(r), scans[row.slot].erased ? "empty" : "used", hex);
        BuildRows();
        return true;
    }
    return false;
}

// --- Progress and saving

// Draws the WORKING box at most 30 times a second while an operation runs.
banks::Progress MakeProgress(const char *title)
{
    view.workTitle = title;
    return [](const char *step, uint32_t done, uint32_t total) {
        view.workStep = step;
        view.workFraction = total ? static_cast<float>(done) / static_cast<float>(total) : 0;
        Clock::time_point now = Clock::now();
        if (now - lastFrame >= std::chrono::milliseconds(33)) {
            screen::Draw(view);
            lastFrame = now;
        }
    };
}

void Notice(bool good, const std::string &question, const std::string &detail)
{
    view.mode = screen::Mode::NOTICE;
    view.good = good;
    view.question = question;
    view.detail = detail;
}

// --- Questions (answered in Answer, below)

enum class Pending : uint8_t {
    NONE, WRITE, COPY, ERASE, VERIFY, GUARD, REPLACE_SETTINGS, REPLACE_FOR_CHANGE,
    EEPROM_STORE, EEPROM_REPLACE, EEPROM_RESTORE, EEPROM_REMOVE, EEPROM_TO_DISK,
};
Pending pending = Pending::NONE;  // what the CONFIRM question is about
uint8_t pendingFrom = 0, pendingTo = 0;
std::string pendingPath;          // the file a WRITE writes
std::function<void(bank_change::Consent)> changeWithConsent;  // REPLACE_FOR_CHANGE: the bank change to run with the answer

constexpr char UNFINISHED_HELP[] = "its last change did not finish: write it again or erase it";
constexpr char NEWER_SETTINGS_HELP[] =
    "the settings of a newer omos are kept, so this omos cannot save changes or change banks. use the newer omos, or restart and choose to reset them";

void Ask(Pending what, const std::string &question, const std::string &detail, const char *confirm = "YES", bool warning = false)
{
    pending = what;
    view.mode = screen::Mode::CONFIRM;
    view.question = question;
    view.detail = detail;
    view.confirmLabel = confirm;
    view.warning = warning;
}


// Saves current. replaceForeign: the owner agreed to replace another firmware's data in the settings slots (a Xenium).
// What a slot holds, for the SETTINGS tab.
screen::SlotState SlotStateOf(bool good, settings::Contents contents, bool foreign, bool newer)
{
    if (good)
        return screen::SlotState::GOOD;
    if (newer)
        return screen::SlotState::NEWER;
    if (foreign)
        return screen::SlotState::FOREIGN;
    return contents == settings::Contents::ERASED ? screen::SlotState::ERASED : screen::SlotState::BAD;
}

// The settings as Load last found them, with the EEPROM backup in the modchip (its bytes are never shown or logged).
settings::Loaded chipSettings{};

// Whether the stored backup is a usable EEPROM (both checksums right, not blank, not zero).
bool BackupUsable()
{
    eeprom::Image image;
    std::memcpy(image.data(), chipSettings.backupImage.data(), image.size());
    bool usable = eeprom::Validate(image).Usable();
    secure::Wipe(image.data(), image.size());
    return usable;
}

// Whether a newer OMOS's settings are on the chip and kept (decision 63): nothing can be saved, so nothing that needs it starts.
// Says so when they are; what: the change asked for, for the log.
bool KeepsNewer(const char *what)
{
    if (!chipSettings.Newer())
        return false;
    std::printf("OMOS: %s refused: the settings of a newer OMOS are kept\n", what);
    Notice(false, "Not changed", NEWER_SETTINGS_HELP);
    return true;
}

// The settings as Load found them, for the information panel and the SETTINGS tab.
void ShowLoaded(const settings::Loaded &loaded)
{
    chipSettings = loaded;
    view.backupAlert = false;
    if (!device->SettingsEnvelope()) {
        view.backupLabel.clear();  // the 1 MB Aladdin keeps none (design 7)
    } else if (loaded.Newer()) {
        view.backupAlert = loaded.newerBackup == settings::NewerBackup::UNKNOWN;
        view.backupLabel = view.backupAlert ? "BACKUP UNKNOWN" : loaded.newerBackup == settings::NewerBackup::READABLE ? "EEPROM BACKED UP" : "NO EEPROM BACKUP";
    } else if (loaded.backupConflict) {
        view.backupLabel = "BACKUPS CONFLICT";
        view.backupAlert = true;
    } else if (loaded.backup) {
        bool usable = BackupUsable();
        view.backupLabel = usable ? "EEPROM BACKED UP" : "BACKUP NOT USABLE";
        view.backupAlert = !usable;
    } else if (loaded.backupResidual) {
        view.backupLabel = "BACKUP UNFINISHED";
        view.backupAlert = true;
    } else {
        view.backupLabel = "NO EEPROM BACKUP";
    }
    view.settingsSource = loaded.Newer() ? "NEWER" : loaded.source == settings::Source::COPY_A ? "A" : loaded.source == settings::Source::COPY_B ? "B" : "DEFAULTS";
    view.settingsGeneration = current.sequence;
    view.settingsWritable = device->SettingsWritable();
    view.settingsSlotsKnown = device->SettingsEnvelope();
    view.slotA = SlotStateOf(loaded.goodA, loaded.contentsA, loaded.foreignA, loaded.newerA != 0);
    view.slotB = SlotStateOf(loaded.goodB, loaded.contentsB, loaded.foreignB, loaded.newerB != 0);
    view.sameGeneration = loaded.sameGeneration;
    view.defaultSlot = current.defaultSlot;
    view.timeoutSeconds = current.timeoutSeconds;
}

bool SaveSettings(const char *why, bool replaceForeign = false)
{
    device->SetLed(chip::Led::AMBER);
    uint32_t sector = 0;
    chip::Result r = settings::Save(*device, current, &sector, replaceForeign);
    device->SetLed(chip::Led::BLUE);
    std::printf("OMOS: settings saved (%s): %s, sector 0x%06lx, sequence %lu\n", why, chip::ResultName(r), static_cast<unsigned long>(sector),
                static_cast<unsigned long>(current.sequence + 1));
    if (r == chip::Result::NOT_QUALIFIED) {
        // A build with settings saving off (OMOS_SETTINGS_WRITES=0): the change holds until the console restarts, and the
        // flash keeps what it had.
        view.settingsSource = "UNSAVED";
        view.status = "kept until restart: settings saving is off in this build";
        return true;
    }
    if (r == chip::Result::FOREIGN_DATA) {
        // Another firmware's settings (and perhaps its EEPROM backup) are where OMOS keeps its own: replaced only with the
        // owner's yes (settings addendum 5.1). Until then the change holds in memory.
        view.settingsSource = "UNSAVED";
        Ask(Pending::REPLACE_SETTINGS, "Replace another firmware's settings?",
            "the top of the flash holds another firmware's data, maybe an eeprom backup: omos replaces it and does not import it");
        return false;
    }
    if (r == chip::Result::NEWER_SETTINGS) {
        Notice(false, "Settings not saved", NEWER_SETTINGS_HELP);
        return false;
    }
    if (r != chip::Result::OK) {
        Notice(false, "Settings not saved", chip::ResultName(r));
        return false;
    }
    // Load again, so current.sequence is the copy just written.
    settings::Loaded loaded;
    if (settings::Load(*device, &loaded) == chip::Result::OK)
        current = loaded.settings;
    ShowLoaded(loaded);
    return true;
}

// --- Booting

// Restarts into slot; returns only when the chip did not take it (a notice says why, and nothing restarts).
void Boot(uint8_t slot)
{
    view.mode = screen::Mode::BOOTING;
    char title[48];
    std::snprintf(title, sizeof(title), "BOOTING SLOT %u", slot);
    view.workTitle = title;
    view.workStep = "RESTARTING";
    view.workFraction = 1;
    screen::Draw(view);
    screen::Draw(view);
    chip::Result r = console::BootSlot(*device, slot, console::Restart::RESET, [] { gamepad::Stop(); });
    view.mode = screen::Mode::LIST;
    Notice(false, "Bank not selected: not restarting", std::string(chip::ResultName(r)) + (device->Faulted() ? "; turn the console off yourself" : ""));
}

// --- The tools

// Before a bank is changed (decision 62): a settings save that marks it not finished and turns auto-boot off when it pointed
// there, so a power cut in the middle never leaves a half-written bank that boots by itself. False: the bank must not be
// touched (a notice says why), or the owner is asked first about another firmware's data in the settings, and redo then
// runs the change again with the answer.
bool BeginChange(uint8_t slot, bank_change::Consent consent, bank_change::Begun *begun, std::function<void(bank_change::Consent)> redo)
{
    chip::Result r = bank_change::Begin(*device, &current, slot, consent, begun);
    std::printf("OMOS: bank %u: before the change: %s, %s%s\n", slot, chip::ResultName(r), begun->marked ? "marked not finished" : "not marked",
                begun->marked && begun->autoBoot ? ", auto-boot off until it is done" : "");
    if (r == chip::Result::OK) {
        settings::Loaded loaded;
        if (begun->marked && settings::Load(*device, &loaded) == chip::Result::OK)
            ShowLoaded(loaded);
        return true;
    }
    BuildRows();
    if (r == chip::Result::FOREIGN_DATA && consent == bank_change::Consent::ASK) {
        changeWithConsent = std::move(redo);
        Ask(Pending::REPLACE_FOR_CHANGE, "Replace another firmware's settings?",
            "omos keeps track of a bank being changed in its settings, where another firmware's data is now: omos replaces it and does not import it");
        return false;
    }
    if (r == chip::Result::NEWER_SETTINGS)
        Notice(false, "Nothing was changed", NEWER_SETTINGS_HELP);
    else if (r == chip::Result::FOREIGN_DATA || r == chip::Result::BACKUP_CONFLICT || r == chip::Result::NOT_QUALIFIED)
        Notice(false, "Nothing was changed", std::string("this is the auto-boot bank, and auto-boot cannot be turned off first: ") + chip::ResultName(r));
    else
        Notice(false, "Nothing was changed", std::string("the settings could not be saved first: ") + chip::ResultName(r));
    return false;
}

// Saves what a finished change recorded in current. With another firmware's settings kept (the owner's answer before the
// change), it is not asked again: the names hold until the console restarts.
bool SaveChange(const char *why, bank_change::Consent consent)
{
    if (consent != bank_change::Consent::WITHOUT_MARK)
        return SaveSettings(why, consent == bank_change::Consent::REPLACE);
    std::printf("OMOS: settings not saved (%s): another firmware's data is kept\n", why);
    view.settingsSource = "UNSAVED";
    return true;
}

// A change that failed: the bank keeps its mark, or without one loses its recorded hash.
void ChangeFailed(uint8_t slot, const bank_change::Begun &begun, bank_change::Consent consent, const char *title, chip::Result r)
{
    if (!begun.marked) {
        settings::RecordHash(&current, slot, nullptr);
        SaveChange("change failed", consent);
    }
    Notice(false, title, std::string(chip::ResultName(r)) + ". write the bank again or erase it");
    BuildRows();
}

void DoCopy(uint8_t from, uint8_t to, bank_change::Consent consent = bank_change::Consent::ASK)
{
    bank_change::Begun begun;
    std::string name = settings::NameOf(current, from);
    if (!BeginChange(to, consent, &begun, [from, to](bank_change::Consent answer) { DoCopy(from, to, answer); }))
        return;
    view.mode = screen::Mode::WORKING;
    device->SetLed(chip::Led::AMBER);
    std::array<uint8_t, 32> sha{};
    chip::Result r = banks::Copy(*device, from, to, &sha, MakeProgress("COPYING"));
    device->SetLed(chip::Led::BLUE);
    char hex[17];
    banks::FormatHash(sha.data(), 8, hex);
    std::printf("OMOS: copy %u -> %u: %s sha256 %s\n", from, to, chip::ResultName(r), hex);
    scans[to] = banks::BankState{};
    if (r != chip::Result::OK) {
        ChangeFailed(to, begun, consent, "Copy failed", r);
        return;
    }
    bank_change::RecordWritten(&current, to, name.c_str(), sha.data(), begun);
    if (SaveChange("copy", consent)) {
        char detail[64];
        std::snprintf(detail, sizeof(detail), "slot %u now holds slot %u's image", to, from);
        Notice(true, "Copied and checked", detail);
    }
    BuildRows();
}

void DoErase(uint8_t slot, bank_change::Consent consent = bank_change::Consent::ASK)
{
    bank_change::Begun begun;
    if (!BeginChange(slot, consent, &begun, [slot](bank_change::Consent answer) { DoErase(slot, answer); }))
        return;
    view.mode = screen::Mode::WORKING;
    device->SetLed(chip::Led::AMBER);
    chip::Result r = banks::Erase(*device, slot, MakeProgress("ERASING"));
    device->SetLed(chip::Led::BLUE);
    std::printf("OMOS: erase %u: %s\n", slot, chip::ResultName(r));
    scans[slot] = banks::BankState{};
    if (r != chip::Result::OK) {
        ChangeFailed(slot, begun, consent, "Erase failed", r);
        return;
    }
    bank_change::RecordErased(&current, slot);
    if (SaveChange("erase", consent))
        Notice(true, "Bank erased", "it reads as empty");
    BuildRows();
}

void DoVerify(uint8_t slot)
{
    view.mode = screen::Mode::WORKING;
    banks::Verdict verdict = banks::Verify(*device, current, slot, &scans[slot], MakeProgress("VERIFYING"));
    char hex[17];
    banks::FormatHash(scans[slot].sha256.data(), 8, hex);
    std::printf("OMOS: verify %u: %s (sha256 %s, %s)\n", slot, banks::VerdictName(verdict), hex, scans[slot].erased ? "empty" : "used");
    Notice(verdict == banks::Verdict::MATCHES, banks::VerdictName(verdict), std::string("sha-256 ") + hex);
    BuildRows();
}

// Tries what the guard must refuse (the chip's GuardProbes: its manager and boot banks, and writes that run out of a settings
// sector or a user bank). Prints each refusal, then checks the manager's header is still there.
void DoGuardCheck()
{
    int refused = 0;
    const uint8_t zeros[16] = {};
    std::span<const chip::GuardProbe> probes = device->GuardProbes();
    for (const chip::GuardProbe &a : probes) {
        chip::Result r = a.erase ? device->EraseSector(a.address) : device->Program(a.address, zeros, sizeof(zeros));
        bool ok = r == chip::Result::PROTECTED;
        refused += ok;
        std::printf("OMOS: guard: %s: %s\n", a.what, chip::ResultName(r));
    }
    uint8_t magic[4] = {};
    static_cast<void>(device->Read(device->ManagerAddress(), magic, 4));
    bool intact = std::memcmp(magic, "OMOS", 4) == 0;
    int total = static_cast<int>(probes.size());
    std::printf("OMOS: guard: %d of %d refused, manager header %s\n", refused, total, intact ? "intact" : "CHANGED");
    char detail[64];
    std::snprintf(detail, sizeof(detail), "%d of %d writes refused, flash unchanged", refused, total);
    Notice(refused == total && intact, refused == total && intact ? "Protected flash is safe" : "Guard check failed", detail);
}

// Reads the file at path and writes it into slot, then records its hash and names the bank after the file.
void DoWrite(uint8_t slot, const std::string &path, bank_change::Consent consent = bank_change::Consent::ASK)
{
    const chip::Slot *s = device->FindSlot(slot);
    view.mode = screen::Mode::WORKING;
    view.workTitle = "WRITING";
    view.workStep = "READING THE FILE";
    view.workFraction = 0;
    screen::Draw(view);
    std::vector<uint8_t> image;
    std::string error;
    if (!files::Read(path, s->size, &image, &error) || image.size() != s->size) {
        std::printf("OMOS: write %u from %s: not read (%s, %zu bytes)\n", slot, path.c_str(), error.c_str(), image.size());
        Notice(false, "The file could not be read", error.empty() ? "its size changed" : error);
        return;
    }
    bank_change::Begun begun;
    if (!BeginChange(slot, consent, &begun, [slot, path](bank_change::Consent answer) { DoWrite(slot, path, answer); }))
        return;
    view.mode = screen::Mode::WORKING;
    device->SetLed(chip::Led::AMBER);
    std::array<uint8_t, 32> sha{};
    chip::Result r = banks::Write(*device, slot, image, &sha, MakeProgress("WRITING"));
    device->SetLed(chip::Led::BLUE);
    char hex[17];
    banks::FormatHash(sha.data(), 8, hex);
    std::printf("OMOS: write %u from %s: %s sha256 %s\n", slot, path.c_str(), chip::ResultName(r), hex);
    scans[slot] = banks::BankState{};
    if (r != chip::Result::OK) {
        ChangeFailed(slot, begun, consent, "Write failed", r);
        return;
    }
    // The bank takes the file's name, without its folder and extension.
    std::string name = path.substr(path.find_last_of("\\:") + 1);
    if (size_t dot = name.rfind('.'); dot != std::string::npos && dot > 0)
        name.resize(dot);
    name.resize(std::min(name.size(), static_cast<size_t>(settings::NAME_LENGTH)));
    bank_change::RecordWritten(&current, slot, name.c_str(), sha.data(), begun);
    if (SaveChange("write", consent)) {
        char detail[64];
        std::snprintf(detail, sizeof(detail), "slot %u now holds %s", slot, name.c_str());
        Notice(true, "Written and checked", detail);
    }
    BuildRows();
}

// The banks of the same size as from, shown by the layout, other than from.
std::vector<uint8_t> CopyTargets(uint8_t from)
{
    std::vector<uint8_t> out;
    const chip::Slot *source = device->FindSlot(from);
    for (const screen::Row &row : view.rows) {
        if (!row.tsop && row.slot != from && row.size == source->size)
            out.push_back(row.slot);
    }
    return out;
}

// --- The EEPROM backup in the modchip (OMOS EEPROM backup design v2, 3.1-3.3; only in builds that save
// settings, which is every build since decision 50). The console's EEPROM is read with the library's checks (two chip reads and the kernel's
// copy must agree); no byte of it, or of the stored backup, is shown or logged: only states and results.

constexpr char EEPROM_FOLDER[] = "E:\\OMOS\\EEPROM";  // the library's backups on the hard disk

void ReadReport();

// Reloads the settings after a change, for the panel and the EEPROM tab.
void ReloadSettings()
{
    settings::Loaded loaded;
    if (settings::Load(*device, &loaded) == chip::Result::OK) {
        current = settings::Usable(loaded);
        ShowLoaded(loaded);
    }
    if (view.reportRead)
        ReadReport();
}

// The actions the EEPROM tab offers now.
std::vector<int> EepromActions()
{
    std::vector<int> actions;
    if (device == nullptr || !device->SettingsWritable())
        return actions;  // a build with settings saving off: the EEPROM is only reported
    if (device->SettingsEnvelope()) {
        if (chipSettings.Newer()) {
            // The modchip's backup belongs to the newer OMOS: only a copy to the hard disk is offered.
        } else if (chipSettings.backupConflict) {
            actions.push_back(screen::EEPROM_REMOVE_BOTH);
        } else {
            actions.push_back(screen::EEPROM_STORE);
            if (chipSettings.backup && BackupUsable())
                actions.push_back(screen::EEPROM_RESTORE);
            if (chipSettings.backup)
                actions.push_back(screen::EEPROM_REMOVE);
            else if (chipSettings.backupResidual)
                actions.push_back(screen::EEPROM_FINISH_REMOVAL);
        }
    }
    actions.push_back(screen::EEPROM_TO_DISK);
    return actions;
}

// A backup file's path for the log: the library names it <serial>_<time>.bin (L6), and the serial is personal (design
// 3.4), so the log gets "<serial>" in its place. The screen shows the whole name, as the EEPROM report shows the serial.
std::string LoggedPath(const std::string &path)
{
    size_t name = path.find_last_of('\\');
    name = name == std::string::npos ? 0 : name + 1;
    size_t cut = path.find('_', name);
    return cut == std::string::npos ? path.substr(0, name) + "<file>" : path.substr(0, name) + "<serial>" + path.substr(cut);
}

// Reads the console's EEPROM with the library's checks; a notice says why when it cannot be used.
bool ReadConsoleEeprom(eeprom::Image *image, const char *what)
{
    eeprom::console::KernelTransport transport;
    eeprom::Validation validation;
    secure::Result r = eeprom::ReadCurrent(transport, image, &validation);
    std::printf("OMOS: eeprom backup: %s: console eeprom read %s\n", what, secure::DescribeResult(r));
    if (r != secure::Result::OK) {
        secure::Wipe(image->data(), image->size());
        Notice(false, "The console's EEPROM cannot be used", secure::DescribeResult(r));
        return false;
    }
    return true;
}

void DoStoreBackup(bool replace)
{
    eeprom::Image image{};
    if (!ReadConsoleEeprom(&image, replace ? "replace" : "store"))
        return;
    settings::Backup backup;
    std::memcpy(backup.data(), image.data(), backup.size());
    secure::Wipe(image.data(), image.size());
    if (!replace && chipSettings.backup && chipSettings.backupImage != backup) {
        secure::Wipe(backup.data(), backup.size());
        std::printf("OMOS: eeprom backup: a different backup is stored: asking again\n");
        Ask(Pending::EEPROM_REPLACE, "Replace the stored backup?",
            "the modchip holds a different eeprom backup. it is replaced by this console's eeprom now", "REPLACE");
        return;
    }
    bool unchanged = false;
    uint32_t written = 0;
    device->SetLed(chip::Led::AMBER);
    chip::Result r = settings::StoreBackup(*device, backup, replace, &unchanged, &written);
    device->SetLed(chip::Led::BLUE);
    secure::Wipe(backup.data(), backup.size());
    std::printf("OMOS: eeprom backup: store %s%s, slot 0x%06lx\n", chip::ResultName(r), unchanged ? " (already stored)" : "",
                static_cast<unsigned long>(written));
    ReloadSettings();
    if (r != chip::Result::OK)
        Notice(false, "EEPROM backup not stored", chip::ResultName(r));
    else if (unchanged)
        Notice(true, "Already stored", "the modchip already holds this console's eeprom");
    else
        Notice(true, "EEPROM backup stored", "it stays in the modchip until you remove it");
}

// Restore: the stored backup over this console's EEPROM, by the library's Restore (a backup of the console's EEPROM goes
// to the hard disk first). Asked first, with what differs; the encrypted or factory section differing is a warning.
void AskRestore()
{
    eeprom::Image now{};
    if (!ReadConsoleEeprom(&now, "restore"))
        return;
    eeprom::Image stored;
    std::memcpy(stored.data(), chipSettings.backupImage.data(), stored.size());
    eeprom::Difference difference = eeprom::Compare(now, stored);
    secure::Wipe(now.data(), now.size());
    secure::Wipe(stored.data(), stored.size());
    bool factory = false;
    int user = 0;
    for (eeprom::Field field : difference.fields) {
        if (eeprom::InfoOf(field).section == eeprom::Section::FACTORY)
            factory = true;
        else
            user++;
    }
    std::printf("OMOS: eeprom backup: compare: %d user field(s), factory %s, encrypted %s, other %s\n", user, factory ? "differs" : "same",
                difference.encryptedDiffers ? "differs" : "same", difference.otherBytesDiffer ? "differ" : "same");
    if (!difference.Any()) {
        Notice(true, "Nothing to restore", "this console's eeprom already matches the backup");
        return;
    }
    if (factory || difference.encryptedDiffers) {
        Ask(Pending::EEPROM_RESTORE, "Restore a backup from another console?",
            "the factory or encrypted section differs: another console's backup, or a new hard disk key. the hard disk may not unlock. "
            "a copy of this console's eeprom goes to e:\\omos\\eeprom first",
            "RESTORE", true);
        return;
    }
    char detail[200];
    std::snprintf(detail, sizeof(detail), "%d user setting(s) differ and go back to the backup's. a copy of this console's eeprom goes to "
                                          "e:\\omos\\eeprom first", user);
    Ask(Pending::EEPROM_RESTORE, "Restore the backup to this console?", detail, "RESTORE");
}

void DoRestoreBackup()
{
    eeprom::Image stored;
    std::memcpy(stored.data(), chipSettings.backupImage.data(), stored.size());
    eeprom::console::KernelTransport transport;
    eeprom::console::HardDiskStorage storage;
    view.mode = screen::Mode::WORKING;
    view.workTitle = "RESTORING THE EEPROM";
    view.workStep = "a copy of the console's eeprom first";
    view.workFraction = 0;
    screen::Draw(view);
    eeprom::WriteReport report = eeprom::Restore(transport, storage, EEPROM_FOLDER, stored, eeprom::console::MakeBackupContext(VERSION));
    secure::Wipe(stored.data(), stored.size());
    std::printf("OMOS: eeprom backup: restore %s, chip written %s, copy %s\n", secure::DescribeResult(report.result), report.chipWritten ? "yes" : "no",
                report.backupPath.empty() ? "none" : LoggedPath(report.backupPath).c_str());
    if (view.reportRead)
        ReadReport();
    if (report.result == secure::Result::OK)
        Notice(true, "EEPROM restored", "the console's eeprom before it: " + report.backupPath);
    else if (report.chipWritten)
        Notice(false, "The EEPROM may be partly written", std::string(secure::DescribeResult(report.result)) + ". its copy: " + report.backupPath);
    else
        Notice(false, "EEPROM not restored", secure::DescribeResult(report.result));
}

void DoRemoveBackup()
{
    settings::Removal removal;
    device->SetLed(chip::Led::AMBER);
    chip::Result r = settings::RemoveBackup(*device, &removal);
    device->SetLed(chip::Led::BLUE);
    std::printf("OMOS: eeprom backup: remove %s (saved %s, slots erased %d)\n", chip::ResultName(r), removal.saved ? "yes" : "no", removal.erased);
    ReloadSettings();
    if (r == chip::Result::OK)
        Notice(true, "Backup removed", "the modchip holds no eeprom backup. your console's eeprom is not changed");
    else
        Notice(false, "Backup removal not finished", std::string(chip::ResultName(r)) + ". finish it from the eeprom tab");
}

void DoBackupToDisk()
{
    eeprom::Image image{};
    if (!ReadConsoleEeprom(&image, "to disk"))
        return;
    eeprom::console::HardDiskStorage storage;
    std::string path;
    secure::Result r = storage.MakeFolder("E:\\OMOS");
    if (r == secure::Result::OK)
        r = eeprom::SaveBackup(storage, EEPROM_FOLDER, image, eeprom::console::MakeBackupContext(VERSION), &path);
    secure::Wipe(image.data(), image.size());
    std::printf("OMOS: eeprom backup: to disk %s%s%s\n", secure::DescribeResult(r), path.empty() ? "" : ", ", path.empty() ? "" : LoggedPath(path).c_str());
    if (r == secure::Result::OK)
        Notice(true, "Copy saved", path);
    else
        Notice(false, "Copy not saved", secure::DescribeResult(r));
}

void OpenEepromAction(int action)
{
    switch (action) {
    case screen::EEPROM_STORE:
        Ask(Pending::EEPROM_STORE, "Store this console's EEPROM in the modchip?",
            "it holds this console's hard disk key and serial: it is only useful for this console. it stays in the modchip until you remove it",
            "STORE");
        return;
    case screen::EEPROM_RESTORE: AskRestore(); return;
    case screen::EEPROM_REMOVE:
    case screen::EEPROM_REMOVE_BOTH:
        Ask(Pending::EEPROM_REMOVE, action == screen::EEPROM_REMOVE ? "Remove the EEPROM backup from the modchip?" : "Remove both EEPROM backups?",
            "your console's eeprom is not changed. copies you made elsewhere (files, dumps) are not removed", "REMOVE");
        return;
    case screen::EEPROM_FINISH_REMOVAL:
        Ask(Pending::EEPROM_REMOVE, "Finish removing the EEPROM backup?", "an earlier removal stopped before the old copy was erased", "FINISH");
        return;
    default:
        Ask(Pending::EEPROM_TO_DISK, "Save a copy of the EEPROM to the hard disk?",
            "into e:\\omos\\eeprom, as a new file. it holds this console's hard disk key and serial", "SAVE");
        return;
    }
}

void EepromMenuPress(Button button)
{
    int count = static_cast<int>(view.eepromActions.size());
    switch (button) {
    case Button::DPAD_UP: view.eepromAction = (view.eepromAction + count - 1) % count; break;
    case Button::DPAD_DOWN: view.eepromAction = (view.eepromAction + 1) % count; break;
    case Button::B:
    case Button::BACK: view.mode = screen::Mode::LIST; break;
    case Button::A:
        std::printf("OMOS: eeprom action %s\n", screen::EepromActionName(view.eepromActions[static_cast<size_t>(view.eepromAction)]));
        OpenEepromAction(view.eepromActions[static_cast<size_t>(view.eepromAction)]);
        break;
    default: break;
    }
}

// --- Questions

void Answer(bool yes)
{
    Pending what = pending;
    pending = Pending::NONE;
    view.mode = screen::Mode::LIST;
    if (what == Pending::REPLACE_FOR_CHANGE) {
        std::printf("OMOS: settings: another firmware's data: %s\n", yes ? "the owner agreed to replace it" : "kept");
        std::exchange(changeWithConsent, nullptr)(yes ? bank_change::Consent::REPLACE : bank_change::Consent::WITHOUT_MARK);
        return;
    }
    if (!yes)
        return;
    switch (what) {
    case Pending::WRITE: DoWrite(pendingFrom, pendingPath); break;
    case Pending::COPY: DoCopy(pendingFrom, pendingTo); break;
    case Pending::ERASE: DoErase(pendingFrom); break;
    case Pending::VERIFY: DoVerify(pendingFrom); break;
    case Pending::GUARD: DoGuardCheck(); break;
    case Pending::REPLACE_SETTINGS:
        std::printf("OMOS: settings: the owner agreed to replace another firmware's data\n");
        if (SaveSettings("replace", true))
            Notice(true, "Settings saved", "the other firmware's data is replaced");
        break;
    case Pending::EEPROM_STORE: DoStoreBackup(false); break;
    case Pending::EEPROM_REPLACE: DoStoreBackup(true); break;
    case Pending::EEPROM_RESTORE: DoRestoreBackup(); break;
    case Pending::EEPROM_REMOVE: DoRemoveBackup(); break;
    case Pending::EEPROM_TO_DISK: DoBackupToDisk(); break;
    case Pending::REPLACE_FOR_CHANGE:
    case Pending::NONE: break;
    }
}

// --- The file browser

std::string SizeText(uint64_t size)
{
    char text[24];
    if (size >= 0x100000 && size % 0x100000 == 0)
        std::snprintf(text, sizeof(text), "%llu MB", static_cast<unsigned long long>(size >> 20));
    else if (size >= 0x400 && size % 0x400 == 0)
        std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>(size >> 10));
    else
        std::snprintf(text, sizeof(text), "%llu BYTES", static_cast<unsigned long long>(size));
    return text;
}

// Lists browsePlace again into the view, keeping the selection on the same name when it is still there.
void LoadPlace(const std::string &select = "")
{
    const chip::Slot *s = device->FindSlot(pendingFrom);
    std::string error;
    bool listed = files::List(browsePlace, &browseItems, &error);
    view.browseRows.clear();
    view.browseSelected = 0;
    for (size_t i = 0; i < browseItems.size(); i++) {
        const files::Item &item = browseItems[i];
        screen::BrowseRow row;
        bool source = browsePlace.empty();
        row.label = item.folder && !source ? item.label + "\\" : item.label;
        row.detail = source ? "" : item.folder ? "FOLDER" : SizeText(item.size);
        row.folder = item.folder;
        row.fits = !item.folder && item.size == s->size;
        if (item.name == select)
            view.browseSelected = static_cast<int>(i);
        view.browseRows.push_back(row);
    }
    view.browsePlace = files::Describe(browsePlace);
    if (browsePlace.empty()) {
        std::string sources;
        for (const files::Item &item : browseItems)
            sources += (sources.empty() ? "" : ", ") + item.label;
        if (sources != lastSources)
            std::printf("OMOS: browse: sources %s\n", sources.empty() ? "none" : sources.c_str());
        lastSources = sources;
    }
    view.browseNote = !listed || !error.empty() ? error : !browseItems.empty() ? "" : browsePlace.empty() ? "no hard disk or memory unit found"
                                                                                                         : "this folder is empty";
    lastSourceScan = Clock::now();
}

void OpenBrowser(uint8_t slot)
{
    const chip::Slot *s = device->FindSlot(slot);
    files::Start();
    pendingFrom = slot;
    char title[48];
    std::snprintf(title, sizeof(title), "Write into slot %u: a %s file", slot, SizeText(s->size).c_str());
    view.browseTitle = title;
    if (!browsePlace.empty()) {
        std::vector<files::Item> ignored;
        std::string error;
        if (!files::List(browsePlace, &ignored, &error))
            browsePlace.clear();  // the drive or unit last browsed is gone: start from the top
    }
    LoadPlace();
    view.mode = screen::Mode::BROWSE;
    std::printf("OMOS: browse %s\n", browsePlace.empty() ? "(drives and units)" : browsePlace.c_str());
}

void BrowsePress(Button button)
{
    int count = static_cast<int>(browseItems.size());
    switch (button) {
    case Button::DPAD_UP:
        if (count > 0)
            view.browseSelected = (view.browseSelected + count - 1) % count;
        break;
    case Button::DPAD_DOWN:
        if (count > 0)
            view.browseSelected = (view.browseSelected + 1) % count;
        break;
    case Button::A: {
        if (count == 0)
            break;
        const files::Item &item = browseItems[static_cast<size_t>(view.browseSelected)];
        std::string path = files::Join(browsePlace, item);
        if (item.folder) {
            browsePlace = path;
            LoadPlace();
            std::printf("OMOS: browse %s: %zu items%s%s\n", browsePlace.c_str(), browseItems.size(), view.browseNote.empty() ? "" : ", ",
                        view.browseNote.c_str());
            break;
        }
        const chip::Slot *s = device->FindSlot(pendingFrom);
        if (item.size != s->size) {
            std::printf("OMOS: write %u: %s is %llu bytes, the bank %lu\n", pendingFrom, path.c_str(), static_cast<unsigned long long>(item.size),
                        static_cast<unsigned long>(s->size));
            view.browseNote = "this file is " + SizeText(item.size) + ": slot " + std::to_string(pendingFrom) + " needs " + SizeText(s->size);
            break;
        }
        pendingPath = path;
        char question[64];
        std::snprintf(question, sizeof(question), "Write %s into slot %u?", item.name.c_str(), pendingFrom);
        Ask(Pending::WRITE, question, "everything in this bank is replaced");
        break;
    }
    case Button::B:
        if (browsePlace.empty()) {
            view.mode = screen::Mode::TOOLS;
        } else {
            // Up one level, with the folder (or drive, or unit) just left selected.
            std::string left = browsePlace.substr(browsePlace.find_last_of('\\') + 1);
            browsePlace = files::Parent(browsePlace);
            LoadPlace(left);
        }
        break;
    case Button::BACK: view.mode = screen::Mode::LIST; break;
    default: break;
    }
}

void OpenTool(int tool)
{
    uint8_t slot = Selected().slot;
    char text[80];
    if ((tool == screen::TOOL_WRITE || tool == screen::TOOL_COPY || tool == screen::TOOL_ERASE) && KeepsNewer(screen::ToolName(tool)))
        return;
    switch (tool) {
    case screen::TOOL_WRITE:
        OpenBrowser(slot);
        return;
    case screen::TOOL_COPY:
        if (Selected().unfinished) {
            std::printf("OMOS: copy slot %u refused: not finished\n", slot);
            Notice(false, "This bank is not finished", UNFINISHED_HELP);
            return;
        }
        view.targets = CopyTargets(slot);
        if (view.targets.empty()) {
            std::printf("OMOS: copy: nowhere to copy slot %u (no other bank of its size)\n", slot);
            Notice(false, "Nowhere to copy to", "no other bank of this size is shown");
            return;
        }
        view.target = 0;
        view.mode = screen::Mode::PICK_TARGET;
        return;
    case screen::TOOL_ERASE:
        pendingFrom = slot;
        std::snprintf(text, sizeof(text), "Erase slot %u?", slot);
        Ask(Pending::ERASE, text, "everything in this bank is lost");
        return;
    case screen::TOOL_VERIFY:
        pendingFrom = slot;
        std::snprintf(text, sizeof(text), "Verify slot %u?", slot);
        Ask(Pending::VERIFY, text, "reads the bank and checks it against its record");
        return;
    default:
        Ask(Pending::GUARD, "Check the flash guard?", "tries to write protected flash: every try must be refused");
        return;
    }
}

// --- The keyboard

void OpenKeyboard()
{
    if (KeepsNewer("RENAME"))
        return;
    view.editText = settings::NameOf(current, Selected().slot);
    view.keyRow = 0;
    view.keyColumn = 0;
    view.mode = screen::Mode::KEYBOARD;
}

void SaveName()
{
    uint8_t slot = Selected().slot;
    settings::SetName(&current, slot, view.editText.c_str());
    std::printf("OMOS: rename %u: \"%s\"\n", slot, settings::NameOf(current, slot));
    view.mode = screen::Mode::LIST;
    SaveSettings("rename");
    BuildRows();
}

void KeyboardPress(Button button)
{
    constexpr int LAST_ROW = screen::KEY_ROWS - 1;
    switch (button) {
    case Button::DPAD_UP: view.keyRow = (view.keyRow + screen::KEY_ROWS - 1) % screen::KEY_ROWS; break;
    case Button::DPAD_DOWN: view.keyRow = (view.keyRow + 1) % screen::KEY_ROWS; break;
    case Button::DPAD_LEFT:
        view.keyColumn = view.keyRow == LAST_ROW ? (view.keyColumn / 5 + 2) % 3 * 5 : (view.keyColumn + screen::KEY_COLUMNS - 1) % screen::KEY_COLUMNS;
        break;
    case Button::DPAD_RIGHT:
        view.keyColumn = view.keyRow == LAST_ROW ? (view.keyColumn / 5 + 1) % 3 * 5 : (view.keyColumn + 1) % screen::KEY_COLUMNS;
        break;
    case Button::A:
        if (view.keyRow == LAST_ROW) {
            int key = view.keyColumn / 5;
            if (key == 0 && view.editText.size() < settings::NAME_LENGTH)
                view.editText += ' ';
            else if (key == 1 && !view.editText.empty())
                view.editText.pop_back();
            else if (key == 2)
                SaveName();
        } else if (view.editText.size() < settings::NAME_LENGTH) {
            view.editText += screen::KeyAt(view.keyRow, view.keyColumn);
        }
        break;
    case Button::B:
        if (!view.editText.empty())
            view.editText.pop_back();
        break;
    case Button::START: SaveName(); break;
    case Button::BACK: view.mode = screen::Mode::LIST; break;
    default: break;
    }
    if (view.keyRow == LAST_ROW)
        view.keyColumn = std::min(view.keyColumn / 5, 2) * 5;
}

// --- The settings of a newer OMOS (decision 63)

// The owner's choice at every start with such settings on the chip: keep them (the first answer), or, asked again, reset them.
enum class NewerStep : uint8_t { KEEP_OR_RESET, SURE };
NewerStep newerStep = NewerStep::KEEP_OR_RESET;

void Choice(const std::string &question, const std::string &detail, std::vector<std::string> answers)
{
    view.mode = screen::Mode::CHOICE;
    view.question = question;
    view.detail = detail;
    view.answers = std::move(answers);
    view.answer = 0;
}

void AskNewer()
{
    newerStep = NewerStep::KEEP_OR_RESET;
    std::string by = chipSettings.newerWriter[0] ? std::string("omos ") + chipSettings.newerWriter.data()
                                                 : "a newer omos (settings format " + std::to_string(std::max(chipSettings.newerA, chipSettings.newerB)) + ")";
    std::printf("OMOS: settings: saved by %s: asking\n", by.c_str());
    std::vector<std::string> answers = {"KEEP THEM"};
    if (device->SettingsWritable())
        answers.push_back("RESET THE SETTINGS");
    Choice("Settings from a newer OMOS",
           "the settings on this chip were saved by " + by + ". this is omos " + VERSION +
               ", which cannot read them. keep them: banks still boot, but no setting or bank can be changed here, and auto-boot is off.",
           std::move(answers));
}

void AskNewerReset()
{
    newerStep = NewerStep::SURE;
    std::printf("OMOS: settings: reset: asking again\n");
    std::string lost = "this loses the bank names, auto-boot and every other setting.";
    if (chipSettings.newerBackup == settings::NewerBackup::UNKNOWN)
        lost += " an eeprom backup in them cannot be read by this omos and is lost: first save this console's eeprom to the hard disk (eeprom tab, x).";
    else if (chipSettings.newerBackup == settings::NewerBackup::READABLE)
        lost += " the eeprom backup stored in them is kept.";
    lost += device->SettingsEnvelope() ? " no bank is erased, but a 512 kb or 1 mb bank then shows as 256 kb pieces." : " the bank is not erased.";
    Choice("Reset the settings?", lost, {"NO, KEEP THEM", "YES, RESET THE SETTINGS"});
}

void ResetNewer()
{
    device->SetLed(chip::Led::AMBER);
    chip::Result r = install::ResetSettings(*device, [](const std::string &line) { std::printf("OMOS: %s\n", line.c_str()); }, false, true);
    device->SetLed(chip::Led::BLUE);
    std::printf("OMOS: settings reset: %s\n", chip::ResultName(r));
    ReloadSettings();
    BuildRows();
    view.status.clear();
    if (r == chip::Result::OK)
        Notice(true, "Settings reset", "no bank was erased");
    else
        Notice(false, "The settings were not reset", chip::ResultName(r));
}

void ChoicePress(Button button)
{
    int count = static_cast<int>(view.answers.size());
    switch (button) {
    case Button::DPAD_UP: view.answer = (view.answer + count - 1) % count; return;
    case Button::DPAD_DOWN: view.answer = (view.answer + 1) % count; return;
    case Button::A: break;
    case Button::B:
    case Button::BACK: view.answer = 0; break;  // the safe answer
    default: return;
    }
    view.mode = screen::Mode::LIST;
    if (view.answer == 0)
        std::printf("OMOS: settings: the newer OMOS's settings are kept\n");
    else if (newerStep == NewerStep::KEEP_OR_RESET)
        AskNewerReset();
    else
        ResetNewer();
}

// --- The list's buttons

void ListPress(Button button)
{
    int count = static_cast<int>(view.rows.size());
    const screen::Row &row = Selected();
    switch (button) {
    case Button::DPAD_UP: view.selected = (view.selected + count - 1) % count; break;
    case Button::DPAD_DOWN: view.selected = (view.selected + 1) % count; break;
    case Button::A:
        if (row.tsop) {
            Boot(chip::SLOT_TSOP);
        } else if (!scans[row.slot].scanned) {
            view.status = "still reading this bank";
        } else if (row.unfinished) {
            std::printf("OMOS: boot slot %u refused: not finished\n", row.slot);
            Notice(false, "This bank is not finished", UNFINISHED_HELP);
        } else if (scans[row.slot].erased) {
            Notice(false, "This bank is empty", "copy an image into it first");
        } else {
            Boot(row.slot);
        }
        break;
    case Button::X:
        if (!row.tsop)
            OpenKeyboard();
        break;
    case Button::Y:
        if (!row.tsop && row.unfinished && current.defaultSlot != row.slot) {
            std::printf("OMOS: default bank %u refused: not finished\n", row.slot);
            Notice(false, "This bank is not finished", UNFINISHED_HELP);
        } else if (!row.tsop && !KeepsNewer("AUTO-BOOT")) {
            current.defaultSlot = current.defaultSlot == row.slot ? 0 : row.slot;
            std::printf("OMOS: default bank %u\n", current.defaultSlot);
            if (SaveSettings("default"))
                view.status = current.defaultSlot ? "auto-boot set" : "auto-boot off";
            BuildRows();
        }
        break;
    case Button::START:
        if (!row.tsop) {
            view.tool = 0;
            view.mode = screen::Mode::TOOLS;
            std::string names;
            for (int tool : view.tools)
                names += std::string(names.empty() ? "" : ", ") + screen::ToolName(tool);
            std::printf("OMOS: tools: %s\n", names.c_str());
        }
        break;
    default: break;
    }
}

void MenuPress(Button button)
{
    bool tools = view.mode == screen::Mode::TOOLS;
    int &selected = tools ? view.tool : view.target;
    int count = static_cast<int>(tools ? view.tools.size() : view.targets.size());
    switch (button) {
    case Button::DPAD_UP: selected = (selected + count - 1) % count; break;
    case Button::DPAD_DOWN: selected = (selected + 1) % count; break;
    case Button::B:
    case Button::BACK: view.mode = tools ? screen::Mode::LIST : screen::Mode::TOOLS; break;
    case Button::A:
        if (tools) {
            OpenTool(view.tools[static_cast<size_t>(view.tool)]);
        } else {
            pendingFrom = Selected().slot;
            pendingTo = view.targets[static_cast<size_t>(view.target)];
            char question[48];
            std::snprintf(question, sizeof(question), "Copy slot %u into slot %u?", pendingFrom, pendingTo);
            Ask(Pending::COPY, question, "everything in the target bank is replaced");
        }
        break;
    default: break;
    }
}

// --- The console report (read only: docs/libraries_plan.md phase 6, decision L1)

// The EEPROM tab's first lines: the backup in the modchip, and how it compares with the console's EEPROM (now: when it
// was read), as states only.
std::vector<report::Line> BackupLines(const eeprom::Image *now)
{
    std::vector<report::Line> lines;
    lines.push_back({"BACKUP IN THE MODCHIP", "", report::Tone::HEADING});
    if (device == nullptr) {
        lines.push_back({"STATE", "NO MODCHIP FOUND", report::Tone::DIM});
    } else if (!device->SettingsEnvelope()) {
        lines.push_back({"STATE", "NOT ON THIS CHIP", report::Tone::DIM});
        lines.push_back({"WHY", "NO ROOM IN ITS SETTINGS", report::Tone::DIM});
    } else if (chipSettings.Newer()) {
        bool unknown = chipSettings.newerBackup == settings::NewerBackup::UNKNOWN, stored = chipSettings.newerBackup == settings::NewerBackup::READABLE;
        lines.push_back({"STATE", unknown ? "NOT KNOWN" : stored ? "STORED" : "NO BACKUP", unknown ? report::Tone::WARN : report::Tone::NORMAL});
        lines.push_back({"SETTINGS", "FROM A NEWER OMOS", report::Tone::DIM});
    } else if (chipSettings.backupConflict) {
        lines.push_back({"STATE", "TWO CONFLICTING BACKUPS", report::Tone::WARN});
        lines.push_back({"TO END IT", "X: REMOVE BOTH", report::Tone::DIM});
    } else if (chipSettings.backup) {
        bool usable = BackupUsable();
        lines.push_back({"STATE", usable ? "STORED, VERIFIED" : "STORED, NOT USABLE", usable ? report::Tone::GOOD : report::Tone::WARN});
        char copy[16];
        std::snprintf(copy, sizeof(copy), "%lu", static_cast<unsigned long>(chipSettings.settings.sequence));
        lines.push_back({"STORED IN COPY", copy, report::Tone::NORMAL});
        if (now != nullptr && usable) {
            eeprom::Image stored;
            std::memcpy(stored.data(), chipSettings.backupImage.data(), stored.size());
            eeprom::Difference difference = eeprom::Compare(*now, stored);
            secure::Wipe(stored.data(), stored.size());
            bool factory = false;
            for (eeprom::Field field : difference.fields)
                factory = factory || eeprom::InfoOf(field).section == eeprom::Section::FACTORY;
            if (!difference.Any())
                lines.push_back({"THIS CONSOLE", "MATCHES", report::Tone::GOOD});
            else if (factory || difference.encryptedDiffers)
                lines.push_back({"THIS CONSOLE", "ANOTHER CONSOLE OR KEY", report::Tone::WARN});
            else
                lines.push_back({"THIS CONSOLE", "USER SETTINGS DIFFER", report::Tone::NORMAL});
        }
    } else if (chipSettings.backupResidual) {
        lines.push_back({"STATE", "REMOVAL NOT FINISHED", report::Tone::WARN});
        lines.push_back({"TO END IT", "X: FINISH THE REMOVAL", report::Tone::DIM});
    } else {
        lines.push_back({"STATE", "NO BACKUP", report::Tone::NORMAL});
    }
    if (device != nullptr && !device->SettingsWritable())
        lines.push_back({"ACTIONS", "OFF IN THIS BUILD", report::Tone::DIM});
    return lines;
}

// Reads the EEPROM (the kernel's copy and the chip, which must agree), whether the kernel's hard disk key is set, and the
// hard disk's IDENTIFY data and power-cycle count, and makes the report's pages. Nothing is written. The log says what
// was read, never a value.
void ReadReport()
{
    static bool drivesRead = false;
    if (!drivesRead) {  // the drives' space for the panel, on the owner's first look at the report (it reads the disk too)
        drivesRead = true;
        facts::ReadDrives(&view.console);
    }
    eeprom::console::KernelTransport transport;
    eeprom::Image image{};
    eeprom::Validation validation;
    secure::Result read = eeprom::ReadCurrent(transport, &image, &validation);
    bool keySet = false;
    {
        hdd::console::KernelKeyProvider keys;
        hdd::HddKey key;
        keySet = keys.HddKey(&key) == secure::Result::OK;
    }
    hdd::console::PassThroughDevice device;
    hdd::IdentifyData data{};
    hdd::Drive drive;
    secure::Result identify = device.Identify(&data);
    if (identify == secure::Result::OK)
        identify = hdd::ParseIdentify(data, &drive);
    uint32_t cycles = 0;
    secure::Result counted = identify == secure::Result::OK ? hdd::console::ReadPowerCycles(&cycles) : secure::Result::STORAGE_FAILED;

    view.reportPages[screen::REPORT_EEPROM] = BackupLines(read == secure::Result::OK ? &image : nullptr);
    for (report::Line &line : report::EepromReport(read, image, validation, keySet))
        view.reportPages[screen::REPORT_EEPROM].push_back(std::move(line));
    view.eepromActions = EepromActions();
    view.eepromAction = 0;
    view.reportPages[screen::REPORT_DISK] = report::DiskReport(identify, drive, counted, cycles);
    secure::Wipe(image.data(), image.size());
    view.reportRead = true;
    screen::ResetReportScroll();
    std::printf("OMOS: report: eeprom %s (factory %s, user %s), hard disk key %s, disk %s (security %#06x)\n", secure::DescribeResult(read),
                validation.factoryValid ? "valid" : "invalid", validation.userValid ? "valid" : "invalid", keySet ? "set" : "not set",
                secure::DescribeResult(identify), drive.security.word);
}

// The EEPROM and HARD DISK tabs: UP and DOWN scroll the page, Y reads again.
void ReportPress(Button button)
{
    int page = view.tab == screen::TAB_EEPROM ? screen::REPORT_EEPROM : screen::REPORT_DISK;
    switch (button) {
    case Button::DPAD_UP:
    case Button::LEFT_STICK_UP: screen::ScrollReport(page, -1); break;
    case Button::DPAD_DOWN:
    case Button::LEFT_STICK_DOWN: screen::ScrollReport(page, 1); break;
    case Button::Y: ReadReport(); break;
    case Button::X:
        if (view.tab == screen::TAB_EEPROM && !view.eepromActions.empty()) {
            view.eepromAction = 0;
            view.mode = screen::Mode::EEPROM_MENU;
        }
        break;
    default: break;
    }
}

// LT and RT move between the tabs while nothing is over them. The report is read when its tabs are first shown, and
// dropped when the BANKS tab is shown again.
bool TabPress(Button button)
{
    if (button != Button::LEFT_TRIGGER && button != Button::RIGHT_TRIGGER)
        return false;
    view.tab = xodk::ui::PressTabs(view.tab, screen::TAB_COUNT, button);
    static const char *const NAMES[screen::TAB_COUNT] = {"banks", "settings", "eeprom", "hard disk", "about"};
    std::printf("OMOS: tab %s\n", NAMES[view.tab]);
    if (view.tab == screen::TAB_BANKS) {
        for (std::vector<report::Line> &page : view.reportPages)
            page.clear();
        view.reportRead = false;
    } else if ((view.tab == screen::TAB_EEPROM || view.tab == screen::TAB_DISK) && !view.reportRead) {
        screen::Draw(view);  // the tab, saying READING, while the EEPROM and the drive are read
        ReadReport();
    }
    return true;
}

// A press while nothing is over the tabs.
void ListLevelPress(Button button, bool chip)
{
    if (TabPress(button))
        return;
    switch (view.tab) {
    case screen::TAB_BANKS:
        if (chip)
            ListPress(button);
        break;
    case screen::TAB_EEPROM:
    case screen::TAB_DISK: ReportPress(button); break;
    default: break;
    }
}

void Press(Button button)
{
    switch (view.mode) {
    case screen::Mode::LIST: ListLevelPress(button, true); break;
    case screen::Mode::TOOLS:
    case screen::Mode::PICK_TARGET: MenuPress(button); break;
    case screen::Mode::BROWSE: BrowsePress(button); break;
    case screen::Mode::EEPROM_MENU: EepromMenuPress(button); break;
    case screen::Mode::CONFIRM:
        if (button == Button::A || button == Button::B) {
            bool write = pending == Pending::WRITE;
            Answer(button == Button::A);
            if (write && button == Button::B)
                view.mode = screen::Mode::BROWSE;  // a write said no to goes back to the browser
        }
        break;
    case screen::Mode::CHOICE: ChoicePress(button); break;
    case screen::Mode::NOTICE:
        if (button == Button::A || button == Button::B || button == Button::START || button == Button::BACK)
            view.mode = screen::Mode::LIST;
        break;
    case screen::Mode::KEYBOARD: KeyboardPress(button); break;
    default: break;
    }
}

// With no chip found the bank list is empty and its buttons do nothing, but the tabs still change, and the EEPROM and
// HARD DISK tabs, which need no chip, still work.
void PressWithoutChip(Button button)
{
    if (view.mode == screen::Mode::LIST)
        ListLevelPress(button, false);
}

// --- Start-up

// Whether the default bank holds anything (an erased one is not booted), and its last change finished.
bool DefaultBootable()
{
    if (current.defaultSlot == 0 || !device->IsShown(current.layout, current.defaultSlot) || settings::IsUnfinished(current, current.defaultSlot))
        return false;
    const chip::Slot *s = device->FindSlot(current.defaultSlot);
    bool erased = true;
    if (device->IsErased(s->offset, s->size, &erased) != chip::Result::OK)
        return false;
    return !erased;
}

// Looks for the chip until one answers or wait runs out; what the chips' ID ports last read goes on the facts line and the
// log when none does, to tell a chip that answers late from one that never answers (or a boot kernel for another chip).
bool DetectDevice(Clock::duration wait)
{
    Clock::time_point end = Clock::now() + wait;
    int tries = 0;
    char found[96] = {};
    for (;;) {
        tries++;
        device = chip::DetectChip(bus, found, sizeof(found));
        if (device != nullptr) {
            if (tries > 1)
                std::printf("OMOS: %s answered after %d reads\n", device->Name(), tries);
            return true;
        }
        if (Clock::now() >= end)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    view.notFound = found;
    std::printf("OMOS: no chip after %d reads: %s\n", tries, found);
    return false;
}

// The chip answered: its status, the flash chip and the settings.
void StartDevice()
{
    view.chipName = device->Name();
    view.aladdin = device->Kind() == chip::Kind::ALADDIN_1MB;
    // The 1 MB Aladdin has one user bank, so nothing to copy to: its menu leaves COPY out (a 2 MB Aladdin, with more banks, would keep it).
    view.tools.clear();
    for (int tool = 0; tool < screen::TOOL_COUNT; tool++) {
        if (tool != screen::TOOL_COPY || !view.aladdin)
            view.tools.push_back(tool);
    }
    chip::Status status = device->ReadStatus();
    view.bankRegister = status.bank;
    view.recoverySwitch = status.recoverySwitch;
    device->SetLed(chip::Led::BLUE);
    chip::Result flash = device->QueryChip(&geometry);
    view.manufacturer = geometry.manufacturer;
    view.device = geometry.device;
    view.sectors = geometry.sectorCount;
    view.flashKnown = flash == chip::Result::OK;
    if (view.aladdin)
        std::printf("OMOS: aladdin 1mb (0xF70F reads 0x%02x); flash %02x/%02x %s, %d sectors\n", status.raw, geometry.manufacturer, geometry.device,
                    chip::ResultName(flash), geometry.sectorCount);
    else
        std::printf("OMOS: xenium bank %u recovery %s; chip %02x/%02x %s, %d sectors\n", status.bank, status.recoverySwitch ? "on" : "off",
                    geometry.manufacturer, geometry.device, chip::ResultName(flash), geometry.sectorCount);
    settings::Loaded loaded;
    chip::Result r = settings::Load(*device, &loaded);
    current = settings::Usable(loaded);
    ShowLoaded(loaded);
    std::printf("OMOS: settings %s from %s (A %s, B %s): layout %u default %u timeout %u sequence %lu\n", chip::ResultName(r),
                view.settingsSource.c_str(), loaded.goodA ? "good" : "bad", loaded.goodB ? "good" : "bad", current.layout, current.defaultSlot,
                current.timeoutSeconds, static_cast<unsigned long>(current.sequence));
    if (loaded.sameGeneration)
        std::printf("OMOS: settings: two copies with the same generation; copy A used\n");
    if (loaded.Newer()) {
        std::printf("OMOS: settings: slot A version %u, slot B version %u from a newer OMOS (0: not); nothing is saved over them\n", loaded.newerA,
                    loaded.newerB);
        std::printf("OMOS: auto-boot: off, the settings are from a newer OMOS\n");
    }
    if (loaded.foreignA || loaded.foreignB)
        std::printf("OMOS: settings: slot %s%s%s holds another firmware's data; a save asks first\n", loaded.foreignA ? "A" : "",
                    loaded.foreignA && loaded.foreignB ? " and " : "", loaded.foreignB ? "B" : "");
}

// The buttons held now, from the presses and releases read so far (the countdown is cancelled by a button held from
// power-on, and the button that cancelled it must be let go before the list takes presses).
bool held[gamepad::BUTTON_COUNT] = {};

// The next press or release, with held kept up to date.
bool NextEvent(gamepad::ButtonEvent *event)
{
    if (!gamepad::NextButtonEvent(event))
        return false;
    size_t index = static_cast<size_t>(event->button);
    if (index < gamepad::BUTTON_COUNT)
        held[index] = event->pressed;
    return true;
}

bool AnyHeld()
{
    for (bool button : held) {
        if (button)
            return true;
    }
    return false;
}

}  // namespace

int main()
{
    std::printf("OMOS manager %s\n", omos::VERSION);
    if (!bus.Open()) {
        std::printf("OMOS: the flash window could not be mapped\n");
        return 1;
    }
    if (DetectDevice(std::chrono::seconds(2)))
        StartDevice();
    xodk::input::usb::Start();
    xodk::console::memory_units::Start();  // before the first walk of the hubs, which screen::Open (ui::Open) makes
    if (!screen::Open()) {  // the screen and the gamepad events
        std::printf("OMOS: no screen\n");
        return 1;
    }
    view.console = facts::Read(false);  // the hard disk is not touched before READY: it may hang (disk_hung)
    std::printf("OMOS: console: %d MB, AV %s, video %s, region %s\n", view.console.memoryMb, view.console.avPack.c_str(), view.console.video.c_str(),
                view.console.region.c_str());
    if (device != nullptr)
        BuildRows();

    if (device != nullptr && chipSettings.Newer()) {
        view.status = "newer omos's settings kept: no changes";
        AskNewer();
    }

    // The automatic boot: counts down unless a button is pressed (or held from power-on).
    if (device != nullptr && current.defaultSlot != 0) {
        if (settings::IsUnfinished(current, current.defaultSlot)) {
            std::printf("OMOS: auto-boot: slot %u is not finished\n", current.defaultSlot);
            view.status = "the auto-boot bank is not finished: write it again or erase it";
        } else if (!DefaultBootable()) {
            std::printf("OMOS: auto-boot: slot %u is empty or not shown\n", current.defaultSlot);
            view.status = "the auto-boot bank is empty";
        } else {
            view.mode = screen::Mode::COUNTDOWN;
            const char *name = settings::NameOf(current, current.defaultSlot);
            char label[48];
            std::snprintf(label, sizeof(label), "slot %u%s%s", current.defaultSlot, *name ? ": " : "", name);
            view.countdownName = label;
            view.countdownTotal = static_cast<float>(current.timeoutSeconds);
            std::printf("OMOS: auto-boot slot %u in %u s\n", current.defaultSlot, current.timeoutSeconds);
            Clock::time_point end = Clock::now() + std::chrono::seconds(current.timeoutSeconds);
            bool cancelled = false;
            while (!cancelled) {
                gamepad::ButtonEvent event;
                while (NextEvent(&event)) {
                    if (event.pressed)
                        cancelled = true;
                }
                cancelled = cancelled || AnyHeld();
                float left = std::chrono::duration<float>(end - Clock::now()).count();
                if (cancelled || left <= 0)
                    break;
                view.countdownLeft = left;
                screen::Draw(view);
            }
            if (!cancelled) {
                std::printf("OMOS: auto-boot: booting slot %u\n", current.defaultSlot);
                Boot(current.defaultSlot);
            }
            std::printf("OMOS: auto-boot cancelled by a button\n");
            view.mode = screen::Mode::LIST;
            // Let go of the button that cancelled it, so it does not also act on the list.
            while (AnyHeld()) {
                gamepad::ButtonEvent ignored;
                while (NextEvent(&ignored)) {
                }
                screen::Draw(view);
            }
        }
    }

    bool ready = false;
    Clock::time_point lastDetect = Clock::now(), lastTemperatures = Clock::now();
    for (;;) {
        // A chip not found at start is looked for again once a second: the facts line shows what its ports read.
        if (device == nullptr && Clock::now() - lastDetect >= std::chrono::seconds(1)) {
            lastDetect = Clock::now();
            if (DetectDevice(Clock::duration::zero())) {
                StartDevice();
                BuildRows();
                if (chipSettings.Newer())
                    AskNewer();
            }
        }
        // The panel's temperatures, every few seconds (a read is about a millisecond on the SMBus).
        if (Clock::now() - lastTemperatures >= std::chrono::seconds(3)) {
            lastTemperatures = Clock::now();
            facts::ReadTemperatures(&view.console);
        }
        gamepad::ButtonEvent event;
        while (NextEvent(&event)) {
            if (event.pressed && device != nullptr)
                Press(event.button);
            else if (event.pressed)
                PressWithoutChip(event.button);
        }
        // The top of the browser follows memory units plugged in and pulled out.
        if (view.mode == screen::Mode::BROWSE && browsePlace.empty() && Clock::now() - lastSourceScan >= std::chrono::seconds(1)) {
            std::string selected = browseItems.empty() ? "" : browseItems[static_cast<size_t>(view.browseSelected)].name;
            LoadPlace(selected);
        }
        // A write the flash did not finish leaves its mode unknown: the driver holds, and so does the manager (addendum
        // v0.2, 4.6). The notice comes back whenever it is closed; only turning the console off ends it.
        if (device != nullptr && device->Faulted() && view.mode != screen::Mode::NOTICE) {
            static bool reported = false;  // the log line, once
            if (!reported) {
                std::printf("OMOS: driver stopped: holding until the console is turned off\n");
                reported = true;
            }
            device->SetLed(chip::Led::RED);
            Notice(false, "Flash driver stopped", "a flash write did not finish: turn the console off at its power button");
        }
        screen::Draw(view);
        if (device != nullptr && (view.mode == screen::Mode::LIST || view.mode == screen::Mode::CHOICE) && ScanNext())
            continue;
        if (!ready) {
            std::printf("READY\n");
            ready = true;
        }
    }
}
