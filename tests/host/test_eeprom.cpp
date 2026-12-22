// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host tests of the EEPROM library (src/eeprom) and the shared secure helpers (src/secure). Every image here is
// synthetic, made by MakeImage from made-up values; no test uses a real console's EEPROM (docs/libraries_brief.md).

#include <cstring>
#include <set>
#include <string>

#include "../../src/eeprom/eeprom.hpp"
#include "../../src/secure/secure.hpp"
#include "sha256.hpp"
#include "test.hpp"

using namespace omos;
using eeprom::Field;
using eeprom::Image;
using eeprom::Section;
using secure::Result;

namespace {

void Put32(Image *image, size_t offset, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        (*image)[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

// A made-up EEPROM: a pattern in the encrypted section, a factory section (serial, MAC, online key, NTSC-M), a user
// section (Pacific time, English, 480p and Dolby Digital, region 1) and a pattern in 0xC0-0xFF, both checksums sealed.
Image MakeImage()
{
    Image image{};
    for (size_t i = 0; i < 0x30; i++)
        image[i] = static_cast<uint8_t>(0xA0 ^ (i * 7));
    std::memcpy(image.data() + 0x34, "123456789012", 12);
    const uint8_t mac[6] = {0x00, 0x50, 0xF2, 0x12, 0x34, 0x56};
    std::memcpy(image.data() + 0x40, mac, 6);
    for (size_t i = 0; i < 16; i++)
        image[0x48 + i] = static_cast<uint8_t>(0x5A + i * 3);  // the "online key": made up
    Put32(&image, 0x58, static_cast<uint32_t>(eeprom::VideoStandard::NTSC_M));
    Put32(&image, 0x64, 480);  // UTC-8
    std::memcpy(image.data() + 0x68, "PST", 3);
    std::memcpy(image.data() + 0x6C, "PDT", 3);
    const uint8_t standardDate[4] = {11, 1, 0, 2}, daylightDate[4] = {3, 2, 0, 2};
    std::memcpy(image.data() + 0x78, standardDate, 4);
    std::memcpy(image.data() + 0x7C, daylightDate, 4);
    Put32(&image, 0x88, 0);
    Put32(&image, 0x8C, static_cast<uint32_t>(-60));
    Put32(&image, 0x90, 1);  // English
    Put32(&image, 0x94, eeprom::video_flags::HDTV_480P | 0x00000100);  // 0x100: a bit OMOS does not know, kept as it is
    Put32(&image, 0x98, eeprom::audio_flags::DOLBY_DIGITAL);
    Put32(&image, 0xA0, 0x1234);  // the "parental passcode": made up
    Put32(&image, 0xB8, 0);
    Put32(&image, 0xBC, 1);
    for (size_t i = 0xC0; i < 0x100; i++)
        image[i] = static_cast<uint8_t>(i);
    eeprom::SealSection(&image, Section::FACTORY);
    eeprom::SealSection(&image, Section::USER);
    return image;
}

// True when a and b differ only inside [offset, offset + length) and in the user section's checksum word.
bool OnlyChanged(const Image &a, const Image &b, size_t offset, size_t length)
{
    for (size_t i = 0; i < eeprom::SIZE; i++) {
        bool allowed = (i >= offset && i < offset + length) || (i >= 0x60 && i < 0x64);
        if (!allowed && a[i] != b[i])
            return false;
    }
    return true;
}

}  // namespace

TEST(eeprom_checksum_folds_carries)
{
    Image image{};
    // An all-zero section needs 0xFFFFFFFF as its checksum.
    eeprom::SealSection(&image, Section::USER);
    CHECK(image[0x60] == 0xFF && image[0x61] == 0xFF && image[0x62] == 0xFF && image[0x63] == 0xFF);
    CHECK(eeprom::SectionValid(image, Section::USER));
    // 0xFFFFFFFF + 1 overflows: the carry folds back in, giving 1.
    Image carry{};
    Put32(&carry, 0x30, 0xFFFFFFFF);
    Put32(&carry, 0x34, 1);
    CHECK(eeprom::SectionSum(carry, Section::FACTORY) == 1);
    eeprom::SealSection(&carry, Section::FACTORY);
    CHECK(eeprom::SectionValid(carry, Section::FACTORY));
    CHECK(eeprom::SectionSum(carry, Section::FACTORY) == 0xFFFFFFFF);
    // Sections without such a checksum are never "valid".
    CHECK(!eeprom::SectionValid(image, Section::ENCRYPTED));
    CHECK(!eeprom::SectionValid(image, Section::UNCHECKED));
}

TEST(eeprom_validate)
{
    Image good = MakeImage();
    eeprom::Validation v = eeprom::Validate(good);
    CHECK(v.Usable() && v.factoryValid && v.userValid && !v.blank && !v.allZero);

    Image blank;
    blank.fill(0xFF);
    v = eeprom::Validate(blank);
    CHECK(v.blank && !v.Usable());

    Image zero{};
    v = eeprom::Validate(zero);
    CHECK(v.allZero && !v.Usable());

    Image badFactory = good;
    badFactory[0x40] ^= 1;
    v = eeprom::Validate(badFactory);
    CHECK(!v.factoryValid && v.userValid && !v.Usable());

    Image badUser = good;
    badUser[0xBC] ^= 1;
    v = eeprom::Validate(badUser);
    CHECK(v.factoryValid && !v.userValid && !v.Usable());

    // The encrypted section and 0xC0-0xFF are not checksummed: changing them keeps the image usable.
    Image other = good;
    other[0x00] ^= 1;
    other[0xF0] ^= 1;
    CHECK(eeprom::Validate(other).Usable());
}

TEST(eeprom_field_table)
{
    std::set<size_t> bytes;
    bool inside = true, disjoint = true, editableUserOnly = true, noChecksumWord = true;
    for (const eeprom::FieldInfo &f : eeprom::Fields()) {
        eeprom::Range r = eeprom::RangeOf(f.section);
        inside &= f.offset >= r.offset && f.offset + f.size <= r.offset + r.length;
        editableUserOnly &= !f.editable || f.section == Section::USER;
        for (size_t i = f.offset; i < f.offset + f.size; i++) {
            disjoint &= bytes.insert(i).second;
            noChecksumWord &= !((i >= 0x30 && i < 0x34) || (i >= 0x60 && i < 0x64));
        }
    }
    CHECK(inside);
    CHECK(disjoint);
    CHECK(editableUserOnly);
    CHECK(noChecksumWord);
    CHECK(eeprom::Fields().size() == static_cast<size_t>(Field::COUNT));
    // Where libprobe found them on xemu and a console (L12-L13).
    CHECK(eeprom::InfoOf(Field::LANGUAGE).offset == 0x90 && eeprom::InfoOf(Field::LANGUAGE).settingIndex == 0x07);
    CHECK(eeprom::InfoOf(Field::DVD_REGION).offset == 0xBC && eeprom::InfoOf(Field::DVD_REGION).settingIndex == 0x12);
    CHECK(eeprom::InfoOf(Field::SERIAL_NUMBER).offset == 0x34 && eeprom::InfoOf(Field::SERIAL_NUMBER).settingIndex == 0x100);
    // The allow-list (L4, L15).
    CHECK(eeprom::InfoOf(Field::DVD_REGION).editable && eeprom::InfoOf(Field::LANGUAGE).editable);
    CHECK(!eeprom::InfoOf(Field::VIDEO_STANDARD).editable && !eeprom::InfoOf(Field::SERIAL_NUMBER).editable);
    CHECK(!eeprom::InfoOf(Field::PARENTAL_GAMES).editable && !eeprom::InfoOf(Field::ONLINE_IP).editable);
    CHECK(!eeprom::InfoOf(Field::MISC_FLAGS).editable);
    CHECK(eeprom::InfoOf(Field::ONLINE_KEY).secret && eeprom::InfoOf(Field::PARENTAL_PASSWORD).secret);
}

TEST(eeprom_format_values)
{
    Image image = MakeImage();
    CHECK(eeprom::FormatValue(image, Field::SERIAL_NUMBER) == "123456789012");
    CHECK(eeprom::FormatValue(image, Field::MAC_ADDRESS) == "00:50:f2:12:34:56");
    CHECK(eeprom::FormatValue(image, Field::VIDEO_STANDARD) == "NTSC-M");
    CHECK(eeprom::FormatValue(image, Field::LANGUAGE) == "English");
    CHECK(eeprom::FormatValue(image, Field::VIDEO_FLAGS) == "normal, 480p");
    CHECK(eeprom::FormatValue(image, Field::AUDIO_FLAGS) == "stereo, Dolby Digital");
    CHECK(eeprom::FormatValue(image, Field::DVD_REGION) == "region 1");
    CHECK(eeprom::FormatValue(image, Field::TIME_ZONE_BIAS) == "480 min");
    CHECK(eeprom::FormatValue(image, Field::TIME_ZONE_DLT_BIAS) == "-60 min");
    CHECK(eeprom::FormatValue(image, Field::TIME_ZONE_STD_NAME) == "PST");
    CHECK(eeprom::FormatValue(image, Field::TIME_ZONE_DLT_DATE) == "month 3, week 2, weekday 0, 02:00");
    CHECK(eeprom::FormatValue(image, Field::ONLINE_KEY) == "(hidden)");
    CHECK(eeprom::FormatValue(image, Field::PARENTAL_PASSWORD) == "(hidden)");
    Put32(&image, 0xBC, 0);
    CHECK(eeprom::FormatValue(image, Field::DVD_REGION) == "not set");
    Put32(&image, 0x58, 0x12345678);
    CHECK(eeprom::FormatValue(image, Field::VIDEO_STANDARD) == "unknown (0x12345678)");
}

TEST(eeprom_edit_preserves_everything_else)
{
    const Image original = MakeImage();
    Image working = original;
    CHECK(eeprom::SetDword(&working, Field::LANGUAGE, static_cast<uint32_t>(eeprom::Language::GERMAN)) == Result::OK);
    CHECK(eeprom::ReadDword(working, Field::LANGUAGE) == 3);
    CHECK(eeprom::Validate(working).Usable());
    CHECK(OnlyChanged(original, working, 0x90, 4));

    working = original;
    CHECK(eeprom::SetDword(&working, Field::DVD_REGION, 2) == Result::OK);
    CHECK(OnlyChanged(original, working, 0xBC, 4));
    CHECK(eeprom::Validate(working).userValid);
}

TEST(eeprom_edit_refusals_leave_the_image_alone)
{
    const Image original = MakeImage();
    Image working = original;
    CHECK(eeprom::SetDword(&working, Field::LANGUAGE, 0) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::LANGUAGE, 10) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::DVD_REGION, 7) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::VIDEO_STANDARD, static_cast<uint32_t>(eeprom::VideoStandard::PAL_I)) == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(&working, Field::PARENTAL_GAMES, 0) == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(&working, Field::PARENTAL_PASSWORD, 0) == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(&working, Field::ONLINE_IP, 0) == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(&working, Field::MISC_FLAGS, 0) == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(&working, Field::TIME_ZONE_BIAS, static_cast<uint32_t>(-841)) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::TIME_ZONE_BIAS, 721) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::TIME_ZONE_DLT_BIAS, 181) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::TIME_ZONE_STD_NAME, 1) == Result::INVALID_INPUT);  // a text field
    CHECK(eeprom::SetText(&working, Field::SERIAL_NUMBER, "1") == Result::NOT_EDITABLE);
    CHECK(eeprom::SetDword(nullptr, Field::LANGUAGE, 1) == Result::INVALID_INPUT);
    CHECK(eeprom::SetDword(&working, Field::COUNT, 1) == Result::INVALID_INPUT);
    CHECK(working == original);
}

