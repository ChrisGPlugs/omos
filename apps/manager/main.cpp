// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The OMOS bank manager: the title OXOS's FLASHBOOT kernel boots from the chip's manager bank (Xenium bank 2, or the 1 MB
// Aladdin's 512 KiB bank). It finds the chip (src/chip), lists its user banks (slot, size, name, empty or used, a short
// SHA-256), boots one (A: the chip selects it, then a restart), renames one (X, on an
// on-screen keyboard), makes one the default (Y), and opens the tools (START): adding a BIOS from a file on the hard disk or a
// memory unit (picked in a folder browser; its size decides the bank, src/bankplan), replacing, copying, erasing and
// verifying one, each behind a question with NO first where something is lost, and a check that the flash guard refuses protected flash. With a default bank set it first counts down and
// boots it, unless a button is pressed or held. START shows the About box (the name and the credits for this chip).
//
// Every step is also printed ("OMOS: ..."), which a serial kernel puts on COM1 for the tests (tools/tests/xemu/).

#include <xodk.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "banks.hpp"
#include "net.hpp"
#include "../../src/bankplan/plan_text.hpp"
#include "../../src/console/console.hpp"
#include "../../src/eeprom/console/adapter.hpp"
#include "../../src/eeprom/service.hpp"
#include "../../src/files/files.hpp"
#include "../../src/hdd_security/console/adapter.hpp"
#include "../../src/install/install.hpp"
#include "../../src/pad_log/pad_log.hpp"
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

// What a browser asked for (docs/network.md): the plan it was shown, and the last result, for the page.
struct Web {
    unsigned plan = 0;                 // the plan's number; it goes up when a plan is made or what it was made from changes
    bool waiting = false;              // the plan waits for the browser's answer
    Clock::time_point since;           // when it was made: an image waits two minutes
    std::string peer;                  // the browser's address while its change runs; empty in a change made on the console
    unsigned resultId = 0;
    bool good = true;
    std::string title, detail;
} web;
constexpr auto WEB_PLAN_LIMIT = std::chrono::minutes(2);

void PublishState(bool now = false);

// --- The list

void BuildRows()
{
    view.rows.clear();
    std::array<uint8_t, 4> slots{};
    int count = device->ListBanks(current.layout, &slots);
    for (int i = 0; i < count; i++) {
        uint8_t slot = slots[static_cast<size_t>(i)];
        if (settings::HasNoRecord(current, slot))  // a settings reset left it out of the list (decision 65)
            continue;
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
        row.found = settings::IsFound(current, slot);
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
        if (done % 0x10000 == 0)  // for the tests, which check that the bar keeps moving
            std::printf("OMOS: progress: %s %lu/%lu\n", step, static_cast<unsigned long>(done), static_cast<unsigned long>(total));
        Clock::time_point now = Clock::now();
        if (now - lastFrame >= std::chrono::milliseconds(33)) {
            screen::Draw(view);
            lastFrame = now;
        }
        PublishState();
    };
}

void Notice(bool good, const std::string &question, const std::string &detail)
{
    web.good = good;
    web.title = question;
    web.detail = detail;
    web.resultId++;
    if (!web.peer.empty()) {  // the browser is told; the console is not left with a box to close
        std::printf("OMOS: web: %s: %s\n", question.c_str(), detail.c_str());
        view.status = question + ": " + detail;
        view.mode = screen::Mode::LIST;
        return;
    }
    view.mode = screen::Mode::NOTICE;
    view.good = good;
    view.question = question;
    view.detail = detail;
}

// --- Questions (answered in Answer, below)

enum class Pending : uint8_t {
    NONE, VERIFY, GUARD, REPLACE_SETTINGS, REPLACE_FOR_CHANGE,
    EEPROM_STORE, EEPROM_REPLACE, EEPROM_RESTORE, EEPROM_REMOVE, EEPROM_TO_DISK,
};
Pending pending = Pending::NONE;  // what the CONFIRM question is about
uint8_t pendingSlot = 0;          // the bank of a VERIFY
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

std::function<void(int)> choiceDone;  // what the CHOICE question's answer (its number) does

// A question with its answers in a list, the first, which changes nothing, selected first; B gives it too. lines: shown one under the
// other (a plan), or detail: one text.
void Choice(const std::string &question, const std::string &detail, std::vector<std::string> lines, std::vector<std::string> answers,
            const char *backLabel, std::function<void(int)> done)
{
    view.mode = screen::Mode::CHOICE;
    view.question = question;
    view.detail = detail;
    view.lines = std::move(lines);
    view.answers = std::move(answers);
    view.answer = 0;
    view.backLabel = backLabel;
    choiceDone = std::move(done);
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
    web.waiting = false;  // a plan made before this is out of date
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
    net::Stop();
    chip::Result r = console::BootSlot(*device, slot, console::Restart::RESET, [] {
        pad_log::Off();
        gamepad::Stop();
    });
    view.mode = screen::Mode::LIST;
    Notice(false, "Bank not selected: not restarting", std::string(chip::ResultName(r)) + (device->Faulted() ? "; turn the console off yourself" : ""));
}

// --- The tools

// A change of the banks: adding a BIOS, replacing, copying or erasing one. It is planned (src/bankplan), shown once with everything that is
// lost, and carried out in steps that a power cut cannot turn into a broken bank that looks good.
struct Job {
    bankplan::Purpose purpose = bankplan::Purpose::ADD;
    uint8_t from = 0;                 // the bank replaced, copied or erased
    std::string path;                 // the file of an ADD or a REPLACE
    bankplan::NewImage image;
    std::vector<uint8_t> removed;     // the images the owner gives up
    bankplan::State state;
    bankplan::Plan plan;
};
Job job;

bankplan::Sha256 HashImage(const uint8_t *data, size_t size)
{
    return banks::Sha256(std::span(data, size));
}

std::string SlotList(const std::vector<uint8_t> &slots)
{
    std::string text;
    for (uint8_t slot : slots)
        text += (text.empty() ? "" : ", ") + std::to_string(slot);
    return text.empty() ? "none" : text;
}

void EndJob()
{
    web.waiting = false;
    job = Job{};
}

