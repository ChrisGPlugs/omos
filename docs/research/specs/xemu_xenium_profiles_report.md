<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xemu Xenium profiles: session report (spec v0.1, work package 3, release gate A)

> **Status:** implementation report (the xemu fork's Xenium profiles, 2026-12-19): what the emulator models, measured (HW) versus model, and test results.  
> **Specimens tested:** none directly; the profiles model the genuine Xenium ICE and the OpenXenium-style specimens of [implementation_specification.md](implementation_specification.md).  
> **Implementation status:** implemented in the xemu fork (branch `omos/dev`). The two OMOS bugs gate 4 found (the CFI 4Fh boot flag, the unprimed port access) were fixed in OMOS's Xenium driver afterwards (OMOS 0.0.12); the suites it names (m1, m2, genuine) have since been replaced by `tools/tests/xemu/` (decision 59).  
> **Edited for publication (2026-12-22):** the repository line names the public fork and its merge; references to the session brief point to the private research record; "user decision" reads "owner decision". Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

**Status:** FINAL (2026-12-19). Gates 1-3 and 5 pass in host tests (31/31); gate 4 behaves as the spec predicts for both profiles.
**Repository:** the xemu fork, https://github.com/ChrisGPlugs/xemu: branch `omos/xenium-profiles` from `omos/ata-security` (`ca0bc22812`), since merged into `omos/dev`.

## 1. What changed

| Commit | Change |
|---|---|
| `c8c0adace8` | xemu exits when it runs with `-display none` (qtest). Before, it waited forever for a display that never started. |
| `13118037e1` | Device refactor, behaviour unchanged: per-device buffers; CPLD and NOR state split; trace events; guest-error logs instead of asserts. |
| `dfba8a7392` | qtest gate 1: bank map, shared array, wide reads. |
| `84ecf8de51` | `profile=` (xemu / genuine-ice / openxenium-legacy); flash-internal protection map; opt-in CPLD write gate; `genuine=on` deprecated and refused with other profiles. |
| `1476019bfb` | Banks 11-15: EF reads them back, the window keeps the last valid bank, logged (it read past the bank table before). |
| `293fae2aa1` | Stale-nibble model (openxenium-legacy) and gate 2 tests. |
| `f147de9676` | NOR command decoder: low-address-bit unlock decode, AMD/Spansion CFI fixtures, invalid sequences, gate 3 tests. |
| `184c6861e2` | Flash and TSOP images of the wrong length are refused; vmstate v2 saves CPLD latches, NOR mode and array (refuses a snapshot of another profile); gate 5 tests. |
| `5f4b04172d` | qtest for the reset lifecycle: power-on bank 1, bank kept across reset, recovery switch, `boot-bank`, TSOP handoff through resets. |

## 2. Device properties (modchip-xenium)

| Property | Default | Meaning |
|---|---|---|
| `profile` | `xemu` | `xemu`: the device as before, so OMOS's suites run unchanged. `genuine-ice`, `openxenium-legacy`: the measured specimens. NONE is a machine without the device. |
| `cpld-write-deny` | none | `START-END[;...]` physical hex ranges where the CPLD drops write cycles before the flash sees them. Lab model only: the public OpenXenium CPLD gates nothing, so no profile sets it (owner decision). |
| `unmeasured-protect` | off | Sectors below 0x180000 (never measured) report and enforce protection instead of the lab default, unprotected. |
| `genuine` | off | Deprecated: protects all of 0x1C0000-0x1FFFFF. Only with `profile=xemu`; refused with any other profile. Kept for `omos_genuine_test.py`. |
| others | | `rom-path`, `recovery`, `tsop-path`, `fail-sector`, `misdirect-sector`/`misdirect-to`, `save-path`, `boot-bank` as before. |

## 3. Measured (HW) versus model

| Behaviour | Profile(s) | Basis |
|---|---|---|
| Bank map 1-10, quarters, mirroring, shared array | all | HW (spec 2.1) |
| Banks 11-15: EF readback, window keeps the last valid bank | all | SOURCE (public VHDL `WHEN OTHERS`); not measured |
| Bank 0: TSOP handoff until power-off | all | SOURCE (unchanged) |
| Stale nibble after flash nibble 0-D; second access good | openxenium-legacy | HW (the transactions tested) |
| Nibble set by a wide access's last byte | openxenium-legacy | MODEL (wide accesses not tested) |
| Nibble at power-on = 0 | openxenium-legacy | MODEL |
| Only flash and EE/EF accesses move the nibble (other LPC I/O does not reach the device in xemu) | openxenium-legacy | MODEL; spec: OPEN |
| Debugger (attrs.debug) accesses change nothing | all | MODEL (spec 3.1 asks for non-mutating peeks) |
| Protection 1C0000/1D0000 = 01, other measured upper sectors 00 | genuine-ice | HW |
| All measured upper sectors 00 | openxenium-legacy | HW |
| Unmeasured sectors (below 0x180000) report 00 | genuine-ice, legacy | MODEL (lab default; `unmeasured-protect` switch) |
| The flash refuses program/erase in protected sectors | all | SOURCE (data sheet); not exercised on hardware |
| No CPLD write gating | all | SOURCE (public VHDL); the installed bitstreams are unknown |
| Device ID 01 C4 in all four quarters of every bank, all four unlock pairs | all | HW |
| CFI fields 10h-4Fh | genuine-ice (AMD), legacy (Spansion) | HW (observed fixtures) |
| CFI fields outside 10h-4Fh read 00; odd byte addresses give the same field | genuine-ice, legacy | MODEL |
| `xemu` profile keeps its original CFI table (fields 10h-4Fh equal the Spansion fixture) | xemu | precedent (LoveMHz dump) |
| Command address decode on `addr & 0xFFF` | all | SOURCE (data sheet A10..A-1); spec 2.6 says 11 bits (divergence 1) |
| F0 at any address; 98 at AA from array or autoselect | all | SOURCE (data sheet); the tests covered F0 at offset 0 |
| Invalid sequence starts over, mode unchanged | all | MODEL |
| Program/erase refused from autoselect until F0 | all | MODEL |
| Program/erase complete instantly; no DQ7/DQ6/DQ5 busy model (optional in the work package, not implemented) | all | MODEL (spec: timing OPEN) |
| Image lengths: flash exactly 2 MiB, TSOP 256 KiB / 512 KiB / 1 MiB | all | MODEL (refusal) |
| Snapshots carry CPLD latches, nibble, NOR mode/cycle and array | all | MODEL |
| LPC reset keeps bank and LED; switch forces bank 10; TSOPBOOT until power-off | all | SOURCE (unchanged) |

## 4. Divergences from the spec and assumptions needing hardware

1. **Command address mask:** 12 bits (data sheet) instead of the spec's 11. Both accept every observed pair; they differ only for unlock addresses that differ in bit 11, which no tested driver uses.
2. **Banks 11-15:** the emulator follows the public VHDL (window keeps the last valid bank). Never exercised on a board. A hardware check would be: select bank 3, OUT 0B, read EF and the window.
3. **Program/erase from autoselect refused** (MODEL). The data sheets imply F0 first; not tested.
4. **CPLD write gate:** none by default, by decision. Protecting 0x1C0000-0x1FFFFF is OMOS policy (spec 2.7 layer (c), 4.3).
5. **Stale nibble from other LPC I/O** (for example SuperIO COM1 at 0x3F8): not modelled; on hardware another LPC I/O cycle probably moves the latch too (OPEN in the spec). A driver that logs to the serial port between priming and OUT could fail on hardware but pass in xemu.

## 5. Existing xemu issues found (not caused by this work)

- **Startup error exit race:** when a device refuses its configuration, xemu calls `exit(1)` from the QEMU thread while the NV2A renderer thread is creating its GL context; the NVIDIA driver then segfaults. The refusal message is printed first. The qtest accepts exit 1 or that crash, and checks the message.
- **Intermittent guest hang after a reset (seen once):** genuine suite `migrate` on the stale-nibble build. After OMOS reset into slot 3, the guest sat at EIP `fffffe33` (top of the flash window, no MCPX ROM) with QMP answering. It passed 3 of 3 reruns on the same build, and the default profile's stale-nibble path cannot reject anything. Cause unknown; watching for it.
- **No-modchip boot on this fork:** see the NONE note in 6. It predates this branch.
- **GLib warning on every shutdown:** `g_source_destroy: assertion ... ref_count > 0 failed` from chardev cleanup; in 109 of 111 OMOS suite logs, windowed runs included. Harmless.

## 6. Test results

### Host tests (`tests/qtest/xenium-test.c`, through xemu's real port and memory dispatch)

Run: `cd build && QTEST_QEMU_BINARY=./qemu-system-i386 ./tests/qtest/xenium-test --tap`

| Gate | Tests | Result |
|---|---|---|
| 1 | bank-map (10 banks x 1 MiB byte for byte, quarter table), shared-alias, wide-reads, undefined-banks | pass |
| 2 | stale-nibble matrix (EE and EF, 0-F) for 3 profiles, wide-and-write, unprimed OUT + guarded select/restore for 2 profiles | pass |
| 3 | protection map for 4 configurations (11 statuses, read twice), status-is-not-permission, unmeasured, erase; autoselect 40 sessions x 4 quarters x 2 per profile (320 ID pairs, full-window compare after each F0); CFI fixtures (both, plus a bank 10 alias entry); unobserved CFI fields; invalid sequences | pass (27/27 in all) |
| 5 | image lengths (flash and TSOP refused when wrong), save-path persistence across a restart, snapshot taken mid-command with nibble F latched (restored device continues the command and answers 55 first), reset lifecycle | pass |
| all | 31 tests | **31/31 pass** |

### Guest regression, default profile (OMOS suites)

| Suite | Refactor | Profiles | Stale nibble | Decoder |
|---|---|---|---|---|
| m1 | pass (10/10 cold boots; one rerun after an operator error) | - | pass | pass |
| m2 | pass | - | pass (one automatic rerun, xemu freeze) | pass (one automatic rerun, xemu freeze) |
| m3 | pass (one automatic rerun, xemu freeze) | - | pass | pass |
| flash tool | 22/22 | 22/22 | 22/22 | 22/22 |
| genuine (`omos/genuine-settings`) | 7/7 (one manual rerun, xemu freeze) | 7/7 | 7/7 (`migrate` hung once, then passed 3/3; see 5) | 7/7 |

The gate 5 and reset-test commits had no separate default-profile run; gate 4 below ran on that final build (`5f4b04172d`).

**NONE (no modchip):** the workspace smoke title boots with no serial output and times out on this fork's xemu, while the Debian xemu passes. An earlier run on `42c67b498b`, before this session, gave the same empty serial log, so the problem predates this work. Not investigated further; see 5.

### Gate 4 (guest, both profiles)

Run on `5f4b04172d` with the unchanged OMOS suites (OMOS `dev` 0.0.9 images; the genuine suite from `omos/genuine-settings`). A wrapper adds `profile=<name>` to the suites' `-device modchip-xenium` line and drops `genuine=on`, which those profiles refuse. In the work package's acceptance criteria (private research record), gate 4 passes when each profile behaves the way the spec predicts for current OMOS. For openxenium-legacy that means reproducing the failure (owner decision). Every failure below is either an OMOS bug for the driver session (work package 4) or a suite expectation written for the old `genuine=on` model. None is an emulator fault.

| Suite | genuine-ice | openxenium-legacy |
|---|---|---|
| m1 | **pass** (10/10 cold boots) | 15 failures: every cold boot gives `*** OMOS title error 80`, with no bank or LED writes |
| m2 | 1 failure (`rename_default`); one automatic rerun after an xemu freeze | 20 failures: the manager never prints READY (guest running, picture still) |
| flash tool | **pass**, 11/11 xenium cases (rerun after the first run had no image; OMOS's regions are 64 KiB sectors below 0x1C0000, where the bottom- and top-boot maps agree) | 7 of 7 xenium cases refused, then the suite hit its 40-minute limit: `NO XENIUM OR ALADDIN FOUND: 0xEE READS 0x55, 0xF70F READS 0xFF` |
| genuine | 4/7: `settings`, `migrate`, `save_refused`, `erase_refused` pass; the `diag_*` cases fail | 0/7: the 2BL finds no title (`flashboot: no title (2BL status 2)`, title error 80) |

**genuine-ice: OMOS reads CFI 4Fh as the boot-block flag** (spec 2.5). `Driver::QueryChip` (`src/xenium/xenium.cpp:189-195`) sets `topBoot` from the AMD primary table byte at +0Fh, which is field 4Fh. The observed AMD fixture has 00 there, so OMOS builds a bottom-boot sector map of the top-boot chip. What follows:
- m2 `rename_default`: `OMOS: settings saved (rename): PROTECTED, sector 0x000000`. The save resolves to the wrong sector, then the second save never comes.
- `diag_genuine`, `diag_open`: these fail for two reasons.
  - The diagnostic reports `SECTORS 0x1C0000-0x1DFFFF (2): PROTECTED`. That is the measured map, and the emulator is right. The suite expects the old `genuine=on` map (0x1C0000-0x1FFFFF, 7 sectors) in `diag_genuine` and nothing protected in `diag_open`; both expectations predate the measurements.
  - The diagnostic tested 5 sectors where the suite expects 8. That is the bottom-boot map: the 8 and 32 KiB sectors at the top are missing. This half is the OMOS bug.
- `diag_misdirect`: the steps stop (exit 3). The diagnostic looks for the 8/32 KiB boot sectors at the wrong end, so it never tests the sector the suite misdirects.
- The cases that pass (`settings`, `migrate`, `save_refused`, `erase_refused`) only touch 64 KiB sectors below 0x1F0000, where the two maps agree.

**openxenium-legacy: OMOS does not prime the port** (spec 2.3, 4.2). Each OMOS stage first touches EE/EF straight after a flash fetch. With the stale-nibble model, that first access is rejected and reads FF, so OMOS decides no Xenium is fitted:
- The 2BL stops with title error 80, so m1 shows no bank writes, and m2 and the genuine suite never reach the manager.
- The flash tool's detection is refused. Its message shows EE answered 55 on the second access, but the detection had already failed. No access was ever refused for a reason other than the nibble: the rejected-write message never appears (no OUT was attempted).

This is the failure the spec predicts. It goes away when OMOS uses the guarded select (spec 2.4). The qtest `stale-nibble/select` checks that sequence against this profile.
