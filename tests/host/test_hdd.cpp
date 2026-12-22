// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host tests of the hard disk security library (src/hdd_security), spec 03 §10: the HMAC-SHA1 reference against RFC
// 2202, the IDENTIFY parser, the password, the command blocks, Operations A and B against a fake drive in every state
// the spec names, a failure injected at every command and every IDENTIFY, and the check after a power cycle. Every
// drive and key here is made up.
//
// The fake drive follows the ATA security feature set (ACS) as public documentation describes it: SET PASSWORD of the
// user password enables security, of the master password does not; a drive with security enabled is locked after
// power-on; UNLOCK and DISABLE take the user password (or the master password at HIGH); a wrong password is rejected
// with ABRT and counted, and after 5 the count expires until the next power-on; FROZEN rejects SET PASSWORD and
// DISABLE; a locked drive rejects SET PASSWORD and DISABLE.

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/hdd_security/hdd_security.hpp"
#include "../../src/hdd_security/operations.hpp"
#include "sha1.hpp"
#include "test.hpp"

using namespace omos;
using hdd::Drive;
using hdd::Operation;
using hdd::Stage;
using secure::Result;

namespace {

constexpr uint8_t ABRT = 0x04;

std::vector<uint8_t> Bytes(std::string_view text)
{
    return std::vector<uint8_t>(text.begin(), text.end());
}

std::string Hex(const uint8_t *data, size_t length)
{
    std::string text;
    char two[3];
    for (size_t i = 0; i < length; i++) {
        std::snprintf(two, sizeof(two), "%02x", data[i]);
        text += two;
    }
    return text;
}

// The reference HMAC-SHA1 over the two parts joined.
class ReferenceCrypto : public hdd::ICrypto {
public:
    std::vector<uint8_t> lastFirst, lastSecond;
    bool fails = false;

    Result HmacSha1(std::span<const uint8_t> key, std::span<const uint8_t> first, std::span<const uint8_t> second,
                    std::span<uint8_t, hdd::PASSWORD_SIZE> digest) override
    {
        lastFirst.assign(first.begin(), first.end());
        lastSecond.assign(second.begin(), second.end());
        if (fails) {
            std::fill(digest.begin(), digest.end(), 0xEE);
            return Result::TRANSPORT_FAILED;
        }
        std::vector<uint8_t> message(first.begin(), first.end());
        message.insert(message.end(), second.begin(), second.end());
        std::array<uint8_t, 20> d = test::HmacSha1(key.data(), key.size(), message.data(), message.size());
        std::copy(d.begin(), d.end(), digest.begin());
        return Result::OK;
    }
};

const uint8_t KEY[16] = {0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};

class FakeKeys : public hdd::IKeyProvider {
public:
    const uint8_t *key = KEY;
    Result HddKey(hdd::HddKey *out) override
    {
        std::memcpy(out->data(), key, 16);
        return Result::OK;
    }
};

// The password a drive of this model and serial has with key: the reference over the literal joined string.
std::array<uint8_t, 20> ExpectedPassword(const uint8_t *key, const std::string &model, const std::string &serial)
{
    std::string joined = model + serial;
    return test::HmacSha1(key, 16, reinterpret_cast<const uint8_t *>(joined.data()), joined.size());
}

// IDENTIFY DEVICE data: word 0 (ATA or ATAPI), the strings in ATA order padded with spaces, word 128, and the integrity
// word when asked.
hdd::IdentifyData MakeIdentify(const std::string &model, const std::string &serial, uint16_t security, bool atapi = false,
                               bool integrity = true)
{
    hdd::IdentifyData data{};
    auto put = [&](size_t word, uint16_t value) {
        data[2 * word] = static_cast<uint8_t>(value);
        data[2 * word + 1] = static_cast<uint8_t>(value >> 8);
    };
    auto putString = [&](size_t firstWord, size_t words, std::string text) {
        text.resize(words * 2, ' ');
        for (size_t w = 0; w < words; w++)
            put(firstWord + w, static_cast<uint16_t>((static_cast<uint8_t>(text[2 * w]) << 8) | static_cast<uint8_t>(text[2 * w + 1])));
    };
    put(0, atapi ? 0x85C0 : 0x0040);
    putString(10, 10, serial);
    putString(27, 20, model);
    put(128, security);
    if (integrity) {
        data[510] = 0xA5;
        uint8_t sum = 0;
        for (size_t i = 0; i < 511; i++)
            sum = static_cast<uint8_t>(sum + data[i]);
        data[511] = static_cast<uint8_t>(-sum);
    }
    return data;
}

struct Sent {
    uint8_t command;
    std::array<uint8_t, 512> block;
};

class FakeDrive : public hdd::IAtaDevice {
public:
    std::string model = "FAKEDISK 8000";
    std::string serial = "        AB12CD34";  // right-aligned, as drives report it (L13)
    bool supported = true, enabled = false, locked = false, frozen = false, maximum = false;
    int wrongTries = 0;
    bool hasUser = false, hasMaster = false;
    std::array<uint8_t, 32> user{}, master{};
    std::vector<Sent> sent;
    int identifies = 0;

