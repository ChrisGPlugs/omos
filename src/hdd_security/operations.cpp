// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk security operations (operations.hpp).

#include "operations.hpp"

namespace omos::hdd {

namespace {

// IDENTIFY sent and parsed.
Result ReadDrive(IAtaDevice &device, Drive *drive)
{
    IdentifyData data{};
    if (Result sent = device.Identify(&data); sent != Result::OK)
        return sent;
    return ParseIdentify(data, drive);
}

// Whether the drive's state lets the operation start (spec 03 §5.2 steps 10-12, §6.3 steps 20-21, §7).
Result CheckState(Operation operation, const SecurityState &s, bool *nothingToDo)
{
    *nothingToDo = false;
    if (!s.supported)
        return Result::NOT_SUPPORTED;
    if (s.frozen)
        return Result::FROZEN;
    if (s.countExpired)
        return Result::UNEXPECTED_STATE;  // wrong passwords were tried since power-on: only a power cycle clears it
    if (operation == Operation::UNLOCK_AND_DISABLE) {
        if (s.locked && !s.enabled)
            return Result::UNEXPECTED_STATE;
        *nothingToDo = !s.enabled;
        return Result::OK;
    }
    // B: a drive with security of its own is never touched (its password is not known; nothing is guessed).
    return s.enabled || s.locked ? Result::UNEXPECTED_STATE : Result::OK;
}

// Sends one security command with a block built for it; the block is cleared when it goes.
Result Send(IAtaDevice &device, uint8_t command, Identifier identifier, std::span<const uint8_t> password, uint8_t *ataError)
{
    Block block;
    if (Result built = BuildBlock(identifier, password, &block); built != Result::OK)
        return built;
    return device.SecurityCommand(command, block, ataError);
}

Report Stop(Report report, Result result, Stage stage)
{
    report.result = result;
    report.stage = stage;
    return report;
}

}  // namespace

const char *DescribeStage(Stage stage)
{
    switch (stage) {
    case Stage::KEY: return "hard disk key";
    case Stage::IDENTIFY: return "identify drive";
    case Stage::STATE: return "security state";
    case Stage::UNLOCK: return "unlock";
    case Stage::CHECK_UNLOCKED: return "check unlocked";
    case Stage::DISABLE: return "disable password";
    case Stage::CHECK_DISABLED: return "check disabled";
    case Stage::SET_MASTER: return "set master password";
    case Stage::SET_USER: return "set user password";
    case Stage::CHECK_ENABLED: return "check enabled";
    case Stage::DONE: return "done";
    case Stage::AWAITING_POWER_CYCLE: return "awaiting power cycle";
    }
    return "unknown stage";
}

Prepared Prepare(Operation operation, IKeyProvider &keys, IAtaDevice &device)
{
    Prepared prepared;
    prepared.operation = operation;
    {
        HddKey key;
        if (keys.HddKey(&key) != Result::OK || key.IsAllZero()) {
            prepared.result = Result::KEY_UNAVAILABLE;
            prepared.stage = Stage::KEY;
            return prepared;
        }
    }
    if ((prepared.result = ReadDrive(device, &prepared.drive)) != Result::OK) {
        prepared.stage = Stage::IDENTIFY;
        return prepared;
    }
    prepared.stage = Stage::STATE;
    prepared.result = CheckState(operation, prepared.drive.security, &prepared.nothingToDo);
    return prepared;
}

Report Execute(const Prepared &prepared, IKeyProvider &keys, ICrypto &crypto, IAtaDevice &device)
{
    Report report;
    if (prepared.result != Result::OK)
        return Stop(report, Result::INVALID_INPUT, prepared.stage);

    HddKey key;
    if (keys.HddKey(&key) != Result::OK || key.IsAllZero())
        return Stop(report, Result::KEY_UNAVAILABLE, Stage::KEY);

    // The drive must be the one the user confirmed, in the state they saw.
    Drive drive;
    if (Result read = ReadDrive(device, &drive); read != Result::OK)
        return Stop(report, read, Stage::IDENTIFY);
    report.finalState = drive.security;
    if (!SameDrive(drive, prepared.drive) || drive.security.word != prepared.drive.security.word)
        return Stop(report, Result::UNEXPECTED_STATE, Stage::IDENTIFY);
    bool nothingToDo = false;
    if (Result state = CheckState(prepared.operation, drive.security, &nothingToDo); state != Result::OK)
        return Stop(report, state, Stage::STATE);
    if (nothingToDo)
        return Stop(report, Result::OK, Stage::DONE);

    Password password;
    if (Result derived = DerivePassword(crypto, key, drive, &password); derived != Result::OK)
        return Stop(report, derived, Stage::KEY);
    key.Clear();
    std::span<const uint8_t> user(password.data(), password.size());

    // Each check after a command: the same drive, then the state the command should have left.
    auto check = [&](auto expected) -> Result {
        Drive after;
        if (Result read = ReadDrive(device, &after); read != Result::OK)
            return read;
        report.finalState = after.security;
        if (!SameDrive(after, drive))
            return Result::UNEXPECTED_STATE;
        return expected(after.security) ? Result::OK : Result::VERIFY_MISMATCH;
    };

    if (prepared.operation == Operation::UNLOCK_AND_DISABLE) {
        if (drive.security.locked) {
            // One try: a rejected unlock stops here, and DISABLE is never sent (spec 03 §8).
            if (Result sent = Send(device, ata::SECURITY_UNLOCK, Identifier::USER, user, &report.ataError); sent != Result::OK)
                return Stop(report, sent, Stage::UNLOCK);
            report.securityChanged = true;
            if (Result checked = check([](const SecurityState &s) { return s.enabled && !s.locked; });
                checked != Result::OK)
                return Stop(report, checked, Stage::CHECK_UNLOCKED);
        }
        if (Result sent = Send(device, ata::SECURITY_DISABLE_PASSWORD, Identifier::USER, user, &report.ataError); sent != Result::OK)
            return Stop(report, sent, Stage::DISABLE);
        report.securityChanged = true;
        if (Result checked = check([](const SecurityState &s) { return s.supported && !s.enabled && !s.locked; });
            checked != Result::OK)
            return Stop(report, checked, Stage::CHECK_DISABLED);
        return Stop(report, Result::OK, Stage::DONE);
    }

    // B: the master password first (it does not enable security), then the user password (which does).
    if (Result sent = Send(device, ata::SECURITY_SET_PASSWORD, Identifier::MASTER, MasterPassword(), &report.ataError); sent != Result::OK)
        return Stop(report, sent, Stage::SET_MASTER);
    report.securityChanged = true;
    if (Result sent = Send(device, ata::SECURITY_SET_PASSWORD, Identifier::USER, user, &report.ataError); sent != Result::OK)
        return Stop(report, sent, Stage::SET_USER);
    if (Result checked = check([](const SecurityState &s) {
            return s.supported && s.enabled && !s.locked && !s.frozen && !s.countExpired && !s.maximum;
        });
        checked != Result::OK)
        return Stop(report, checked, Stage::CHECK_ENABLED);
    return Stop(report, Result::OK, Stage::AWAITING_POWER_CYCLE);
}

}  // namespace omos::hdd
