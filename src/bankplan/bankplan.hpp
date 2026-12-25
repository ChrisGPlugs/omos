// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Where a BIOS image goes among the user banks, and the work that puts it there (docs/bank_sizes.md). In two parts:
//   the planner (ReadState, MakePlan, MakeErasePlan): from what each bank holds, the image's size and the images to remove, the bank it
//   goes into, the one image that has to move first, and everything that is lost. It writes nothing;
//   the runner (Run): the plan's steps, each marked in the settings before the flash is touched (src/bank_change, decision 62), so that a
//   power cut leaves every bank listed whole, empty or marked not finished, and a moved image listed once, at a place that holds all of it.
// Nothing here uses the screen or XODK, so the host tests cut the power in every step (tests/host/test_bankplan.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../bank_change/bank_change.hpp"
#include "../chip/chip.hpp"
#include "../settings/settings.hpp"

namespace omos::bankplan {

// What a bank holds, as far as a plan is concerned.
enum class Holds : uint8_t {
    EMPTY,       // every byte FF
    UNFINISHED,  // marked not finished: free
    NO_RECORD,   // data a settings reset left out of the list: free, and the plan says that it is erased
    FOUND,       // data the settings know nothing of (they were missing): used only after empty space, and named; never moved
    LISTED,      // a bank in the list without a recorded hash: may be half of a larger image, so it is never moved
    RECORDED,    // an image with its hash: may be moved
};
struct Bank {
    uint8_t slot = 0;
    uint32_t offset = 0, size = 0;
    Holds holds = Holds::EMPTY;
    // Space a plan may use without removing an image the owner has a record of.
    [[nodiscard]] bool Free() const { return holds != Holds::LISTED && holds != Holds::RECORDED; }
};
struct State {
    settings::Settings settings;
    std::vector<Bank> banks;  // every bank of the settings' layout, in flash order, the ones the list hides too
    [[nodiscard]] const Bank *Find(uint8_t slot) const;
};
// Reads which banks are empty and takes the rest from settings.
[[nodiscard]] chip::Result ReadState(chip::Chip &chip, const settings::Settings &settings, State *state);
[[nodiscard]] Holds HoldsOf(const settings::Settings &settings, uint8_t slot, bool erased);

struct Request {
    uint32_t size = 0;             // the image's
    std::vector<uint8_t> removed;  // the images the owner gives up
    uint8_t replace = 0;           // REPLACE THIS BIOS: this bank (also removed). The same size stays in it, and auto-boot goes to the new image
    uint8_t keep = 0;              // COPY: its source, which is neither used nor moved, whatever is known of it
};

enum class Outcome : uint8_t {
    READY,        // the plan can run
    BAD_SIZE,     // the chip has no bank of this size
    NEED_ROOM,    // not enough free space: missing says how much
    MAY_BE_HALF,  // room enough, but the image that would have to move has no recorded hash (blockers): something has to be removed
};
enum class AutoBoot : uint8_t {
    NONE,    // it was off
    KEPT,    // on a bank the plan does not touch
    MOVES,   // with the moved image
    TO_NEW,  // from the replaced image to the new one
    OFF,     // its bank is removed or written over
};
struct Plan {
    Outcome outcome = Outcome::BAD_SIZE;
    uint32_t missing = 0;
    std::vector<uint8_t> blockers;
    uint8_t target = 0;                // the new image's bank; 0 in an erase
    uint8_t moveFrom = 0, moveTo = 0;  // 0: no move
    std::vector<uint8_t> lost;         // the images removed
    std::vector<uint8_t> found;        // found banks that are erased without having been picked
    std::vector<uint8_t> unrecorded;   // space without a record whose data is erased
    std::vector<uint8_t> changed;      // every bank of the old layout that is erased or written, but for moveTo
    uint8_t layout = 0;                // the layout after it
    AutoBoot autoBoot = AutoBoot::NONE;
    // Whether it needs the settings saved: a move, a removal outside the target or another layout. Without that it is a change of one bank,
    // which can go on without the mark (bank_change::Begin).
    bool needsSettings = false;
    [[nodiscard]] bool Ready() const { return outcome == Outcome::READY; }
};
// The best plan: the least data without a record erased (found banks first of all), then the fewest moves, then the order of
// docs/bank_sizes.md section 2. At most one image ever moves.
[[nodiscard]] Plan MakePlan(const chip::Chip &chip, const State &state, const Request &request);
// The bank slot erased, and nothing written.
[[nodiscard]] Plan MakeErasePlan(const State &state, uint8_t slot);
// The images the owner can pick from when there is not enough room.
[[nodiscard]] std::vector<uint8_t> Removable(const State &state);
// Whether only one choice exists: every image has to go (removed gets them). The question is then the plan itself, not the list.
[[nodiscard]] bool OnlyChoice(const chip::Chip &chip, const State &state, const Request &request, std::vector<uint8_t> *removed);

// The steps of docs/bank_sizes.md section 3.
enum class Step : uint8_t { CHECK, FIRST_SAVE, MOVE, SWITCH, ERASE, WRITE, LAST_SAVE, DONE };
[[nodiscard]] const char *StepName(Step step);

using Sha256 = std::array<uint8_t, 32>;
using HashFunction = std::function<Sha256(const uint8_t *data, size_t size)>;
using Progress = std::function<void(Step step, const char *what, uint32_t done, uint32_t total)>;

struct NewImage {
    std::vector<uint8_t> bytes;
    std::string name;
};
struct Report {
    chip::Result result = chip::Result::OK;
    Step step = Step::CHECK;             // where it stopped; DONE when nothing failed
    bool sourceDamaged = false;          // the image to move differs from its own record: nothing was written
    bool moved = false;                  // the switch is saved
    bool unsaved = false;                // done, but the settings could not be saved (result): they hold until the restart
    bank_change::Begun begun;
    Sha256 sha256{};                     // the new image's
};
// Carries plan out. *current: the settings in use, then those after it. image: nullptr in an erase. FOREIGN_DATA at FIRST_SAVE with
// Consent::ASK: the owner is asked and Run called again; nothing was touched. A plan that needs the settings saved never starts without that.
[[nodiscard]] Report Run(chip::Chip &chip, settings::Settings *current, const Plan &plan, const NewImage *image, bank_change::Consent consent,
                         const HashFunction &hash, const Progress &progress = nullptr);

}  // namespace omos::bankplan
