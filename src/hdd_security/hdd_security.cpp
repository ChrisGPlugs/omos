// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk's ATA security as data (hdd_security.hpp).

#include "hdd_security.hpp"

#include <charconv>
#include <cstring>

namespace omos::hdd {

namespace {

constexpr size_t SERIAL_WORD = 10, SERIAL_WORDS = 10;
constexpr size_t MODEL_WORD = 27, MODEL_WORDS = 20;
constexpr size_t SECURITY_WORD = 128;
constexpr size_t INTEGRITY_WORD = 255;
constexpr uint8_t INTEGRITY_SIGNATURE = 0xA5;

constexpr char PENDING_HEADER[] = "omos-hdd-lock-check 1";

uint16_t Word(const IdentifyData &data, size_t word)
{
    return static_cast<uint16_t>(data[2 * word] | (data[2 * word + 1] << 8));
}

// An ATA string: each word's high byte is its first character. False when a character is not printable ASCII.
bool AtaString(const IdentifyData &data, size_t firstWord, size_t words, std::string *text)
{
    text->clear();
    for (size_t w = firstWord; w < firstWord + words; w++) {
        uint16_t value = Word(data, w);
        for (char c : {static_cast<char>(value >> 8), static_cast<char>(value & 0xFF)}) {
            if (c < 0x20 || c > 0x7E)
                return false;
            text->push_back(c);
        }
    }
    while (!text->empty() && text->back() == ' ')
        text->pop_back();
    return true;
}

bool Printable(std::string_view text)
{
    for (char c : text)
        if (c < 0x20 || c > 0x7E)
            return false;
    return true;
}

// Locked by the derived password and unlocked by the kernel: Operation B's state after a cold boot, and before it.
bool LockedReady(const SecurityState &s)
{
    return s.supported && s.enabled && !s.locked && !s.frozen && !s.countExpired && !s.maximum;
}

}  // namespace

SecurityState DecodeSecurity(uint16_t word)
{
    SecurityState s;
    s.word = word;
    s.supported = (word & 0x0001) != 0;
    s.enabled = (word & 0x0002) != 0;
    s.locked = (word & 0x0004) != 0;
    s.frozen = (word & 0x0008) != 0;
    s.countExpired = (word & 0x0010) != 0;
    s.maximum = (word & 0x0100) != 0;
    return s;
}

Result ParseIdentify(const IdentifyData &data, Drive *drive)
{
    if (drive == nullptr)
        return Result::INVALID_INPUT;
    *drive = Drive{};
    if ((Word(data, 0) & 0x8000) != 0)
        return Result::NOT_SUPPORTED;
    if ((Word(data, INTEGRITY_WORD) & 0xFF) == INTEGRITY_SIGNATURE) {
        uint8_t sum = 0;
        for (uint8_t b : data)
            sum = static_cast<uint8_t>(sum + b);
        if (sum != 0)
            return Result::VALIDATION_FAILED;
    }
    Drive parsed;
    if (!AtaString(data, MODEL_WORD, MODEL_WORDS, &parsed.model) || !AtaString(data, SERIAL_WORD, SERIAL_WORDS, &parsed.serial) ||
        parsed.model.empty())
        return Result::UNSUPPORTED_FORMAT;
    parsed.security = DecodeSecurity(Word(data, SECURITY_WORD));
    *drive = parsed;
    return Result::OK;
}

bool SameDrive(const Drive &a, const Drive &b)
{
    return a.model == b.model && a.serial == b.serial;
}

Result DerivePassword(ICrypto &crypto, const HddKey &key, const Drive &drive, Password *password)
{
    if (password == nullptr || key.IsAllZero() || drive.model.empty())
        return Result::INVALID_INPUT;
    Result result = crypto.HmacSha1(std::span<const uint8_t>(key.data(), key.size()),
                                    std::span(reinterpret_cast<const uint8_t *>(drive.model.data()), drive.model.size()),
                                    std::span(reinterpret_cast<const uint8_t *>(drive.serial.data()), drive.serial.size()),
                                    std::span<uint8_t, PASSWORD_SIZE>(password->data(), PASSWORD_SIZE));
    if (result != Result::OK) {
        password->Clear();
        return result;
    }
    return Result::OK;
}

std::span<const uint8_t> MasterPassword()
{
    static constexpr uint8_t MASTER[] = {'T', 'E', 'A', 'M', 'A', 'S', 'S', 'E', 'M', 'B', 'L', 'Y'};
    return MASTER;
}

Result BuildBlock(Identifier identifier, std::span<const uint8_t> password, Block *block)
{
    if (block == nullptr)
        return Result::INVALID_INPUT;
    block->Clear();
    if (password.empty() || password.size() > PASSWORD_FIELD_SIZE)
        return Result::INVALID_INPUT;
    // Control word: bit 0 master, bit 8 maximum security, never set here.
    block->data()[0] = identifier == Identifier::MASTER ? 0x01 : 0x00;
    block->data()[1] = 0x00;
    std::memcpy(block->data() + 2, password.data(), password.size());
    return Result::OK;
}

std::string FormatPendingCheck(const PendingCheck &check)
{
    return std::string(PENDING_HEADER) + "\nmodel=" + check.model + "\nserial=" + check.serial + "\npower_cycles=" +
           std::to_string(check.powerCycles) + "\n";
}

Result ParsePendingCheck(std::string_view text, PendingCheck *check)
{
    if (check == nullptr)
        return Result::INVALID_INPUT;
    *check = PendingCheck{};
    std::string_view lines[4];
    for (std::string_view &line : lines) {
        size_t end = text.find('\n');
        if (end == std::string_view::npos)
            return Result::UNSUPPORTED_FORMAT;
        line = text.substr(0, end);
        text.remove_prefix(end + 1);
    }
    if (!text.empty() || lines[0] != PENDING_HEADER || !lines[1].starts_with("model=") || !lines[2].starts_with("serial=") ||
        !lines[3].starts_with("power_cycles="))
        return Result::UNSUPPORTED_FORMAT;
    PendingCheck parsed;
    parsed.model = lines[1].substr(6);
    parsed.serial = lines[2].substr(7);  // as it is: a serial's leading spaces are part of it
    std::string_view count = lines[3].substr(13);
    auto [end, error] = std::from_chars(count.data(), count.data() + count.size(), parsed.powerCycles);
    if (error != std::errc() || end != count.data() + count.size() || count.empty() || parsed.model.empty() ||
        !Printable(parsed.model) || !Printable(parsed.serial))
        return Result::UNSUPPORTED_FORMAT;
    *check = parsed;
    return Result::OK;
}

Result VerifyAfterPowerCycle(const PendingCheck &check, const Drive &now, uint32_t powerCyclesNow)
{
    if (now.model != check.model || now.serial != check.serial)
        return Result::UNEXPECTED_STATE;
    if (!LockedReady(now.security))
        return Result::UNEXPECTED_STATE;
    return powerCyclesNow > check.powerCycles ? Result::OK : Result::NOT_VERIFIED;
}

}  // namespace omos::hdd
