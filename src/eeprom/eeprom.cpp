// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "eeprom.hpp"

#include <cstdio>
#include <cstring>

namespace omos::eeprom {

namespace {

// Indexed as Field. Offsets and setting indexes: the public layout, checked by libprobe on xemu and a console (L12-L13).
constexpr FieldInfo FIELDS[] = {
    {Field::SERIAL_NUMBER, "serial number", Section::FACTORY, 0x34, 12, Kind::TEXT, 0x100, false, false},
    {Field::MAC_ADDRESS, "MAC address", Section::FACTORY, 0x40, 6, Kind::BYTES, 0x101, false, false},
    {Field::ONLINE_KEY, "online key", Section::FACTORY, 0x48, 16, Kind::BYTES, 0x102, false, true},
    {Field::VIDEO_STANDARD, "video standard", Section::FACTORY, 0x58, 4, Kind::DWORD, 0x103, false, false},
    {Field::TIME_ZONE_BIAS, "time zone bias", Section::USER, 0x64, 4, Kind::DWORD, 0x00, true, false},
    {Field::TIME_ZONE_STD_NAME, "standard time name", Section::USER, 0x68, 4, Kind::TEXT, 0x01, true, false},
    {Field::TIME_ZONE_STD_DATE, "standard time starts", Section::USER, 0x78, 4, Kind::TRANSITION, 0x02, true, false},
    {Field::TIME_ZONE_STD_BIAS, "standard time bias", Section::USER, 0x88, 4, Kind::DWORD, 0x03, true, false},
    {Field::TIME_ZONE_DLT_NAME, "daylight time name", Section::USER, 0x6C, 4, Kind::TEXT, 0x04, true, false},
    {Field::TIME_ZONE_DLT_DATE, "daylight time starts", Section::USER, 0x7C, 4, Kind::TRANSITION, 0x05, true, false},
    {Field::TIME_ZONE_DLT_BIAS, "daylight time bias", Section::USER, 0x8C, 4, Kind::DWORD, 0x06, true, false},
    {Field::LANGUAGE, "language", Section::USER, 0x90, 4, Kind::DWORD, 0x07, true, false},
    {Field::VIDEO_FLAGS, "video settings", Section::USER, 0x94, 4, Kind::DWORD, 0x08, true, false},
    {Field::AUDIO_FLAGS, "audio settings", Section::USER, 0x98, 4, Kind::DWORD, 0x09, true, false},
    {Field::PARENTAL_GAMES, "parental control (games)", Section::USER, 0x9C, 4, Kind::DWORD, 0x0A, false, false},
    {Field::PARENTAL_PASSWORD, "parental control passcode", Section::USER, 0xA0, 4, Kind::DWORD, 0x0B, false, true},
    {Field::PARENTAL_MOVIES, "parental control (movies)", Section::USER, 0xA4, 4, Kind::DWORD, 0x0C, false, false},
    {Field::ONLINE_IP, "IP address", Section::USER, 0xA8, 4, Kind::DWORD, 0x0D, false, false},
    {Field::ONLINE_DNS, "DNS server", Section::USER, 0xAC, 4, Kind::DWORD, 0x0E, false, false},
    {Field::ONLINE_GATEWAY, "gateway", Section::USER, 0xB0, 4, Kind::DWORD, 0x0F, false, false},
    {Field::ONLINE_SUBNET, "subnet mask", Section::USER, 0xB4, 4, Kind::DWORD, 0x10, false, false},
    {Field::MISC_FLAGS, "other flags", Section::USER, 0xB8, 4, Kind::DWORD, 0x11, false, false},
    {Field::DVD_REGION, "DVD region", Section::USER, 0xBC, 4, Kind::DWORD, 0x12, true, false},
};
static_assert(sizeof(FIELDS) / sizeof(FIELDS[0]) == static_cast<size_t>(Field::COUNT));

constexpr bool FieldsInOrder()
{
    for (size_t i = 0; i < static_cast<size_t>(Field::COUNT); i++) {
        if (static_cast<size_t>(FIELDS[i].field) != i)
            return false;
    }
    return true;
}
static_assert(FieldsInOrder());

uint32_t LoadWord(const uint8_t *p)
{
    return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 |
           static_cast<uint32_t>(p[3]) << 24;
}

void StoreWord(uint8_t *p, uint32_t value)
{
    p[0] = static_cast<uint8_t>(value);
    p[1] = static_cast<uint8_t>(value >> 8);
    p[2] = static_cast<uint8_t>(value >> 16);
    p[3] = static_cast<uint8_t>(value >> 24);
}

uint32_t SumWords(const uint8_t *p, size_t length, size_t skipWordAt = SIZE)
{
    uint64_t sum = 0;
    for (size_t i = 0; i + 4 <= length; i += 4) {
        if (i != skipWordAt)
            sum += LoadWord(p + i);
    }
    while (sum >> 32)
        sum = (sum & 0xFFFFFFFF) + (sum >> 32);
    return static_cast<uint32_t>(sum);
}

bool IsChecksumWord(size_t offset)
{
    return (offset >= 0x30 && offset < 0x34) || (offset >= 0x60 && offset < 0x64);
}

int32_t AsSigned(uint32_t value)
{
    return static_cast<int32_t>(value);
}

// The checks every edit makes before writing.
Result CheckEditable(const Image *working, Field field, Kind kind)
{
    if (!working || field >= Field::COUNT)
        return Result::INVALID_INPUT;
    const FieldInfo &info = InfoOf(field);
    if (!info.editable || info.section != Section::USER)
        return Result::NOT_EDITABLE;
    if (info.kind != kind)
        return Result::INVALID_INPUT;
    return Result::OK;
}

Result CheckDword(const Image &current, Field field, uint32_t value)
{
    switch (field) {
    case Field::TIME_ZONE_BIAS:  // UTC-12 (+720) to UTC+14 (-840)
        return AsSigned(value) >= -840 && AsSigned(value) <= 720 ? Result::OK : Result::OUT_OF_RANGE;
    case Field::TIME_ZONE_STD_BIAS:
    case Field::TIME_ZONE_DLT_BIAS:
        return AsSigned(value) >= -180 && AsSigned(value) <= 180 ? Result::OK : Result::OUT_OF_RANGE;
    case Field::LANGUAGE:
        return value >= 1 && value <= 9 ? Result::OK : Result::OUT_OF_RANGE;
    case Field::VIDEO_FLAGS: {
        uint32_t unknownNow = ReadDword(current, field) & ~video_flags::KNOWN;
        if ((value & ~video_flags::KNOWN) != unknownNow)
            return Result::OUT_OF_RANGE;
        bool both = (value & video_flags::WIDESCREEN) && (value & video_flags::LETTERBOX);
        return both ? Result::OUT_OF_RANGE : Result::OK;
    }
    case Field::AUDIO_FLAGS: {
        uint32_t unknownNow = ReadDword(current, field) & ~audio_flags::KNOWN;
        if ((value & ~audio_flags::KNOWN) != unknownNow)
            return Result::OUT_OF_RANGE;
        return (value & audio_flags::SPEAKERS_MASK) <= 2 ? Result::OK : Result::OUT_OF_RANGE;
    }
    case Field::DVD_REGION:
        return value <= DVD_REGION_MAX ? Result::OK : Result::OUT_OF_RANGE;
    default:
        return Result::NOT_EDITABLE;
    }
}

void AppendHex(std::string *out, const uint8_t *bytes, size_t length, const char *separator)
{
    char two[3];
    for (size_t i = 0; i < length; i++) {
        if (i && separator)
            *out += separator;
        std::snprintf(two, sizeof(two), "%02x", bytes[i]);
        *out += two;
    }
}

std::string TextOf(const Image &image, const FieldInfo &info)
{
    std::string text;
    for (size_t i = 0; i < info.size; i++) {
        uint8_t c = image[info.offset + i];
        if (c == 0)
            break;
        text += (c >= 0x20 && c < 0x7F) ? static_cast<char>(c) : '?';
    }
    return text;
}

}  // namespace

// --- Sections and checksums

Range RangeOf(Section section)
{
    switch (section) {
    case Section::ENCRYPTED: return {0x00, 0x30};
    case Section::FACTORY: return {0x30, 0x30};
    case Section::USER: return {0x60, 0x60};
    case Section::UNCHECKED: return {0xC0, 0x40};
    }
    return {0, 0};
}

uint32_t SectionSum(const Image &image, Section section)
{
    Range r = RangeOf(section);
    return SumWords(image.data() + r.offset, r.length);
}

bool SectionValid(const Image &image, Section section)
{
    if (section != Section::FACTORY && section != Section::USER)
        return false;
    return SectionSum(image, section) == 0xFFFFFFFF;
}

void SealSection(Image *image, Section section)
{
    if (!image || (section != Section::FACTORY && section != Section::USER))
        return;
    Range r = RangeOf(section);
    uint32_t rest = SumWords(image->data() + r.offset, r.length, 0);
    // The checksum c must make rest + c (with the carry folded) 0xFFFFFFFF: c = ~rest does.
    StoreWord(image->data() + r.offset, ~rest);
}

Validation Validate(const Image &image)
{
    Validation v;
    v.blank = true;
    v.allZero = true;
    for (uint8_t b : image) {
        v.blank &= b == 0xFF;
        v.allZero &= b == 0x00;
    }
    v.factoryValid = SectionValid(image, Section::FACTORY);
    v.userValid = SectionValid(image, Section::USER);
    return v;
}

// --- Fields

const FieldInfo &InfoOf(Field field)
{
    return FIELDS[static_cast<size_t>(field) < static_cast<size_t>(Field::COUNT) ? static_cast<size_t>(field) : 0];
}

std::span<const FieldInfo> Fields()
{
    return FIELDS;
}

uint32_t ReadDword(const Image &image, Field field)
{
    const FieldInfo &info = InfoOf(field);
    return info.size == 4 ? LoadWord(image.data() + info.offset) : 0;
}

std::span<const uint8_t> ReadBytes(const Image &image, Field field)
{
    const FieldInfo &info = InfoOf(field);
    return {image.data() + info.offset, info.size};
}

const char *DescribeLanguage(uint32_t language)
{
    switch (static_cast<Language>(language)) {
    case Language::NOT_SET: return "not set";
    case Language::ENGLISH: return "English";
    case Language::JAPANESE: return "Japanese";
    case Language::GERMAN: return "German";
    case Language::FRENCH: return "French";
    case Language::SPANISH: return "Spanish";
    case Language::ITALIAN: return "Italian";
    case Language::KOREAN: return "Korean";
    case Language::TRADITIONAL_CHINESE: return "Traditional Chinese";
    case Language::PORTUGUESE: return "Portuguese";
    }
    return "unknown";
}

const char *DescribeVideoStandard(uint32_t standard)
{
    switch (static_cast<VideoStandard>(standard)) {
    case VideoStandard::NTSC_M: return "NTSC-M";
    case VideoStandard::NTSC_J: return "NTSC-J";
    case VideoStandard::PAL_I: return "PAL-I";
    case VideoStandard::PAL_M: return "PAL-M";
    }
    return "unknown";
}

std::string FormatValue(const Image &image, Field field)
{
    if (field >= Field::COUNT)
        return "";
    const FieldInfo &info = InfoOf(field);
    if (info.secret)
        return "(hidden)";
    char text[64];
    uint32_t value = info.size == 4 ? ReadDword(image, field) : 0;
    switch (field) {
    case Field::SERIAL_NUMBER:
    case Field::TIME_ZONE_STD_NAME:
    case Field::TIME_ZONE_DLT_NAME:
        return TextOf(image, info);
    case Field::MAC_ADDRESS: {
        std::string mac;
        AppendHex(&mac, image.data() + info.offset, info.size, ":");
        return mac;
    }
    case Field::VIDEO_STANDARD:
        if (std::strcmp(DescribeVideoStandard(value), "unknown") != 0)
            return DescribeVideoStandard(value);
        std::snprintf(text, sizeof(text), "unknown (%#010x)", value);
        return text;
    case Field::TIME_ZONE_BIAS:
    case Field::TIME_ZONE_STD_BIAS:
    case Field::TIME_ZONE_DLT_BIAS:
        std::snprintf(text, sizeof(text), "%d min", AsSigned(value));
        return text;
    case Field::TIME_ZONE_STD_DATE:
    case Field::TIME_ZONE_DLT_DATE: {
        const uint8_t *t = image.data() + info.offset;
        if (t[0] == 0)
            return "none";
        std::snprintf(text, sizeof(text), "month %u, week %u, weekday %u, %02u:00", t[0], t[1], t[2], t[3]);
        return text;
    }
    case Field::LANGUAGE:
        return DescribeLanguage(value);
    case Field::VIDEO_FLAGS: {
        std::string s = (value & video_flags::WIDESCREEN) ? "widescreen" : (value & video_flags::LETTERBOX) ? "letterbox" : "normal";
        if (value & video_flags::HDTV_480P)
            s += ", 480p";
        if (value & video_flags::HDTV_720P)
            s += ", 720p";
        if (value & video_flags::HDTV_1080I)
            s += ", 1080i";
        if (value & video_flags::PAL_60HZ)
            s += ", PAL 60 Hz";
        return s;
    }
    case Field::AUDIO_FLAGS: {
        uint32_t speakers = value & audio_flags::SPEAKERS_MASK;
        std::string s = speakers == 0 ? "stereo" : speakers == 1 ? "mono" : speakers == 2 ? "surround" : "speakers ?";
        if (value & audio_flags::DOLBY_DIGITAL)
            s += ", Dolby Digital";
        if (value & audio_flags::DTS)
            s += ", DTS";
        return s;
    }
    case Field::DVD_REGION:
        if (value == 0)
            return "not set";
        std::snprintf(text, sizeof(text), "region %u", value);
        return text;
    default:
        std::snprintf(text, sizeof(text), "0x%08x", value);
        return text;
    }
}

// --- Edits

Result SetDword(Image *working, Field field, uint32_t value)
{
    if (Result r = CheckEditable(working, field, Kind::DWORD); r != Result::OK)
        return r;
    if (Result r = CheckDword(*working, field, value); r != Result::OK)
        return r;
    StoreWord(working->data() + InfoOf(field).offset, value);
    SealSection(working, Section::USER);
    return Result::OK;
}

Result SetText(Image *working, Field field, std::string_view text)
{
    if (Result r = CheckEditable(working, field, Kind::TEXT); r != Result::OK)
        return r;
    const FieldInfo &info = InfoOf(field);
    if (text.size() > info.size)
        return Result::OUT_OF_RANGE;
    for (char c : text) {
        if (c < 0x20 || c > 0x7E)
            return Result::OUT_OF_RANGE;
    }
    std::memset(working->data() + info.offset, 0, info.size);
    std::memcpy(working->data() + info.offset, text.data(), text.size());
    SealSection(working, Section::USER);
    return Result::OK;
}

Result SetTransition(Image *working, Field field, const Transition &t)
{
    if (Result r = CheckEditable(working, field, Kind::TRANSITION); r != Result::OK)
        return r;
    bool none = t.month == 0 && t.day == 0 && t.dayOfWeek == 0 && t.hour == 0;
    bool valid = t.month >= 1 && t.month <= 12 && t.day >= 1 && t.day <= 5 && t.dayOfWeek <= 6 && t.hour <= 23;
    if (!none && !valid)
        return Result::OUT_OF_RANGE;
    uint8_t *p = working->data() + InfoOf(field).offset;
    p[0] = t.month;
    p[1] = t.day;
    p[2] = t.dayOfWeek;
    p[3] = t.hour;
    SealSection(working, Section::USER);
    return Result::OK;
}

Result SetDaylightSaving(Image *working, bool enabled)
{
    if (!working)
        return Result::INVALID_INPUT;
    uint32_t flags = ReadDword(*working, Field::MISC_FLAGS);
    flags = enabled ? flags & ~misc_flags::DISABLE_DST : flags | misc_flags::DISABLE_DST;
    StoreWord(working->data() + InfoOf(Field::MISC_FLAGS).offset, flags);
    SealSection(working, Section::USER);
    return Result::OK;
}

// --- Differences

Difference Compare(const Image &before, const Image &after)
{
    Difference d;
    std::array<bool, SIZE> known{};
    for (const FieldInfo &info : FIELDS) {
        if (std::memcmp(before.data() + info.offset, after.data() + info.offset, info.size) != 0)
            d.fields.push_back(info.field);
        for (size_t i = 0; i < info.size; i++)
            known[info.offset + i] = true;
    }
    Range encrypted = RangeOf(Section::ENCRYPTED);
    d.encryptedDiffers = std::memcmp(before.data() + encrypted.offset, after.data() + encrypted.offset, encrypted.length) != 0;
    for (size_t i = encrypted.length; i < SIZE; i++) {
        if (!known[i] && !IsChecksumWord(i) && before[i] != after[i])
            d.otherBytesDiffer = true;
    }
    return d;
}

// --- Backups

std::string BackupBaseName(const Image &image, const DateTime &when)
{
    std::string serial;
    bool anyAlphanumeric = false;
    const FieldInfo &info = InfoOf(Field::SERIAL_NUMBER);
    for (size_t i = 0; i < info.size; i++) {
        char c = static_cast<char>(image[info.offset + i]);
        if (c == 0)
            break;
        bool alphanumeric = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        anyAlphanumeric |= alphanumeric;
        serial += alphanumeric ? c : '_';
    }
    if (!anyAlphanumeric)
        serial = "unknown";
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "_%04u%02u%02u-%02u%02u%02u", when.year, when.month, when.day, when.hour, when.minute,
                  when.second);
    return serial + stamp;
}