    // Faults: the nth security command (counted from 0) or IDENTIFY answers with this result; a drive that accepts a
    // command and does nothing; another drive put in after this many IDENTIFYs.
    int failCommand = -1;
    Result commandFault = Result::TIMEOUT;
    int failIdentify = -1;
    Result identifyFault = Result::TRANSPORT_FAILED;
    bool ignoresCommands = false;
    int swapAfterIdentifies = -1;

    bool CountExpired() const { return wrongTries >= 5; }
    uint16_t SecurityWord() const
    {
        return static_cast<uint16_t>((supported ? 0x0001 : 0) | (enabled ? 0x0002 : 0) | (locked ? 0x0004 : 0) | (frozen ? 0x0008 : 0) |
                                     (CountExpired() ? 0x0010 : 0) | (maximum ? 0x0100 : 0) | 0x0020);
    }
    // Power off and on: locked when security is enabled, the count of wrong tries cleared, not frozen.
    void PowerCycle()
    {
        locked = enabled;
        wrongTries = 0;
        frozen = false;
    }
    // What the kernel does at a cold boot: one UNLOCK with the password derived from its key.
    bool KernelUnlock(const uint8_t *key)
    {
        std::array<uint8_t, 20> password = ExpectedPassword(key, model, serial);
        hdd::Block block;
        CHECK(hdd::BuildBlock(hdd::Identifier::USER, password, &block) == Result::OK);
        uint8_t error = 0;
        return Execute(hdd::ata::SECURITY_UNLOCK, block.data(), &error) == Result::OK;
    }

    Result Identify(hdd::IdentifyData *data) override
    {
        int n = identifies++;
        if (n == failIdentify)
            return identifyFault;
        if (swapAfterIdentifies >= 0 && n >= swapAfterIdentifies)
            *data = MakeIdentify("OTHERDISK 500", "ZZ99", SecurityWord());
        else
            *data = MakeIdentify(model, serial, SecurityWord());
        return Result::OK;
    }
    Result SecurityCommand(uint8_t command, const hdd::Block &block, uint8_t *ataError) override
    {
        Sent s{command, {}};
        std::memcpy(s.block.data(), block.data(), 512);
        sent.push_back(s);
        if (static_cast<int>(sent.size()) - 1 == failCommand) {
            if (commandFault == Result::COMMAND_REJECTED)
                *ataError = ABRT;
            return commandFault;
        }
        if (ignoresCommands)
            return Result::OK;
        return Execute(command, block.data(), ataError);
    }

