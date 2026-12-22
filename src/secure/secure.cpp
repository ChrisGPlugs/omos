// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "secure.hpp"

namespace omos::secure {

const char *DescribeResult(Result result)
{
    switch (result) {
    case Result::OK: return "ok";
    case Result::INVALID_INPUT: return "invalid input";
    case Result::UNSUPPORTED_FORMAT: return "unsupported format";
    case Result::VALIDATION_FAILED: return "validation failed";
    case Result::NOT_EDITABLE: return "not editable";
    case Result::OUT_OF_RANGE: return "out of range";
    case Result::TRANSPORT_FAILED: return "transport failed";
    case Result::COMMAND_REJECTED: return "command rejected";
    case Result::TIMEOUT: return "timeout";
    case Result::VERIFY_MISMATCH: return "verify mismatch";
    case Result::CANCELLED: return "cancelled";
    case Result::KEY_UNAVAILABLE: return "key unavailable";
    case Result::STORAGE_FAILED: return "storage failed";
    case Result::ALREADY_EXISTS: return "already exists";
    case Result::NOT_SUPPORTED: return "not supported";
    case Result::FROZEN: return "security frozen";
    case Result::UNEXPECTED_STATE: return "unexpected state";
    case Result::NOT_VERIFIED: return "not verified";
    }
    return "unknown result";
}

void Wipe(void *buffer, size_t length)
{
    volatile uint8_t *bytes = static_cast<volatile uint8_t *>(buffer);
    for (size_t i = 0; i < length; i++)
        bytes[i] = 0;
}

}  // namespace omos::secure
