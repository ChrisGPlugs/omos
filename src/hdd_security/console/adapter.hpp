// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk security operations' console side (docs/libraries_plan.md §2, §3.2): the drive through the kernel's IDE
// pass-through, the console's hard disk key and HMAC-SHA1 from the kernel, the refurb record's power-cycle count, and the
// pending-check file Operation B leaves on the drive (L7). Needs XODK and the kernel; the host tests use fakes.
#pragma once

#include <string>

#include "../operations.hpp"

namespace omos::hdd::console {

// The primary master drive: IOCTL_IDE_PASS_THROUGH on \Device\Harddisk0\Partition0 (a task file, a 512-byte PIO block in
// either direction, the drive's status and error registers back). A failed command still completes the request: ERR in
// the returned status is COMMAND_REJECTED, with the error register.
class PassThroughDevice : public IAtaDevice {
public:
    [[nodiscard]] Result Identify(IdentifyData *data) override;
    [[nodiscard]] Result SecurityCommand(uint8_t command, const Block &block, uint8_t *ataError) override;
};

// XboxHDKey, which the kernel sets at boot when the EEPROM's security section authenticates (L9).
class KernelKeyProvider : public IKeyProvider {
public:
    [[nodiscard]] Result HddKey(hdd::HddKey *key) override;
};

// The kernel's XcHMAC (two message parts), the function the kernel derives the drive password with.
class KernelCrypto : public ICrypto {
public:
    [[nodiscard]] Result HmacSha1(std::span<const uint8_t> key, std::span<const uint8_t> first, std::span<const uint8_t> second,
                                  std::span<uint8_t, PASSWORD_SIZE> digest) override;
};

// The refurb record's power-cycle count (ExReadWriteRefurbInfo): the kernel adds one at each cold boot of a disk with an
// exFAT or FATX layout. STORAGE_FAILED when the record cannot be read or has no signature.
[[nodiscard]] Result ReadPowerCycles(uint32_t *count);

// Operation B's record (FormatPendingCheck), on the drive it locked.
constexpr char PENDING_CHECK_PATH[] = "E:\\OMOS\\HDDLOCK.TXT";
[[nodiscard]] Result SavePendingCheck(const PendingCheck &check);
// STORAGE_FAILED when there is none, UNSUPPORTED_FORMAT when it is not one.
[[nodiscard]] Result LoadPendingCheck(PendingCheck *check);
[[nodiscard]] Result RemovePendingCheck();

}  // namespace omos::hdd::console
