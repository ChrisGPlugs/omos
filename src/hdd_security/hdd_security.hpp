// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk's ATA security as data (docs/libraries_plan.md §3.2, spec 03 §3-§4): the drive's IDENTIFY DEVICE data,
// the Xbox drive password derived from the console's hard disk key and the drive's own model and serial, the 512-byte
// blocks of the security commands, and the record Operation B leaves for the check after a power cycle (L7). Portable:
// the drive, the key and HMAC-SHA1 are reached through the interfaces of operations.hpp.
//
// From the ATA/ATAPI command set (ACS): IDENTIFY DEVICE word 0 bit 15 (0: an ATA device), words 10-19 the serial (20
// characters), 27-46 the model (40 characters), each word's two characters stored high byte first; word 128 the security
// status; word 255 the integrity word (low byte 0xA5: the high byte makes all 512 bytes sum to 0). SECURITY SET PASSWORD
// (0xF1), UNLOCK (0xF2) and DISABLE PASSWORD (0xF6) each send one 512-byte block: the control word (bit 0: master,
// bit 8: maximum security) in bytes 0-1, little-endian, and the password in bytes 2-33.
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "../secure/secure.hpp"

namespace omos::hdd {

using secure::Result;

constexpr size_t IDENTIFY_SIZE = 512;
constexpr size_t BLOCK_SIZE = 512;
constexpr size_t KEY_SIZE = 16;
constexpr size_t PASSWORD_SIZE = 20;        // the derived password: an HMAC-SHA1 digest, sent as binary
constexpr size_t PASSWORD_FIELD_SIZE = 32;  // the block's password field

using IdentifyData = std::array<uint8_t, IDENTIFY_SIZE>;
using HddKey = secure::Secret<KEY_SIZE>;
using Password = secure::Secret<PASSWORD_SIZE>;
using Block = secure::Secret<BLOCK_SIZE>;

namespace ata {
constexpr uint8_t IDENTIFY_DEVICE = 0xEC;
constexpr uint8_t SECURITY_SET_PASSWORD = 0xF1;
constexpr uint8_t SECURITY_UNLOCK = 0xF2;
constexpr uint8_t SECURITY_DISABLE_PASSWORD = 0xF6;
}  // namespace ata

// Word 128, the six bits spec 03 §4.2 names. Other bits (bit 5, enhanced erase, L13) are kept in word only.
struct SecurityState {
    uint16_t word = 0;
    bool supported = false;     // bit 0
    bool enabled = false;       // bit 1
    bool locked = false;        // bit 2
    bool frozen = false;        // bit 3
    bool countExpired = false;  // bit 4: too many wrong passwords since power-on
    bool maximum = false;       // bit 8: maximum security (clear: high)
};
[[nodiscard]] SecurityState DecodeSecurity(uint16_t word);

struct Drive {
    std::string model;   // byte order put right, trailing spaces removed
    std::string serial;  // the same; leading spaces kept (L13): the kernel derives the password with them
    SecurityState security;
};

// Parses IDENTIFY DEVICE data. NOT_SUPPORTED for an ATAPI device (word 0 bit 15: the DVD drive), VALIDATION_FAILED when
// the integrity word is there and the sum is wrong, UNSUPPORTED_FORMAT when the model is empty or the strings hold
// bytes other than printable ASCII.
[[nodiscard]] Result ParseIdentify(const IdentifyData &data, Drive *drive);

// The same drive: model and serial equal (the security state may differ).
[[nodiscard]] bool SameDrive(const Drive &a, const Drive &b);

// --- The password

// HMAC-SHA1 with two message parts (the kernel's XcHMAC on the console, a reference on the host).
class ICrypto {
public:
    virtual ~ICrypto() = default;
    [[nodiscard]] virtual Result HmacSha1(std::span<const uint8_t> key, std::span<const uint8_t> first, std::span<const uint8_t> second,
                                          std::span<uint8_t, PASSWORD_SIZE> digest) = 0;
};

// The drive's user password: HMAC-SHA1(key, model || serial), the model and serial as Drive holds them (spec 03 §3.3).
[[nodiscard]] Result DerivePassword(ICrypto &crypto, const HddKey &key, const Drive &drive, Password *password);

// The master password Operation B sets (L2): a generic one unlockers use, never logged or shown.
[[nodiscard]] std::span<const uint8_t> MasterPassword();

// --- Blocks

enum class Identifier : uint8_t { USER, MASTER };

// A security command's block: zeros, the control word (HIGH security only: maximum cannot be asked for), the password
// at bytes 2-33. INVALID_INPUT for an empty password or one longer than 32 bytes (the block is then all zeros).
[[nodiscard]] Result BuildBlock(Identifier identifier, std::span<const uint8_t> password, Block *block);

// --- Operation B's check after a power cycle (L7)

// What Operation B records, in a file on the drive it locked, before the user powers the console off and on.
struct PendingCheck {
    std::string model;
    std::string serial;
    uint32_t powerCycles = 0;  // the refurb record's count when the drive was locked
};
// "omos-hdd-lock-check 1\nmodel=...\nserial=...\npower_cycles=...\n" (no password, no key).
[[nodiscard]] std::string FormatPendingCheck(const PendingCheck &check);
[[nodiscard]] Result ParsePendingCheck(std::string_view text, PendingCheck *check);

// After a restart: OK when it is the same drive, the count went up (a cold boot happened, so the drive came up locked
// and the kernel unlocked it with the derived password) and the drive is enabled, not locked, not frozen, HIGH.
// NOT_VERIFIED when the count did not go up (no cold boot seen yet), UNEXPECTED_STATE for another drive or another
// state.
[[nodiscard]] Result VerifyAfterPowerCycle(const PendingCheck &check, const Drive &now, uint32_t powerCyclesNow);

}  // namespace omos::hdd