    int Count(uint8_t command) const
    {
        return static_cast<int>(std::count_if(sent.begin(), sent.end(), [&](const Sent &s) { return s.command == command; }));
    }

private:
    Result Reject(uint8_t *ataError)
    {
        *ataError = ABRT;
        return Result::COMMAND_REJECTED;
    }
    Result Wrong(uint8_t *ataError)
    {
        wrongTries++;
        return Reject(ataError);
    }
    bool Matches(const uint8_t *block) const
    {
        bool masterId = (block[0] & 0x01) != 0;
        if (masterId)
            return hasMaster && !maximum && std::memcmp(block + 2, master.data(), 32) == 0;
        return hasUser && std::memcmp(block + 2, user.data(), 32) == 0;
    }
    Result Execute(uint8_t command, const uint8_t *block, uint8_t *ataError)
    {
        if (!supported)
            return Reject(ataError);
        switch (command) {
        case hdd::ata::SECURITY_SET_PASSWORD:
            if (locked || frozen)
                return Reject(ataError);
            if ((block[0] & 0x01) != 0) {
                std::memcpy(master.data(), block + 2, 32);
                hasMaster = true;
            } else {
                std::memcpy(user.data(), block + 2, 32);
                hasUser = true;
                enabled = true;
                maximum = (block[1] & 0x01) != 0;
            }
            return Result::OK;
        case hdd::ata::SECURITY_UNLOCK:
            if (CountExpired())
                return Reject(ataError);
            if (!Matches(block))
                return Wrong(ataError);
            locked = false;
            return Result::OK;
        case hdd::ata::SECURITY_DISABLE_PASSWORD:
            if (locked || frozen || CountExpired())
                return Reject(ataError);
            if (!Matches(block))
                return Wrong(ataError);
            enabled = false;
            hasUser = false;
            user.fill(0);
            return Result::OK;
        default:
            return Reject(ataError);
        }
    }
};

// A drive locked by this console (Operation B done earlier, then a power cycle).
FakeDrive LockedDrive(bool kernelUnlocked)
{
    FakeDrive drive;
    std::array<uint8_t, 20> password = ExpectedPassword(KEY, drive.model, drive.serial);
    std::memcpy(drive.user.data(), password.data(), 20);
    drive.hasUser = true;
    const auto master = hdd::MasterPassword();
    std::memcpy(drive.master.data(), master.data(), master.size());
    drive.hasMaster = true;
    drive.enabled = true;
    drive.locked = !kernelUnlocked;
    return drive;
}

hdd::Report Run(Operation operation, FakeDrive &drive, FakeKeys &keys)
{
    ReferenceCrypto crypto;
    hdd::Prepared prepared = hdd::Prepare(operation, keys, drive);
    return hdd::Execute(prepared, keys, crypto, drive);
}

hdd::Report Run(Operation operation, FakeDrive &drive)
{
    FakeKeys keys;
    return Run(operation, drive, keys);
}

}  // namespace

