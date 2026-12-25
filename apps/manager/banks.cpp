// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's bank operations (banks.hpp).

#include "banks.hpp"

#include <cstdio>
#include <cstring>
#include <span>
#include <vector>
#include <xodk.hpp>

namespace omos::banks {

namespace {

constexpr uint32_t CHUNK = 0x4000;  // read and program in 16 KiB pieces, reporting progress after each

std::array<uint8_t, 32> ToArray(const xodk::crypto::hash::SHA256Digest &digest)
{
    std::array<uint8_t, 32> out{};
    std::memcpy(out.data(), digest.data(), out.size());
    return out;
}

}  // namespace

void FormatHash(const uint8_t *hash, int bytes, char *out)
{
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < bytes; i++) {
        out[2 * i] = HEX[hash[i] >> 4];
        out[2 * i + 1] = HEX[hash[i] & 15];
    }
    out[2 * bytes] = 0;
}

chip::Result Scan(chip::Chip &driver, uint8_t slot, BankState *state, const Progress &progress)
{
    const chip::Slot *s = driver.FindSlot(slot);
    if (s == nullptr)
        return chip::Result::OUT_OF_RANGE;
    xodk::crypto::hash::SHA256Hash hash;
    std::vector<uint8_t> chunk(CHUNK);
    bool erased = true;
    for (uint32_t done = 0; done < s->size; done += CHUNK) {
        if (chip::Result r = driver.Read(s->offset + done, chunk.data(), CHUNK); r != chip::Result::OK)
            return r;
        for (uint8_t b : chunk)
            erased = erased && b == 0xFF;
        hash.AddBytes(std::as_bytes(std::span(chunk)));
        if (progress)
            progress("READING", done + CHUNK, s->size);
    }
    state->slot = slot;
    state->erased = erased;
    state->sha256 = ToArray(hash.FinishDigest());
    state->scanned = true;
    return chip::Result::OK;
}

chip::Result ReadImage(chip::Chip &driver, uint8_t slot, std::vector<uint8_t> *image, const Progress &progress)
{
    const chip::Slot *s = driver.FindSlot(slot);
    if (s == nullptr || !driver.IsUserSlot(slot))
        return chip::Result::OUT_OF_RANGE;
    image->resize(s->size);
    for (uint32_t done = 0; done < s->size; done += CHUNK) {
        if (chip::Result r = driver.Read(s->offset + done, image->data() + done, CHUNK); r != chip::Result::OK)
            return r;
        if (progress)
            progress("READING", done + CHUNK, s->size);
    }
    return chip::Result::OK;
}

std::array<uint8_t, 32> Sha256(std::span<const uint8_t> data)
{
    return ToArray(xodk::crypto::hash::HashBytesSHA256(std::as_bytes(data)));
}

Verdict Verify(chip::Chip &driver, const settings::Settings &settings, uint8_t slot, BankState *state, const Progress &progress)
{
    if (Scan(driver, slot, state, progress) != chip::Result::OK)
        return Verdict::READ_FAILED;
    if (settings::IsUnfinished(settings, slot))
        return Verdict::NOT_FINISHED;
    const uint8_t *recorded = nullptr;
    if (!settings::RecordedHash(settings, slot, &recorded))
        return Verdict::NO_RECORD;
    return std::memcmp(recorded, state->sha256.data(), settings::RECORDED_HASH_BYTES) == 0 ? Verdict::MATCHES : Verdict::DIFFERS;
}

const char *VerdictName(Verdict verdict)
{
    switch (verdict) {
    case Verdict::MATCHES: return "MATCHES ITS RECORD";
    case Verdict::DIFFERS: return "DIFFERS FROM ITS RECORD";
    case Verdict::NO_RECORD: return "NO RECORD TO CHECK AGAINST";
    case Verdict::NOT_FINISHED: return "NOT FINISHED: WRITE IT AGAIN OR ERASE IT";
    case Verdict::READ_FAILED: return "COULD NOT BE READ";
    }
    return "?";
}

}  // namespace omos::banks
