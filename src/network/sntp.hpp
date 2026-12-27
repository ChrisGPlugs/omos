// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The time from a server on the internet: one SNTP request and its answer (RFC 4330, docs/network.md section 4). Only the bytes: the
// manager sends them and sets the clock.
#pragma once

#include <array>
#include <cstdint>
#include <span>

namespace omos::sntp {

constexpr uint16_t PORT = 123;
constexpr char DEFAULT_SERVER[] = "time.cloudflare.com";
constexpr size_t PACKET = 48;
constexpr int64_t EARLIEST = 1767225600, LATEST = 4102444800;  // 2026-01-01 and 2100-01-01, as seconds since 1970 (UTC)

// A request carrying nonce, which the server's answer must give back: an answer to anything else is not taken.
[[nodiscard]] std::array<uint8_t, PACKET> MakeRequest(uint64_t nonce);

// The time in answer, as 100 ns units since 1601 (the kernel's clock, UTC). False when it is not a usable answer to the request with nonce:
// too short, not a server's, not synchronised, or a date outside EARLIEST to LATEST.
[[nodiscard]] bool ReadAnswer(std::span<const uint8_t> answer, uint64_t nonce, int64_t *time);

}  // namespace omos::sntp
