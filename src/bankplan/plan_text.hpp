// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// A bank plan in words (docs/bank_sizes.md section 2, "The plan, shown once"): the one question the owner answers. It names every bank whose
// data is lost, and what happens to auto-boot; the host tests check that no plan touches a bank its text does not name.
#pragma once

#include <string>
#include <vector>

#include "bankplan.hpp"

namespace omos::bankplan {

enum class Purpose : uint8_t { ADD, REPLACE, COPY, ERASE };

struct Text {
    std::string question;            // "ADD "BIOS 512" (512 KB)?"
    std::vector<std::string> lines;  // the numbered steps, then what is lost
    std::string yes;                 // the answer that runs it; the other one, always first, changes nothing
};
// name: the new image's (ADD, REPLACE) or the copied or erased bank's own label. from: the bank copied, replaced or erased, else 0.
[[nodiscard]] Text Describe(const State &state, const Plan &plan, Purpose purpose, const std::string &name, uint32_t size, uint8_t from);
// A bank as the texts name it: "RED OXOS" (SLOT 3), (NO NAME) (SLOT 5), (FOUND, NO RECORD) (SLOT 6).
[[nodiscard]] std::string BankLabel(const State &state, uint8_t slot);
// Why there is no plan yet, for the list of images to remove: "PICK 256 KB MORE", or which image OMOS does not move.
[[nodiscard]] std::string WhyNot(const State &state, const Plan &plan);
// "256 KB", "1 MB", "307 BYTES".
[[nodiscard]] std::string SizeText(uint64_t size);

}  // namespace omos::bankplan
