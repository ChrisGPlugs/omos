// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// SHA-1 (FIPS 180-4) and HMAC-SHA1 (RFC 2104) for the host tests: the reference the hard disk password is checked with
// (spec 03 §12.2), where the console uses the kernel's XcHMAC. Checked against FIPS 180's "abc" vector and RFC 2202's
// HMAC-SHA1 cases in test_hdd.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace omos::test {

inline std::array<uint8_t, 20> Sha1(const uint8_t *data, size_t length)
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    auto rotate = [](uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    auto block = [&](const uint8_t *p) {
        uint32_t w[80];
        for (int i = 0; i < 16; i++)
            w[i] = (uint32_t{p[4 * i]} << 24) | (uint32_t{p[4 * i + 1]} << 16) | (uint32_t{p[4 * i + 2]} << 8) | p[4 * i + 3];
        for (int i = 16; i < 80; i++)
            w[i] = rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            uint32_t f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            uint32_t t = rotate(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotate(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    };
    size_t full = length / 64;
    for (size_t i = 0; i < full; i++)
        block(data + 64 * i);
    uint8_t tail[128] = {};
    size_t rest = length - 64 * full;
    if (rest != 0)
        std::memcpy(tail, data + 64 * full, rest);
    tail[rest] = 0x80;
    size_t tailLength = rest + 9 <= 64 ? 64 : 128;
    uint64_t bits = static_cast<uint64_t>(length) * 8;
    for (int i = 0; i < 8; i++)
        tail[tailLength - 1 - i] = static_cast<uint8_t>(bits >> (8 * i));
    block(tail);
    if (tailLength == 128)
        block(tail + 64);
    std::array<uint8_t, 20> digest{};
    for (int i = 0; i < 5; i++)
        for (int j = 0; j < 4; j++)
            digest[4 * i + j] = static_cast<uint8_t>(h[i] >> (24 - 8 * j));
    return digest;
}

inline std::array<uint8_t, 20> HmacSha1(const uint8_t *key, size_t keyLength, const uint8_t *message, size_t messageLength)
{
    uint8_t k[64] = {};
    if (keyLength > 64) {
        std::array<uint8_t, 20> hashed = Sha1(key, keyLength);
        std::memcpy(k, hashed.data(), hashed.size());
    } else if (keyLength != 0) {
        std::memcpy(k, key, keyLength);
    }
    std::vector<uint8_t> inner(64 + messageLength);
    for (int i = 0; i < 64; i++)
        inner[i] = k[i] ^ 0x36;
    if (messageLength != 0)
        std::memcpy(inner.data() + 64, message, messageLength);
    std::array<uint8_t, 20> innerDigest = Sha1(inner.data(), inner.size());
    uint8_t outer[84];
    for (int i = 0; i < 64; i++)
        outer[i] = k[i] ^ 0x5C;
    std::memcpy(outer + 64, innerDigest.data(), 20);
    return Sha1(outer, sizeof(outer));
}

}  // namespace omos::test
