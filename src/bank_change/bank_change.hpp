// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Changing a user bank so that a power cut never leaves a half-written bank looking whole (decision 62):
//   1. Begin: a settings save first. The bank loses its name and gets the unfinished mark (settings::MarkUnfinished), and
//      auto-boot goes off when it pointed there. If that save fails, the bank is not touched;
//   2. the bank erased, programmed and compared (WriteImage), or erased;
//   3. RecordWritten or RecordErased, and a second save: the mark goes, and auto-boot comes back on a rewritten bank.
// Nothing here uses the console, so the host tests cut the power at every write (tests/host/test_bank_change.cpp).
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "../chip/chip.hpp"
#include "../settings/settings.hpp"

namespace omos::bank_change {

// What the owner said about another firmware's data in the settings slots.
enum class Consent : uint8_t {
    ASK,           // nothing yet: Begin returns FOREIGN_DATA when the question is needed
    REPLACE,       // replace it with OMOS's settings
    WITHOUT_MARK,  // leave it: change the bank without the mark
};

struct Begun {
    bool marked = false;    // the mark is in the flash
    bool autoBoot = false;  // the bank was the auto-boot bank: RecordWritten puts that back
    uint32_t written = 0;   // the settings slot the save went to
    chip::Result save = chip::Result::OK;  // what the save said (why there is no mark, when marked is false)
};

// Step 1. OK: the caller may change the bank (*current is then what the flash holds, when marked). Settings that cannot be
// saved because the owner keeps another firmware's data (WITHOUT_MARK), because of two conflicting EEPROM backups or
// because this build saves none do not stop a change (marked false), unless the stored settings auto-boot this bank: then
// their result is returned. Any other failure is returned: the bank must not be touched.
[[nodiscard]] chip::Result Begin(chip::Chip &chip, settings::Settings *current, uint8_t slot, Consent consent, Begun *begun);

// The same for a change of several banks at once (src/bankplan): one save marks them all. autoBoot: one of them was the auto-boot bank.
[[nodiscard]] chip::Result Begin(chip::Chip &chip, settings::Settings *current, const std::vector<uint8_t> &slots, Consent consent, Begun *begun);
// Marks slots in *settings only: their names cleared, the unfinished mark, auto-boot off when it pointed at one (true then).
bool Mark(settings::Settings *settings, const std::vector<uint8_t> &slots);

// Called as bytes are done, with the step's name.
using Progress = std::function<void(const char *step, uint32_t done, uint32_t total)>;

// Erases flash [offset, offset + size), 64 KiB at a time (both 64 KiB-aligned), telling progress before each piece. Checks nothing itself.
[[nodiscard]] chip::Result EraseWithProgress(chip::Chip &chip, uint32_t offset, uint32_t size, const Progress &progress);

// Step 2 of a write: the user bank slot erased, programmed with image (exactly its size) and compared with it.
[[nodiscard]] chip::Result WriteImage(chip::Chip &chip, uint8_t slot, const std::vector<uint8_t> &image, const Progress &progress = nullptr);

// Step 3, in *current; the caller saves it.
void RecordWritten(settings::Settings *current, uint8_t slot, const char *name, const uint8_t *sha256, const Begun &begun);
void RecordErased(settings::Settings *current, uint8_t slot);

}  // namespace omos::bank_change
