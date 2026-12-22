<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium and OpenXenium research: findings

> **Status:** summary of measured results and of what is only proposed, written for publication on 2026-12-22 from the specifications
> in this folder and the private research record (its newest checkpoint, v0.17, 19-20 December 2026).  
> **Specimens tested:** one genuine Xenium ICE, one Black ICE and one blue OpenXenium (details in section 1). Not tested: genuine Xenium
> Blue or Gold, other OpenXenium revisions, the 01 49 bottom-boot flash.  
> **Implementation status:** OMOS's Xenium driver and settings envelope follow these findings; the recovery firmware and payload are a
> specification only, not yet implemented or qualified.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

This page states the conclusions. The documents beside it hold the requirements, the experiment designs and the numbers; the research
logs, checkpoints and diagnostics stay private. "Measured" below means observed on the named physical specimens under the stated
conditions; "proposal" means a design or a model that no hardware test has confirmed.

## 1. The specimens

| Name used here | Board | Flash (from its markings) | CPLD |
|---|---|---|---|
| Genuine ICE | genuine Xenium ICE | AMD AM29LV160MT-100EI, 2 MiB | XC9572XL |
| Black ICE | Black ICE, an OpenXenium-compatible board | Spansion S29AL016J70TFI01, 2 MiB | XC9572XL |
| Blue OpenXenium | blue OpenXenium | Spansion S29AL016J70TFI01, 2 MiB | XC9572XL |

The CPLD bitstream revisions on the two OpenXenium-style boards were not read back. The blue OpenXenium took part in the normal-mode
read and query experiments only. Every write and every physical recovery mode experiment used Genuine ICE, Black ICE or both, as each
section says.

## 2. Flash part and sector map

**Measured (all three boards, normal mode):** both flash parts answer the byte-mode autoselect with manufacturer 01, device C4: the same
identity for the AMD and the Spansion part, so it cannot tell the boards apart. The parts are 2 MiB **top-boot** NOR. From address 0
upwards: 31 sectors of 64 KiB, then 32 KiB at 0x1F0000, 8 KiB at 0x1F8000, 8 KiB at 0x1FA000 and 16 KiB at 0x1FC000 (35 sectors).

The CFI tables list the four erase regions from small to large on both parts, which is the reverse of their address order on a
top-boot part. The primary vendor table's boot flag at field 4Fh reads 00 on the AMD part and 03 on the Spansion part. A driver that
takes 00 as "bottom boot" places the small sectors at address 0, and an erase meant for a small sector then erases a whole 64 KiB
sector: this happened in an early experiment. **The ID decides the map; the CFI regions are checked against it, in either order, and
anything contradictory refuses writes.** The 01 49 bottom-boot variant was not tested.

Mode commands (autoselect, CFI query, reset with F0) worked with both the AAAA/5555 and the 0AAA/0555 unlock pairs, in every bank and
in every quarter of the 1 MiB window, on all three boards (120 sessions, no failures). They left the array unchanged.

## 3. Banks and the control registers

**Measured (all three boards, normal mode):** the CPU sees a 1 MiB flash window (0xFF000000-0xFF0FFFFF in the tests); the bank register
chooses which part of the 2 MiB it shows. Banks 1-10 map as below; a bank smaller than 1 MiB repeats to fill the window. An experiment
with distinct contents in every 256 KiB quarter found each quarter exactly where expected, mirrors included, on all three boards.

| Bank | Flash | Size | Usual purpose |
|---:|---|---:|---|
| 1 | 0x180000 | 256 KiB | boot |
| 2 | 0x100000 | 512 KiB | manager |
| 3-6 | 0x000000, 0x040000, 0x080000, 0x0C0000 | 256 KiB each | user banks |
| 7, 8 | 0x000000, 0x080000 | 512 KiB each | user halves |
| 9 | 0x000000 | 1 MiB | the whole user area |
| 10 | 0x1C0000 | 256 KiB | recovery, its data and the settings sectors |

Overlapping banks are views of the same flash, not separate storage. Bank 0 (the onboard TSOP hand-off, from the public OpenXenium
source) and IDs 11-15 were not tested.

The two registers are 8-bit I/O ports:

| Port | Read | Write |
|---|---|---|
| 0xEE | 0x55, a signature | LED outputs (bits 0-2, from the public OpenXenium source) |
| 0xEF | bits 0-3: the current bank; bit 7: the recovery switch, 0 when the switch is on; bits 4-6: not a readback of the write | bits 0-3: select a bank |

