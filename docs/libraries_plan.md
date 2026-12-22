<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Plan: OMOS's EEPROM and hard disk security libraries

From `docs/libraries_brief.md` and the three specifications in `docs/research/OXOS_Technical_Specifications_XODK_0.1.14_Revised/`
(the specifications win where they differ from the brief). The maintainer's answers (2026-12-18) are in §5 and in `docs/libraries_decisions.md`.

## 1. The specifications checked against what OMOS pins

OMOS pins XODK `feature/memory-units-0.1.14` (`sdk/xodk_memory_units/xodk`) and OXOS `omos/flashboot-0.6.10-final`. The specifications
audited XODK only and left OXOS's side open. OXOS's source answers most of it:

| Specification's open point | What the pinned code does | Source |
|---|---|---|
| Raw EEPROM read (no API in XODK) | `ExQueryNonVolatileSetting(0xFFFF)` returns all 256 bytes, `0xFFFE` returns the encrypted section (0x00-0x2F). | `OXOS/kernel/src/hardware/chipset/eeprom.cpp` |
| Raw EEPROM write | `ExSaveNonVolatileSetting(0xFFFF, …, 256)` writes the whole image: word writes over SMBus 0xA8, 5 ms per word, only the words that differ from its shadow copy, under the kernel's EEPROM lock. | same |
| Indexed setting writes | User section indexes 0x00-0x12 only (offset, size, type from the kernel's table); the checksum is recomputed. Factory indexes (≥ 0x100) are refused. A corrupt user section is rewritten from zeros. | same |
| SMBus device, protocol, timing | Address 0xA8, byte reads, 16-bit word writes, 5 ms write cycle. | same |
| Checksums | Factory section 0x30-0x5F and user section 0x60-0xBF are each valid when their 32-bit end-around-carry sum is 0xFFFFFFFF. 0xC0-0xFF is not checked. | same |
| `XboxHDKey` | The kernel decrypts the security section at boot (RC4 + HMAC-SHA1 with the EEPROM key or one of the open image's known-key states) and fills `XboxHDKey` only when the section authenticates (`EepromSecurityValid`, which is not exported). | same, `core/startup.cpp` |
| `XboxEEPROMKey` | Zeroed before every title without the manufacturing region bit. OMOS's titles will see zeros. The decrypt may also have used a key state rather than this key. | `titles/title_loader.cpp:500` |
| `XcHMAC` | Exported (ordinal 340), two input segments. The kernel computes the drive password with it: `XcHMAC(XboxHDKey, 16, model, len, serial, len)`. | `ide/hard_disk.cpp:500` |
| ATA transport | `IOCTL_IDE_PASS_THROUGH` (0x4D028) on `\Device\Harddisk0\Partition0`: a task file, PIO data in either direction, the returned status/error registers. 10 s timeout. A failed command (ERR) still completes the IRP successfully. | `ide/hard_disk.cpp:291-345`, `ide/ide.h:77-91` |
| Unlock at boot | The cold boot sends SECURITY UNLOCK with the derived password. If it fails, fatal error 6 (except manufacturing units). A quick reboot sends nothing. | `ide/hard_disk.cpp:526-560` |
| xemu's ATA security | UNLOCK only, and it takes any password. SET PASSWORD, DISABLE and FREEZE are not implemented. | `xemu-xenium/hw/ide/core.c:2559` |

The plan only counts these as true after a run on the pinned kernel (the README's audit boundary). Each one gets a check in phase 1.

### Three things the specifications could not have known

1. **The kernel's read-back is not a read-back.** `0xFFFF` returns the kernel's shadow copy once it has read the chip. Reading after a
   write would compare the image with itself. Verification (and the "read twice" check) must read the chip itself:
   `HalReadSMBusValue(0xA8, i)` for each byte, outside the kernel's lock. The kernel only touches the EEPROM at boot and on a save, and
   OMOS is the only caller during an operation.
2. **The spec's reference key path can't be done without shipping a key.** Specs 02 §15.4 and 03 §12.1 make "decrypt the EEPROM
   ourselves" the reference and the kernel key a cross-check. A retail OMOS title gets `XboxEEPROMKey` as zeros, and OMOS must not
   carry a key (the brief's rules). So the kernel's `XboxHDKey` is the only source. That makes option 3 the only one that works, and
   it needs a different kind of validation (§3.3).
3. **"Locked after reset" can't be seen from a title.** Every cold boot unlocks the drive before any title runs. After Operation B and
   a power cycle, OMOS sees *enabled, not locked*. If the kernel's unlock had failed, the console would stop at fatal error 6. So a
   title that is running is itself evidence that the derived password unlocked the drive. Word 128 as the kernel saw it before
   unlocking (`DiskSecurityWord`) is kept but not exported, and OMOS works on stock OXOS (decision L5). What a title *can* see is that
   a cold boot happened: at each cold boot of a retail unit, the kernel adds one to the power-cycle count in the disk's refurb record
   (`CountDiskPowerCycle`, `ide/hard_disk.cpp:562`), and titles read it with `ExReadWriteRefurbInfo` (ordinal 25, declared in XODK's
   `kernel.h`). It only counts on a disk with an exFAT or FATX layout (§3.2).

### Conflicts with OMOS's rules

- **The master password (settled, 2026-12-18).** Spec 03 §6.2's `TEAMASSEMBLY` is not a Microsoft key: it is the generic master
  password unlockers commonly set to replace a drive's master password. Operation B uses it as the spec says. It is still kept out of
  logs and the UI (spec 03 §7).
- **OXOS changes: none.** Everything works on stock OXOS (decision L5). No exports are added, even behind `FLASHBOOT`.

## 2. Where the code goes (recommendation for brief question 3)

`src/eeprom/` and `src/hdd_security/` in this repo, built through `src/omos.mk` like the existing modules. Reasons: OMOS is the only
user, the portable/console split already matches the specifications' domain/adapter split, and the host tests are already set up.
Moving them to XODK later stays possible because the domain code has no OMOS dependency. OXOS (GPL-2.0) is read for how the
kernel behaves, never copied (L10).

```
src/eeprom/            portable: image, checksum, field map, validator, decoder, editor, diff, backup naming/metadata
src/eeprom/console/    adapters: EepromTransport (kernel 0xFFFF/indexed + SMBus read-back), kernel HDD-key provider
src/hdd_security/      portable: IDENTIFY parser, password (HMAC-SHA1 via ICrypto), 512-byte block builder, state model, operation services
src/hdd_security/console/  adapters: ATA pass-through transport, kernel XcHMAC crypto
src/secure/            (small) Secret<N> buffer that clears itself, Result/Error enums shared by both
```

`omos.mk` gains `OMOS_EEPROM_SOURCES` / `OMOS_HDD_SOURCES`. Their portable parts join `OMOS_PORTABLE_SOURCES` for the host tests.
Interfaces follow spec 01 §5/§11.3: `IEepromTransport`, `IHddKeyProvider`, `ICrypto`, `IAtaDevice`, `IFileStorage` (over `src/files` and
XODK `safe_save` / `memory_units`), `IConfirm`, `IProgress`. The services take these as constructor arguments and never call the UI.
Every write returns a result enum (spec 01 §7's error kinds plus `kCancelled`) and is never retried.

## 3. Design points

### 3.1 EEPROM
- **Read:** the chip byte by byte twice over SMBus. The two reads and the kernel's shadow (`0xFFFF`) must all agree. A blank chip
  (all 0xFF) and short or failed reads are errors, never data.
- **Validate:** length 256, the factory and user checksums, reported per section. The encrypted section is opaque. It is valid only as
  far as "the kernel's key is set" (§3.3). No repair on read.
- **Field map (editable allow-list, user section only, decision L4):** language, video flags, audio flags, time zone fields, parental
  control, and the DVD region. The DVD region lives in the user section (index 0x12 in the kernel's table, offset 0x5C there), so its
  write recomputes the same checksum. It gets its own warning (it decides which DVD movies play) and a check that the value is a known
  region. The factory section (serial, MAC, online key, video standard) is shown read-only, and the encrypted section is never decoded
  or edited. The offsets come from the kernel's table and the public xboxdevwiki EEPROM page. A host test checks each one, and an xemu
  run checks it against XODK's getters.
- **Edit:** a working copy, only allow-listed fields, the user checksum recomputed, a before/after diff of named fields. The write goes
  through the indexed `ExSaveNonVolatileSetting` per changed field, so the kernel's shadow stays right. Then a full SMBus read-back that
  must equal the intended image. Indexed and whole-image writes are never mixed in one operation (spec 02 §15.7).
- **Backup:** `<serial>_<YYYYMMDD-HHMMSS>.bin` (exactly 256 bytes) plus a `.json` sidecar (time, length, SHA-256, section checksums,
  OMOS version, no secrets). Never overwrites. After saving it is read back and compared byte for byte. The serial comes from factory
  index 0x100, and having it in the name is accepted (decision L6). **Destination:** the backup service takes the destination as a
  parameter (a volume and folder from `IFileStorage`: a hard disk folder or a memory unit). The library has no built-in default. The
  manager asks the user each time, offering the destinations that are present and the last one used.
- **Restore:** check the file (length, checksums, and the sidecar if present), show a summary, take a verified pre-restore backup
  (mandatory, no expert override at first), confirm "full EEPROM restore", write `0xFFFF`, read back over SMBus, compare all 256 bytes.
  If anything fails, report "EEPROM may be partially written" and keep the source backup.
- **HDD-key warning without a key:** if bytes 0x00-0x2F differ between the current image and the backup, the restore "changes the
  security section and probably the hard disk key". The warning names this, and adds that a locked drive may not unlock on the next
  boot (fatal error 6).

### 3.2 Hard disk security
- **Transport:** `NtDeviceIoControlFile(Partition0, IOCTL_IDE_PASS_THROUGH)` with a buffer used for both input and output. It succeeds
  only when the IRP succeeds and the returned status has no ERR, and it returns the error register. Check whether the title must open
  `Partition0` itself or go through `src/files`. Timeouts map to `kTimeout`.
- **IDENTIFY (0xEC):** all 512 bytes kept. Model words 27-46 and serial words 10-19 are byte-swapped and trimmed of spaces. Word 128 is
  decoded into the six flags of spec 03 §4.2. The parsed model/serial are cross-checked against `HalDiskModelNumber`/`HalDiskSerialNumber`.
- **Password:** `ICrypto::HmacSha1(key, model, serial)`. On the console this uses `XcHMAC`, and the host uses a portable reference.
  Known-answer tests: RFC 2202 vectors on both, then the same synthetic identity on both.
- **Blocks:** 512 zero bytes, control word little-endian at 0-1, password at 2-33, HIGH only. A MAXIMUM request cannot be expressed.
- **Operations A and B** as in spec 03 §5-6, as a step machine. Each step's result is checked before the next, and a failed unlock never
  goes on to DISABLE. No ERASE UNIT, no FREEZE (decision L3), no repeated attempts.
- **Operation B's post-reset check on stock OXOS (decision L7).** Spec 03 §6.3 steps 26-28 want IDENTIFY to show *locked* after a
  reset. No title can see that (§1, point 3), so the check uses what a title can see:
  1. Before the user restarts, OMOS records the drive's model and serial and the refurb power-cycle count in a pending-check file on
     that same drive (an ordinary file on its formatted volume, beside the refurb record the count lives in). Not in the flash: the
     genuine Xenium's settings are on hold (`omos/genuine-settings`, decision 45), and a file on the drive cannot be confused with another drive.
  2. The user powers the console off and on (or OMOS asks the SMC for a power cycle, which cuts the drive's power too). A quick reboot
     doesn't count.
  3. On its next start, OMOS checks: same drive, the count went up (a cold boot happened, so the drive came up locked), and IDENTIFY
     shows enabled, not locked, not frozen, HIGH. A locked drive the kernel failed to unlock stops at fatal error 6 before OMOS runs.
  4. Only then is Operation B reported as complete. If the count didn't go up (no cold boot, or a disk without an exFAT/FATX layout
     where the kernel doesn't count), it stays "not verified", with the reason, and it is never reported as done. The confirmation
     screen tells the user to format the replacement drive before locking it, so that the count works.
- Only the primary master drive (the Xbox's only ATA disk). The DVD drive is ATAPI and is refused.

### 3.3 Accepting the kernel's HDD key
Without the EEPROM key, OMOS accepts `XboxHDKey` only when all of these hold. Otherwise the HDD operations refuse with
`kKeyUnavailable`:
1. It is not all zeros (the kernel leaves it zero when the section did not authenticate).
2. On a drive with security enabled, the drive is not locked now. The kernel's boot unlock with this key worked, or the console would
   have stopped at error 6.

For a drive whose security is not enabled (Operation B's replacement), check 2 tells nothing, and check 1 is all the evidence there
is before locking. The confirmation screen says so. Operation B's post-reset check (§3.2) then proves the key worked for that drive.

## 4. Phases

Each phase ends with host tests passing and an xemu run. Hardware runs happen only when the maintainer says so.

0. **Decisions:** recorded in `docs/libraries_decisions.md`.
1. **Probe title (read only), `tests/titles/libprobe/` (L11):** confirms each row of §1 on the pinned kernel: the raw read via 0xFFFF and via
   SMBus (twice), the section checksums, 0xFFFE, every indexed setting at its public offset, `XboxHDKey` set (only zero or not, never
   printed), `XboxEEPROMKey` zeros, `XcHMAC` against RFC 2202 (one segment and two), the refurb record, IDENTIFY through the
   pass-through, word 128, and model/serial against the HAL strings. Prints `RESULT: PASSED/FAILED`. **Passed in xemu, 2026-12-18
   (L12).** A report-only hardware run is next, when the maintainer says so.
2. **Portable EEPROM library + host tests:** checksum, validator, field map, editor, diff, backup naming/metadata, using synthetic
   images that the tests generate.
   **Done, 2026-12-18 (L15-L16):** `src/secure` and `src/eeprom`, with 13 tests in `tests/host/test_eeprom.cpp`.
3. **EEPROM console adapter, backup and restore services:** on xemu with a copy of `eeprom.bin` per run (the runner already makes
   `$work/eeprom.bin`). Tests: backup, a user field edit, restore of an edited image, a forced read-back mismatch (fake transport).
   **Done, 2026-12-18 (L17-L18):** `src/eeprom/service` and `src/eeprom/console/adapter`, 7 host tests in
   `tests/host/test_eeprom_service.cpp`, and `tests/titles/eepromtest/` (xemu only) passing 26 checks.
4. **Portable HDD library + host tests:** IDENTIFY parser, password (portable HMAC against the RFC vectors plus synthetic identities),
   block builder, Operation A/B step machines against a fake `IAtaDevice` (spec 03 §10's cases, a failure injected at every command).
   **Done, 2026-12-18 (L19-L20):** `src/hdd_security`, with 9 tests in `tests/host/test_hdd.cpp`.
5. **ATA adapter and xemu's security model (decision L8):** reporting on xemu. `xemu-xenium`'s IDE gains a real ATA security state
   machine: SET PASSWORD (user and master, HIGH/MAXIMUM recorded), UNLOCK and DISABLE that check the password, locked after a power-on
   or hardware reset when enabled, a count of failed tries (expired after 5), and the right ERR/ABRT for wrong passwords and wrong
   states. The state is kept in a small file beside the disk image, so a power cycle in the runner keeps it. Operations A and B, and
   the post-reset check, then run end to end in xemu with the OXOS kernel's real boot unlock, before any hardware.
   **Done, 2026-12-18 (L21-L23):** `src/hdd_security/console/adapter`, `xemu-xenium` branch `omos/ata-security`, `tests/titles/hddtest/`
   and `tools/omos_hdd_test.py` (now `tools/tests/xemu/test_hdd_security.py`) (12 checks, including the kernel's fatal error 6 for another console's lock).
6. **UI in the OMOS manager (decision L1):** the first release is reporting only. An EEPROM screen (sections valid or not, settings
   decoded, factory fields read-only, the key present yes/no, never its value) and a hard disk screen (model, serial, the security
   flags). Backup, editing, restore and Operations A/B come in later releases, behind confirmations.
   **Done, 2026-12-18 (L24-L25):** `src/report` with 3 host tests, and the manager's report (START, then X), seen in xemu and on the console.
7. **Hardware:** EEPROM report and backup, then a user field edit, then a restore, on the maintainer's console with a backup kept
   outside it. HDD reporting, then Operation A/B on a spare drive. Each run is agreed beforehand.
   **EEPROM done, 2026-12-18 (L27):** backup, edit (survived a cold boot), restore on the console, with `tests/titles/eepromhw/` (now `tests/hardware/eepromhw/`). HDD
   reporting done with phase 6. **Operations A/B done, 2026-12-18 (L28):** on the console's own (expendable) drive, with
   `tests/titles/hddtest/`'s hardware counterpart `tests/titles/hddhw/` (now `tests/hardware/hddhw/`), a power cycle between steps; the kernel unlocked the drive B locked.

## 5. The maintainer's answers (2026-12-18)

1. **The OMOS manager** uses the libraries first, and the first release is reporting only (decision L1).
2. **Unlocking and locking** (Operations A and B). No FREEZE (decisions L2-L3).
3. **`TEAMASSEMBLY`** as the master password, as spec 03 says (decision L2).
4. **Editing:** the user section only, including the DVD region. The factory section is read-only (decision L4).
5. **Stock OXOS:** no OXOS changes (decisions L5, L7).
6. **The serial in the backup name is fine.** The destination is a parameter, and the manager asks each time (decision L6).
7. **Option 3:** the kernel's `XboxHDKey`, accepted as in §3.3 (decision L9).
8. **Extend `xemu-xenium`** with an ATA security model for testing (decision L8).
