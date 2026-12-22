<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium / Xemu / OMOS — Black ICE recovery-sector write qualification

> **Status:** measured result (program, erase and restore of both 64 KiB recovery sectors, normal mode) and a settings layout proposal (section 4).  
> **Specimens tested:** one Black ICE. Genuine ICE's recovery sectors report protected and were not written.  
> **Implementation status:** OMOS never writes the recovery sectors (its driver refuses them). The settings layout of section 4 is implemented as described in [docs/settings_format.md](../../settings_format.md).  
> **Edited for publication (2026-12-22):** section 4 describes the original firmware's settings in general terms, without its configuration key names; "User prefers" reads "The owner chose". Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

**19 December 2026 | Implementation addendum v0.1 | Normal mode, tested Black ICE only**

This supplements the base implementation specification, the recovery-command-access addendum and the Black ICE user-sector write qualification. It does not supersede the measured genuine ICE protection status, and does not authorize unrestricted flash writes or an installer release.

## 1. Scope and observed results [HW]

The tested Black ICE (OpenXenium-compatible CPLD, AMD-compatible 01 C4 top-boot NOR) was started in normal mode from user bank 3, physical recovery switch OFF. Both 64 KiB sectors of the 128 KiB factory recovery image were separately modified and restored. The target was bank 10, physical 1C0000–1FFFFF, mirrored into the 1 MiB read aperture. The target sector offsets were 00000 and 10000 respectively. Two independently read 2 MiB baseline images agreed exactly; original full CRC32 3117F11F. Each stage used verified primed bank selection, full aperture and independent full-image checks, and returned to bank 3. Restorations were independently checked after the operator disconnected mains power for at least 30 seconds; the BIOS entries and settings remained intact. No supply rails were instrumented.

| Physical sector | Bank 10 offset | Protection query | Marker | Original target CRC32 | Programmed target CRC32 | Erased target CRC32 | Restored target CRC32 |
|---|---|---|---|---|---|---|---|
| 1C0000–1CFFFF | 00000–0FFFF | 00 | 1C0030 FF→25 | 404F2AC3 | 04012408 | DEAB7E4E | 404F2AC3 |
| 1D0000–1DFFFF | 10000–1FFFF | 00 | 1DD000 FF→25 | 28988E15 | 6EF71B2B | DEAB7E4E | 28988E15 |

| Physical sector | Full CRC after marker | Full CRC after erase | Restored and cold verified full CRC | Bytes outside target changed |
|---|---|---|---|---|
| 1C0000 | 50F56318 | 32894693 | 3117F11F | 0 |
| 1D0000 | 0B68E730 | C06F82CD | 3117F11F | 0 |

Each marker changed exactly one byte; neither marker location is a declared safe scratch location. Each sector erase produced all 65,536 bytes FF. Both restoration cycles returned the entire 2 MiB exactly to original bytes (not merely equal CRCs). All 176 recorded normal-mode bank scans and 256 ordered sector-audit records across the two cycles agree with the independently recombined expected CRCs. Canary reads after the first restoration block agree with documented historical target-sector fingerprints. Both the other recovery sector and the remaining flash were unchanged in each individual test.

| Physical sector | Erase poll reads | Measured erase interval | Non-FF bytes verified on restore | Original FF skipped | Restore polls/readbacks | Summed block program intervals |
|---|---:|---:|---:|---:|---:|---:|
| 1C0000 | 198182 | 429 ms | 64874 | 662 | 388488 | 2599 ms |
| 1D0000 | 197082 | 427 ms | 41732 | 23804 | 249771 | 1673 ms |

The successful flows used DQ7 match with two exact target reads. Each marker completed in six reads and 0 ms at timer resolution; maximum observed restored-byte interval 1 ms. These are observed software timer intervals, not guaranteed chip limits. Summed block program intervals exclude full-image scan and other overhead. Per-sector tests passed immediately after programming/erase, and after complete restoration and cold mains removal. The temporary programmed and erased states were **not** separately cold-power tested for recovery sectors. The physical recovery switch was OFF throughout, and no subsequent boot into factory recovery itself was recorded by these tests.

## 2. Driver contract [HW for qualified path; policy for other paths]