TEST(eeprom_edit_flag_fields)
{
    const Image original = MakeImage();
    Image working = original;
    uint32_t video = eeprom::ReadDword(original, Field::VIDEO_FLAGS);
    // The known bits change; the unknown bit (0x100) must stay.
    CHECK(eeprom::SetDword(&working, Field::VIDEO_FLAGS, video | eeprom::video_flags::WIDESCREEN | eeprom::video_flags::HDTV_720P) == Result::OK);
    CHECK(eeprom::ReadDword(working, Field::VIDEO_FLAGS) & 0x100);
    CHECK(eeprom::SetDword(&working, Field::VIDEO_FLAGS, video & ~0x100u) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::VIDEO_FLAGS, video | 0x01000000) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::VIDEO_FLAGS, video | eeprom::video_flags::WIDESCREEN | eeprom::video_flags::LETTERBOX) ==
          Result::OUT_OF_RANGE);

    working = original;
    CHECK(eeprom::SetDword(&working, Field::AUDIO_FLAGS, 2 | eeprom::audio_flags::DTS) == Result::OK);
    CHECK(eeprom::FormatValue(working, Field::AUDIO_FLAGS) == "surround, DTS");
    CHECK(eeprom::SetDword(&working, Field::AUDIO_FLAGS, 3) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetDword(&working, Field::AUDIO_FLAGS, 0x00100000) == Result::OUT_OF_RANGE);

    working = original;
    CHECK(eeprom::SetDaylightSaving(&working, false) == Result::OK);
    CHECK(eeprom::ReadDword(working, Field::MISC_FLAGS) == eeprom::misc_flags::DISABLE_DST);
    CHECK(OnlyChanged(original, working, 0xB8, 4));
    CHECK(eeprom::SetDaylightSaving(&working, true) == Result::OK);
    CHECK(working == original);
}