Read and write meanings differ, so a driver must not read-modify-write 0xEF; it writes the bank number alone (the tests wrote the high
nibble as 0, with no SPI device in use). Masked with 0x8F, a read in normal mode is 0x80 plus the bank.

## 4. The legacy OpenXenium stale-nibble problem and the guarded selection

**Measured (Black ICE and Blue OpenXenium, normal mode):** the first read of 0xEE or 0xEF after a flash access whose address ends in a
low nibble of 0 to D returns 0xFF; after an address ending in E or F it returns the right value. A second consecutive read is always
right. A single write to 0xEF straight after such a flash access can fail to change the bank. Genuine ICE has no such fault: all 96 of
its first reads were right, against 84 of 96 wrong on each OpenXenium-style board. The fault depends on the previous address, not on
time. The public OpenXenium VHDL explains it: the port decoder compares address bits that still hold the previous bus cycle's low
nibble. Which bitstream the boards carry is unknown.

**Measured remedy (all three boards; 48 of 48 transitions, later every selection in every experiment):** select a bank like this:

1. Read 0xEE three times in a row: ignore the first, require the second and third to be 0x55.
2. Read 0xEF three times in a row: ignore the first, require the second and third, masked with 0x8F, to equal 0x80 plus the current
   bank (so the recovery switch is off).
3. Write the new bank to 0xEF immediately, with no other bus access between the reads and the write.
4. Check 0xEE and 0xEF again with the same triplet rule, and check that the window shows the expected contents.
5. Restore the original bank the same way when done, and verify it.

No added delay was needed. A failed check stops the operation; the driver neither retries blindly nor falls back to bank 0.

## 5. Sector protection: genuine ICE versus Black ICE and OpenXenium

**Measured (all three boards, normal mode; Genuine ICE and Black ICE again in physical recovery mode):** in autoselect, the byte at a
sector's start + 4 reports 00 (unprotected) or 01 (protected).

| Sectors | Genuine ICE | Black ICE, Blue OpenXenium |
|---|---|---|
| 0x1C0000 and 0x1D0000 (64 KiB each: the recovery image, 0x1C0000-0x1DFFFF) | **01, protected** | 00 |
| 0x180000-0x1B0000, 0x1E0000, 0x1F0000, 0x1F8000, 0x1FA000, 0x1FC000 | 00 | 00 |

Protection outside these sectors was not measured. Together with the stale-nibble fault, this gives a behavioural fingerprint: correct
first reads plus a protected recovery area matches the genuine specimen; the stale nibble plus an unprotected recovery area matches the
OpenXenium-style specimens. It is not proof of origin, and a status of 00 is not by itself permission to write.

**Measured writes (normal mode, recovery switch off, writer running from RAM):**

- Black ICE: one 64 KiB user sector (0x0F0000) programmed, erased and restored, each state checked again after the mains were
  disconnected for at least 30 seconds.
- Black ICE: both recovery sectors (0x1C0000, 0x1D0000) programmed, erased and restored, one at a time; the whole 2 MiB came back
  byte for byte after a cold start. The intermediate states of these two were not checked after a power cycle.
- Genuine ICE: its recovery sectors were not written (they report protected).

The program and erase sequences, the DQ7/DQ5 polling and the observed times are in
[blackice_flash_write_qualification.md](blackice_flash_write_qualification.md) and
[blackice_recovery_sector_write_qualification.md](blackice_recovery_sector_write_qualification.md).

## 6. The settings sectors

**Measured (Genuine ICE and Black ICE, normal mode):** each of the three top sectors, 0x1F8000 (8 KiB), 0x1FA000 (8 KiB) and 0x1FC000
(16 KiB), accepted a one-byte program, a sector erase and the restoration of its original contents, with no change anywhere else in the
2 MiB: six qualifications, three on each board. All six restored images were checked after the mains were disconnected for at least 30
seconds, with the BIOS entries and settings intact; the 8 KiB sectors' programmed and erased states were also checked after a power
cycle. On both boards the original firmware keeps its settings, including an EEPROM backup, in the 16 KiB sector at 0x1FC000.

**Conclusion, implemented:** OMOS keeps two 16 KiB settings copies there: slot A is the two 8 KiB sectors (always two erases, never one
16 KiB erase) and slot B the 16 KiB sector, both in bank 10. A save writes the slot not in use and commits it last, so a power cut
leaves the old copy or the new one. The format is [docs/settings_format.md](../../settings_format.md); OMOS settings saves passed on a
genuine Xenium ICE and an OpenXenium on 2026-12-20. The completion contract (a confirmed DQ5 failure may be followed by one verified F0
reset; a timeout or an uncertain state stops all flash commands until power-off) was tested in host and emulator fault tests, not by
inducing failures on hardware.

