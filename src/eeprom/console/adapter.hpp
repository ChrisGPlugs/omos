// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The EEPROM operations' console side (docs/libraries_plan.md §2): the chip through the kernel's non-volatile settings and
// the SMBus, backups on the hard disk, XODK's SHA-256 and the clock. Needs XODK and the kernel; the host tests use fakes.
#pragma once

#include "../service.hpp"

namespace omos::eeprom::console {

// The chip: the kernel's copy (ExQueryNonVolatileSetting 0xFFFF), the chip itself (HalReadSMBusValue at 0xA8, a byte at a
// time), a user setting (ExSaveNonVolatileSetting with its index) and the whole image (ExSaveNonVolatileSetting 0xFFFF).
class KernelTransport : public ITransport {
public:
    [[nodiscard]] Result ReadKernelCopy(Image *image) override;
    [[nodiscard]] Result ReadChip(Image *image) override;
    [[nodiscard]] Result WriteSetting(uint16_t settingIndex, std::span<const uint8_t> value) override;
    [[nodiscard]] Result WriteImage(const Image &image) override;
};

// Backups on the hard disk's drives ("E:\OMOS\EEPROM"): files written whole with XODK's safe_save (a power cut leaves
// the old file or the new one), never over an existing one. Memory units are read (src/files) but not written: XODK
// writes no files on them yet, so WriteNew and MakeFolder refuse a memory unit's path with STORAGE_FAILED.
class HardDiskStorage : public IStorage {
public:
    [[nodiscard]] bool Exists(const std::string &path) override;
    [[nodiscard]] Result MakeFolder(const std::string &folder) override;
    [[nodiscard]] Result WriteNew(const std::string &path, std::span<const uint8_t> contents) override;
    [[nodiscard]] Result Read(const std::string &path, size_t maxBytes, std::vector<uint8_t> *contents) override;
};

// The backups' context on the console: the time now (UTC, from the kernel's clock), XODK's SHA-256, and version.
[[nodiscard]] BackupContext MakeBackupContext(std::string_view omosVersion);

}  // namespace omos::eeprom::console