TEST(eeprom_edit_time_zone)
{
    const Image original = MakeImage();
    Image working = original;
    CHECK(eeprom::SetText(&working, Field::TIME_ZONE_STD_NAME, "GMT") == Result::OK);
    CHECK(eeprom::FormatValue(working, Field::TIME_ZONE_STD_NAME) == "GMT");
    CHECK(OnlyChanged(original, working, 0x68, 4));
    CHECK(eeprom::SetText(&working, Field::TIME_ZONE_STD_NAME, "ABCD") == Result::OK);
    CHECK(eeprom::SetText(&working, Field::TIME_ZONE_STD_NAME, "ABCDE") == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetText(&working, Field::TIME_ZONE_STD_NAME, std::string_view("A\x01", 2)) == Result::OUT_OF_RANGE);
    CHECK(eeprom::Validate(working).Usable());

    working = original;
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {3, 5, 0, 1}) == Result::OK);
    CHECK(OnlyChanged(original, working, 0x7C, 4));
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {}) == Result::OK);
    CHECK(eeprom::FormatValue(working, Field::TIME_ZONE_DLT_DATE) == "none");
    Image before = working;
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {13, 1, 0, 0}) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {3, 6, 0, 0}) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {3, 1, 7, 0}) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {3, 1, 0, 24}) == Result::OUT_OF_RANGE);
    CHECK(eeprom::SetTransition(&working, Field::TIME_ZONE_DLT_DATE, {0, 1, 0, 0}) == Result::OUT_OF_RANGE);
    CHECK(working == before);
}