// What happened to a job that stopped in step, for the notice.
void JobFailed(const bankplan::Report &report)
{
    const bankplan::Plan &plan = job.plan;
    std::string why = chip::ResultName(report.result);
    bool erase = job.purpose == bankplan::Purpose::ERASE;
    const char *title = job.purpose == bankplan::Purpose::COPY ? "Copy failed" : erase ? "Erase failed" : "Write failed";
    std::string from = "slot " + std::to_string(plan.moveFrom), to = "slot " + std::to_string(plan.moveTo);
    switch (report.step) {
    case bankplan::Step::CHECK:
        Notice(false, "Nothing was changed", report.sourceDamaged ? "the image in " + from + " differs from its record: it is damaged, so omos does not move it" : why);
        return;
    case bankplan::Step::FIRST_SAVE:
        if (report.result == chip::Result::NEWER_SETTINGS)
            Notice(false, "Nothing was changed", NEWER_SETTINGS_HELP);
        else if (report.result == chip::Result::FOREIGN_DATA || report.result == chip::Result::BACKUP_CONFLICT || report.result == chip::Result::NOT_QUALIFIED)
            Notice(false, "Nothing was changed", (plan.needsSettings ? "this change needs its steps saved in the settings: "
                                                                     : "this is the auto-boot bank, and auto-boot cannot be turned off first: ") + why);
        else
            Notice(false, "Nothing was changed", "the settings could not be saved first: " + why);
        return;
    case bankplan::Step::MOVE:
    case bankplan::Step::SWITCH:
        Notice(false, "The image was not moved", why + ". it is still in " + from + ". " + to + " is not finished: write it again or erase it");
        return;
    default:
        Notice(false, title, why + ". write the bank again or erase it" + (report.moved ? ". the moved image is in " + to : ""));
        return;
    }
}

void JobDone(const bankplan::Report &report)
{
    const bankplan::Plan &plan = job.plan;
    std::string detail;
    const char *title = "Written and checked";
    if (job.purpose == bankplan::Purpose::ERASE) {
        title = "Bank erased";
        detail = "it reads as empty";
    } else if (job.purpose == bankplan::Purpose::COPY) {
        title = "Copied and checked";
        detail = "slot " + std::to_string(plan.target) + " now holds slot " + std::to_string(job.from) + "'s image";
    } else {
        detail = "slot " + std::to_string(plan.target) + " now holds " + job.image.name;
    }
    if (report.moved)
        detail += ", and the moved image is in slot " + std::to_string(plan.moveTo);
    if (report.unsaved)
        detail += ". the settings were not saved: names hold until the restart";
    Notice(true, title, detail);
}

// Runs job.plan. consent: what the owner said about another firmware's data in the settings, once asked.
void RunJob(bank_change::Consent consent)
{
    const bankplan::Plan &plan = job.plan;
    bool erase = job.purpose == bankplan::Purpose::ERASE, copy = job.purpose == bankplan::Purpose::COPY;
    view.mode = screen::Mode::WORKING;
    device->SetLed(chip::Led::AMBER);
    banks::Progress draw = MakeProgress(erase ? "ERASING" : copy ? "COPYING" : "WRITING");
    bankplan::Step shown = bankplan::Step::CHECK;
    bankplan::Report report = bankplan::Run(*device, &current, plan, erase ? nullptr : &job.image, consent, HashImage,
                                            [&](bankplan::Step step, const char *what, uint32_t done, uint32_t total) {
        if (step != shown) {
            shown = step;
            std::printf("OMOS: step: %s\n", bankplan::StepName(step));
            view.workTitle = step == bankplan::Step::MOVE ? "MOVING SLOT " + std::to_string(plan.moveFrom) + " TO SLOT " + std::to_string(plan.moveTo)
                             : erase                      ? "ERASING SLOT " + std::to_string(job.from)
                             : step == bankplan::Step::ERASE ? "MAKING ROOM"
                                                             : (copy ? "COPYING INTO SLOT " : "WRITING SLOT ") + std::to_string(plan.target);
            if (!web.peer.empty())
                view.workTitle += " FOR " + web.peer;
        }
        draw(what, done, total);
    });
    device->SetLed(chip::Led::BLUE);
    const std::string first = plan.moveTo != 0 ? std::to_string(plan.moveTo) : SlotList(plan.changed);
    if (report.step == bankplan::Step::FIRST_SAVE && report.result == chip::Result::FOREIGN_DATA && consent == bank_change::Consent::ASK) {
        BuildRows();
        std::printf("OMOS: bank %s: before the change: %s, not marked\n", first.c_str(), chip::ResultName(report.result));
        changeWithConsent = RunJob;
        Ask(Pending::REPLACE_FOR_CHANGE, "Replace another firmware's settings?",
            "omos keeps track of a bank being changed in its settings, where another firmware's data is now: omos replaces it and does not import it");
        return;
    }
    if (report.step != bankplan::Step::CHECK) {
        const bank_change::Begun &begun = report.begun;
        chip::Result marking = begun.marked || report.step != bankplan::Step::FIRST_SAVE ? chip::Result::OK : report.result;
        std::printf("OMOS: bank %s: before the change: %s, %s%s\n", first.c_str(), chip::ResultName(marking),
                    begun.marked ? "marked not finished" : "not marked", begun.marked && begun.autoBoot ? ", auto-boot off until it is done" : "");
    }
    if (report.moved)
        std::printf("OMOS: moved %u -> %u\n", plan.moveFrom, plan.moveTo);
    // The change itself went well once the last save is reached.
    chip::Result change = report.step == bankplan::Step::LAST_SAVE || report.step == bankplan::Step::DONE ? chip::Result::OK : report.result;
    if (report.step != bankplan::Step::CHECK && report.step != bankplan::Step::FIRST_SAVE) {
        char hex[17];
        banks::FormatHash(report.sha256.data(), 8, hex);
        if (erase)
            std::printf("OMOS: erase %u: %s\n", job.from, chip::ResultName(change));
        else if (copy)
            std::printf("OMOS: copy %u -> %u: %s sha256 %s\n", job.from, plan.target, chip::ResultName(change), hex);
        else
            std::printf("OMOS: write %u from %s: %s sha256 %s\n", plan.target, job.path.c_str(), chip::ResultName(change), hex);
    } else {
        std::printf("OMOS: plan stopped at the %s: %s%s\n", bankplan::StepName(report.step), chip::ResultName(report.result),
                    report.sourceDamaged ? " (the image to move differs from its record)" : "");
    }
    const char *kind = erase ? "erase" : copy ? "copy" : "write";
    if (change == chip::Result::OK && consent == bank_change::Consent::WITHOUT_MARK)
        std::printf("OMOS: settings not saved (%s): another firmware's data is kept\n", kind);
    else if (change == chip::Result::OK)
        std::printf("OMOS: settings saved (%s): %s, sequence %lu, layout %u, default %u\n", kind, chip::ResultName(report.result),
                    static_cast<unsigned long>(current.sequence), current.layout, current.defaultSlot);
    // What was known of the banks that changed, or that share flash with one that did, is out of date.
    for (const chip::Slot &s : device->Slots()) {
        auto touches = [&](uint8_t slot) {
            const chip::Slot *other = slot != 0 ? device->FindSlot(slot) : nullptr;
            return other != nullptr && s.offset < other->offset + other->size && other->offset < s.offset + s.size;
        };
        bool stale = touches(plan.target) || touches(plan.moveTo);
        for (uint8_t slot : plan.changed)
            stale = stale || touches(slot);
        if (stale && s.id < scans.size())
            scans[s.id] = banks::BankState{};
    }
    settings::Loaded loaded;
    if (settings::Load(*device, &loaded) == chip::Result::OK)
        ShowLoaded(loaded);
    if (report.unsaved)
        view.settingsSource = "UNSAVED";
    BuildRows();
    if (change != chip::Result::OK)
        JobFailed(report);
    else if (report.step == bankplan::Step::LAST_SAVE || (report.unsaved && consent != bank_change::Consent::WITHOUT_MARK && report.result != chip::Result::NOT_QUALIFIED))
        Notice(false, "Settings not saved", chip::ResultName(report.result));
    else
        JobDone(report);
    EndJob();
}