- For normal-mode bank 10, use the verified primed EF select/readback and verify the actual target aperture, not merely the reported nibble. Execute from RAM using a stable non-target boot bank, then verify restoration of the original bank. Bank-relative program/erase unlock addresses are 0AAA and 0555. Confirm electronic ID 01 C4 and internal sector protection 00 before any authorized modification (protection read at target sector-relative offset +4 in autoselect).
- Byte programming: AA at 0AAA, 55 at 0555, A0 at 0AAA, then data at verified bank-relative target. Only permit 1→0 transitions. Erase: AA/55/80/AA/55 followed by 30 at the selected physical sector's verified bank-relative start. The command-cycle addresses do not establish separate data-write permissions.
- Before a command, verify whole baseline, geometry, permissions, data and physical offset. After a command, use bounded polls, verify exact target and unaffected regions, and stop on unknown mode/timeout; no blind retry, bank switch or reset while busy or uncertain. DQ5/timeout paths remain host-model tests, not induced hardware failures. Do not optimize away bank priming.
- The demonstrated scope is the tested Black ICE, normal mode, the two 64 KiB recovery sectors individually. This is evidence of effective write capability in addition to status 00. A combined recovery replacement installer still requires independent firmware validation, staged/cold boot and failure-recovery testing, explicitly permitted recovery write scope, trusted backup and recovery route. Do not write the original proprietary firmware in an OMOS distribution.
- Genuine ICE recovery internal status remains 01 (both sectors). Neither these Black ICE tests nor the same-bank recovery-mode query workaround prove genuine recovery-sector programmability. Preserve these sectors on genuine/unknown hardware.

## 3. Xemu implementation guidance

The existing compatibility default remains unchanged. For the measured openxenium-legacy profile, model the two normal-mode recovery sectors as internally unprotected and capable of byte program and sector erase subject to the verified bank-selection/flash command state machine. For genuine-ice keep the measured internal protection at 1C0000–1DFFFF; do not remap the legacy genuine=on alias in this addendum. Preserve support for other profiles without extrapolating hardware permissions.

Fixtures should use synthetic NOR contents and exercise program 1→0, per-sector erase, neighbors unaffected, marker/erase/restore sequence, protection refusal, DQ7/readback, injected DQ5/timeouts, and persistence across guest reset and emulator backing-store reload where supported. Timings above may inform optional model parameters, not hardcoded acceptance thresholds. Cold-power fixture tests should distinguish immediate command verification, persistence of an intermediate state, and persistence of restored data. Physical recovery-mode effective program/erase gating remains unmeasured.

## 4. Original settings observation and future storage decision [content observation; design proposal]

A captured original XeniumOS configuration on Black ICE occupies the final 16 KiB sector from physical 1FC000. Its readable configuration entries include bank names, mapping, LED colours, boot and network options, and an EEPROM backup with a validity flag. Thus the final sector is not exclusively an EEPROM-backup region. The EEPROM field encoding and validity, and equivalent location on a current genuine ICE image, still require independent confirmation. No configuration contents, keys, passwords, EEPROM bytes or proprietary images are included here.

Agreed future OMOS layout: use the final 32 KiB as two logical 16 KiB configuration copies. Slot A comprises the separate 8 KiB sectors 1F8000–1F9FFF and 1FA000–1FBFFF; slot B is the single 16 KiB sector 1FC000–1FFFFF. Both lie in bank 10; no separate CPLD bank switch is needed. The owner chose replacing the original XeniumOS configuration after backup/migration rather than reserving a separate permanent original area. Each copy should include a 256-byte Xbox EEPROM backup, validity and checksum, versioned config, generation number and a final commit mechanism. The exact format, migration and atomicity tests remain future design work. Erase the inactive logical slot only (both component sectors for A), verify content before committing, keep the previously valid copy intact. Preserve independently backed-up original configuration and verified EEPROM contents.

All three top-boot sectors report 00 internal protection on both Black ICE and genuine ICE, but no complete verified program/erase/cold-persistence/restoration cycle has yet been recorded for any of them. Do not enable this storage layout on hardware based on status alone. Six independent sector qualifications are the next release gate: three sectors on each board. Start on Black ICE, then genuine ICE, using trusted board-specific backups, independent restoration, exact sector boundaries and power-cycle checks. The chosen design is conditional on these measurements.

## 5. Remaining gates

- Normal-mode writes to all three settings sectors, on both boards, including intermediate program and erase cold persistence, original restoration and retention of other flash.
- Genuine/other variant modifying permissions; physical-recovery-mode modifying commands (distinct from query acceptance); active flash execution and interruption behavior.
- Harmless factory recovery loader boot validation following restoration; independent open recovery firmware and installer recovery workflow.
- Deferred blue OpenXenium and additional Xenium variants, electrical timing/logic analysis as practical.

The research diagnostics remain separate from production OMOS. This addendum records measurements, requirements and explicitly unqualified decisions; it is not a release or authority to overwrite a device.