TEST(eeprom_compare)
{
    const Image a = MakeImage();
    CHECK(!eeprom::Compare(a, a).Any());

    Image b = a;
    CHECK(eeprom::SetDword(&b, Field::LANGUAGE, 4) == Result::OK);
    eeprom::Difference d = eeprom::Compare(a, b);
    CHECK(d.fields.size() == 1 && d.fields[0] == Field::LANGUAGE);  // the checksum word that changed with it is not listed
    CHECK(!d.encryptedDiffers && !d.otherBytesDiffer);

    b = a;
    b[0x10] ^= 0x80;
    d = eeprom::Compare(a, b);
    CHECK(d.encryptedDiffers && d.fields.empty() && !d.otherBytesDiffer);

    b = a;
    b[0x70] ^= 1;  // padding between the time zone names and dates
    CHECK(eeprom::Compare(a, b).otherBytesDiffer);
    b = a;
    b[0xC5] ^= 1;
    CHECK(eeprom::Compare(a, b).otherBytesDiffer);
    b = a;
    b[0x31] ^= 1;  // the factory checksum word alone
    CHECK(!eeprom::Compare(a, b).Any());
}

TEST(eeprom_backup_names)
{
    Image image = MakeImage();
    eeprom::DateTime when{2026, 12, 18, 9, 5, 7};
    CHECK(eeprom::BackupBaseName(image, when) == "123456789012_20261218-090507");
    std::memcpy(image.data() + 0x34, "12/45 78:\\12", 12);
    CHECK(eeprom::BackupBaseName(image, when) == "12_45_78__12_20261218-090507");
    std::memset(image.data() + 0x34, 0, 12);
    CHECK(eeprom::BackupBaseName(image, when) == "unknown_20261218-090507");

    std::set<std::string> taken;
    auto exists = [&](const std::string &name) { return taken.count(name) != 0; };
    CHECK(eeprom::UniqueBackupName("b", exists) == "b.bin");
    taken = {"b.bin", "b-2.bin"};
    CHECK(eeprom::UniqueBackupName("b", exists) == "b-3.bin");
    taken.clear();
    taken.insert("b.bin");
    for (int n = 2; n <= 99; n++)
        taken.insert("b-" + std::to_string(n) + ".bin");
    CHECK(eeprom::UniqueBackupName("b", exists).empty());
}