// Shows job.plan in words and asks, NO first. back: where NO goes.
void AskPlan(screen::Mode back)
{
    std::string name = job.purpose == bankplan::Purpose::ERASE ? "" : job.image.name;
    uint32_t size = job.purpose == bankplan::Purpose::ERASE ? job.state.Find(job.from)->size : static_cast<uint32_t>(job.image.bytes.size());
    bankplan::Text text = bankplan::Describe(job.state, job.plan, job.purpose, name, size, job.from);
    std::printf("OMOS: plan: %s\n", text.question.c_str());
    for (const std::string &line : text.lines)
        std::printf("OMOS: plan: %s\n", line.c_str());
    Choice(text.question, "", text.lines, {"NO, CHANGE NOTHING", text.yes}, "NO", [back](int answer) {
        std::printf("OMOS: plan: %s\n", answer == 0 ? "no, nothing changed" : "yes");
        if (answer != 0) {
            RunJob(bank_change::Consent::ASK);
            return;
        }
        EndJob();
        view.mode = back;
    });
}

// What the banks hold now, for a plan; a notice when they cannot be read.
bool ReadBanks()
{
    chip::Result r = bankplan::ReadState(*device, current, &job.state);
    if (r != chip::Result::OK)
        Notice(false, "The banks could not be read", chip::ResultName(r));
    return r == chip::Result::OK;
}

// The list of images to remove, and how much is still needed.
void ShowPicks()
{
    view.picks.clear();
    for (uint8_t slot : bankplan::Removable(job.state)) {
        const bankplan::Bank *bank = job.state.Find(slot);
        screen::PickRow row;
        row.slot = slot;
        row.size = bank->size;
        row.name = settings::NameOf(current, slot);
        row.isDefault = current.defaultSlot == slot;
        row.picked = std::find(job.removed.begin(), job.removed.end(), slot) != job.removed.end();
        view.picks.push_back(row);
    }
    view.pickNote = job.plan.Ready() ? "ENOUGH ROOM: START SHOWS THE PLAN" : bankplan::WhyNot(job.state, job.plan);
    view.pickReady = job.plan.Ready();
}

void PlanJob()
{
    uint8_t replace = job.purpose == bankplan::Purpose::REPLACE ? job.from : 0;
    job.plan = bankplan::MakePlan(*device, job.state, {static_cast<uint32_t>(job.image.bytes.size()), job.removed, replace, 0});
}

// The plan for the image in job; when only one choice of images to remove exists, with that one made.
void PlanImage()
{
    if (job.purpose == bankplan::Purpose::REPLACE)
        job.removed = {job.from};
    PlanJob();
    if (!job.plan.Ready()) {
        std::vector<uint8_t> all;
        uint8_t replace = job.purpose == bankplan::Purpose::REPLACE ? job.from : 0;
        if (bankplan::OnlyChoice(*device, job.state, {static_cast<uint32_t>(job.image.bytes.size()), job.removed, replace, 0}, &all)) {
            job.removed = all;
            PlanJob();
        }
    }
}

// The image is read: its plan, or the images to pick from when there is not enough room.
void PlaceImage()
{
    PlanImage();
    if (job.plan.Ready()) {
        AskPlan(screen::Mode::BROWSE);
        return;
    }
    ShowPicks();
    view.pick = 0;
    view.pickTitle = "Not enough room for " + job.image.name + " (" + bankplan::SizeText(job.image.bytes.size()) + ")";
    view.mode = screen::Mode::PICK;
    std::printf("OMOS: pick what to remove: slots %s: %s\n", SlotList(bankplan::Removable(job.state)).c_str(), view.pickNote.c_str());
}

void PickPress(Button button)
{
    int count = static_cast<int>(view.picks.size());
    switch (button) {
    case Button::DPAD_UP: view.pick = (view.pick + count - 1) % count; break;
    case Button::DPAD_DOWN: view.pick = (view.pick + 1) % count; break;
    case Button::A: {
        uint8_t slot = view.picks[static_cast<size_t>(view.pick)].slot;
        if (job.purpose == bankplan::Purpose::REPLACE && slot == job.from)
            break;  // the image being replaced goes in any case
        if (std::erase(job.removed, slot) == 0)
            job.removed.push_back(slot);
        PlanJob();
        ShowPicks();
        std::printf("OMOS: picked: slots %s: %s\n", SlotList(job.removed).c_str(), view.pickNote.c_str());
        break;
    }
    case Button::START:
        if (job.plan.Ready())
            AskPlan(screen::Mode::BROWSE);
        break;
    case Button::B:
    case Button::BACK:
        std::printf("OMOS: pick: left, nothing changed\n");
        EndJob();
        view.mode = button == Button::B ? screen::Mode::BROWSE : screen::Mode::LIST;
        break;
    default: break;
    }
}

void AskErase(uint8_t slot)
{
    EndJob();
    job.purpose = bankplan::Purpose::ERASE;
    job.from = slot;
    if (!ReadBanks())
        return;
    job.plan = bankplan::MakeErasePlan(job.state, slot);
    AskPlan(screen::Mode::LIST);
}

