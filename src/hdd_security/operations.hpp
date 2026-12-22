// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The hard disk security operations (spec 03 §5-§8, docs/libraries_plan.md §3.2-§3.3):
//   A (UNLOCK_AND_DISABLE): unlock the drive if it is locked, then remove its password, so it works in any machine;
//   B (LOCK_REPLACEMENT): give a replacement drive the master password and the console's derived user password, HIGH
//     security, so the console's kernel unlocks it at each cold boot.
//
// In two calls, so the screen can show the drive and ask before anything changes: Prepare reads the key and the drive and
// says whether the operation can start (nothing is sent but IDENTIFY); Execute reads them again, refuses if the drive or
// its state changed since Prepare, and sends the commands, checking each one's result and the drive's state after it.
// Nothing is retried: a wrong password is tried once (the drive counts wrong tries). No SECURITY ERASE UNIT, no FREEZE
// LOCK (L3). The key and passwords live in secure::Secret buffers for the call only and are never logged.
//
// Operation B ends at AWAITING_POWER_CYCLE, never DONE: the lock is proven only after a cold boot (L7, VerifyAfterPowerCycle).
#pragma once

#include <cstdint>

#include "hdd_security.hpp"

namespace omos::hdd {

// The primary master drive, through the IDE pass-through (the console adapter) or a fake (the host tests).
class IAtaDevice {
public:
    virtual ~IAtaDevice() = default;
    [[nodiscard]] virtual Result Identify(IdentifyData *data) = 0;
    // SECURITY SET PASSWORD, UNLOCK or DISABLE PASSWORD with its block. OK when the drive completed it without error;
    // COMMAND_REJECTED when it set ERR (*ataError: its error register, 0x04 ABRT for a wrong password or state);
    // TIMEOUT or TRANSPORT_FAILED when no answer came.
    [[nodiscard]] virtual Result SecurityCommand(uint8_t command, const Block &block, uint8_t *ataError) = 0;
};

// The console's hard disk key (the kernel's XboxHDKey, L9): KEY_UNAVAILABLE when it is not set (all zeros).
class IKeyProvider {
public:
    virtual ~IKeyProvider() = default;
    [[nodiscard]] virtual Result HddKey(HddKey *key) = 0;
};

enum class Operation : uint8_t {
    UNLOCK_AND_DISABLE,  // A
    LOCK_REPLACEMENT,    // B
};

// Where an operation stopped (the step that failed), or how far it got.
enum class Stage : uint8_t {
    KEY,
    IDENTIFY,
    STATE,               // the drive's state does not allow the operation
    UNLOCK,              // A
    CHECK_UNLOCKED,
    DISABLE,
    CHECK_DISABLED,
    SET_MASTER,          // B
    SET_USER,
    CHECK_ENABLED,
    DONE,                // A finished and verified (or nothing to do: the drive was not secured)
    AWAITING_POWER_CYCLE // B set and verified for this session; the cold boot check is next (L7)
};
[[nodiscard]] const char *DescribeStage(Stage stage);

struct Prepared {
    Operation operation = Operation::UNLOCK_AND_DISABLE;
    Result result = Result::OK;     // OK: Execute may be called (after the user confirmed)
    Stage stage = Stage::KEY;       // where it was refused, when result is not OK
    Drive drive;                    // to show: model, serial, security state
    bool nothingToDo = false;       // A on a drive whose security is not enabled (spec 03 §5.2 step 12)
};

struct Report {
    Result result = Result::OK;
    Stage stage = Stage::KEY;       // where it stopped, or DONE / AWAITING_POWER_CYCLE
    uint8_t ataError = 0;           // the error register when a command was rejected
    bool securityChanged = false;   // a security command completed: the drive is no longer as Prepare saw it
    SecurityState finalState;       // the last IDENTIFY's (when one was read)
};

[[nodiscard]] Prepared Prepare(Operation operation, IKeyProvider &keys, IAtaDevice &device);
[[nodiscard]] Report Execute(const Prepared &prepared, IKeyProvider &keys, ICrypto &crypto, IAtaDevice &device);

}  // namespace omos::hdd
