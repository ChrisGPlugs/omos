// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's bank operations on top of the chip driver (src/chip): reading a bank's state (empty or used, its SHA-256), and
// copying, writing (an image from a file), erasing and verifying banks, with a progress callback so the screen keeps moving.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

#include "../../src/settings/settings.hpp"
#include "../../src/chip/chip.hpp"
#include "../../src/bank_change/bank_change.hpp"

namespace omos::banks {

struct BankState {
    uint8_t slot = 0;
    bool scanned = false;
    bool erased = false;                 // every byte 0xFF
    std::array<uint8_t, 32> sha256{};    // of the whole bank
};

// done / total bytes of the current step, and the step's name ("READING", "ERASING", "WRITING", "CHECKING").
using Progress = std::function<void(const char *step, uint32_t done, uint32_t total)>;

[[nodiscard]] chip::Result Scan(chip::Chip &driver, uint8_t slot, BankState *state, const Progress &progress);

// Copies slot from into slot to (the same size): reads the source, erases the destination, programs it and verifies
// it; *sha256 gets the bank's hash. Refused (PROTECTED) unless both are user slots.
[[nodiscard]] chip::Result Copy(chip::Chip &driver, uint8_t from, uint8_t to, std::array<uint8_t, 32> *sha256, const Progress &progress);

// Writes image (exactly the size of slot, a user slot) into slot: erases it, programs it and verifies it; *sha256 gets
// the bank's hash.
[[nodiscard]] chip::Result Write(chip::Chip &driver, uint8_t slot, const std::vector<uint8_t> &image, std::array<uint8_t, 32> *sha256,
                                   const Progress &progress);

// Erases slot (a user slot) and checks it reads as erased.
[[nodiscard]] chip::Result Erase(chip::Chip &driver, uint8_t slot, const Progress &progress);

// What Verify found.
enum class Verdict : uint8_t { MATCHES, DIFFERS, NO_RECORD, NOT_FINISHED, READ_FAILED };
// Hashes slot again and compares the first 16 bytes with the hash the settings recorded when it was written.
[[nodiscard]] Verdict Verify(chip::Chip &driver, const settings::Settings &settings, uint8_t slot, BankState *state, const Progress &progress);
[[nodiscard]] const char *VerdictName(Verdict verdict);

// The first bytes of a hash as hex ("1a2b3c4d" for 4).
void FormatHash(const uint8_t *hash, int bytes, char *out);

}  // namespace omos::banks