// COPY picks its place by the same rules as ADD, and never removes an image.
void AskCopy(uint8_t slot)
{
    const chip::Slot *s = device->FindSlot(slot);
    EndJob();
    job.purpose = bankplan::Purpose::COPY;
    job.from = slot;
    if (!ReadBanks())
        return;
    job.plan = bankplan::MakePlan(*device, job.state, {s->size, {}, 0, slot});
    if (!job.plan.Ready()) {
        std::printf("OMOS: copy: no room for slot %u (%lu bytes)\n", slot, static_cast<unsigned long>(s->size));
        Notice(false, "No room for a copy", "a copy needs " + bankplan::SizeText(s->size) + " of free space in one place. erase a bank first: a copy never removes an image");
        return;
    }
    view.mode = screen::Mode::WORKING;
    banks::Progress progress = MakeProgress("READING THE BANK");
    job.image.name = settings::NameOf(current, slot);
    chip::Result r = banks::ReadImage(*device, slot, &job.image.bytes, progress);
    if (r != chip::Result::OK) {
        Notice(false, "The bank could not be read", chip::ResultName(r));
        return;
    }
    AskPlan(screen::Mode::LIST);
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

// Whether the chip has a bank of size, and the sizes it takes, for the browser.
bool HasBankOf(uint64_t size)
{
    for (const chip::Slot &s : device->Slots()) {
        if (device->IsUserSlot(s.id) && s.size == size)
            return true;
    }
    return false;
}

// Reads the whole file at path before anything is planned, so that a read error leaves the flash untouched, and places it.
void PlaceFile(const std::string &path, uint64_t size)
{
    view.mode = screen::Mode::WORKING;
    view.workTitle = "READING THE FILE";
    view.workStep = "";
    view.workFraction = 0;
    screen::Draw(view);
    job.path = path;
    job.removed.clear();
    std::string error;
    if (!files::Read(path, static_cast<uint32_t>(size), &job.image.bytes, &error) || job.image.bytes.size() != size) {
        std::printf("OMOS: %s: not read (%s, %zu bytes)\n", path.c_str(), error.c_str(), job.image.bytes.size());
        Notice(false, "The file could not be read", error.empty() ? "its size changed" : error);
        return;
    }
    // The bank takes the file's name, without its folder and extension.
    std::string name = files::Shown(path.substr(path.find_last_of("\\:") + 1));
    if (size_t dot = name.rfind('.'); dot != std::string::npos && dot > 0)
        name.resize(dot);
    name.resize(std::min(name.size(), static_cast<size_t>(settings::NAME_LENGTH)));
    job.image.name = name;
    if (ReadBanks())
        PlaceImage();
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
    case Pending::VERIFY: DoVerify(pendingSlot); break;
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

// Lists browsePlace again into the view, keeping the selection on the same name when it is still there.
void LoadPlace(const std::string &select = "")
{
    std::string error;
    bool listed = files::List(browsePlace, &browseItems, &error);
    view.browseRows.clear();
    view.browseSelected = 0;
    for (size_t i = 0; i < browseItems.size(); i++) {
        const files::Item &item = browseItems[i];
        screen::BrowseRow row;
        bool source = browsePlace.empty();
        row.label = item.folder && !source ? item.label + "\\" : item.label;
        row.detail = source ? "" : item.folder ? "FOLDER" : bankplan::SizeText(item.size);
        row.folder = item.folder;
        row.fits = !item.folder && HasBankOf(item.size);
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
    view.browseNote = !listed || !error.empty() ? error : !browseItems.empty() ? "" : browsePlace.empty() ? "no hard disk, memory unit or USB stick found"
                                                                                                         : "this folder is empty";
    lastSourceScan = Clock::now();
}

// For ADD A BIOS, or with replace, REPLACE THIS BIOS: the file's size decides the bank.
uint8_t browseReplace = 0;

void OpenBrowser(uint8_t replace)
{
    files::Start();
    browseReplace = replace;
    view.browseTitle = (replace != 0 ? "Replace slot " + std::to_string(replace) : std::string("Add a BIOS")) +
                       (view.aladdin ? ": a 256 KB file" : ": a 256 KB, 512 KB or 1 MB file");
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
        if (!HasBankOf(item.size)) {
            std::printf("OMOS: add: %s is %llu bytes: no bank of this size\n", path.c_str(), static_cast<unsigned long long>(item.size));
            view.browseNote = "this file is " + bankplan::SizeText(item.size) +
                              (view.aladdin ? ": the 1 MB Aladdin has one 256 KB bank" : ": a bank takes 256 KB, 512 KB or 1 MB");
            break;
        }
        view.browseNote.clear();
        EndJob();
        job.purpose = browseReplace != 0 ? bankplan::Purpose::REPLACE : bankplan::Purpose::ADD;
        job.from = browseReplace;
        PlaceFile(path, item.size);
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

// The tools that make sense on the selected row: ADD A BIOS from any row; COPY and REPLACE only for a whole image. The 1 MB Aladdin has one
// user bank, so nothing to copy to.
void ListTools()
{
    const screen::Row &row = Selected();
    bool image = !row.tsop && row.scanned && !row.erased && !row.unfinished;
    view.tools = {screen::TOOL_ADD};
    if (image)
        view.tools.push_back(screen::TOOL_REPLACE);
    if (image && !view.aladdin)
        view.tools.push_back(screen::TOOL_COPY);
    if (!row.tsop) {
        view.tools.push_back(screen::TOOL_ERASE);
        view.tools.push_back(screen::TOOL_VERIFY);
    }
    view.tools.push_back(screen::TOOL_GUARD);
}

void OpenTool(int tool)
{
    uint8_t slot = Selected().slot;
    char text[80];
    bool changes = tool != screen::TOOL_VERIFY && tool != screen::TOOL_GUARD;
    if (changes && KeepsNewer(screen::ToolName(tool)))
        return;
    switch (tool) {
    case screen::TOOL_ADD: OpenBrowser(0); return;
    case screen::TOOL_REPLACE: OpenBrowser(slot); return;
    case screen::TOOL_COPY: AskCopy(slot); return;
    case screen::TOOL_ERASE: AskErase(slot); return;
    case screen::TOOL_VERIFY:
        pendingSlot = slot;
        std::snprintf(text, sizeof(text), "Verify slot %u?", slot);
        Ask(Pending::VERIFY, text, "reads the bank and checks it against its record");
        return;
    default:
        Ask(Pending::GUARD, "Check the flash guard?", "tries to write protected flash: every try must be refused");
        return;
    }
}

// --- The keyboard

size_t editLimit = 0;
std::function<std::string(const std::string &)> editDone;  // takes the text: "" when it is good, else what is wrong with it

void OpenTextBox(const std::string &title, const std::string &text, const char *hint, size_t limit, std::function<std::string(const std::string &)> done)
{
    view.editTitle = title;
    view.editText = text;
    view.editHint = hint;
    editLimit = limit;
    editDone = std::move(done);
    view.keyRow = 0;
    view.keyColumn = 0;
    view.mode = screen::Mode::KEYBOARD;
}

void SaveText()
{
    view.mode = screen::Mode::LIST;
    auto done = std::exchange(editDone, nullptr);
    if (std::string wrong = done(view.editText); !wrong.empty())
        Notice(false, "Not changed", wrong);
}

void SaveName(const std::string &name);

void OpenKeyboard()
{
    if (KeepsNewer("RENAME"))
        return;
    OpenTextBox("RENAME BANK", settings::NameOf(current, Selected().slot), "NO NAME", settings::NAME_LENGTH, [](const std::string &name) {
        SaveName(name);
        return std::string();
    });
}

void SaveName(const std::string &name)
{
    uint8_t slot = Selected().slot;
    settings::Rename(&current, slot, name.c_str());
    std::printf("OMOS: rename %u: \"%s\"\n", slot, settings::NameOf(current, slot));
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
            if (key == 0 && view.editText.size() < editLimit)
                view.editText += ' ';
            else if (key == 1 && !view.editText.empty())
                view.editText.pop_back();
            else if (key == 2)
                SaveText();
        } else if (view.editText.size() < editLimit) {
            view.editText += screen::KeyAt(view.keyRow, view.keyColumn);
        }
        break;
    case Button::B:
        if (!view.editText.empty())
            view.editText.pop_back();
        break;
    case Button::START: SaveText(); break;
    case Button::BACK: view.mode = screen::Mode::LIST; break;
    default: break;
    }
    if (view.keyRow == LAST_ROW)
        view.keyColumn = std::min(view.keyColumn / 5, 2) * 5;
}

// --- The settings of a newer OMOS (decision 63)

// The owner's choice at every start with such settings on the chip: keep them (the first answer), or, asked again, reset them.
void KeepNewer()
{
    std::printf("OMOS: settings: the newer OMOS's settings are kept\n");
}

void ResetNewer();

void AskNewerReset()
{
    std::printf("OMOS: settings: reset: asking again\n");
    std::vector<std::string> lines = {"LOST: BANK NAMES, AUTO-BOOT AND ALL OTHER SETTINGS.",
                                      "EVERY BANK EXCEPT TSOP LEAVES THE LIST. ITS SPACE WILL BE REUSED FOR NEW IMAGES; NOTHING IS ERASED UNTIL THEN."};
    if (chipSettings.newerBackup == settings::NewerBackup::UNKNOWN)
        lines.push_back("AN EEPROM BACKUP IN THEM CANNOT BE READ BY THIS OMOS AND IS LOST: SAVE THE EEPROM TO THE HARD DISK FIRST (EEPROM TAB, X).");
    else if (chipSettings.newerBackup == settings::NewerBackup::READABLE)
        lines.push_back("THE EEPROM BACKUP STORED IN THE SETTINGS IS KEPT.");
    Choice("Reset the settings?", "", std::move(lines), {"NO, KEEP THEM", "YES, RESET THE SETTINGS"}, "KEEP", [](int answer) {
        if (answer == 0)
            KeepNewer();
        else
            ResetNewer();
    });
}

void AskNewer()
{
    std::string by = chipSettings.newerWriter[0] ? std::string("omos ") + chipSettings.newerWriter.data()
                                                 : "a newer omos (settings format " + std::to_string(std::max(chipSettings.newerA, chipSettings.newerB)) + ")";
    std::printf("OMOS: settings: saved by %s: asking\n", by.c_str());
    std::vector<std::string> answers = {"KEEP THEM"};
    if (device->SettingsWritable())
        answers.push_back("RESET THE SETTINGS");
    Choice("Settings from a newer OMOS",
           "the settings on this chip were saved by " + by + ". this is omos " + VERSION +
               ", which cannot read them. keep them: banks still boot, but no setting or bank can be changed here, and auto-boot is off.",
           {}, std::move(answers), "KEEP", [](int answer) {
        if (answer == 0)
            KeepNewer();
        else
            AskNewerReset();
    });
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
        Notice(true, "Settings reset", "only tsop is listed now. no bank was erased: add a bios to use the space");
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
    std::exchange(choiceDone, nullptr)(view.answer);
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
            Notice(false, "This bank is empty", "add a bios first (start)");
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
    case Button::START: {
        ListTools();
        view.tool = 0;
        view.mode = screen::Mode::TOOLS;
        std::string names;
        for (int tool : view.tools)
            names += std::string(names.empty() ? "" : ", ") + screen::ToolName(tool);
        std::printf("OMOS: tools: %s\n", names.c_str());
        break;
    }
    default: break;
    }
}

void MenuPress(Button button)
{
    int count = static_cast<int>(view.tools.size());
    switch (button) {
    case Button::DPAD_UP: view.tool = (view.tool + count - 1) % count; break;
    case Button::DPAD_DOWN: view.tool = (view.tool + 1) % count; break;
    case Button::B:
    case Button::BACK: view.mode = screen::Mode::LIST; break;
    case Button::A: OpenTool(view.tools[static_cast<size_t>(view.tool)]); break;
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
    static const char *const NAMES[screen::TAB_COUNT] = {"banks", "settings", "eeprom", "hard disk", "network", "about"};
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

// --- Restart and power off (BACK on the tabs)

void AskPower()
{
    std::printf("OMOS: power: asking\n");
    std::vector<std::string> answers = {"CANCEL", "RESTART OMOS", "POWER OFF", "POWER OFF AND ON"};
    if (device != nullptr && device->Faulted())
        answers = {"CANCEL", "POWER OFF"};  // the driver stopped: no restart (addendum v0.2, 4.6)
    Choice("Restart or power off?", web.waiting ? "a browser has sent an image that is not written yet: it will be lost" : "", {}, answers, "CANCEL", [answers](int answer) {
        if (answer == 0)
            return;
        const std::string &chosen = answers[static_cast<size_t>(answer)];
        std::printf("OMOS: power: %s\n", chosen.c_str());
        view.mode = screen::Mode::BOOTING;
        view.workTitle = chosen;
        view.workStep = "";
        screen::Draw(view);
        screen::Draw(view);
        net::Stop();
        pad_log::Off();
        if (chosen == "POWER OFF") {
            console::PowerOff();
            std::this_thread::sleep_for(std::chrono::seconds(10));
            view.mode = screen::Mode::LIST;
            Notice(false, "The console did not power off", "turn it off at its power button");
            return;
        }
        if (device == nullptr)
            console::RestartOnly();
        chip::Result r = console::BootSlot(*device, chip::SLOT_BOOT, chosen == "RESTART OMOS" ? console::Restart::RESET : console::Restart::POWER_CYCLE);
        view.mode = screen::Mode::LIST;
        Notice(false, "Not restarting", std::string(chip::ResultName(r)) + ": turn the console off at its power button");
    });
}

// --- The network's settings and its tab

std::string AddressText(const std::array<uint8_t, 4> &a)
{
    char text[16];
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u", a[0], a[1], a[2], a[3]);
    return a == std::array<uint8_t, 4>{} ? std::string() : text;
}

// Text as an address; an empty one is none, where that is allowed.
bool ReadAddress(const std::string &text, bool allowNone, std::array<uint8_t, 4> *address)
{
    *address = {};
    if (text.empty())
        return allowNone;
    unsigned part[4];
    char rest = 0;
    if (std::sscanf(text.c_str(), "%3u.%3u.%3u.%3u%c", &part[0], &part[1], &part[2], &part[3], &rest) != 4)
        return false;
    for (size_t i = 0; i < 4; i++) {
        if (part[i] > 255)
            return false;
        (*address)[i] = static_cast<uint8_t>(part[i]);
    }
    return true;
}

void SaveNetwork(const settings::Network &network)
{
    bool first = current.network == settings::Network{} && network != settings::Network{};
    current.network = network;
    view.webServer = network.webServer;
    net::Apply(network);
    if (SaveSettings("network") && first)
        Notice(true, "Saved", "omos 0.1 cannot read settings with a network change: it asks to keep or reset them");
}

// The fixed address, one text after another; nothing is saved before the last. The network's own answers are offered first.
struct AddressForm {
    settings::Network network;
    std::array<std::string, 4> texts;
} form;

void AskAddress(size_t step)
{
    static const char *const TITLES[] = {"CONSOLE'S ADDRESS", "NETWORK MASK", "GATEWAY", "DNS SERVER"};
    OpenTextBox(TITLES[step], form.texts[step], step < 2 ? "192.168.1.50" : "NONE", 15, [step](const std::string &text) -> std::string {
        settings::Network &n = form.network;
        std::array<uint8_t, 4> *fields[] = {&n.address, &n.mask, &n.gateway, &n.dns1};
        if (!ReadAddress(text, step >= 2, fields[step]))
            return "this is not an address: four numbers from 0 to 255 with dots between them";
        if (step == 1 && !settings::IsAddressUsable(n.address, n.mask))
            return "this address and mask do not go together";
        if (step < 3) {
            AskAddress(step + 1);
            return "";
        }
        n.fixedAddress = true;
        std::printf("OMOS: network: fixed address %s\n", AddressText(n.address).c_str());
        SaveNetwork(n);
        return "";
    });
}

void OpenNetMenu()
{
    if (device == nullptr || KeepsNewer("NETWORK SETTINGS"))
        return;
    const settings::Network &n = current.network;
    view.netItems = {n.webServer ? "TURN THE WEB SERVER OFF" : "TURN THE WEB SERVER ON", n.fixedAddress ? "ADDRESS: AUTOMATIC" : "ADDRESS: FIXED...", "TIME SERVER...",
                     "SET THE CLOCK NOW"};
    view.netItem = 0;
    view.mode = screen::Mode::NET_MENU;
    std::printf("OMOS: network: menu\n");
}

void NetMenuPress(Button button)
{
    int count = static_cast<int>(view.netItems.size());
    settings::Network n = current.network;
    switch (button) {
    case Button::DPAD_UP: view.netItem = (view.netItem + count - 1) % count; return;
    case Button::DPAD_DOWN: view.netItem = (view.netItem + 1) % count; return;
    case Button::B:
    case Button::BACK: view.mode = screen::Mode::LIST; return;
    case Button::A: break;
    default: return;
    }
    view.mode = screen::Mode::LIST;
    if (view.netItem == 0) {
        n.webServer = !n.webServer;
        std::printf("OMOS: network: web server %s\n", n.webServer ? "on" : "off");
        SaveNetwork(n);
    } else if (view.netItem == 1 && n.fixedAddress) {
        n.fixedAddress = false;
        n.address = n.mask = n.gateway = n.dns1 = n.dns2 = {};
        std::printf("OMOS: network: automatic address\n");
        SaveNetwork(n);
    } else if (view.netItem == 1) {
        net::Status now = net::GetStatus();
        form.network = n;
        form.texts = {now.address, now.mask, now.gateway, now.dns1};
        AskAddress(0);
    } else if (view.netItem == 2) {
        OpenTextBox("TIME SERVER", n.timeServer.data(), "TIME.CLOUDFLARE.COM", settings::HOST_LENGTH, [](const std::string &text) -> std::string {
            if (!text.empty() && !settings::IsHostName(text.c_str()))
                return "this is not a server's name";
            settings::Network changed = current.network;
            changed.timeServer = {};
            std::copy(text.begin(), text.end(), changed.timeServer.begin());
            std::printf("OMOS: network: time server %s\n", text.empty() ? "default" : text.c_str());
            SaveNetwork(changed);
            return "";
        });
    } else {
        net::SetClockNow();
    }
}

// The NETWORK tab's lines, made again while it is shown.
void ShowNetwork()
{
    using report::Tone;
    net::Status now = net::GetStatus();
    std::vector<report::Line> &lines = view.networkLines;
    lines.clear();
    bool up = now.link == net::Link::UP;
    lines.push_back({"STATE", up ? "CONNECTED" : now.link == net::Link::NO_CABLE ? "NO CABLE" : now.link == net::Link::NO_ADDRESS ? "NO ADDRESS: IS THE CABLE IN?" : "STARTING...",
                     up ? Tone::GOOD : now.link == net::Link::STARTING ? Tone::DIM : Tone::WARN});
    if (up) {
        lines.push_back({"ADDRESS", now.address, Tone::NORMAL});
        lines.push_back({"FROM", now.source, Tone::DIM});
        lines.push_back({"GATEWAY", now.gateway.empty() ? "NONE" : now.gateway, Tone::DIM});
        lines.push_back({"DNS SERVER", now.dns1.empty() ? "NONE" : now.dns1, Tone::DIM});
    }
    lines.push_back({"WEB SERVER", "", Tone::HEADING});
    if (!current.network.webServer) {
        lines.push_back({"STATE", "OFF", Tone::NORMAL});
    } else {
        lines.push_back({"OPEN", now.serving && up ? "HTTP://" + now.address + "/" : "WAITING FOR THE NETWORK", now.serving && up ? Tone::GOOD : Tone::WARN});
        lines.push_back({"", "ANYONE ON THIS NETWORK CAN CHANGE THE BANKS WHILE IT IS ON", Tone::WARN});
    }
    lines.push_back({"CLOCK", "", Tone::HEADING});
    static const std::optional<xodk::console::settings::TimeZone> zone = xodk::console::settings::GetTimeZone();
    bool zoned = zone && zone->standardName[0] != 0;
    std::time_t seconds = std::time(nullptr);
    std::tm *local = zoned ? std::localtime(&seconds) : std::gmtime(&seconds);
    char text[48] = "";
    std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", local);
    lines.push_back({"TIME", std::string(text) + " " + (!zoned ? "UTC (NO TIME ZONE SET)" : local->tm_isdst > 0 ? zone->daylightName : zone->standardName), Tone::NORMAL});
    lines.push_back({"SET FROM", now.timeServer, Tone::DIM});
    lines.push_back({"STATE", now.clock == net::ClockState::SET ? "SET" : now.clock == net::ClockState::FAILED ? "NO ANSWER: TRYING AGAIN EACH MINUTE" : "WAITING FOR THE NETWORK",
                     now.clock == net::ClockState::SET ? Tone::GOOD : now.clock == net::ClockState::FAILED ? Tone::WARN : Tone::DIM});
}

// A press while nothing is over the tabs.
void ListLevelPress(Button button, bool chip)
{
    if (TabPress(button))
        return;
    if (button == Button::BACK) {
        AskPower();
        return;
    }
    switch (view.tab) {
    case screen::TAB_BANKS:
        if (chip)
            ListPress(button);
        break;
    case screen::TAB_EEPROM:
    case screen::TAB_DISK: ReportPress(button); break;
    case screen::TAB_SETTINGS:
    case screen::TAB_NETWORK:
        if (button == Button::X)
            OpenNetMenu();
        break;
    default: break;
    }
}

void Press(Button button)
{
    switch (view.mode) {
    case screen::Mode::LIST: ListLevelPress(button, true); break;
    case screen::Mode::TOOLS: MenuPress(button); break;
    case screen::Mode::PICK: PickPress(button); break;
    case screen::Mode::BROWSE: BrowsePress(button); break;
    case screen::Mode::EEPROM_MENU: EepromMenuPress(button); break;
    case screen::Mode::CONFIRM:
        if (button == Button::A || button == Button::B)
            Answer(button == Button::A);
        break;
    case screen::Mode::CHOICE: ChoicePress(button); break;
    case screen::Mode::NOTICE:
        if (button == Button::A || button == Button::B || button == Button::START || button == Button::BACK)
            view.mode = screen::Mode::LIST;
        break;
    case screen::Mode::KEYBOARD: KeyboardPress(button); break;
    case screen::Mode::NET_MENU: NetMenuPress(button); break;
    default: break;
    }
}

// With no chip found the bank list is empty and its buttons do nothing, but the tabs still change, and the EEPROM and
// HARD DISK tabs, which need no chip, still work.
void PressWithoutChip(Button button)
{
    if (view.mode == screen::Mode::LIST)
        ListLevelPress(button, false);
    else if (view.mode == screen::Mode::CHOICE)
        ChoicePress(button);
    else if (view.mode == screen::Mode::NOTICE)
        view.mode = screen::Mode::LIST;
}

// --- The web page's commands (docs/network.md sections 5 and 6). They run here, on the manager's own thread, by the same plans and
// saves as the console's buttons; net.cpp keeps the network away from the chip.

// Why no command is taken now, for the page; "" when one is.
std::string WebBusy()
{
    if (device == nullptr)
        return "no modchip was found";
    if (device->Faulted())
        return "the flash driver stopped: turn the console off at its power button";
    if (chipSettings.Newer())
        return NEWER_SETTINGS_HELP;
    if (view.mode == screen::Mode::WORKING)
        return "a change is running";
    if (view.mode != screen::Mode::LIST && view.mode != screen::Mode::COUNTDOWN)
        return "the console is in use: close what is open there first";
    return "";
}

std::string WebState()
{
    using http::Quote;
    std::string text = "{\"version\":" + Quote(VERSION) + ",\"chip\":" + Quote(view.chipName) + ",\"busy\":" + Quote(WebBusy()) + ",\"foreign\":" +
                       (chipSettings.foreignA || chipSettings.foreignB ? "true" : "false");
    bool counting = view.mode == screen::Mode::COUNTDOWN;
    text += ",\"countdown\":" + std::to_string(counting ? static_cast<int>(view.countdownLeft) + 1 : -1) + ",\"starts\":" + Quote(view.countdownName) + ",\"banks\":[";
    bool first = true;
    for (const screen::Row &row : view.rows) {
        if (row.tsop)
            continue;
        const char *holds = row.unfinished ? "Not finished: write it again or erase it" : !row.scanned ? "Reading" : row.erased ? "Empty" : row.found ? "Found, no record" : "An image";
        text += std::string(first ? "" : ",") + "{\"slot\":" + std::to_string(row.slot) + ",\"size\":" + std::to_string(row.size) + ",\"name\":" + Quote(row.name) +
                ",\"holds\":" + Quote(holds) + ",\"hash\":" + Quote(row.scanned && !row.erased ? row.hash : "") + ",\"auto\":" + (row.isDefault ? "true" : "false") + "}";
        first = false;
    }
    text += "],\"work\":";
    if (view.mode == screen::Mode::WORKING)
        text += "{\"title\":" + Quote(view.workTitle) + ",\"step\":" + Quote(view.workStep) + ",\"done\":" + std::to_string(std::clamp(view.workFraction, 0.0f, 1.0f)) + "}";
    else
        text += "null";
    text += ",\"result\":{\"id\":" + std::to_string(web.resultId) + ",\"good\":" + (web.good ? "true" : "false") + ",\"title\":" + Quote(web.title) + ",\"detail\":" +
            Quote(web.detail) + "}}";
    return text;
}

// Gives the page the state, a few times a second at most, or now.
void PublishState(bool now)
{
    static Clock::time_point last;
    if (!now && Clock::now() - last < std::chrono::milliseconds(200))
        return;
    last = Clock::now();
    std::vector<uint32_t> sizes;
    if (device != nullptr) {
        for (const chip::Slot &s : device->Slots()) {
            if (device->IsUserSlot(s.id))
                sizes.push_back(s.size);
        }
        std::sort(sizes.begin(), sizes.end());
        sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
    }
    net::Publish(WebState(), WebBusy(), std::move(sizes));
}

// The plan in job, for the page; it waits for the browser's answer.
net::Answer WebPlan()
{
    using http::Quote;
    web.plan++;
    web.waiting = true;
    web.since = Clock::now();
    std::string text = "{\"plan\":" + std::to_string(web.plan);
    if (!job.plan.Ready()) {
        ShowPicks();
        text += ",\"ready\":false,\"question\":" + Quote("Not enough room for " + job.image.name + " (" + bankplan::SizeText(job.image.bytes.size()) + ")") + ",\"note\":" +
                Quote(view.pickNote) + ",\"picks\":[";
        for (size_t i = 0; i < view.picks.size(); i++) {
            const screen::PickRow &row = view.picks[i];
            text += std::string(i == 0 ? "" : ",") + "{\"slot\":" + std::to_string(row.slot) + ",\"size\":" + std::to_string(row.size) + ",\"name\":" + Quote(row.name) +
                    ",\"auto\":" + (row.isDefault ? "true" : "false") + ",\"picked\":" + (row.picked ? "true" : "false") + "}";
        }
        return {200, text + "]}"};
    }
    bool erase = job.purpose == bankplan::Purpose::ERASE;
    uint32_t size = erase ? job.state.Find(job.from)->size : static_cast<uint32_t>(job.image.bytes.size());
    bankplan::Text words = bankplan::Describe(job.state, job.plan, job.purpose, erase ? "" : job.image.name, size, job.from);
    if (chipSettings.foreignA || chipSettings.foreignB)
        words.lines.push_back("LOST: ANOTHER FIRMWARE'S SETTINGS, WHERE OMOS KEEPS ITS OWN");
    std::printf("OMOS: web: plan %u: %s\n", web.plan, words.question.c_str());
    text += ",\"ready\":true,\"question\":" + Quote(words.question) + ",\"yes\":" + Quote(words.yes) + ",\"lines\":[";
    for (size_t i = 0; i < words.lines.size(); i++)
        text += std::string(i == 0 ? "" : ",") + Quote(words.lines[i]);
    return {200, text + "]}"};
}

// A listed bank the request names, or nullptr.
const screen::Row *WebSlot(const http::Request &request, const char *name)
{
    long slot = request.Number(name, 9);
    for (const screen::Row &row : view.rows) {
        if (!row.tsop && row.slot == slot)
            return &row;
    }
    return nullptr;
}

// Carries out a command, or makes its plan. *runPlan: the plan is to run once the browser has its answer.
net::Answer WebCommand(net::Command &command, bool *runPlan)
{
    const http::Request &request = command.request;
    const std::string &path = request.path;
    if (std::string busy = WebBusy(); !busy.empty())
        return {409, busy};
    if (view.mode == screen::Mode::COUNTDOWN)
        return {409, "the console is about to start its auto-boot bank: choose to stay in omos first"};
    if (path == "/api/stay")
        return {200, "{}"};
    if (path == "/api/cancel") {
        EndJob();
        return {200, "{}"};
    }
    const screen::Row *row = WebSlot(request, "slot");
    if (path == "/api/upload" || path == "/api/erase") {
        bool erase = path == "/api/erase";
        const screen::Row *replaced = erase ? row : WebSlot(request, "replace");
        if (erase ? row == nullptr : replaced == nullptr && request.Number("replace", 0) != 0 && !request.Get("replace").empty())
            return {400, "there is no such bank"};
        EndJob();
        job.purpose = erase ? bankplan::Purpose::ERASE : replaced != nullptr ? bankplan::Purpose::REPLACE : bankplan::Purpose::ADD;
        job.from = replaced != nullptr ? replaced->slot : 0;
        job.path = "browser " + command.peer;
        job.image.bytes = std::move(command.image);
        job.image.name = files::Shown(request.Get("name")).substr(0, settings::NAME_LENGTH);
        if (chip::Result r = bankplan::ReadState(*device, current, &job.state); r != chip::Result::OK) {
            EndJob();
            return {409, std::string("the banks could not be read: ") + chip::ResultName(r)};
        }
        if (erase)
            job.plan = bankplan::MakeErasePlan(job.state, job.from);
        else
            PlanImage();
        return WebPlan();
    }
    if (path == "/api/pick" || path == "/api/apply") {
        if (!web.waiting || request.Number("plan", 999999999) != static_cast<long>(web.plan))
            return {409, "the banks changed, or this waited too long: start again"};
        if (path == "/api/apply") {
            if (!job.plan.Ready())
                return {400, "there is not enough room yet"};
            *runPlan = true;
            return {202, "{}"};
        }
        job.removed = job.purpose == bankplan::Purpose::REPLACE ? std::vector<uint8_t>{job.from} : std::vector<uint8_t>{};
        std::vector<uint8_t> removable = bankplan::Removable(job.state);
        for (char c : request.Get("remove")) {
            uint8_t slot = static_cast<uint8_t>(c - '0');
            if (std::find(removable.begin(), removable.end(), slot) != removable.end() && std::find(job.removed.begin(), job.removed.end(), slot) == job.removed.end())
                job.removed.push_back(slot);
        }
        PlanJob();
        return WebPlan();
    }
    if ((chipSettings.foreignA || chipSettings.foreignB) && request.Get("foreign") != "replace")
        return {409, "another firmware's settings are where omos keeps its own: they are replaced only when you say so"};
    if (path == "/api/rename") {
        if (row == nullptr)
            return {400, "there is no such bank"};
        settings::Rename(&current, row->slot, files::Shown(request.Get("name")).c_str());
        std::printf("OMOS: web: rename %u: \"%s\"\n", row->slot, settings::NameOf(current, row->slot));
        SaveSettings("rename", true);
    } else {
        if (row == nullptr && request.Number("slot", 0) != 0)
            return {400, "there is no such bank"};
        if (row != nullptr && (row->unfinished || !row->scanned || row->erased))
            return {409, "this bank holds no whole image"};
        current.defaultSlot = row != nullptr ? row->slot : 0;
        std::printf("OMOS: web: default bank %u\n", current.defaultSlot);
        SaveSettings("default", true);
    }
    BuildRows();
    return {200, "{}"};
}

// Takes what a browser asked since the last frame.
void ServeWeb()
{
    if (web.waiting && Clock::now() - web.since > WEB_PLAN_LIMIT) {
        std::printf("OMOS: web: plan %u: no answer, dropped\n", web.plan);
        EndJob();
    }
    std::optional<net::Command> command = net::Take();
    if (command) {
        std::printf("OMOS: web: %s from %s\n", command->request.path.c_str(), command->peer.c_str());
        bool runPlan = false;
        web.peer = command->peer;
        net::Answer answer = WebCommand(*command, &runPlan);
        if (runPlan) {
            view.mode = screen::Mode::WORKING;  // so the page sees it running from its next look on
            view.workTitle = "STARTING";
            view.workStep = "";
            view.workFraction = 0;
        }
        PublishState(true);
        net::Reply(std::move(answer));
        if (runPlan)
            RunJob(bank_change::Consent::REPLACE);
        web.peer.clear();
        PublishState(true);
        return;
    }
    PublishState();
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
    pad_log::Taken(*event);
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
    settings::writer = omos::VERSION;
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
    view.webServer = current.network.webServer;
    screen::Draw(view);
    net::Start(current.network);  // on its own thread: nothing here waits for it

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
                if (std::optional<net::Command> command = net::Take()) {  // a browser: it can stop the countdown, nothing else
                    bool stay = command->request.path == "/api/stay";
                    net::Reply(stay ? net::Answer{200, "{}"} : net::Answer{409, "the console is about to start its auto-boot bank: choose to stay in omos first"});
                    if (stay)
                        std::printf("OMOS: web: stay from %s\n", command->peer.c_str());
                    cancelled = cancelled || stay;
                }
                float left = std::chrono::duration<float>(end - Clock::now()).count();
                if (cancelled || left <= 0)
                    break;
                view.countdownLeft = left;
                PublishState();
                screen::Draw(view);
            }
            if (!cancelled) {
                std::printf("OMOS: auto-boot: booting slot %u\n", current.defaultSlot);
                Boot(current.defaultSlot);
            }
            std::printf("OMOS: auto-boot cancelled by a button\n");  // or by a browser's STAY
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
                view.webServer = current.network.webServer;
                net::Apply(current.network);
                if (chipSettings.Newer())
                    AskNewer();
            }
        }
        // The panel's temperatures, every few seconds (a read is about a millisecond on the SMBus).
        if (Clock::now() - lastTemperatures >= std::chrono::seconds(3)) {
            lastTemperatures = Clock::now();
            facts::ReadTemperatures(&view.console);
        }
        ServeWeb();
        if (view.tab == screen::TAB_NETWORK)
            ShowNetwork();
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
