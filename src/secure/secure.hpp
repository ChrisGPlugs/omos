// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// What the EEPROM and hard disk security libraries share (docs/libraries_plan.md §2): one result type for every
// operation (spec 01 §7's kinds of failure), and buffers for secret material that are cleared when they go. Portable:
// no XODK, no kernel.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace omos::secure {

enum class Result : uint8_t {
    OK,
    INVALID_INPUT,       // the caller's value or file is not acceptable (wrong length, out of range)
    UNSUPPORTED_FORMAT,  // the data is not a format the library knows
    VALIDATION_FAILED,   // the data's own integrity fields are wrong (checksums)
    NOT_EDITABLE,        // the field is not on the allow-list
    OUT_OF_RANGE,        // the value is outside the field's permitted values
    TRANSPORT_FAILED,    // the bus, the kernel call or the device did not answer
    COMMAND_REJECTED,    // the device answered with an error
    TIMEOUT,
    VERIFY_MISMATCH,     // what was read back is not what was written
    CANCELLED,           // the user declined
    KEY_UNAVAILABLE,     // no validated key to work with
    STORAGE_FAILED,      // a file could not be written, read or verified
    ALREADY_EXISTS,      // the file is there and is never overwritten
    NOT_SUPPORTED,       // the device does not offer the feature (a drive without ATA security, an ATAPI device)
    FROZEN,              // the drive's security is frozen until its next power-on
    UNEXPECTED_STATE,    // the device is in a state the operation does not start from (or changed since it was shown)
    NOT_VERIFIED,        // the change could not be confirmed yet (Operation B before a power cycle was seen)
    LAST = NOT_VERIFIED,
};

// A short English name of a result, for logs and screens ("verify mismatch").
[[nodiscard]] const char *DescribeResult(Result result);

// Sets length bytes to zero in a way the compiler keeps, even when the buffer is not read again.
void Wipe(void *buffer, size_t length);

// A fixed-size secret (a key, a password): cleared when it goes, never copied. Moving is not offered either, so a
// secret lives in exactly one place.
template <size_t N>
class Secret {
public:
    Secret() = default;
    ~Secret() { Wipe(bytes_.data(), N); }
    Secret(const Secret &) = delete;
    Secret &operator=(const Secret &) = delete;

    [[nodiscard]] uint8_t *data() { return bytes_.data(); }
    [[nodiscard]] const uint8_t *data() const { return bytes_.data(); }
    [[nodiscard]] static constexpr size_t size() { return N; }
    void Clear() { Wipe(bytes_.data(), N); }
    [[nodiscard]] bool IsAllZero() const;

private:
    std::array<uint8_t, N> bytes_{};
};

template <size_t N>
bool Secret<N>::IsAllZero() const
{
    uint8_t any = 0;
    for (uint8_t b : bytes_)
        any |= b;
    return any == 0;
}

}  // namespace omos::secure