TEST(hdd_reference_hmac_sha1)
{
    auto sha1 = [](std::string_view text) {
        std::array<uint8_t, 20> d = test::Sha1(reinterpret_cast<const uint8_t *>(text.data()), text.size());
        return Hex(d.data(), 20);
    };
    CHECK(sha1("abc") == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(sha1("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    CHECK(sha1("") == "da39a3ee5e6b4b0d3255bfef95601890afd80709");

    // RFC 2202, HMAC-SHA1 cases 1, 2, 3 and 6, through the two-part interface split at every point.
    struct Case {
        std::vector<uint8_t> key, data;
        const char *digest;
    };
    const Case cases[] = {
        {std::vector<uint8_t>(20, 0x0B), Bytes("Hi There"), "b617318655057264e28bc0b6fb378c8ef146be00"},
        {Bytes("Jefe"), Bytes("what do ya want for nothing?"), "effcdf6ae5eb2fa2d27416d5f184df9c259a7c79"},
        {std::vector<uint8_t>(20, 0xAA), std::vector<uint8_t>(50, 0xDD), "125d7342b9ac11cd91a39af48aa17b4f63f175d3"},
        {std::vector<uint8_t>(80, 0xAA), Bytes("Test Using Larger Than Block-Size Key - Hash Key First"),
         "aa4ae5e15272d00e95705637ce8a3b55ed402112"},
    };
    ReferenceCrypto crypto;
    for (const Case &c : cases) {
        for (size_t split = 0; split <= c.data.size(); split++) {
            std::array<uint8_t, 20> digest{};
            CHECK(crypto.HmacSha1(c.key, std::span(c.data.data(), split), std::span(c.data.data() + split, c.data.size() - split), digest) ==
                  Result::OK);
            CHECK(Hex(digest.data(), 20) == c.digest);
        }
    }
}

TEST(hdd_parse_identify)
{
    Drive drive;
    // Byte order put right, trailing spaces removed, leading spaces kept (L13).
    CHECK(hdd::ParseIdentify(MakeIdentify("ST3500312CS", "            5VVTW2S0", 0x0021), &drive) == Result::OK);
    CHECK(drive.model == "ST3500312CS" && drive.serial == "            5VVTW2S0");
    CHECK(drive.security.word == 0x0021 && drive.security.supported && !drive.security.enabled && !drive.security.locked);
    // An odd length (the last word half space) and a model filling all 40 characters.
    std::string full(40, 'M');
    CHECK(hdd::ParseIdentify(MakeIdentify(full, "ABC", 0x0001), &drive) == Result::OK && drive.model == full && drive.serial == "ABC");
    // A space inside a name stays.
    CHECK(hdd::ParseIdentify(MakeIdentify("WDC WD800BB-00CAA1", "WD-WMA8E1234567", 0), &drive) == Result::OK);
    CHECK(drive.model == "WDC WD800BB-00CAA1" && drive.serial == "WD-WMA8E1234567" && !drive.security.supported);
    // No integrity word: not checked.
    CHECK(hdd::ParseIdentify(MakeIdentify("QEMU HARDDISK", "QM00001", 0x0003, false, false), &drive) == Result::OK);

    // Word 128: each of the six bits on its own; the others (bit 5) kept in word only.
    hdd::SecurityState s = hdd::DecodeSecurity(0x011F);
    CHECK(s.supported && s.enabled && s.locked && s.frozen && s.countExpired && s.maximum);
    s = hdd::DecodeSecurity(0x0020);
    CHECK(!s.supported && !s.enabled && !s.locked && !s.frozen && !s.countExpired && !s.maximum && s.word == 0x0020);
    CHECK(hdd::DecodeSecurity(0x0004).locked && !hdd::DecodeSecurity(0x0004).enabled);  // enabled and locked are distinct

    // Refusals: the DVD drive (ATAPI), a bad integrity sum, a control character, an empty model.
    CHECK(hdd::ParseIdentify(MakeIdentify("XBOX DVD", "123", 0, true), &drive) == Result::NOT_SUPPORTED);
    hdd::IdentifyData data = MakeIdentify("FAKEDISK", "1", 0x0001);
    data[100] ^= 1;
    CHECK(hdd::ParseIdentify(data, &drive) == Result::VALIDATION_FAILED);
    CHECK(hdd::ParseIdentify(MakeIdentify(std::string("BAD\x01NAME", 8), "1", 0x0001), &drive) == Result::UNSUPPORTED_FORMAT);
    CHECK(hdd::ParseIdentify(MakeIdentify("", "1", 0x0001), &drive) == Result::UNSUPPORTED_FORMAT);
    CHECK(drive.model.empty());
    CHECK(hdd::ParseIdentify(data, nullptr) == Result::INVALID_INPUT);

    Drive a{"M", "S", {}}, b{"M", "S ", {}}, c{"M", "S", hdd::DecodeSecurity(0x0003)};
    CHECK(hdd::SameDrive(a, c) && !hdd::SameDrive(a, b));
}

TEST(hdd_password)
{
    ReferenceCrypto crypto;
    hdd::HddKey key;
    std::memcpy(key.data(), KEY, 16);
    Drive drive;
    CHECK(hdd::ParseIdentify(MakeIdentify("FAKEDISK 8000", "        AB12CD34", 0x0001), &drive) == Result::OK);
    hdd::Password password;
    CHECK(hdd::DerivePassword(crypto, key, drive, &password) == Result::OK);
    // The model, then the serial with its leading spaces and without trailing ones; the digest as binary.
    CHECK(crypto.lastFirst == Bytes("FAKEDISK 8000") && crypto.lastSecond == Bytes("        AB12CD34"));
    std::array<uint8_t, 20> expected = test::HmacSha1(KEY, 16, reinterpret_cast<const uint8_t *>("FAKEDISK 8000        AB12CD34"), 29);
    CHECK(std::memcmp(password.data(), expected.data(), 20) == 0);
    // Another serial, another password.
    Drive other = drive;
    other.serial = "AB12CD34";
    hdd::Password otherPassword;
    CHECK(hdd::DerivePassword(crypto, key, other, &otherPassword) == Result::OK);
    CHECK(std::memcmp(password.data(), otherPassword.data(), 20) != 0);

    // Refusals: a key of zeros, a crypto failure (the password is cleared, not left half made).
    hdd::HddKey zero;
    CHECK(hdd::DerivePassword(crypto, zero, drive, &password) == Result::INVALID_INPUT);
    crypto.fails = true;
    CHECK(hdd::DerivePassword(crypto, key, drive, &password) == Result::TRANSPORT_FAILED && password.IsAllZero());
}

TEST(hdd_blocks)
{
    hdd::Block block;
    const uint8_t password[20] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20};
    CHECK(hdd::BuildBlock(hdd::Identifier::USER, password, &block) == Result::OK);
    CHECK(block.size() == 512 && block.data()[0] == 0x00 && block.data()[1] == 0x00);
    CHECK(std::memcmp(block.data() + 2, password, 20) == 0);
    bool restZero = true;
    for (size_t i = 22; i < 512; i++)
        restZero &= block.data()[i] == 0;
    CHECK(restZero);

    const auto master = hdd::MasterPassword();
    // The library's constant (L2), never spelled out in the tests: 12 upper-case ASCII letters.
    bool letters = master.size() == 12;
    for (uint8_t c : master)
        letters &= c >= 'A' && c <= 'Z';
    CHECK(letters);
    CHECK(hdd::BuildBlock(hdd::Identifier::MASTER, master, &block) == Result::OK);
    CHECK(block.data()[0] == 0x01 && block.data()[1] == 0x00 && std::memcmp(block.data() + 2, master.data(), 12) == 0);
    restZero = true;
    for (size_t i = 14; i < 512; i++)
        restZero &= block.data()[i] == 0;
    CHECK(restZero);

    // A full 32-byte field fits; 33 bytes and an empty password do not (the block is left all zeros).
    std::vector<uint8_t> field(32, 0x5A);
    CHECK(hdd::BuildBlock(hdd::Identifier::USER, field, &block) == Result::OK && block.data()[33] == 0x5A && block.data()[34] == 0);
    field.push_back(1);
    CHECK(hdd::BuildBlock(hdd::Identifier::USER, field, &block) == Result::INVALID_INPUT && block.IsAllZero());
    CHECK(hdd::BuildBlock(hdd::Identifier::USER, {}, &block) == Result::INVALID_INPUT && block.IsAllZero());
}

TEST(hdd_operation_a_states)
{
    // Not secured: nothing to do, nothing sent.
    FakeDrive plain;
    FakeKeys keys;
    hdd::Prepared prepared = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, plain);
    CHECK(prepared.result == Result::OK && prepared.nothingToDo && prepared.drive.model == "FAKEDISK 8000");
    hdd::Report report = Run(Operation::UNLOCK_AND_DISABLE, plain);
    CHECK(report.result == Result::OK && report.stage == Stage::DONE && plain.sent.empty() && !report.securityChanged);

    // Enabled and unlocked (the kernel unlocked it at boot): DISABLE only, then verified.
    FakeDrive unlocked = LockedDrive(true);
    report = Run(Operation::UNLOCK_AND_DISABLE, unlocked);
    CHECK(report.result == Result::OK && report.stage == Stage::DONE && report.securityChanged);
    CHECK(unlocked.sent.size() == 1 && unlocked.sent[0].command == hdd::ata::SECURITY_DISABLE_PASSWORD);
    CHECK(!unlocked.enabled && !report.finalState.enabled && !report.finalState.locked);
    // The block: user, high, the derived password.
    std::array<uint8_t, 20> password = ExpectedPassword(KEY, unlocked.model, unlocked.serial);
    CHECK(unlocked.sent[0].block[0] == 0 && unlocked.sent[0].block[1] == 0 && std::memcmp(unlocked.sent[0].block.data() + 2, password.data(), 20) == 0);

    // Enabled and locked: UNLOCK, then DISABLE.
    FakeDrive locked = LockedDrive(false);
    report = Run(Operation::UNLOCK_AND_DISABLE, locked);
    CHECK(report.result == Result::OK && report.stage == Stage::DONE);
    CHECK(locked.sent.size() == 2 && locked.sent[0].command == hdd::ata::SECURITY_UNLOCK && locked.sent[1].command == hdd::ata::SECURITY_DISABLE_PASSWORD);
    CHECK(!locked.enabled && !locked.locked);

    // Another console's key on a locked drive: one UNLOCK, rejected, and no DISABLE.
    const uint8_t otherKey[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    FakeKeys wrongKeys;
    wrongKeys.key = otherKey;
    FakeDrive lockedOther = LockedDrive(false);
    report = Run(Operation::UNLOCK_AND_DISABLE, lockedOther, wrongKeys);
    CHECK(report.result == Result::COMMAND_REJECTED && report.stage == Stage::UNLOCK && report.ataError == ABRT);
    CHECK(lockedOther.sent.size() == 1 && lockedOther.Count(hdd::ata::SECURITY_DISABLE_PASSWORD) == 0 && lockedOther.wrongTries == 1);
    CHECK(lockedOther.locked && lockedOther.enabled && !report.securityChanged);
    // ... and on an unlocked drive: DISABLE rejected, the drive still secured.
    FakeDrive unlockedOther = LockedDrive(true);
    report = Run(Operation::UNLOCK_AND_DISABLE, unlockedOther, wrongKeys);
    CHECK(report.result == Result::COMMAND_REJECTED && report.stage == Stage::DISABLE && unlockedOther.enabled && unlockedOther.sent.size() == 1);

    // Refused before anything is sent: frozen, unsupported, count expired, locked without enabled, no key, the DVD drive.
    auto refused = [](FakeDrive &drive, Result expected, Stage stage, FakeKeys keys = FakeKeys()) {
        hdd::Prepared p = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, drive);
        return p.result == expected && p.stage == stage && drive.sent.empty();
    };
    FakeDrive frozen = LockedDrive(true);
    frozen.frozen = true;
    CHECK(refused(frozen, Result::FROZEN, Stage::STATE));
    FakeDrive frozenPlain;
    frozenPlain.frozen = true;
    CHECK(refused(frozenPlain, Result::FROZEN, Stage::STATE));
    FakeDrive unsupported;
    unsupported.supported = false;
    CHECK(refused(unsupported, Result::NOT_SUPPORTED, Stage::STATE));
    FakeDrive expired = LockedDrive(false);
    expired.wrongTries = 5;
    CHECK(refused(expired, Result::UNEXPECTED_STATE, Stage::STATE));
    FakeDrive odd;
    odd.locked = true;
    CHECK(refused(odd, Result::UNEXPECTED_STATE, Stage::STATE));
    const uint8_t zeros[16] = {};
    FakeKeys noKey;
    noKey.key = zeros;
    FakeDrive any = LockedDrive(true);
    CHECK(refused(any, Result::KEY_UNAVAILABLE, Stage::KEY, noKey));
    CHECK(any.identifies == 0);
    FakeDrive broken;
    broken.failIdentify = 0;
    CHECK(refused(broken, Result::TRANSPORT_FAILED, Stage::IDENTIFY));
}

TEST(hdd_operation_b_and_power_cycle)
{
    FakeDrive fresh;
    hdd::Report report = Run(Operation::LOCK_REPLACEMENT, fresh);
    CHECK(report.result == Result::OK && report.stage == Stage::AWAITING_POWER_CYCLE && report.securityChanged);
    CHECK(fresh.sent.size() == 2 && fresh.sent[0].command == hdd::ata::SECURITY_SET_PASSWORD && fresh.sent[1].command == hdd::ata::SECURITY_SET_PASSWORD);
    CHECK(fresh.sent[0].block[0] == 0x01 && std::memcmp(fresh.sent[0].block.data() + 2, hdd::MasterPassword().data(), 12) == 0 && fresh.sent[0].block[14] == 0);
    std::array<uint8_t, 20> password = ExpectedPassword(KEY, fresh.model, fresh.serial);
    CHECK(fresh.sent[1].block[0] == 0x00 && fresh.sent[1].block[1] == 0x00 && std::memcmp(fresh.sent[1].block.data() + 2, password.data(), 20) == 0);
    CHECK(fresh.enabled && !fresh.locked && !fresh.maximum && report.finalState.enabled && !report.finalState.locked);

    // The record, a power cycle, the kernel's unlock with this console's key, the check.
    hdd::PendingCheck pending{fresh.model, fresh.serial, 41};
    fresh.PowerCycle();
    CHECK(fresh.locked);
    CHECK(fresh.KernelUnlock(KEY) && !fresh.locked);
    Drive now;
    hdd::IdentifyData data{};
    CHECK(fresh.Identify(&data) == Result::OK && hdd::ParseIdentify(data, &now) == Result::OK);
    CHECK(hdd::VerifyAfterPowerCycle(pending, now, 42) == Result::OK);
    CHECK(hdd::VerifyAfterPowerCycle(pending, now, 41) == Result::NOT_VERIFIED);  // no cold boot seen
    // Another console's key would not have unlocked it (the console stops at fatal error 6 instead).
    FakeDrive copy = fresh;
    copy.PowerCycle();
    const uint8_t otherKey[16] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
    CHECK(!copy.KernelUnlock(otherKey) && copy.locked);
    // And the master password unlocks it too (HIGH security).
    hdd::Block masterBlock;
    CHECK(hdd::BuildBlock(hdd::Identifier::MASTER, hdd::MasterPassword(), &masterBlock) == Result::OK);
    uint8_t error = 0;
    CHECK(copy.SecurityCommand(hdd::ata::SECURITY_UNLOCK, masterBlock, &error) == Result::OK && !copy.locked);

    // Then Operation A on it gives the drive back unsecured.
    report = Run(Operation::UNLOCK_AND_DISABLE, fresh);
    CHECK(report.result == Result::OK && !fresh.enabled);

    // Refused: already secured (locked or not), frozen, unsupported. Nothing sent.
    auto refused = [](FakeDrive &drive, Result expected) {
        FakeKeys keys;
        hdd::Prepared p = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, drive);
        return p.result == expected && p.stage == Stage::STATE && drive.sent.empty();
    };
    FakeDrive secured = LockedDrive(true), securedLocked = LockedDrive(false), frozen, unsupported;
    frozen.frozen = true;
    unsupported.supported = false;
    CHECK(refused(secured, Result::UNEXPECTED_STATE));
    CHECK(refused(securedLocked, Result::UNEXPECTED_STATE));
    CHECK(refused(frozen, Result::FROZEN));
    CHECK(refused(unsupported, Result::NOT_SUPPORTED));
}

