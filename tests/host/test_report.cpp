// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host tests of the console report (src/report): what the manager's report screens say for each EEPROM and drive state,
// and that no line ever carries the online key, the parental passcode or a byte of the encrypted section. Every image
// and drive here is made up.

#include <cstring>
#include <string>
#include <vector>

#include "../../src/eeprom/eeprom.hpp"
#include "../../src/report/report.hpp"
#include "test.hpp"

using namespace omos;
using eeprom::Field;
using eeprom::Image;
using eeprom::Section;
using report::Line;
using report::Tone;
using secure::Result;

namespace {

void Put32(Image *image, size_t offset, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        (*image)[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

Image MakeImage()
{
    Image image{};
    for (size_t i = 0; i < 0x30; i++)
        image[i] = static_cast<uint8_t>(0xC3 ^ (i * 11));
    std::memcpy(image.data() + 0x34, "246813579135", 12);
    const uint8_t mac[6] = {0x00, 0x50, 0xF2, 0xAB, 0xCD, 0xEF};
    std::memcpy(image.data() + 0x40, mac, 6);
    for (size_t i = 0; i < 16; i++)
        image[0x48 + i] = static_cast<uint8_t>(0x71 + i * 13);  // the "online key"
    Put32(&image, 0x58, static_cast<uint32_t>(eeprom::VideoStandard::NTSC_M));
    Put32(&image, 0x90, 3);   // German
    Put32(&image, 0xA0, 0x12BEEF34);  // the "parental passcode"
    Put32(&image, 0xBC, 1);
    eeprom::SealSection(&image, Section::FACTORY);
    eeprom::SealSection(&image, Section::USER);
    return image;
}

std::string All(const std::vector<Line> &lines)
{
    std::string text;
    for (const Line &line : lines)
        text += line.label + "=" + line.value + "\n";
    return text;
}

const Line *Find(const std::vector<Line> &lines, const std::string &label)
{
    for (const Line &line : lines)
        if (line.label == label)
            return &line;
    return nullptr;
}

bool Has(const std::vector<Line> &lines, const std::string &label, const std::string &value, Tone tone)
{
    const Line *line = Find(lines, label);
    return line != nullptr && line->value == value && line->tone == tone;
}

// No 3-byte run of these bytes, as hex in either case (either byte order) or as raw characters, is anywhere in the
// report. (Two bytes would match by chance: "00 00" in any zero value, "an" in "standard".)
bool Leaks(const std::string &text, const uint8_t *bytes, size_t length)
{
    for (size_t i = 0; i + 2 < length; i++) {
        const uint8_t *b = bytes + i;
        char forward[7], backward[7], forwardUpper[7], backwardUpper[7], raw[4] = {static_cast<char>(b[0]), static_cast<char>(b[1]), static_cast<char>(b[2]), 0};
        std::snprintf(forward, sizeof(forward), "%02x%02x%02x", b[0], b[1], b[2]);
        std::snprintf(backward, sizeof(backward), "%02x%02x%02x", b[2], b[1], b[0]);
        std::snprintf(forwardUpper, sizeof(forwardUpper), "%02X%02X%02X", b[0], b[1], b[2]);
        std::snprintf(backwardUpper, sizeof(backwardUpper), "%02X%02X%02X", b[2], b[1], b[0]);
        for (const char *hex : {forward, backward, forwardUpper, backwardUpper})
            if (text.find(hex) != std::string::npos)
                return true;
        bool printable = b[0] >= 0x20 && b[0] < 0x7F && b[1] >= 0x20 && b[1] < 0x7F && b[2] >= 0x20 && b[2] < 0x7F;
        if (printable && text.find(raw) != std::string::npos)
            return true;
    }
    return false;
}

hdd::Drive MakeDrive(uint16_t word)
{
    return hdd::Drive{"ST3500312CS", "            5VVTW2S0", hdd::DecodeSecurity(word)};
}

}  // namespace

TEST(report_eeprom)
{
    const Image image = MakeImage();
    std::vector<Line> lines = report::EepromReport(Result::OK, image, eeprom::Validate(image), true);
    CHECK(Has(lines, "Factory section", "checksum valid", Tone::GOOD) && Has(lines, "User section", "checksum valid", Tone::GOOD));
    CHECK(Has(lines, "Hard disk key", "set by the kernel", Tone::GOOD));
    CHECK(Has(lines, "Security section", "encrypted, not decoded", Tone::DIM));
    CHECK(Has(lines, "Factory (read-only)", "", Tone::HEADING) && Has(lines, "User settings", "", Tone::HEADING));
    // Every field, once; the secrets hidden; the others decoded.
    for (const eeprom::FieldInfo &info : eeprom::Fields()) {
        int count = 0;
        for (const Line &line : lines)
            count += line.label == info.name;
        CHECK(count == 1);
    }
    CHECK(Has(lines, "online key", "(hidden)", Tone::DIM) && Has(lines, "parental control passcode", "(hidden)", Tone::DIM));
    CHECK(Find(lines, "serial number")->value == "246813579135" && Find(lines, "language")->value != "3");
    // The factory fields come under the read-only heading, before the user settings.
    size_t factoryAt = 0, serialAt = 0, userAt = 0, languageAt = 0;
    for (size_t i = 0; i < lines.size(); i++) {
        factoryAt = lines[i].label == "Factory (read-only)" ? i : factoryAt;
        serialAt = lines[i].label == "serial number" ? i : serialAt;
        userAt = lines[i].label == "User settings" ? i : userAt;
        languageAt = lines[i].label == "language" ? i : languageAt;
    }
    CHECK(factoryAt < serialAt && serialAt < userAt && userAt < languageAt);
    // Nothing of the online key, the passcode or the encrypted section.
    std::string text = All(lines);
    CHECK(!Leaks(text, image.data() + 0x48, 16));
    CHECK(!Leaks(text, image.data() + 0xA0, 4));
    CHECK(!Leaks(text, image.data(), 0x30));
    // The check itself finds a leak: the online key as hex.
    std::string leaked = text;
    for (size_t i = 0; i < 16; i++) {
        char two[3];
        std::snprintf(two, sizeof(two), "%02X", image[0x48 + i]);
        leaked += two;
    }
    CHECK(Leaks(leaked, image.data() + 0x48, 16));
    CHECK(text.find("beef") == std::string::npos && text.find("BEEF") == std::string::npos && text.find("314502964") == std::string::npos);
    // A zero value reads as one, and an empty name as "(none)".
    CHECK(Find(lines, "IP address")->value == "0x00000000" && Find(lines, "standard time name")->value == "(none)");
}

TEST(report_eeprom_states)
{
    const Image image = MakeImage();
    // No key: said, with why.
    std::vector<Line> lines = report::EepromReport(Result::OK, image, eeprom::Validate(image), false);
    CHECK(Has(lines, "Hard disk key", "not set", Tone::WARN));
    CHECK(All(lines).find("did not authenticate") != std::string::npos);
    // A wrong user checksum: said, and the settings still shown.
    Image corrupt = image;
    corrupt[0x91] ^= 1;
    lines = report::EepromReport(Result::VALIDATION_FAILED, corrupt, eeprom::Validate(corrupt), true);
    CHECK(Has(lines, "User section", "checksum wrong", Tone::WARN) && Has(lines, "Factory section", "checksum valid", Tone::GOOD));
    CHECK(All(lines).find("default settings") != std::string::npos && Find(lines, "language") != nullptr);
    // Not read: no field at all.
    lines = report::EepromReport(Result::TRANSPORT_FAILED, image, eeprom::Validate(image), true);
    CHECK(Has(lines, "EEPROM", "not read: transport failed", Tone::WARN) && Find(lines, "serial number") == nullptr);
    lines = report::EepromReport(Result::VERIFY_MISMATCH, image, eeprom::Validate(image), true);
    CHECK(All(lines).find("disagree") != std::string::npos && Find(lines, "language") == nullptr);
    // Blank and zero chips.
    Image blank;
    blank.fill(0xFF);
    lines = report::EepromReport(Result::VALIDATION_FAILED, blank, eeprom::Validate(blank), false);
    CHECK(Has(lines, "EEPROM", "blank (every byte 0xFF)", Tone::WARN) && Find(lines, "language") == nullptr);
    Image zero{};
    lines = report::EepromReport(Result::VALIDATION_FAILED, zero, eeprom::Validate(zero), false);
    CHECK(Has(lines, "EEPROM", "all zeros", Tone::WARN));
}

TEST(report_disk)
{
    // Not secured (this console's drive before L14), with bit 5 set.
    std::vector<Line> lines = report::DiskReport(Result::OK, MakeDrive(0x0021), Result::OK, 254);
    CHECK(Has(lines, "Model", "ST3500312CS", Tone::NORMAL) && Has(lines, "Serial", "5VVTW2S0", Tone::NORMAL));
    CHECK(Has(lines, "Power cycles", "254", Tone::NORMAL) && Has(lines, "State", "not secured", Tone::NORMAL));
    CHECK(Has(lines, "Enabled", "no", Tone::NORMAL) && Find(lines, "Level") == nullptr && Has(lines, "Security word", "0x0021", Tone::DIM));
    // Secured and unlocked by the kernel (after L14's lock).
    lines = report::DiskReport(Result::OK, MakeDrive(0x0023), Result::OK, 263);
    CHECK(Has(lines, "State", "secured, unlocked", Tone::GOOD) && Has(lines, "Level", "high", Tone::NORMAL));
    CHECK(All(lines).find("unlocked at boot with this console") != std::string::npos);
    // Locked, frozen, count expired, maximum, unsupported.
    lines = report::DiskReport(Result::OK, MakeDrive(0x0007), Result::OK, 1);
    CHECK(Has(lines, "State", "locked", Tone::WARN) && Has(lines, "Locked", "yes", Tone::WARN));
    lines = report::DiskReport(Result::OK, MakeDrive(0x000B), Result::OK, 1);
    CHECK(Has(lines, "State", "secured, frozen", Tone::WARN) && Has(lines, "Frozen", "yes", Tone::WARN));
    lines = report::DiskReport(Result::OK, MakeDrive(0x0013), Result::OK, 1);
    CHECK(Has(lines, "Wrong passwords", "too many: power off to retry", Tone::WARN));
    lines = report::DiskReport(Result::OK, MakeDrive(0x0103), Result::OK, 1);
    CHECK(Has(lines, "Level", "maximum", Tone::NORMAL));
    lines = report::DiskReport(Result::OK, MakeDrive(0x0000), Result::OK, 1);
    CHECK(Has(lines, "State", "not supported by this drive", Tone::DIM) && Find(lines, "Enabled") == nullptr);
    // No power-cycle count, no serial, no drive.
    hdd::Drive bare = MakeDrive(0x0001);
    bare.serial = "   ";
    lines = report::DiskReport(Result::OK, bare, Result::STORAGE_FAILED, 0);
    CHECK(Has(lines, "Power cycles", "not counted on this disk", Tone::DIM) && Has(lines, "Serial", "(none)", Tone::NORMAL));
    lines = report::DiskReport(Result::NOT_SUPPORTED, hdd::Drive{}, Result::OK, 0);
    CHECK(Has(lines, "Hard disk", "not read: not an ATA hard disk", Tone::WARN) && Find(lines, "Model") == nullptr);
    lines = report::DiskReport(Result::TIMEOUT, hdd::Drive{}, Result::OK, 0);
    CHECK(Has(lines, "Hard disk", "not read: timeout", Tone::WARN));
}
