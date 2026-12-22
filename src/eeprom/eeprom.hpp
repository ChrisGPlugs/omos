// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console's EEPROM as data (docs/libraries_plan.md §3.1, spec 02): the 256-byte image, its sections and checksums,
// the fields OMOS knows, validation, edits of allow-listed fields on a working copy, the differences between two images,
// and the backup's file name, check and metadata. Portable: no XODK, no kernel; reading and writing the chip is the
// console adapter's (phase 3).
//
// The layout is the public one (xboxdevwiki, "EEPROM"; the setting indexes are ExQueryNonVolatileSetting's), confirmed
// on xemu and on a console by libprobe (docs/libraries_decisions.md L12-L13):
//   0x00-0x2F  encrypted section: never decoded here, compared and restored only as opaque bytes (L4, L9)
//   0x30-0x5F  factory section: serial, MAC, online key, video standard (read-only, L4)
//   0x60-0xBF  user section: time zone, language, video, audio, parental control, network, flags, DVD region
//   0xC0-0xFF  not covered by a checksum; preserved as it is
// A section's first 32-bit word is its checksum: the section is valid when its words, added with every carry folded
// back in, sum to 0xFFFFFFFF.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "../secure/secure.hpp"

namespace omos::eeprom {

using secure::Result;

constexpr size_t SIZE = 256;
using Image = std::array<uint8_t, SIZE>;

// --- Sections and checksums

enum class Section : uint8_t {
    ENCRYPTED,  // 0x00-0x2F
    FACTORY,    // 0x30-0x5F
    USER,       // 0x60-0xBF
    UNCHECKED,  // 0xC0-0xFF
};
struct Range {
    uint8_t offset;
    uint8_t length;
};
[[nodiscard]] Range RangeOf(Section section);

// The section's words summed with end-around carry (0xFFFFFFFF when valid).
[[nodiscard]] uint32_t SectionSum(const Image &image, Section section);
// FACTORY and USER only: true when the sum is 0xFFFFFFFF. ENCRYPTED and UNCHECKED have no such checksum: false.
[[nodiscard]] bool SectionValid(const Image &image, Section section);
// Rewrites the checksum word of FACTORY or USER so the section is valid (after an edit of its fields).
void SealSection(Image *image, Section section);

struct Validation {
    bool blank = false;      // every byte 0xFF (a new chip or a failed write): not an EEPROM's contents
    bool allZero = false;    // every byte 0
    bool factoryValid = false;
    bool userValid = false;
    // Usable for backup, display and restore: not blank, not zero, both checksums valid.
    [[nodiscard]] bool Usable() const { return !blank && !allZero && factoryValid && userValid; }
};
[[nodiscard]] Validation Validate(const Image &image);

// --- Fields

enum class Field : uint8_t {
    SERIAL_NUMBER,         // factory, 12 ASCII characters
    MAC_ADDRESS,           // factory, 6 bytes
    ONLINE_KEY,            // factory, 16 bytes: secret
    VIDEO_STANDARD,        // factory, the TV standard the console was made for
    TIME_ZONE_BIAS,        // user, minutes: UTC = local + bias (Win32's convention)
    TIME_ZONE_STD_NAME,    // user, up to 4 ASCII characters, not terminated
    TIME_ZONE_STD_DATE,    // user, a transition: {month, day (week of month), day of week, hour}
    TIME_ZONE_STD_BIAS,    // user, minutes added to the bias in standard time
    TIME_ZONE_DLT_NAME,
    TIME_ZONE_DLT_DATE,
    TIME_ZONE_DLT_BIAS,
    LANGUAGE,
    VIDEO_FLAGS,
    AUDIO_FLAGS,
    PARENTAL_GAMES,
    PARENTAL_PASSWORD,     // secret
    PARENTAL_MOVIES,
    ONLINE_IP,
    ONLINE_DNS,
    ONLINE_GATEWAY,
    ONLINE_SUBNET,
    MISC_FLAGS,
    DVD_REGION,
    COUNT
};

enum class Kind : uint8_t {
    DWORD,       // a little-endian 32-bit value
    TEXT,        // ASCII, padded with zeros, not terminated
    BYTES,       // binary
    TRANSITION,  // 4 bytes: month (0: none), day (1-5, the fifth meaning the last), day of week (0 Sunday-6), hour (0-23)
};

struct FieldInfo {
    Field field;
    const char *name;        // for screens: "DVD region"
    Section section;
    uint8_t offset;          // in the image
    uint8_t size;
    Kind kind;
    uint16_t settingIndex;   // ExQueryNonVolatileSetting's index
    bool editable;           // on the allow-list (L4, L15)
    bool secret;             // never shown or logged
};
[[nodiscard]] const FieldInfo &InfoOf(Field field);
[[nodiscard]] std::span<const FieldInfo> Fields();

[[nodiscard]] uint32_t ReadDword(const Image &image, Field field);  // DWORD fields
[[nodiscard]] std::span<const uint8_t> ReadBytes(const Image &image, Field field);

// The field's value as a screen shows it: a name where the value has one ("English", "NTSC-M", "Region 2"), the
// number otherwise; "(hidden)" for a secret field.
[[nodiscard]] std::string FormatValue(const Image &image, Field field);

// --- Values (the dashboard's; the same as XODK's console::settings and graphics::video)

enum class Language : uint32_t {
    NOT_SET = 0,
    ENGLISH = 1,
    JAPANESE = 2,
    GERMAN = 3,
    FRENCH = 4,
    SPANISH = 5,
    ITALIAN = 6,
    KOREAN = 7,
    TRADITIONAL_CHINESE = 8,
    PORTUGUESE = 9,
};
enum class VideoStandard : uint32_t {
    NTSC_M = 0x00400100,
    NTSC_J = 0x00400200,
    PAL_I = 0x00800300,
    PAL_M = 0x00400400,
};
namespace video_flags {
constexpr uint32_t WIDESCREEN = 0x00010000;
constexpr uint32_t HDTV_720P = 0x00020000;
constexpr uint32_t HDTV_1080I = 0x00040000;
constexpr uint32_t HDTV_480P = 0x00080000;
constexpr uint32_t LETTERBOX = 0x00100000;
constexpr uint32_t PAL_60HZ = 0x00400000;
constexpr uint32_t KNOWN = WIDESCREEN | HDTV_720P | HDTV_1080I | HDTV_480P | LETTERBOX | PAL_60HZ;
}  // namespace video_flags
namespace audio_flags {
constexpr uint32_t SPEAKERS_MASK = 0x00000003;  // 0 stereo, 1 mono, 2 surround
constexpr uint32_t DOLBY_DIGITAL = 0x00010000;
constexpr uint32_t DTS = 0x00020000;
constexpr uint32_t KNOWN = SPEAKERS_MASK | DOLBY_DIGITAL | DTS;
}  // namespace audio_flags
namespace misc_flags {
constexpr uint32_t DISABLE_DST = 0x00000002;  // the dashboard's "daylight saving" turned off
}  // namespace misc_flags
constexpr uint32_t DVD_REGION_MAX = 6;          // 0 not set, 1-6 the DVD regions the dashboard offers

[[nodiscard]] const char *DescribeLanguage(uint32_t language);
[[nodiscard]] const char *DescribeVideoStandard(uint32_t standard);

// --- Edits (on a working copy: the caller keeps the original image unchanged, spec 02 §4)

struct Transition {
    uint8_t month = 0;      // 0: no transition (then all fields are 0)
    uint8_t day = 0;        // 1-5
    uint8_t dayOfWeek = 0;  // 0-6
    uint8_t hour = 0;       // 0-23
};

// Each checks that the field is editable and the value permitted, writes it, and reseals the user section. On any
// failure the image is unchanged. Bits of VIDEO_FLAGS and AUDIO_FLAGS OMOS does not know must stay as they are.
[[nodiscard]] Result SetDword(Image *working, Field field, uint32_t value);
[[nodiscard]] Result SetText(Image *working, Field field, std::string_view text);
[[nodiscard]] Result SetTransition(Image *working, Field field, const Transition &transition);
// MISC_FLAGS is not editable as a whole; only its daylight-saving bit is.
[[nodiscard]] Result SetDaylightSaving(Image *working, bool enabled);

// --- Differences

struct Difference {
    std::vector<Field> fields;        // known fields whose bytes differ, in the order of Fields()
    bool encryptedDiffers = false;    // 0x00-0x2F: the hard disk key may change (spec 02 §10)
    bool otherBytesDiffer = false;    // bytes in no known field and no checksum word (padding, 0xC0-0xFF)
    [[nodiscard]] bool Any() const { return !fields.empty() || encryptedDiffers || otherBytesDiffer; }
};
// What differs between two images (the checksum words are left out: they follow the fields).
[[nodiscard]] Difference Compare(const Image &before, const Image &after);

// --- Backups (L6)

struct DateTime {
    uint16_t year;
    uint8_t month, day, hour, minute, second;
};

// "<serial>_<YYYYMMDD-HHMMSS>": the serial's letters and digits (any other character becomes '_'; "unknown" when it has
// none).
[[nodiscard]] std::string BackupBaseName(const Image &image, const DateTime &when);
// The first of "<base>.bin", "<base>-2.bin", "<base>-3.bin"... that exists() says is not there (an existing backup is
// never overwritten, spec 02 §7.1); empty when 99 names are taken.
[[nodiscard]] std::string UniqueBackupName(const std::string &base, const std::function<bool(const std::string &)> &exists);
// A backup file's bytes: INVALID_INPUT unless exactly 256 bytes; VALIDATION_FAILED when the image is not usable
// (*image and *validation are filled either way when the length is right); OK otherwise.
[[nodiscard]] Result ParseBackup(std::span<const uint8_t> file, Image *image, Validation *validation);
// The metadata file written beside a backup (<name>.json): format, time, length, the image's SHA-256 (computed by the
// caller: XODK on the console, the tests' own on the host), the checksums' state, the serial and OMOS's version. No
// key, no other EEPROM contents.
[[nodiscard]] std::string BackupMetadata(const Image &image, const DateTime &when, std::span<const uint8_t, 32> sha256,
                                         std::string_view omosVersion);

}  // namespace omos::eeprom
