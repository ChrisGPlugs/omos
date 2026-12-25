// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Reading the banks through the chip driver (src/chip): a bank's state (empty or used, its SHA-256), its image, and whether it matches its
// record, with a progress callback so the screen keeps moving. Every change of a bank is a plan (src/bankplan).
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "../../src/settings/settings.hpp"
#include "../../src/chip/chip.hpp"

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

// The whole image in slot.
[[nodiscard]] chip::Result ReadImage(chip::Chip &driver, uint8_t slot, std::vector<uint8_t> *image, const Progress &progress);
[[nodiscard]] std::array<uint8_t, 32> Sha256(std::span<const uint8_t> data);

// What Verify found.
enum class Verdict : uint8_t { MATCHES, DIFFERS, NO_RECORD, NOT_FINISHED, READ_FAILED };
// Hashes slot again and compares the first 16 bytes with the hash the settings recorded when it was written.
[[nodiscard]] Verdict Verify(chip::Chip &driver, const settings::Settings &settings, uint8_t slot, BankState *state, const Progress &progress);
[[nodiscard]] const char *VerdictName(Verdict verdict);

// The first bytes of a hash as hex ("1a2b3c4d" for 4).
void FormatHash(const uint8_t *hash, int bytes, char *out);

}  // namespace omos::banks