TEST(hdd_failure_at_every_boundary)
{
    // Every security command and every IDENTIFY of Execute fails in turn, each way: the operation stops there, never
    // reports success, never sends a command after the one that failed, and never sends DISABLE after a failed UNLOCK.
    struct Scenario {
        Operation operation;
        FakeDrive (*make)();
        int commands;
        std::vector<int> sentBeforeIdentify;  // Execute's IDENTIFYs (Prepare's is the first, not counted): commands sent before each
    };
    const Scenario scenarios[] = {
        {Operation::UNLOCK_AND_DISABLE, [] { return LockedDrive(false); }, 2, {0, 1, 2}},
        {Operation::UNLOCK_AND_DISABLE, [] { return LockedDrive(true); }, 1, {0, 1}},
        {Operation::LOCK_REPLACEMENT, [] { return FakeDrive(); }, 2, {0, 2}},
    };
    for (const Scenario &scenario : scenarios) {
        for (Result fault : {Result::TIMEOUT, Result::TRANSPORT_FAILED, Result::COMMAND_REJECTED}) {
            for (int n = 0; n < scenario.commands; n++) {
                FakeDrive drive = scenario.make();
                drive.failCommand = n;
                drive.commandFault = fault;
                hdd::Report report = Run(scenario.operation, drive);
                CHECK(report.result == fault);
                CHECK(report.stage != Stage::DONE && report.stage != Stage::AWAITING_POWER_CYCLE);
                CHECK(static_cast<int>(drive.sent.size()) == n + 1);
                if (drive.sent.front().command == hdd::ata::SECURITY_UNLOCK && n == 0)
                    CHECK(drive.Count(hdd::ata::SECURITY_DISABLE_PASSWORD) == 0 && report.stage == Stage::UNLOCK);
                CHECK(report.securityChanged == (n > 0));
                CHECK(fault != Result::COMMAND_REJECTED || report.ataError == ABRT);
            }
        }
        for (size_t n = 0; n < scenario.sentBeforeIdentify.size(); n++) {
            FakeDrive drive = scenario.make();
            drive.failIdentify = static_cast<int>(n) + 1;
            hdd::Report report = Run(scenario.operation, drive);
            CHECK(report.result == Result::TRANSPORT_FAILED);
            CHECK(report.stage != Stage::DONE && report.stage != Stage::AWAITING_POWER_CYCLE);
            CHECK(static_cast<int>(drive.sent.size()) == scenario.sentBeforeIdentify[n]);
        }
        // A drive that says yes and does nothing: caught by the check after the first command.
        FakeDrive liar = scenario.make();
        liar.ignoresCommands = true;
        hdd::Report report = Run(scenario.operation, liar);
        CHECK(report.result == Result::VERIFY_MISMATCH);
        CHECK(report.stage == Stage::CHECK_UNLOCKED || report.stage == Stage::CHECK_DISABLED || report.stage == Stage::CHECK_ENABLED);
        // Another drive put in between Prepare and Execute, or after the first command: nothing (more) sent.
        FakeDrive swapped = scenario.make();
        swapped.swapAfterIdentifies = 1;
        report = Run(scenario.operation, swapped);
        CHECK(report.result == Result::UNEXPECTED_STATE && report.stage == Stage::IDENTIFY && swapped.sent.empty());
        FakeDrive swappedLater = scenario.make();
        swappedLater.swapAfterIdentifies = 2;
        report = Run(scenario.operation, swappedLater);
        CHECK(report.result == Result::UNEXPECTED_STATE && static_cast<int>(swappedLater.sent.size()) == scenario.sentBeforeIdentify[1]);
    }
}

