// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The OMOS images the flash tool offers: packed images (tools/omos_pack.py) named omos_<chip>_vX.Y.Z.bin, each with its
// .bin.sha256 and .manifest.json beside it, found in the tool's own folder (D:), then on E:, then on the memory units
// (their top folder and \OMOS), through the shared file finder (src/files). Loading one reads all three files and turns
// the manifest's JSON into install::Manifest; the checks themselves are src/install's.
#pragma once

#include <string>
#include <vector>

#include "../../src/install/install.hpp"

namespace omos::images {

// One image found.
struct Found {
    std::string folder;   // the place it is in ("D:", "E:\OMOS", "MU1:\OMOS")
    std::string name;     // "omos_xenium_v0.0.9.bin"
    std::string where;    // what the screen shows for the folder ("THIS FOLDER", "E:\OMOS", "MEMORY UNIT 1A \OMOS")
    std::string version;  // from its manifest, else its name ("0.0.9"); "" when neither says
    bool hasSha256 = false;
    bool hasManifest = false;
    bool newest = false;  // the highest version among those found
};

// The images for chipKey ("xenium", "aladdin1mb") in every place, newest first. *looked gets the places searched, for a
// message when none is found.
[[nodiscard]] std::vector<Found> Find(const std::string &chipKey, std::string *looked);

// An image read whole, with its SHA-256 file and its manifest.
struct Loaded {
    std::vector<uint8_t> image;
    bool haveSha256 = false;
    install::Digest sha256{};  // from the .sha256 file
    install::Manifest manifest;
};

// Reads image, its .sha256 and its manifest. False with *error saying what is missing or unreadable: a missing .sha256
// or manifest stops here, before any check, and nothing is written.
[[nodiscard]] bool Load(const Found &image, Loaded *loaded, std::string *error);

// The manifest's JSON as install::Manifest. False with *error saying which field is wrong.
[[nodiscard]] bool ParseManifest(const std::string &text, install::Manifest *manifest, std::string *error);

}  // namespace omos::images
