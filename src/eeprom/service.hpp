// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The EEPROM's operations (docs/libraries_plan.md §3.1, spec 02 §6-§10): reading the chip, backing it up, writing edited
// user settings and restoring a backup. Portable: the chip and the files are reached through ITransport and IStorage,
// which the console adapter (console/adapter.hpp) implements over the kernel, and the host tests over fakes. Nothing
// here asks the user anything: the caller shows the differences (Compare) and confirms before Apply or Restore.
//
// Every write is followed by a read-back of the chip itself, never of the kernel's copy alone (the kernel's whole-image
// read returns its shadow, L12): the chip and the kernel's copy must both equal what was meant. A write is never
// retried.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "eeprom.hpp"

namespace omos::eeprom {

// The chip, as the kernel offers it.
class ITransport {
public:
    virtual ~ITransport() = default;
    // The kernel's copy of the whole image (ExQueryNonVolatileSetting 0xFFFF).
    [[nodiscard]] virtual Result ReadKernelCopy(Image *image) = 0;
    // The chip itself, byte by byte over the SMBus.
    [[nodiscard]] virtual Result ReadChip(Image *image) = 0;
    // One user setting (ExSaveNonVolatileSetting with the setting's index): the kernel writes it into its copy of the
    // user section, reseals the section's checksum and writes the words that changed.
    [[nodiscard]] virtual Result WriteSetting(uint16_t settingIndex, std::span<const uint8_t> value) = 0;
    // The whole image (ExSaveNonVolatileSetting 0xFFFF): the words that differ from the kernel's copy.
    [[nodiscard]] virtual Result WriteImage(const Image &image) = 0;
};

// Where backups go: a folder on the hard disk (memory units later, when XODK writes files on them).
class IStorage {
public:
    virtual ~IStorage() = default;
    [[nodiscard]] virtual bool Exists(const std::string &path) = 0;
    // Makes the folder when it is not there (its parent must be).
    [[nodiscard]] virtual Result MakeFolder(const std::string &folder) = 0;
    // Writes a new file whole: ALREADY_EXISTS when path is there (a file is never overwritten).
    [[nodiscard]] virtual Result WriteNew(const std::string &path, std::span<const uint8_t> contents) = 0;
    // Reads the file whole, when it holds at most maxBytes (INVALID_INPUT when it holds more).
    [[nodiscard]] virtual Result Read(const std::string &path, size_t maxBytes, std::vector<uint8_t> *contents) = 0;
};

using Sha256 = std::function<std::array<uint8_t, 32>(std::span<const uint8_t>)>;

// What the backups need besides the image: the time for the name (UTC), the hash for the metadata, OMOS's version.
struct BackupContext {
    DateTime when{};
    Sha256 sha256;
    std::string omosVersion;
};

// What a write did. chipWritten: a write reached the kernel, so when result is not OK the chip may be partly written
// (the screen says "EEPROM may be partially written", spec 02 §8.3) and the backups stay where they are.
struct WriteReport {
    Result result = Result::OK;
    bool chipWritten = false;
    std::string backupPath;  // Restore: the backup taken of the chip before it (empty when none was made)
};

// Reads the image: the kernel's copy and the chip read twice must agree (VERIFY_MISMATCH otherwise), and it must be a
// usable image (VALIDATION_FAILED: blank, all zeros, or a checksum wrong; *image is filled even then, for a report).
[[nodiscard]] Result ReadCurrent(ITransport &transport, Image *image, Validation *validation);

// Saves image as <folder>\<serial>_<YYYYMMDD-HHMMSS>.bin (or -2, -3...: never over another file), reads it back and
// compares it byte for byte, then writes the metadata beside it (<name>.json). *path is the .bin file's when it worked.
[[nodiscard]] Result SaveBackup(IStorage &storage, const std::string &folder, const Image &image, const BackupContext &context,
                                std::string *path);

// Reads a backup file and checks it (ParseBackup's rules). A .json beside it is not needed.
[[nodiscard]] Result LoadBackup(IStorage &storage, const std::string &path, Image *image, Validation *validation);

// Writes the user settings edited from original (the image ReadCurrent gave) into edited (SetDword, SetText... on a
// copy). Refused before anything is written when: edited is not usable, something other than editable fields differs
// (NOT_EDITABLE), nothing differs (INVALID_INPUT), or the chip no longer holds original (VERIFY_MISMATCH, nothing
// written). Each changed field goes through its setting index, so the kernel's copy follows; then the chip and the
// kernel's copy must equal edited.
[[nodiscard]] WriteReport ApplyEdits(ITransport &transport, const Image &original, const Image &edited);

// Restores backup (from LoadBackup) over the chip: reads the chip (it must read as ReadCurrent says; a chip that cannot
// be read or is not usable is not restored over here), saves a backup of it in backupFolder first (spec 02 §8.1: no
// restore without one), writes the whole image, then the chip and the kernel's copy must equal backup. The caller has
// shown Compare(current, backup) (Difference::encryptedDiffers: the hard disk key changes) and confirmed.
[[nodiscard]] WriteReport Restore(ITransport &transport, IStorage &storage, const std::string &backupFolder, const Image &backup,
                                  const BackupContext &context);

}  // namespace omos::eeprom