TEST(hdd_execute_guards)
{
    // A Prepare that refused cannot be executed; a state that changed since Prepare stops Execute.
    FakeDrive frozen;
    frozen.frozen = true;
    FakeKeys keys;
    ReferenceCrypto crypto;
    hdd::Prepared prepared = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, frozen);
    frozen.frozen = false;
    hdd::Report report = hdd::Execute(prepared, keys, crypto, frozen);
    CHECK(report.result == Result::INVALID_INPUT && frozen.sent.empty());

    FakeDrive drive = LockedDrive(true);
    prepared = hdd::Prepare(Operation::UNLOCK_AND_DISABLE, keys, drive);
    drive.PowerCycle();  // now locked: not what the user was shown
    report = hdd::Execute(prepared, keys, crypto, drive);
    CHECK(report.result == Result::UNEXPECTED_STATE && report.stage == Stage::IDENTIFY && drive.sent.empty());

    // The key gone between the two calls.
    FakeDrive fresh;
    prepared = hdd::Prepare(Operation::LOCK_REPLACEMENT, keys, fresh);
    const uint8_t zeros[16] = {};
    FakeKeys noKey;
    noKey.key = zeros;
    report = hdd::Execute(prepared, noKey, crypto, fresh);
    CHECK(report.result == Result::KEY_UNAVAILABLE && fresh.sent.empty());
    // The crypto failing: no command with a bad password.
    crypto.fails = true;
    report = hdd::Execute(prepared, keys, crypto, fresh);
    CHECK(report.result == Result::TRANSPORT_FAILED && report.stage == Stage::KEY && fresh.sent.empty());

    for (int s = 0; s <= static_cast<int>(Stage::AWAITING_POWER_CYCLE); s++)
        CHECK(std::strcmp(hdd::DescribeStage(static_cast<Stage>(s)), "unknown stage") != 0);
}

