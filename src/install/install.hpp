// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Installing or updating OMOS on a chip from a packed image (tools/omos_pack.py) and its manifest: checking the image
// against its SHA-256 and the manifest against the chip, planning which sectors of OMOS's own regions differ, and
// writing only those, sector by sector, in the hard guard's install scope (chip.hpp, WriteScope::INSTALL). Nothing here
// decides what to write from the bytes themselves: only the manifest's owned regions are written, and only where they
// are the chip's own (Chip::OwnedRegions). The flash tool (apps/flash_tool/) drives it; the host tests run it on simulated
// chips.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "../chip/chip.hpp"
#include "../settings/settings.hpp"

namespace omos::install {

using Digest = std::array<uint8_t, 32>;
// SHA-256 of data: the console's from XODK (xodk::crypto), the host tests' own.
using HashFunction = std::function<Digest(const uint8_t *data, size_t length)>;

// An image's manifest (tools/omos_pack.py writes it; the flash tool reads it with XODK's JSON).
struct OwnedRegion {
    std::string name;
    uint32_t offset = 0;
    uint32_t size = 0;
    Digest sha256{};
};
struct NeverWritten {
    std::string name;
    uint32_t offset = 0;
    uint32_t size = 0;
};
struct Manifest {
    uint32_t formatVersion = 0;  // 1
    std::string chip;            // "xenium", "aladdin1mb"
    uint32_t imageSize = 0;
    Digest imageSha256{};
    std::string omosVersion;     // "0.0.9"
    uint32_t settingsFormat = 0; // the settings record's format version
    std::vector<OwnedRegion> owned;
    std::vector<NeverWritten> neverWrite;
};
constexpr uint32_t MANIFEST_FORMAT_VERSION = 1;

// The manifest's name for chip ("xenium", "aladdin1mb").
[[nodiscard]] const char *ChipKey(chip::Kind kind);

// The first problem that stops an install, or "" when the image may be written to chip: the whole image's SHA-256
// against its .sha256 file (sha256File null: there was none) and the manifest's, the chip and size against the chip
// fitted, each owned region's SHA-256, the owned regions against the chip's own, and no owned region overlapping a
// never-written one.
[[nodiscard]] std::string CheckImage(const chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, const Digest *sha256File,
                                     const HashFunction &hash);

// One erase sector of an owned region, and whether the chip's bytes differ from the image's there.
struct SectorPlan {
    uint32_t start = 0;
    uint32_t size = 0;
    bool differs = false;
};
struct Plan {
    std::vector<SectorPlan> sectors;  // every sector of every owned region, in flash order
    uint32_t regionBytes = 0;         // the owned regions' size
    uint32_t changedBytes = 0;        // the differing sectors' size: what will be erased and programmed
};

// Where a long step is, told often enough for a bar to keep moving.
struct Step {
    const char *phase = "";       // "COMPARING"; then for each sector "ERASING", "WRITING", "CHECKING"; at the end "READING BACK"
    const char *region = "";      // the owned region it is in ("manager", "boot bank")
    uint32_t sector = 0;          // the sector being written, from 1; 0 when the phase does not count sectors
    uint32_t sectors = 0;         // how many the plan writes
    uint32_t done = 0, total = 0; // bytes: of the whole comparison, the whole write or the whole reading back; never goes down within one
};
using Progress = std::function<void(const Step &step)>;
// A line for the log file ("sector 0x100000: erased").
using Log = std::function<void(const std::string &line)>;

// Reads the owned regions and compares them with the image, sector by sector (the chip's erase sectors). image must
// have passed CheckImage.
[[nodiscard]] chip::Result MakePlan(chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, Plan *plan,
                                    const Progress &progress);

// What Apply did.
struct Outcome {
    chip::Result result = chip::Result::OK;
    uint32_t failedAddress = 0;  // the sector being written when it failed
    uint32_t sectorsWritten = 0;
    std::string message;         // for the screen: "" when all went well
};

// Writes the plan's differing sectors (erase, program, verify each), then reads every owned region back and checks it
// against the manifest's SHA-256. Runs in the install scope and puts the scope back, whatever happens.
[[nodiscard]] Outcome Apply(chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, const Plan &plan, const HashFunction &hash,
                            const Progress &progress, const Log &log);

// The OMOS version the manager's header in flash records: "0.0.9"; "unknown" for an OMOS header from before versions
// were recorded (0.0.8 and older); "" when there is no OMOS header (no OMOS on the chip).
[[nodiscard]] std::string InstalledVersion(chip::Chip &chip);

// Compares two versions "X.Y.Z" by number: < 0, 0 or > 0. Text that is not a version sorts first.
[[nodiscard]] int CompareVersions(const std::string &a, const std::string &b);

// The settings record's format version on the chip: the highest version among the copies with OMOS's magic (on the
// Xenium the record inside the envelope, or a bare record at a slot's start); 0 when neither slot holds one. A copy a newer
// OMOS wrote gives its version (settings::Loaded::newerA).
[[nodiscard]] uint16_t StoredSettingsFormat(chip::Chip &chip);

// OMOS starts from its defaults (the settings scope only; settings addendum v0.2, 5.3): a defaults copy written and verified in
// the slot without the newest good copy first, then the other slot erased. banks says what the list shows then: a reset the owner
// chose leaves only TSOP (decision 65); one that only replaces another firmware's data leaves the banks found, without a record.
// No bank is erased either way. A slot with another firmware's data is touched only with replaceForeign (the owner's yes), and settings a
// newer OMOS wrote only with replaceNewer (the owner's yes to a reset; else NEWER_SETTINGS and nothing written).
[[nodiscard]] chip::Result ResetSettings(chip::Chip &chip, const Log &log, bool replaceForeign = false, bool replaceNewer = false,
                                         settings::Banks banks = settings::Banks::TSOP_ONLY);
// Whether either settings slot holds another firmware's data (not erased, not OMOS's): an install or a settings write
// over it needs the owner's yes first (settings addendum v0.2, 5.1). Always false on chips without the envelope.
[[nodiscard]] bool ForeignSettingsData(chip::Chip &chip);

}  // namespace omos::install