TEST(eeprom_parse_backup)
{
    const Image image = MakeImage();
    Image parsed{};
    eeprom::Validation v;
    CHECK(eeprom::ParseBackup(std::span<const uint8_t>(image.data(), 256), &parsed, &v) == Result::OK);
    CHECK(parsed == image && v.Usable());
    CHECK(eeprom::ParseBackup(std::span<const uint8_t>(image.data(), 255), &parsed, &v) == Result::INVALID_INPUT);
    std::vector<uint8_t> longer(image.begin(), image.end());
    longer.push_back(0);
    CHECK(eeprom::ParseBackup(longer, &parsed, &v) == Result::INVALID_INPUT);
    Image blank;
    blank.fill(0xFF);
    CHECK(eeprom::ParseBackup(blank, &parsed, &v) == Result::VALIDATION_FAILED);
    CHECK(v.blank && parsed == blank);
    Image corrupt = image;
    corrupt[0x95] ^= 4;
    CHECK(eeprom::ParseBackup(corrupt, &parsed, &v) == Result::VALIDATION_FAILED);
    CHECK(!v.userValid && v.factoryValid);
    CHECK(eeprom::ParseBackup(image, nullptr, &v) == Result::INVALID_INPUT);
}

TEST(eeprom_backup_metadata_has_no_secrets)
{
    const Image image = MakeImage();
    std::array<uint8_t, 32> digest = test::Sha256(image.data(), image.size());
    std::string json = eeprom::BackupMetadata(image, {2026, 12, 18, 9, 5, 7}, digest, "0.0.12");
    CHECK(json.find("\"format\": \"omos-eeprom-backup\"") != std::string::npos);
    CHECK(json.find("\"created\": \"2026-12-18T09:05:07\"") != std::string::npos);
    CHECK(json.find("\"serial\": \"123456789012\"") != std::string::npos);
    CHECK(json.find("\"omos_version\": \"0.0.12\"") != std::string::npos);
    CHECK(json.find("\"factory_checksum_valid\": true") != std::string::npos);
    char hex[65];
    for (int i = 0; i < 32; i++)
        std::snprintf(hex + 2 * i, 3, "%02x", digest[i]);
    CHECK(json.find(hex) != std::string::npos);
    // Neither the online key nor any run of the encrypted section's bytes appears, in hex of either case (the image's
    // own SHA-256 left out, as it is meant to be there).
    std::string rest = json;
    rest.erase(rest.find(hex), 64);
    for (size_t start : {size_t{0x48}, size_t{0x00}, size_t{0x10}}) {
        char lower[9], upper[9];
        std::snprintf(lower, sizeof(lower), "%02x%02x%02x%02x", image[start], image[start + 1], image[start + 2], image[start + 3]);
        std::snprintf(upper, sizeof(upper), "%02X%02X%02X%02X", image[start], image[start + 1], image[start + 2], image[start + 3]);
        CHECK(rest.find(lower) == std::string::npos);
        CHECK(rest.find(upper) == std::string::npos);
    }
    // A version with a quote cannot break the JSON.
    json = eeprom::BackupMetadata(image, {2026, 1, 1, 0, 0, 0}, digest, "1\"2");
    CHECK(json.find("\"omos_version\": \"1_2\"") != std::string::npos);
}

TEST(secure_helpers)
{
    secure::Secret<16> key;
    CHECK(key.IsAllZero() && key.size() == 16);
    key.data()[3] = 0x42;
    CHECK(!key.IsAllZero());
    key.Clear();
    CHECK(key.IsAllZero());
    uint8_t buffer[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    secure::Wipe(buffer, sizeof(buffer));
    bool zero = true;
    for (uint8_t b : buffer)
        zero &= b == 0;
    CHECK(zero);
    for (int r = 0; r <= static_cast<int>(Result::LAST); r++)
        CHECK(std::strcmp(secure::DescribeResult(static_cast<Result>(r)), "unknown result") != 0);
}