TEST(hdd_pending_check)
{
    hdd::PendingCheck check{"ST3500312CS", "            5VVTW2S0", 263};
    std::string text = hdd::FormatPendingCheck(check);
    CHECK(text == "omos-hdd-lock-check 1\nmodel=ST3500312CS\nserial=            5VVTW2S0\npower_cycles=263\n");
    hdd::PendingCheck back;
    CHECK(hdd::ParsePendingCheck(text, &back) == Result::OK);
    CHECK(back.model == check.model && back.serial == check.serial && back.powerCycles == 263);

    for (const char *bad : {"", "omos-hdd-lock-check 2\nmodel=A\nserial=B\npower_cycles=1\n", "omos-hdd-lock-check 1\nmodel=A\nserial=B\npower_cycles=1",
                            "omos-hdd-lock-check 1\nmodel=\nserial=B\npower_cycles=1\n", "omos-hdd-lock-check 1\nmodel=A\nserial=B\npower_cycles=x\n",
                            "omos-hdd-lock-check 1\nmodel=A\nserial=B\npower_cycles=99999999999\n",
                            "omos-hdd-lock-check 1\nserial=B\nmodel=A\npower_cycles=1\n",
                            "omos-hdd-lock-check 1\nmodel=A\nserial=B\npower_cycles=1\nextra\n",
                            "omos-hdd-lock-check 1\nmodel=A\tB\nserial=B\npower_cycles=1\n"}) {
        CHECK(hdd::ParsePendingCheck(bad, &back) == Result::UNSUPPORTED_FORMAT);
    }

    Drive now{check.model, check.serial, hdd::DecodeSecurity(0x0023)};
    CHECK(hdd::VerifyAfterPowerCycle(check, now, 264) == Result::OK);
    CHECK(hdd::VerifyAfterPowerCycle(check, now, 263) == Result::NOT_VERIFIED);
    Drive other = now;
    other.serial = "5VVTW2S0";  // the same characters without the leading spaces: another identity, another password
    CHECK(hdd::VerifyAfterPowerCycle(check, other, 264) == Result::UNEXPECTED_STATE);
    for (uint16_t word : {0x0021, 0x0027, 0x002B, 0x0033, 0x0123}) {
        Drive wrong{check.model, check.serial, hdd::DecodeSecurity(word)};
        CHECK(hdd::VerifyAfterPowerCycle(check, wrong, 264) == Result::UNEXPECTED_STATE);
    }
}
