// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "sntp.hpp"

namespace omos::sntp {

namespace {

constexpr size_t STRATUM = 1, ORIGINATE = 24, TRANSMIT = 40;  // offsets in a packet
constexpr uint8_t VERSION_4_CLIENT = 0x23;
constexpr int64_t ERA_SECONDS = 1LL << 32;             // an NTP era; the second begins in February 2036
constexpr int64_t FROM_1900 = 2208988800, FROM_1601 = 11644473600;  // to 1970, in seconds

uint64_t Get(const uint8_t *p, int bytes)
{
    uint64_t value = 0;
    for (int i = 0; i < bytes; i++)
        value = value << 8 | p[i];
    return value;
}

}  // namespace

std::array<uint8_t, PACKET> MakeRequest(uint64_t nonce)
{
    std::array<uint8_t, PACKET> packet{};
    packet[0] = VERSION_4_CLIENT;
    for (size_t i = 0; i < 8; i++)
        packet[TRANSMIT + i] = static_cast<uint8_t>(nonce >> (56 - 8 * i));
    return packet;
}

bool ReadAnswer(std::span<const uint8_t> answer, uint64_t nonce, int64_t *time)
{
    if (answer.size() < PACKET)
        return false;
    int leap = answer[0] >> 6, mode = answer[0] & 7;
    // Leap 3: the server's own clock is not set. Stratum 0: it refuses us; above 15: not synchronised.
    if (mode != 4 || leap == 3 || answer[STRATUM] == 0 || answer[STRATUM] > 15 || Get(&answer[ORIGINATE], 8) != nonce)
        return false;
    int64_t seconds = static_cast<int64_t>(Get(&answer[TRANSMIT], 4));
    if (seconds < ERA_SECONDS / 2)
        seconds += ERA_SECONDS;
    seconds -= FROM_1900;
    if (seconds < EARLIEST || seconds >= LATEST)
        return false;
    int64_t fraction = static_cast<int64_t>(Get(&answer[TRANSMIT + 4], 4) * 10000000 >> 32);
    *time = (seconds + FROM_1601) * 10000000 + fraction;
    return true;
}

}  // namespace omos::sntp