std::string UniqueBackupName(const std::string &base, const std::function<bool(const std::string &)> &exists)
{
    for (int n = 1; n <= 99; n++) {
        std::string name = n == 1 ? base + ".bin" : base + "-" + std::to_string(n) + ".bin";
        if (!exists(name))
            return name;
    }
    return "";
}

Result ParseBackup(std::span<const uint8_t> file, Image *image, Validation *validation)
{
    if (!image || !validation || file.size() != SIZE)
        return Result::INVALID_INPUT;
    std::memcpy(image->data(), file.data(), SIZE);
    *validation = Validate(*image);
    return validation->Usable() ? Result::OK : Result::VALIDATION_FAILED;
}

std::string BackupMetadata(const Image &image, const DateTime &when, std::span<const uint8_t, 32> sha256, std::string_view omosVersion)
{
    Validation v = Validate(image);
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04u-%02u-%02uT%02u:%02u:%02u", when.year, when.month, when.day, when.hour, when.minute,
                  when.second);
    std::string serial;
    for (char c : FormatValue(image, Field::SERIAL_NUMBER))
        serial += (c == '"' || c == '\\') ? '_' : c;
    std::string version;
    for (char c : omosVersion)
        version += (c == '"' || c == '\\' || c < 0x20) ? '_' : c;
    std::string json = "{\n  \"format\": \"omos-eeprom-backup\",\n  \"format_version\": 1,\n  \"created\": \"";
    json += stamp;
    json += "\",\n  \"length\": 256,\n  \"sha256\": \"";
    AppendHex(&json, sha256.data(), sha256.size(), nullptr);
    json += "\",\n  \"factory_checksum_valid\": ";
    json += v.factoryValid ? "true" : "false";
    json += ",\n  \"user_checksum_valid\": ";
    json += v.userValid ? "true" : "false";
    json += ",\n  \"serial\": \"" + serial + "\",\n  \"omos_version\": \"" + version + "\"\n}\n";
    return json;
}

}  // namespace omos::eeprom
