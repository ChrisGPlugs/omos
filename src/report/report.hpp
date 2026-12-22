// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console report the OMOS manager shows (docs/libraries_plan.md phase 6, decision L1): the EEPROM's sections and
// settings, and the hard disk's identity and ATA security state, as lines of label and value. Report only: nothing here
// changes anything. Portable, so the host tests check what it says and what it never says: no key, no password, no
// online key, no parental passcode, no byte of the encrypted section (the key is reported only as set or not set).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../eeprom/eeprom.hpp"
#include "../hdd_security/hdd_security.hpp"

namespace omos::report {

using secure::Result;

enum class Tone : uint8_t {
    NORMAL,
    DIM,      // a remark
    GOOD,     // as it should be
    WARN,     // something the user should know about
    HEADING,  // a section of the report (value empty)
};

struct Line {
    std::string label;
    std::string value;
    Tone tone = Tone::NORMAL;
};

// The EEPROM as eeprom::ReadCurrent read it (read: its result; image and validation are used when it is OK or
// VALIDATION_FAILED), and whether the kernel's hard disk key is set.
[[nodiscard]] std::vector<Line> EepromReport(Result read, const eeprom::Image &image, const eeprom::Validation &validation, bool hddKeySet);

// The hard disk as IDENTIFY DEVICE showed it (identify: the result of sending and parsing it), and the refurb record's
// power-cycle count (cycles: its result).
[[nodiscard]] std::vector<Line> DiskReport(Result identify, const hdd::Drive &drive, Result cycles, uint32_t powerCycles);

}  // namespace omos::report
