<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Brief: OMOS libraries for EEPROM management and hard disk security

Draft for a new session. Sections marked **To decide** need the maintainer's answer before code is written.

## Specifications (read these first)

The maintainer's research, approved for this work, is in `docs/research/OXOS_Technical_Specifications_XODK_0.1.14_Revised/`
(revised 16 December 2026, against XODK 0.1.14):

| Document | What it covers |
|---|---|
| `README.txt` | the revision's corrections and its audit boundary |
| `01_OXOS_Shared_Libraries_Architecture.docx` | how the libraries are layered and what they take from XODK and the kernel |
| `02_OXOS_EEPROM_Management_Specification.docx` | EEPROM management: requirements and processes |
| `03_OXOS_HDD_Security_Specification.docx` | hard disk security: requirements and processes |

- **They take precedence over this brief.** Where they differ, follow them; the rest of this brief is a starting outline and a
  list of OMOS's rules. Read all three in full before planning.
- They are Word files: convert them to text to read them, e.g.
  `soffice --headless --convert-to txt:Text --outdir /tmp/specs docs/research/OXOS_Technical_Specifications_XODK_0.1.14_Revised/*.docx`
  (LibreOffice is installed; python-docx is not).
- Their README's audit boundary applies: the findings are for XODK 0.1.14 as supplied. Re-check each one against the XODK release
  and OXOS kernel OMOS actually pins; a declaration or export-map entry is not proof that a call works at run time.
- Points from their README that change this brief:
  - XODK reads single EEPROM-backed settings (`ExQueryNonVolatileSetting`) but has no raw EEPROM API;
    `ExSaveNonVolatileSetting` is declared in the kernel but not wrapped by XODK's public API.
  - The kernel declares SMBus primitives, the `XboxHDKey` and `XboxEEPROMKey` data exports, and SHA-1, HMAC and RC4. Wrap and test
    them; do not call them directly from the libraries' domain code or assume the keys are equivalent.
  - XODK has no ATA IDENTIFY or ATA SECURITY implementation, and raw partition-sector I/O is not ATA pass-through: the ATA transport
    is an adapter the libraries need.
- The documents stay local (not committed) until the maintainer says otherwise.

## Goal

Two libraries that OMOS's apps (the manager, the flash tool, later tools) link, so EEPROM and hard disk work is written once:

1. **EEPROM library:** read the console's EEPROM, back it up, restore it, check it, and change the settings it holds.
2. **Hard disk security library:** report a drive's ATA security state and lock, unlock, or remove its password.

## What the session starts from

- OMOS (this repo): XODK titles built from `src/omos.mk`; shared code in `src/<module>/` (`chip`, `xenium`, `aladdin`, `files`,
  `settings`, `install`, `console`, `tool`); decisions in `docs/decisions.md`; the paused genuine-Xenium settings work on branch
  `omos/genuine-settings`.
- XODK, pinned like OMOS's other apps. It already has `console::memory_units` (fork branch, PR #9 upstream) and the console settings
  API; check what it exposes before writing EEPROM or ATA code of OMOS's own.
- OXOS, the kernel underneath. Check which of its services the libraries can call (SMBus access, IDE pass-through) instead of
  driving the hardware directly.

## Rules (from the OMOS brief, unchanged)

- OMOS code is MIT, with an SPDX line in every new file.
  Superseded: OMOS relicensed to GPL-2.0-or-later, see decision 54.
- No Microsoft code, keys or ROM dumps. No XeniumOS or PrometheOS material.
- Learn formats and commands only from public documentation, the ATA standard, and OMOS's own observed tests.
- Never flash real hardware, push a branch, or commit to `main` without the maintainer saying so. No `sudo`.
- Change OXOS only behind `FLASHBOOT`.

## Shape

- Static libraries, not shared ones: XBEs are linked statically and OXOS loads no libraries at run time. Each library is a folder
  of sources built into a `.a` (or into each app through `src/omos.mk`) that apps include.
- **To decide:** where they live: `src/eeprom/` and `src/hdd_security/` in this repo, a separate repo that OMOS pins, or XODK
  itself (then XODK's clean-room rules and review apply).
- C++23 in XODK's style; a C API only if a C app needs one.
- Every call that writes returns a result enum and never retries a write silently.

## EEPROM library

| Function | Notes |
|---|---|
| read the 256 bytes | through the kernel or SMBus; read twice and compare before trusting it |
| back up | to the hard disk and to a memory unit, named with the console's serial and the date; never overwrite an older backup |
| check | the checksums of each section; report which section is bad |
| change settings | only fields of the unencrypted user section (video, audio, language, time zone and similar) to start with |
| restore | from a backup, after checking it and showing what will change; read back and compare after writing |

**To decide (the keys), after reading the specifications:** the factory section that holds the hard disk key, region and video standard is encrypted, and decrypting
it needs a key OMOS must not ship. Options:
1. Leave the encrypted section alone: back it up and restore it as opaque bytes, and edit only the user section.
2. The user supplies the key at run time (a file they made from their own console), never stored in OMOS.
3. Use what the running kernel exposes (`XboxEEPROMKey`, `XboxHDKey` and its crypto exports, per the specifications), so OMOS
   never contains a key; validate each on xemu and on hardware first.

Option 1 is the safe start and is enough for backups; the specifications point towards option 3 for the rest.

## Hard disk security library

| Function | Notes |
|---|---|
| report the state | ATA IDENTIFY DEVICE word 128: supported, enabled, locked, frozen, count expired; model and serial |
| unlock | SECURITY UNLOCK with a password the caller gives |
| remove the password | SECURITY DISABLE PASSWORD after an unlock |
| lock | SECURITY SET PASSWORD; only with a confirmed backup of the EEPROM and the password written down first |
| freeze | SECURITY FREEZE LOCK, so nothing later can lock the drive until power-off |

- Commands from the ATA/ATAPI standard (ACS), through an ATA transport adapter: XODK has none, so the specifications' design for
  it comes first.
- The Xbox's own password is derived from the hard disk key in the EEPROM's encrypted section, so locking or unlocking a drive the
  console's way depends on the key decision above. Without it the library still reports the state and handles passwords the user
  gives.
- **To decide:** which of these OMOS needs first (reporting and unlocking only, or locking too).

## Risks

- A wrong EEPROM write can leave the console unable to boot or the hard disk unreadable; a wrong password locks a drive for good.
- Every write path backs up first, shows what will change, asks for confirmation on the console, and verifies by reading back.
- Writes go to xemu first; on hardware only on a spare drive and after the maintainer has a backup, and only when the maintainer says so.

## Tests

- Host tests for parsing, checksums and the IDENTIFY decoding, from synthetic data written by the tests (never from a real EEPROM).
- xemu: its EEPROM file (a copy per run) for reads, backups and user-section writes. Check whether xemu's IDE emulation implements
  the ATA security feature set before relying on it; if not, the security commands are tested only on hardware.
- Hardware: report-only runs first; writes only as agreed with the maintainer for each run.

## Open questions for the maintainer

Ask only those the specifications leave open:

1. Which apps use these first, and what screens do they need?
2. The key decision above (1, 2 or 3).
3. Where the libraries live (the specifications are titled for OXOS: OMOS's repo, a separate repo, XODK or OXOS).
4. Is locking a drive in scope, or only reporting, unlocking and removing a password?
5. Where backups go by default (hard disk, memory unit, both, over FTP).