**Policy, not a measurement:** the EEPROM backup rules (stored only on the owner's explicit request, carried forward byte for byte,
removed by a verified two-step removal) are OMOS's own, implemented and tested in host and xemu tests; their full runs on hardware are
confirmations still to do.

## 7. Physical recovery mode

**Measured (Genuine ICE and Black ICE, recovery switch on):** the chip starts in bank 10, and the flash reads normally. On Black ICE,
autoselect and CFI queries work at once. On Genuine ICE they are ignored (the array keeps reading as data) until the bank register is
written once, even with the bank it already holds (0x0A), after the usual priming reads; after that they work on all three tested CPU
aliases (0xFF000000, 0xFFF00000, 0xFFFC0000), and bank selections 10, 1, 2, 10 worked. The protection status in this mode agrees with
normal mode. The chip was unplugged from the LPC header for each switch change; the reset lifetime and the first write of any other
bank value were not measured. The Blue OpenXenium was not tested in this mode.

**Measured on Black ICE only:** program, erase and restore cycles of a user sector, a sector at 0x1E0000 and the second recovery sector
in physical recovery mode, each returning the original data; and a prototype recovery program that restored the manager and boot banks
from RAM (12 sectors), followed by a normal OMOS boot. On Genuine ICE the same prototype found the banks already identical and wrote
nothing, so a modifying restore on genuine hardware is still untested. Erasing the settings sectors in physical recovery mode was not
tested on either board.

## 8. The recovery loader interface

**Measured (Genuine ICE and Black ICE, the installed factory recovery):** with the recovery switch on, the factory recovery loads
`recovery.bin` from the root of the E: partition of an unlocked hard disk, copies the whole file to RAM at **0x00100000** and jumps to its
**first byte (entry 0x00100000)**: a raw 32-bit x86 program, not an XBE. The program runs without the kernel; the tested programs ran
from RAM with paging off, did their own flash and disk access, and shut the console down through the SMC. A **2 MiB** (0x200000-byte)
test program loaded intact on both boards: it checked its own SHA-256 over all 2 MiB and reported it. The factory loader occupies high
RAM around 0x03A00000, so a program must not use that area.

Known limits:

- The factory loader's file-name match is not an exact full-length comparison: a root entry whose name starts like `recovery.bin` (for
  example `recovery.bin.og`) can be loaded instead. Keep exactly one such name in the E: root.
- Its upper size limit is not established, and it is not known to refuse an oversized file safely. OMOS fixes 2 MiB as its maximum and
  prefers 1 MiB or less.
- Loading from the DVD drive and from a locked disk was not tested.

**Proposal only, not implemented or qualified:** an open OMOS recovery ROM for the 128 KiB recovery area of supported OpenXenium boards,
a universal `recovery.bin` with a versioned header (`OMOSRCV1`) and three modes chosen by a `recovery.cfg` file, and a flash tool page
that installs the ROM only where the recovery area is verified empty or restores it from the owner's own full-flash backup. Recovery never
writes the recovery sectors themselves, and genuine Xenium recovery stays untouched. See
[recovery_firmware_and_payload.md](recovery_firmware_and_payload.md) and
[recovery_installation_policy.md](recovery_installation_policy.md).

## 9. Where each topic is specified

| Topic | Document |
|---|---|
| Flash identity, geometry, banks, registers, stale nibble, guarded selection, protection, emulator profiles | [implementation_specification.md](implementation_specification.md) |
| Query access in physical recovery mode | [recovery_command_access.md](recovery_command_access.md) |
| Program and erase, Black ICE user sector | [blackice_flash_write_qualification.md](blackice_flash_write_qualification.md) |
| Program and erase, Black ICE recovery sectors | [blackice_recovery_sector_write_qualification.md](blackice_recovery_sector_write_qualification.md) |
| Settings sectors, completion and error contract, EEPROM consent | [settings_sector_qualification.md](settings_sector_qualification.md) |
| Going back to an earlier build, recovering from a failed save | [settings_rollback_workflow.md](settings_rollback_workflow.md) |
| Recovery firmware, payload and release packaging (specification only) | [recovery_firmware_and_payload.md](recovery_firmware_and_payload.md) |
| Recovery installation policy (specification only) | [recovery_installation_policy.md](recovery_installation_policy.md) |
| The xemu fork's Xenium profiles: what is measured and what is model | [xemu_xenium_profiles_report.md](xemu_xenium_profiles_report.md) |
| The settings format OMOS implements | [docs/settings_format.md](../../settings_format.md) |
