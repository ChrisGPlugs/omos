// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console report (report.hpp).

#include "report.hpp"

#include <cstdio>

namespace omos::report {

namespace {

using eeprom::Field;
using eeprom::Section;

const char *YesNo(bool value)
{
    return value ? "yes" : "no";
}

// What a field shows: secrets always "(hidden)" (FormatValue's own rule, kept here as well).
std::string Value(const eeprom::Image &image, Field field)
{
    if (eeprom::InfoOf(field).secret)
        return "(hidden)";
    std::string value = eeprom::FormatValue(image, field);
    return value.empty() ? "(none)" : value;
}

}  // namespace

std::vector<Line> EepromReport(Result read, const eeprom::Image &image, const eeprom::Validation &validation, bool hddKeySet)
{
    std::vector<Line> lines;
    lines.push_back({"Sections", "", Tone::HEADING});
    if (read != Result::OK && read != Result::VALIDATION_FAILED) {
        lines.push_back({"EEPROM", std::string("not read: ") + secure::DescribeResult(read), Tone::WARN});
        if (read == Result::VERIFY_MISMATCH)
            lines.push_back({"", "the chip and the kernel's copy disagree", Tone::DIM});
        lines.push_back({"Hard disk key", hddKeySet ? "set by the kernel" : "not set", hddKeySet ? Tone::GOOD : Tone::WARN});
        return lines;
    }
    if (validation.blank || validation.allZero) {
        lines.push_back({"EEPROM", validation.blank ? "blank (every byte 0xFF)" : "all zeros", Tone::WARN});
        lines.push_back({"Hard disk key", hddKeySet ? "set by the kernel" : "not set", hddKeySet ? Tone::GOOD : Tone::WARN});
        return lines;
    }
    lines.push_back({"Factory section", validation.factoryValid ? "checksum valid" : "checksum wrong",
                     validation.factoryValid ? Tone::GOOD : Tone::WARN});
    lines.push_back({"User section", validation.userValid ? "checksum valid" : "checksum wrong", validation.userValid ? Tone::GOOD : Tone::WARN});
    if (!validation.userValid)
        lines.push_back({"", "the kernel uses default settings", Tone::DIM});
    lines.push_back({"Security section", "encrypted, not decoded", Tone::DIM});
    lines.push_back({"Hard disk key", hddKeySet ? "set by the kernel" : "not set", hddKeySet ? Tone::GOOD : Tone::WARN});
    if (!hddKeySet)
        lines.push_back({"", "the security section did not authenticate", Tone::DIM});

    lines.push_back({"Factory (read-only)", "", Tone::HEADING});
    lines.push_back({"Note", "the factory section is never changed", Tone::DIM});
    for (const eeprom::FieldInfo &info : eeprom::Fields())
        if (info.section == Section::FACTORY)
            lines.push_back({info.name, Value(image, info.field), info.secret ? Tone::DIM : Tone::NORMAL});

    lines.push_back({"User settings", "", Tone::HEADING});
    for (const eeprom::FieldInfo &info : eeprom::Fields())
        if (info.section == Section::USER)
            lines.push_back({info.name, Value(image, info.field), info.secret ? Tone::DIM : Tone::NORMAL});
    return lines;
}

std::vector<Line> DiskReport(Result identify, const hdd::Drive &drive, Result cycles, uint32_t powerCycles)
{
    std::vector<Line> lines;
    lines.push_back({"Drive", "", Tone::HEADING});
    if (identify != Result::OK) {
        const char *why = identify == Result::NOT_SUPPORTED ? "not an ATA hard disk" : secure::DescribeResult(identify);
        lines.push_back({"Hard disk", std::string("not read: ") + why, Tone::WARN});
        return lines;
    }
    std::string serial = drive.serial;
    serial.erase(0, serial.find_first_not_of(' '));  // shown without the leading spaces the drive pads it with (kept for the password)
    lines.push_back({"Model", drive.model, Tone::NORMAL});
    lines.push_back({"Serial", serial.empty() ? "(none)" : serial, Tone::NORMAL});
    if (cycles == Result::OK)
        lines.push_back({"Power cycles", std::to_string(powerCycles), Tone::NORMAL});
    else
        lines.push_back({"Power cycles", "not counted on this disk", Tone::DIM});

    const hdd::SecurityState &s = drive.security;
    lines.push_back({"ATA security", "", Tone::HEADING});
    if (!s.supported) {
        lines.push_back({"State", "not supported by this drive", Tone::DIM});
    } else if (s.frozen) {
        lines.push_back({"State", s.enabled ? "secured, frozen" : "not secured, frozen", Tone::WARN});
    } else if (s.locked) {
        lines.push_back({"State", "locked", Tone::WARN});
    } else if (s.enabled) {
        lines.push_back({"State", "secured, unlocked", Tone::GOOD});
        lines.push_back({"", "unlocked at boot with this console's key", Tone::DIM});
    } else {
        lines.push_back({"State", "not secured", Tone::NORMAL});
    }
    if (s.supported) {
        lines.push_back({"Enabled", YesNo(s.enabled), Tone::NORMAL});
        lines.push_back({"Locked", YesNo(s.locked), s.locked ? Tone::WARN : Tone::NORMAL});
        lines.push_back({"Frozen", YesNo(s.frozen), s.frozen ? Tone::WARN : Tone::NORMAL});
        lines.push_back({"Wrong passwords", s.countExpired ? "too many: power off to retry" : "count not expired",
                         s.countExpired ? Tone::WARN : Tone::NORMAL});
        if (s.enabled)
            lines.push_back({"Level", s.maximum ? "maximum" : "high", Tone::NORMAL});
    }
    char word[16];
    std::snprintf(word, sizeof(word), "0x%04X", s.word);
    lines.push_back({"Security word", word, Tone::DIM});
    return lines;
}

}  // namespace omos::report
