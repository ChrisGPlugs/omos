<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Test audit (phase 1: proposal, nothing changed yet)

**Done (phase 2, 2026-12-22):** the layout below was carried out as approved, with the owner's answers to section 9; decision 59 in
[decisions.md](decisions.md) records where every test went, and [testing.md](testing.md) is how to run them now. This file stays as the
proposal and the measurements it was based on.

Audit of every test in OMOS as of `c2ac791` (v0.1.0), branch `omos/test-audit`, 2026-12-22. The goal is to see which tests still
earn their place, then regroup them by feature into four tiers without losing coverage of anything that once broke on hardware.
**This document only proposes.** No test was changed, moved or removed; phase 2 does only what the owner approves.

All times are measured on the maintainer's workstation (16 threads) in one sequential run, 01:48 to 04:09 on 2026-12-22, output in
`out/audit_014806/` (not committed). Hardware-only titles are described, never run.

Contents: 1 inventory · 2 coverage map · 3 PROTECTED list · 4 classification · 5 proposed layout and tiers · 6 reproducible builds ·
7 time per tier · 8 file changes · 9 questions for the owner.

---

## 1. Inventory

### 1.1 Results of the timing run

| Suite (how it was run) | Runs on | Cases | Result | Time | Referenced by |
|---|---|---|---|---|---|
| `make -C tests/host` | host (clang 21, ASan+UBSan) | 93 TEST cases, 507 974 checks, + 2 Python cross-checks | PASS | 272 s (compile 29 s cold; run 260 s, of which 257 s are the 4 power-cut-at-every-write cases) | README, testing.md, m2/m3 `host` case |
| `omos_m1_test.py` | xemu, default profile, m1_test title | 6 (15 boots) | PASS | 455 s | README, decisions.md, m2 `m1` case |
| `omos_m2_test.py` | xemu profile | 22 | PASS | 832 s | README, facts.hpp, manager main.cpp, m3, freeze |
| `OMOS_XENIUM_PROFILE=genuine-ice omos_m2_test.py` | genuine-ice | 22 | PASS | 829 s | as above |
| `OMOS_XENIUM_PROFILE=openxenium-legacy omos_m2_test.py` | openxenium-legacy | 22 | PASS | 825 s | as above |
| `omos_m3_test.py` | modchip-aladdin (1 MB) | 23 | PASS | 660 s | README |
| `omos_driver_test.py` | xemu, genuine-ice, openxenium-legacy (xenium_driver_test title) | 3 profiles × 12 checks | PASS 3/3 | 40 s | README, the title's Makefile |
| `omos_genuine_test.py` | genuine-ice (diag_open: legacy) | 6 | PASS 6/6 | 136 s | README, cut, eeprom |
| `omos_flash_test.py` | xemu profile, Xenium + Aladdin | 19 + 11 | PASS 30/30 | 1030 s | README, testing.md, release checklist, cut, eeprom, driver, genuine |
| `OMOS_XENIUM_PROFILE=genuine-ice omos_flash_test.py --chips xenium` | genuine-ice | 19 | PASS 19/19 | 667 s | as above |
| `OMOS_XENIUM_PROFILE=openxenium-legacy omos_flash_test.py --chips xenium` | openxenium-legacy | 19 | **17/19** (`update`, `write_fail`: the known issue in testing.md) | 1195 s | as above |
| `omos_eeprom_test.py` | genuine-ice | 6 | PASS 6/6 | 128 s | inventory only |
| `omos_hdd_test.py` | xemu, ide-hd security-state, hddtest title | 4 boots | PASS | 36 s | libraries docs, decisions.md, release checklist |
| `omos_cut_test.py` | genuine-ice, cut-after-writes / cut-tear | 48 cut points (to_a 24, to_b 24) | PASS 48/48 | 1245 s | README, decisions.md |
| `omos_freeze_test.py IMAGE OUT` | xemu (tests the harness) | 2 | PASS | 97 s | omos_xemu.py only |
| `omos_boot_time.py --boots 3` | xemu, serial kernel | measures only | median cold boot 1.41 s, READY 7.66 s | 25 s | decisions.md:50 |
| `tools/xodk-run.sh omos/tests/titles/libprobe` (workspace tool) | xemu | ~20 checks | PASS | 8 s (prebuilt) | README, libraries docs, eeprom sources |
| `tools/xodk-run.sh omos/tests/titles/eepromtest` | xemu | 4 steps | PASS | 19 s | README, libraries docs |
| eepromhw (`make STEP=backup\|edit\|restore`) | **real console only** | 3 steps | not run (hardware) | n/a | README, libraries docs |
| hddhw (`make STEP=a\|b\|verify`) | **real console only**, expendable drive | 3 steps across power cycles | not run (hardware) | n/a | README, libraries docs, decisions.md |
| **Total, sequential** | | | | **≈ 8 500 s (2 h 22 min)** | |

No freeze or rerun happened in this run (every suite reports `reruns: 0`). The flakes listed in testing.md (genuine `settings`,
eeprom `store`, flash_genuine `downgrade`, flash_legacy `backup_residual`) did not recur.

Where the time goes inside the milestone suites (from the evidence folders' file times):

| Suite | Host-test rerun | m1 rerun | Own xemu cases |
|---|---|---|---|
| m2 (each profile) | ~270 s | ~244 s | ~317 s |
| m3 | ~265 s | n/a | ~395 s |

So about **1 560 s (26 min)** of the run is the same host tests and the same m1 suite run again inside m2 ×3 and m3.

### 1.2 Files

**Host (`tests/host/`, one binary):**

| File | Lines | What |
|---|---|---|
| `test_main.cpp` | 782 | `main()`, plus 19 tests: older Xenium driver API checks, Aladdin driver, settings format, install scope |
| `test_xenium.cpp` | 629 | 26 Xenium driver tests on `sim_xenium` (profiles, priming, geometry, protection, write paths) |
| `test_settings.cpp` | 280 | 7 settings-envelope tests |
| `test_settings_backup.cpp` | 412 | 9 EEPROM-backup-in-settings tests |
| `test_eeprom.cpp` | 388 | 13 EEPROM library tests |
| `test_eeprom_service.cpp` | 418 | 7 EEPROM service tests (read, backup, edit, restore) |
| `test_hdd.cpp` | 662 | 9 HDD security tests |
| `test_report.cpp` | 204 | 3 manager-report tests |
| `check_settings_format.py` | 71 | cross-checks `tools/omos_settings.py` against the C++ decoder |
| `check_manifest_regions.py` | 28 | cross-checks manifest regions against the C++ region table |
| `sim_xenium.hpp`, `sim_aladdin.hpp` | 357, 148 | chip models (Xenium profiles, priming, protection, failures) |
| `test.hpp`, `sha1.hpp`, `sha256.hpp` | 28, 100, 66 | framework and hashes |

**xemu suites (`tools/`):** `omos_m1_test.py` (182), `omos_m2_test.py` (472), `omos_m3_test.py` (441), `omos_flash_test.py` (454),
`omos_genuine_test.py` (254), `omos_cut_test.py` (168), `omos_eeprom_test.py` (249), `omos_hdd_test.py` (195), `omos_driver_test.py`
(97), `omos_freeze_test.py` (44), `omos_boot_time.py` (55).

**Helpers they import:** `omos_xemu.py` (410: runner, QMP, pad, freeze diagnosis), `omos_pad.py` (85), `omos_media.py` (179: FATX disk
and memory-unit builder, dashboard layout), `omos_test_images.py` (84). Product tools also used by tests: `omos_settings.py` (200),
`omos_pack.py` (268), `omos_handoff.py` (152). Suites also import each other: genuine, cut, eeprom and driver import
`omos_flash_test`; cut and eeprom import `omos_genuine_test`; m3 and freeze import `omos_m2_test`; m2 imports `omos_m1_test`.

**Test titles (`tests/titles/`):** m1_test (73 lines), xenium_driver_test (159), libprobe (428), eepromtest (186), hddtest (256),
eepromhw (223), hddhw (212). `apps/diag` is a product (the diagnostic), tested by the genuine suite.

**Other things that assert behaviour:** `tools/hooks/pre-commit` (repository hygiene, not behaviour; out of scope);
`omos_handoff.py`/`omos_pack.py` `check_fatx_names` (a build-time guard with no test). There is no top-level Makefile and no CI.
libprobe and eepromtest are run by hand only; no suite runs them.

---

## 2. Coverage map

Shared vocabulary (feature areas):

| Code | Feature area |
|---|---|
| BOOT | boot and FLASHBOOT hand-over, error screens, reset survival |
| DET | chip detection (Xenium vs Aladdin vs none, profile, wrong chip) |
| XSEL | Xenium bank select, primed/guarded selection, restore, readback |
| XFL | Xenium flash write/erase, geometry, protection checks, flash guard |
| ALD | Aladdin banking and flash |
| TOOL | flash tool (image checks, manifest, sector diff, write order, guards, backup handling) |
| SET | settings envelope, slots A/B, power cut |
| EEP | EEPROM library and backup |
| HDD | HDD security library |
| MU | memory units and disks (USB MSC, FATX, dashboard layouts) |
| UI | manager UI and report |
| PACK | packer and image layout (regions, manifest, FATX names) |
| TIME | boot time and freezes (harness) |
| DIAG | the diagnostic |
| KER | kernel-service contract (EEPROM/SMBus/HMAC/IDENTIFY as the kernel gives them) |

### 2.1 Host tests (per case)

| Case | File | Areas | Asserts |
|---|---|---|---|
| DetectsTheXeniumAndReadsItsStatus | main | DET XSEL | detect, bank 1, recovery switch, LED value |
| TakesTheSectorLayoutFromCfiTopBootReversed | main | XFL | 35 sectors, top-boot descriptors reversed, settings sectors at 0x1F8000/0x1FA000/0x1FC000 |
| GuardAllowsOnlyUserFlashAndTheSettingsSectors | main | XFL SET | `IsWriteAllowed` byte-exact boundaries, slots A/B, wrap, both slots at once refused |
| GuardHoldsAgainstEveryProtectedEraseAndProgram | main | XFL | every protected sector refused for erase/program, straddling ranges refused, no operation reaches the chip |
| ErasesProgramsAndVerifiesAUserBank | main | XFL | NOT_ERASED, erase/blank-check/program/verify, MISMATCH address, OUT_OF_RANGE for partial sectors |
| ReadsAcrossBankWindows | main | XSEL | reads across window edges, OUT_OF_RANGE at the end |
| SettingsEncodeAndDecode, SettingsKeepTwoCopiesAndSurviveADamagedOne, SequenceNumbersSurviveTheWrap | main | SET | record format, two copies, damaged copy, sequence wrap |
| DetectsEachChipAndNotTheOther | main | DET | Xenium driver does not take an Aladdin and vice versa |
| Aladdin* (6 cases) | main | ALD SET | flash ID in the manager bank and bank restored, guard, erase/program/verify, reads across banks, WP refused writes reported, settings sectors |
| InstallScopeWritesOnlyOmosRegions, InstallWritesOnlyWhatDiffersInOmosRegions | main | TOOL PACK | install touches OMOS regions only, sector diff writes only what differs |
| IdentifyTakesOnlyChipsOmosInstallsOn | main | TOOL DET | the tool refuses chips it does not install on |
| XeniumDetectsEachProfileAndItsFirstRead | xenium | DET XSEL | each profile detected, the legacy dropped first read handled |
| XeniumSimulatorBitesUnprimedAccess | xenium | XSEL | the model reproduces the stale nibble (guards the model itself) |
| XeniumStatusMatrix | xenium | XSEL | status bits across profiles |
| XeniumSelectsEveryBankWithReadback, XeniumLostBankWriteIsReportedAndStopsTheOperation, XeniumRestoresOnceMoreThenStops, XeniumRestoreChecksTheFingerprint | xenium | XSEL | guarded selection: readback, lost write, single retry, fingerprint |
| XeniumReadsTheWholeFlashInEveryProfile, XeniumBankWindowsShowTheirQuarters | xenium | XSEL | whole-flash reads per profile, window mapping |
| XeniumTakesTheKnownMapWhateverTheBootFlag, XeniumAcceptsTheDescriptorsInEitherOrder, XeniumRefusesContradictoryOrMissingGeometry, XeniumRefusesAnUnknownOrUnconfirmedId | xenium | XFL | geometry from CFI, either descriptor order, refusals |
| XeniumStopsWhenTheFlashDoesNotReturnToItsData | xenium | XFL | read-array return check |
| XeniumReportsTheMeasuredProtection, XeniumTreatsOddProtectionAsUnknown, XeniumKeepsTheRecoveryAreaAndUnqualifiedSettings | xenium | XFL | genuine protection map, unknown protection, recovery area kept |
| XeniumWritesAUserBankOnEveryProfile, XeniumWritesNothingAfterAFailedCheck, XeniumEndsAReportedFailureAndStaysUsable, XeniumHoldsWhenAnEraseDoesNotFinish, XeniumDoesNotTakeStaleDataForAProgram, XeniumNeverTakesAStuckEraseAsDone, XeniumUsesTheLowUnlockAddresses | xenium | XFL | write paths, failure handling, stuck erase, stale data, unlock addresses |
| XeniumHandsOffToTheConsolesFlash, XeniumIdentifyReportsWhatItSaw | xenium | BOOT DIAG | TSOP hand-off, identify report |
| Envelope* (6), GuardProbesNeverTouchTheSettings | settings | SET | envelope rules, newest good copy, foreign data asked, writes off, reset order, probes never touch settings |
| EnvelopeSaveSurvivesAPowerCutAtEveryWrite | settings | SET | power cut at every write of a save (69 s) |
| Backup* (6) | settings_backup | EEP SET | backup envelope, asked storage, carried forward, conflict, three-step removal, leftovers |
| BackupStore/Removal/CarriedThroughASave…SurvivesAPowerCutAtEveryWrite | settings_backup | EEP SET | power cut at every write (71 + 73 + 45 s) |
| eeprom_* (13) | eeprom | EEP | checksum, validate, field table, edits keep the rest, refusals, flags, time zone, compare, backup names/parse/metadata without secrets |
| eeprom_service_* (7) | eeprom_service | EEP | read, backup, edit, refusals, failures, restore |
| hdd_* (9) | hdd | HDD | HMAC reference, IDENTIFY parse (serial spaces, word 128), password, blocks, operation A/B, power-cycle check, failure at every boundary, guards, pending check |
| report_eeprom, report_eeprom_states, report_disk | report | UI EEP HDD | console report text |
| check_settings_format.py | | SET PACK | Python settings writer equals the C++ decoder |
| check_manifest_regions.py | | PACK | manifest regions equal the C++ table; never-write regions overlap nothing |

### 2.2 xemu suites (per case)

| Suite / case | Profiles today | Areas | Asserts |
|---|---|---|---|
| m1 baseline | xemu | TIME | stock OXOS with no disk ends at fatal error 9 (the harness and model are sane) |
| m1 good | xemu | BOOT XSEL | m1_test boots from bank 2 via 1, LED 4 |
| m1 corrupt / bad_header / empty | xemu | BOOT | error screens 83 / 82 / 81 for a damaged, bad-header or missing manager |
| m1 cold_boots | xemu | BOOT | 10 cold boots give the same screen |
| m2 host | 3 Xenium profiles | (dup) | reruns `make -C tests/host` |
| m2 list | " | UI XSEL | lists banks, SHA-256s equal the files |
| m2 boot_256 / boot_512 / boot_1m | " | BOOT XSEL | boots a bank of each size (512K/1M via test-written layouts, decision 58) |
| m2 boot_tsop | " | BOOT | TSOP latch, console flash after reset |
| m2 restart | " | BOOT | bank survives a reset |
| m2 autoboot, autoboot_held | " | BOOT SET UI | auto-boot, held button cancels |
| m2 bad_settings, newer_damaged | " | SET | defaults from damaged A; newer B damaged → A |
| m2 copy_verify, erase, guard | " | UI XFL | copy and verify against record, erase + rescan, 8 guard attempts refused |
| m2 rename_default | " | SET | rename → B 0x1FC000, default → A 0x1F8000 (slot alternation) |
| m2 write_hdd, write_mu | " | MU XFL | write from disk / dashboard-layout unit, 512 KiB file refused |
| m2 disk_blank / disk_slow / disk_hung / disk_control | " | BOOT MU | manager READY within 30 s with odd disks; control: stock kernel hangs |
| m2 m1 | " | (dup) | reruns the whole m1 suite |
| m2 size | " | PACK | manager size in bank 2 (report only) |
| m3 host | aladdin | (dup) | reruns `make -C tests/host` |
| m3 list, about | aladdin | UI ALD | Aladdin found, register values, ABOUT tab |
| m3 boot_user, restart, boot_tsop, autoboot | aladdin | BOOT ALD | control writes, resets, splash |
| m3 verify, copy_hidden, erase, guard, wp_refused | aladdin | UI ALD | verify, copy hidden on 1-bank chip, erase, guard, WP refusal |
| m3 settings_reset, bad_settings | aladdin | SET ALD | rename/default at 0x07F000/0x07E000, reset, defaults |
| m3 no_manager / bad_manager | aladdin | BOOT | screens 81 / 83 |
| m3 write_hdd, write_mu | aladdin | MU ALD | as m2 |
| m3 mu_other_layout, mu_leftover, mu_damaged | aladdin | MU | other formatter's layout, leftover slots skipped, garbled top folder refused |
| m3 xenium_on_aladdin / aladdin_on_xenium | aladdin, xemu | DET BOOT | screens 80 / 86 for the wrong image |
| driver (12 checks) | xemu, genuine-ice, legacy | DET XSEL XFL | detect, status, select every bank, refuse banks, back to boot, read flash, query chip (35 sectors, top boot), protection, user bank write, policy, flash kept, end state |
| genuine settings | genuine-ice | SET XFL | saves land in A/B, reboot reads them and auto-boots, nothing else in 0x1C0000-0x1FFFFF changed |
| genuine save_refused, foreign | genuine-ice | SET | failed erase keeps A; foreign B asked twice, replaced on yes |
| genuine erase_refused | genuine-ice | XFL UI | failed erase changes only slot 4 |
| genuine diag_genuine / diag_open | genuine-ice / legacy | DIAG XSEL | protection report, board identified, banks selected and put back, flash unchanged |
| flash (19 Xenium, 11 Aladdin) | xemu (both), genuine-ice, legacy | TOOL PACK | fresh, update, same, damaged, wrong chip, no manifest, no sha256, downgrade, settings kept, foreign firmware asked/cancel, write failure, run under OMOS, EEPROM-backup keep/remove/cancel/unverifiable/conflict/residual |
| eeprom store/restore/remove/finish/conflict/to_disk | genuine-ice | EEP SET UI | backup in settings through the manager |
| hdd boots 1-4 | xemu | HDD | lock, unlock, final, foreign lock across boots |
| cut to_a / to_b (48) | genuine-ice | SET | power cut or torn write at each sampled write cycle: old copy kept, active slot kept, outside kept, next save OK |
| freeze guest_hang / xemu_freeze | xemu | TIME | the harness tells a guest hang from an xemu freeze |
| boot_time | xemu serial | TIME | measures; no pass/fail |

### 2.3 Titles

| Title | Areas | Unique at xemu level? |
|---|---|---|
| m1_test | DET XSEL BOOT | No: every check is in xenium_driver_test (detect, status, select, back to boot, LED end state) |
| xenium_driver_test | DET XSEL XFL | Yes: the driver on the real kernel in each profile |
| libprobe | KER | Yes: the kernel-service contract (EEPROM raw vs SMBus, sections, XcHMAC RFC 2202 vectors, refurb record, IDENTIFY words). The manager's report uses the libraries, not the kernel calls, so it does not supersede it |
| eepromtest | EEP KER | Yes for the kernel's indexed-save edit (the eeprom suite goes through the manager's backup, not an edit) |
| hddtest | HDD | Yes (driven by the hdd suite) |
| eepromhw, hddhw | EEP, HDD | Hardware only |

---

## 3. PROTECTED tests (regressions of bugs found on real hardware)

A PROTECTED test can only be KEEP or MERGE, and is never removed without a decision entry.

| Bug found on hardware | Where it came from | PROTECTED tests | Status |
|---|---|---|---|
| Memory-unit short reads (USB MSC returned less than asked) | build 0.0.4 (flash_builds.md); fixed in XODK's transport (`memory_units.cpp` residue and data-length check) | none in OMOS; XODK has no host test for it either | **GAP**: hardware checklist only (§5.5); propose an XODK host test with a short-reading fake device |
| 4 KiB-cluster units counted wrongly | 0.0.6 | m2 `write_mu`, m3 `write_mu` (dashboard-layout units); XODK `CheckConsoleUnit` | covered |
| Other formatter's layout not found | 0.0.5, 0.0.7, decision 7 (superseded) | m3 `mu_other_layout`; XODK `CheckOtherFormatter` | covered (Aladdin only) |
| Leftover slots | 0.0.8, decisions 11-13 | m3 `mu_leftover`; XODK `CheckLeftoverSlots` | covered (Aladdin only) |
| Garbled folder names | 0.0.4 | m3 `mu_damaged`; XODK `CheckDamagedFolder` | covered |
| Genuine Xenium settings not saving (top-boot sector map read the wrong way) | 0.0.9, decision 35 | TakesTheSectorLayoutFromCfiTopBootReversed, XeniumTakesTheKnownMapWhateverTheBootFlag, XeniumAcceptsTheDescriptorsInEitherOrder, XeniumRefusesContradictoryOrMissingGeometry, driver `query_chip`, genuine `settings` | covered |
| Legacy OpenXenium stale-nibble bank selection | decision 34 (measured on hardware), fixed for 0.0.12 | XeniumDetectsEachProfileAndItsFirstRead, XeniumSimulatorBitesUnprimedAccess, XeniumSelectsEveryBankWithReadback, XeniumLostBankWriteIsReportedAndStopsTheOperation, XeniumRestoresOnceMoreThenStops, XeniumReadsTheWholeFlashInEveryProfile, driver (legacy), m2 on legacy, flash on legacy, genuine `diag_open` | covered |
| Genuine protection map (0x1C0000-0x1DFFFF protected) | decision 36 (measured) | XeniumReportsTheMeasuredProtection, XeniumTreatsOddProtectionAsUnknown, XeniumKeepsTheRecoveryAreaAndUnqualifiedSettings, driver (genuine-ice), genuine `diag_genuine` | covered |
| Settings slot alternation across a cold boot | 0.0.14, decision 45 (hardware confirmation) | EnvelopeLoadTakesTheNewestGoodCopyAndWritesNothing, EnvelopeKeepsEveryRule, genuine `settings`, m2 `rename_default`, m3 `settings_reset` | covered |
| Power cut during a settings save | decision 42 | EnvelopeSaveSurvivesAPowerCutAtEveryWrite, BackupStore/Removal/CarriedThroughASave…SurvivesAPowerCutAtEveryWrite, cut `to_a`/`to_b` | covered |
| HDD lock must survive a power cycle (post-power-cycle check) | L7, L14, L28 | hdd_operation_b_and_power_cycle, hdd_pending_check, hdd suite boots 1-4, hddhw `verify` | covered |
| HDD serial with leading spaces; word 128 extra bits | L13 (hardware) | hdd_parse_identify, hdd_password, hdd_pending_check | covered |
| FATX names over 42 characters (0.0.13 withdrawn) | 0.0.13, commit f6a4700 | `check_fatx_names` in omos_pack.py and omos_handoff.py:88-91 is a guard, **no test** | **GAP**: add `tests/host/check_fatx_names.py` (fast tier) |
| Not hardware, but real regressions: manager hung on a disk that hangs | 5e09241 | m2 `disk_hung` (+ `disk_control` proving the trap is real) | covered; treat as PROTECTED |
| Not hardware: stale object trap | decision 31 | XeniumDoesNotTakeStaleDataForAProgram, XeniumStopsWhenTheFlashDoesNotReturnToItsData | covered; treat as PROTECTED |

---

## 4. Classification

### 4.1 Host

| Item | Class | Reason / where checks go |
|---|---|---|
| test_xenium.cpp | KEEP (PROTECTED) | unique driver coverage |
| test_main.cpp, Xenium cases (6) | MERGE → test_xenium.cpp | API-level checks test_xenium does not repeat (byte-exact `IsWriteAllowed` boundaries, every protected erase/program, NOT_ERASED, MISMATCH address, OUT_OF_RANGE). TakesTheSectorLayout… is PROTECTED |
| test_main.cpp, settings format (3) | MERGE → test_settings.cpp | record format and sequence wrap: a lower layer than the envelope tests |
| test_main.cpp, Aladdin cases (6) + DetectsEachChipAndNotTheOther | MERGE → new test_aladdin.cpp | chip feature in its own file |
| test_main.cpp, install cases (3) | MERGE → new test_install.cpp | flash-tool logic |
| test_main.cpp, `main()` | KEEP | the runner; gains a name filter and a `--sampled` mode (below) |
| test_settings.cpp, test_settings_backup.cpp | KEEP (PROTECTED: power cut, alternation) | the 4 exhaustive power-cut cases run in full and standard; fast runs them sampled |
| test_eeprom.cpp, test_eeprom_service.cpp, test_report.cpp | KEEP | unique |
| test_hdd.cpp | KEEP (PROTECTED) | unique |
| check_settings_format.py, check_manifest_regions.py | KEEP | the only Python-vs-C++ cross-checks |
| sim_*, test.hpp, sha*.hpp | KEEP | helpers |

### 4.2 xemu suites

| Item | Class | Reason / where checks go |
|---|---|---|
| m2 `host`, m3 `host` | REMOVE | exactly `make -C tests/host`, which is the fast tier |
| m2 `m1` | REMOVE | exactly the m1 suite |
| m1 suite (`omos_m1_test.py`) | MERGE, then REMOVE | `corrupt`/`bad_header`/`empty` → test_boot.py on the Xenium profiles with the real manager image damaged (82 is tested nowhere else; 81/83 only on the Aladdin); `cold_boots` → test_boot.py (3 boots in standard, 10 in full); `baseline` → test_harness.py; `good` is covered by the driver title and every m2 boot case |
| m2 suite | MERGE (split by feature) | boot cases and disk cases → test_boot.py; list/copy_verify/erase/guard → test_manager.py; bad_settings/newer_damaged/rename_default → test_settings.py; write_hdd/write_mu → test_media.py; size → test_manager.py (report). Not superseded: it holds the only Xenium end-to-end boot and manager coverage |
| m3 suite | MERGE (split by feature) | boot/no_manager/bad_manager/xenium_on_aladdin/aladdin_on_xenium → test_boot.py; list/about/verify/copy_hidden/erase/guard/wp_refused → test_manager.py; settings_reset/bad_settings → test_settings.py; write_*/mu_* → test_media.py. Not superseded |
| genuine suite | MERGE (split) | settings/save_refused/foreign → test_settings.py; erase_refused → test_manager.py; diag_genuine/diag_open → test_diag.py |
| flash suite | KEEP, rename → test_flash_tool.py | unique; the three profile runs become one script with a profile list. Start images to be built from the tree (testing.md to-do), which fixes the fresh-clone gap and the legacy known issue |
| cut | KEEP (PROTECTED), rename → test_power_cut.py | standard runs 8 cut points, full all 48 |
| eeprom | KEEP, rename → test_eeprom_backup.py; add the eepromtest title as a case | eepromtest's indexed-save edit is unique |
| hdd | KEEP (PROTECTED), rename → test_hdd_security.py | unique |
| driver | KEEP (PROTECTED), rename → test_xenium_driver.py | unique, cheap (40 s) |
| freeze | KEEP, rename → test_harness.py (full tier) | guards the harness's freeze verdicts, which every suite relies on |
| boot_time | UNSURE | it only measures. Either a bench tool outside the tiers (`tools/bench/omos_boot_time.py`) or a full-tier check with a ceiling the owner sets (§9) |
| omos_xemu.py, omos_pad.py, omos_media.py, omos_test_images.py, and the shared parts of omos_flash_test/omos_genuine_test/omos_m2_test | MERGE → `tools/tests/xemu/harness.py` | one helper module; suites stop importing each other |
| omos_settings.py, omos_pack.py, omos_handoff.py | KEEP in `tools/` | product tools, not tests |

### 4.3 Titles

| Title | Class | Reason |
|---|---|---|
| m1_test | REMOVE | superseded by xenium_driver_test check by check: ID → `detect`; bank → `status`, `select_banks`, `back_to_boot`; LED → `end_state`. The m1 error-screen cases move to the real manager image (above) |
| xenium_driver_test | KEEP (PROTECTED) | |
| libprobe | KEEP, wire into the standard tier (test_kernel_contract.py, 8 s) and the hardware checklist | not superseded by the manager's report: it checks the kernel services themselves, which matters on each new OXOS |
| eepromtest | KEEP, wire into test_eeprom_backup.py | unique edit step |
| hddtest | KEEP (PROTECTED) | |
| eepromhw, hddhw | MOVE TO HARDWARE → `tests/hardware/` | real console only; never in routine builds |

---

## 5. Proposed layout and tiers

### 5.1 Layout

```
tests/host/                     fast tier (one binary + Python checks)
  test_main.cpp                 runner only (name filter, --sampled)
  test_xenium.cpp  test_aladdin.cpp  test_install.cpp
  test_settings.cpp  test_settings_backup.cpp
  test_eeprom.cpp  test_eeprom_service.cpp  test_hdd.cpp  test_report.cpp
  check_settings_format.py  check_manifest_regions.py  check_fatx_names.py (new)
  sim_xenium.hpp  sim_aladdin.hpp  test.hpp  sha1.hpp  sha256.hpp
tools/tests/xemu/
  harness.py                    runner, QMP, pad, media builder, test images, freeze diagnosis, profiles, evidence
  test_boot.py  test_xenium_driver.py  test_manager.py  test_settings.py  test_power_cut.py
  test_media.py  test_flash_tool.py  test_eeprom_backup.py  test_hdd_security.py
  test_kernel_contract.py  test_diag.py  test_harness.py  test_reproducible.py (new)
tests/titles/                   xenium_driver_test  libprobe  eepromtest  hddtest
tests/hardware/                 eepromhw  hddhw   (built only by hand)
tools/bench/omos_boot_time.py   (if boot_time is not made a check)
```

Every xemu script takes `--profiles`, `--only`, `--tier standard|full` and writes `out/tests/<tier>/<suite>/<profile>/<case>/`.

### 5.2 Which profiles each xemu test runs on

| Test | standard | full |
|---|---|---|
| test_boot | xemu, genuine-ice, openxenium-legacy, aladdin1mb (boot cases); error screens on xemu + aladdin1mb; 3 cold boots | all four for every case; 10 cold boots |
| test_xenium_driver | xemu, genuine-ice, openxenium-legacy | same |
| test_manager | xemu, aladdin1mb (+ erase_refused on genuine-ice) | all four |
| test_settings | genuine-ice (settings, save_refused, foreign), openxenium-legacy (rename_default, bad_settings, newer_damaged), aladdin1mb (settings_reset, bad_settings) | all four |
| test_power_cut | genuine-ice, 8 cut points | genuine-ice, all 48; + openxenium-legacy, 8 points |
| test_media | xemu (write_hdd, write_mu), aladdin1mb (all) | all four (MU layout cases on a Xenium too: today they run on the Aladdin only) |
| test_flash_tool | 7 core cases (fresh, update, same, wrong_chip, settings, write_fail, backup_keep) on all four | every case on all four |
| test_eeprom_backup | genuine-ice | same |
| test_hdd_security | xemu | same |
| test_kernel_contract | xemu | same |
| test_diag | genuine-ice, openxenium-legacy | same |
| test_harness | n/a | xemu |
| test_reproducible | n/a | host only (two builds) |

### 5.3 Tiers

| Tier | make target | When | Budget | Contents |
|---|---|---|---|---|
| fast | `make test-fast` | every commit | **< 1 min** | host binary (29 s cold compile, incremental after) with `--sampled` power cuts (every 16th write plus the first and last 32), the three Python checks |
| standard | `make test-standard` | every merge to dev | **< 50 min** | fast with exhaustive power cuts, then each xemu test once per its standard profiles (§5.2) |
| full | `make test-full` | before each release | **< 2 h** | standard plus every case on every profile, all 48 cut points, 10 cold boots, the harness's freeze cases, boot time, two builds compared byte for byte (§6) |
| hardware | `docs/testing.md` checklist | before each release and each new chip | by hand | §5.5 |

A top-level `Makefile` holds the four targets (OMOS has none today). The host tests keep `make -C tests/host`.

Power-cut sampling: the fast tier keeps every power-cut test (PROTECTED) but runs it at a subset of write points; standard and full run
every point. The 4 exhaustive cases are 257 of the host binary's 260 seconds.

### 5.4 Rules for docs/testing.md
- PROTECTED tests are never removed or weakened without a decision entry that names where their coverage goes.
- A new hardware bug gets a regression test in the lowest tier that can reproduce it, tagged PROTECTED with the build or decision.
- The coverage map in this file is kept up to date when tests move.

### 5.5 Hardware checklist (draft for docs/testing.md)

For each chip (OpenXenium, genuine Xenium-ICE, Aladdin 1 MB), with the release images:
1. **Flash** with the flash tool from a disk: it identifies the chip, shows only OMOS regions changing, verifies. Look for: no write
   outside OMOS regions; reboot comes up in the manager.
2. **Boot** each user bank and the TSOP/console flash; reset returns to the same bank. Look for: on OpenXenium, every bank boots first
   time (stale nibble, decision 34).
3. **Settings**: rename a bank, set a default, cold-boot (power off at the wall), check both survive; repeat once (slot alternation,
   decision 45). On the genuine Xenium-ICE this is the 0.0.9 bug (decision 35).
4. **Memory units**: write a bank from each of the 8 MB, 1 GB and 4 GB units (one formatted by a dashboard, one by another formatter,
   one with leftover slots). Look for: the unit is listed, the file's SHA-256 matches after writing (short reads, 0.0.4; 4 KiB clusters,
   0.0.6; leftover slots, 0.0.8).
5. **Diagnostic** on each board: board type and protection as expected (genuine: 0x1C0000-0x1DFFFF protected), flash unchanged.
6. **libprobe** once per new OXOS kernel: RESULT: PASSED.
7. **eepromhw** (`STEP=backup`, `edit`, `restore`, one run each): the chip equals the backup at the end.
8. **hddhw** on an expendable drive only (`STEP=a`, power cycle, `STEP=b`, cold boot, `STEP=verify`): the kernel unlocks the drive
   after the power cycle (L7, L14, L28).

---

## 6. Reproducible builds (5b)

**Finding.** A clean rebuild of v0.1.0 differs from the published files only in build timestamps:

| File | Differences | Source |
|---|---|---|
| `omos_flash_v0.1.0.xbe` | 8 bytes: XBE header time (0x114), PE header TimeDateStamp copy (0x148), certificate time (0x17c; certificate at 0x178), and the `.buildid` section's PE debug-directory TimeDateStamp (0xa1004) | `tools/cxbe/Xbe.cpp:42` `time(&CurrentTime)` → dwTimeDate (line 85) and the certificate (line 272); `dwPeTimeDate` (line 81) and the debug directory come from lld-link |
| the two images | boot banks identical; the manager region (raw deflate) differs as a whole; inflated, the manager disc image differs in 13 bytes: the same four XBE fields and the XDVDFS volume descriptor FILETIME (0x1001c) | the XBE fields as above; `tools/xodk/isonator.py:426` `int(time.time()) + 11644473600` |

`omos_pack`'s deflate is already deterministic. Nothing in the toolchain reads `SOURCE_DATE_EPOCH` today.

**Proposal.**
1. OMOS's build exports `SOURCE_DATE_EPOCH=$(git log -1 --format=%ct)` (overridable) for every title, image and the flash tool.
2. XODK (`make/toolchain.mk`, `LINKER := lld-link`): pass `/timestamp:$(SOURCE_DATE_EPOCH)` when it is set (or `/Brepro`), which
   fixes the PE header and the debug-directory stamp.
3. XODK `tools/cxbe/Xbe.cpp`: take `CurrentTime` from `SOURCE_DATE_EPOCH` when set.
4. XODK `tools/xodk/isonator.py`: take the volume time from `SOURCE_DATE_EPOCH` when set.
5. Items 2-4 are XODK changes: a branch on ChrisGPlugs/xodk and an upstream PR, then a new XODK pin for OMOS (recorded as a decision).
6. **Full-tier check** `test_reproducible.py`: build the images and the flash tool twice in two clean output folders (different paths,
   a minute apart) and compare SHA-256s; then, for a release, compare with the published `.sha256` files. Fails on any difference and
   names the first differing offset.

v0.1.0 itself cannot be made to match without a rebuild at its original time; the check applies from the next release.

---

## 7. Time per tier, before and after

Before, there are no tiers; the closest equivalents:

| | Before | After (estimate) |
|---|---|---|
| fast (every commit) | `make -C tests/host`: 272 s | ~35-45 s (29 s compile cold, less incremental; ~3 s of cases; ~10 s sampled power cuts) |
| standard (every merge) | "the standard suites": host + m1 + m2 ×3 + m3 + driver + genuine + flash ×3 + eeprom + hdd + cut ≈ 8 350 s (2 h 19 min), with 1 560 s of repeats | ≈ 2 800 s (~46 min): fast exhaustive 265, boot 740, driver 40, manager 145, settings 210, media 140, power cut 210, flash tool core 980, eeprom 150, hdd 36, kernel contract 8, diag 46 |
| full (release) | everything above + freeze + boot time ≈ 8 500 s (2 h 22 min), flash_legacy failing 2 cases | ≈ 6 500 s (~1 h 48 min) plus the reproducibility check (two builds, to be measured, estimated 5 min), with every profile covered evenly and no known failures |
| hardware | by hand, no written list | by hand, the §5.5 checklist |

Per-case averages behind the estimates: flash tool 35 s/case (legacy failures ~60 s), cut 26 s/point, m2/m3 cases 9-29 s, m1 boots
30 s each, genuine 23 s/case.

---

## 8. Files that would change (phase 2, only after approval)

**Deleted:**
- `tools/omos_m1_test.py` (after its cases move to test_boot.py / test_harness.py)
- `tests/titles/m1_test/` (superseded by xenium_driver_test)
- the `host` cases of m2/m3 and the `m1` case of m2 (go with the split)

**Merged (split by feature, then deleted):**
- `tools/omos_m2_test.py` → test_boot, test_manager, test_settings, test_media
- `tools/omos_m3_test.py` → test_boot, test_manager, test_settings, test_media
- `tools/omos_genuine_test.py` → test_settings, test_manager, test_diag
- `tools/omos_xemu.py`, `omos_pad.py`, `omos_media.py`, `omos_test_images.py` → `tools/tests/xemu/harness.py`
- `tests/host/test_main.cpp` cases → test_xenium.cpp, test_settings.cpp, test_aladdin.cpp (new), test_install.cpp (new)

**Renamed (moved to `tools/tests/xemu/`):**
- `omos_flash_test.py` → `test_flash_tool.py`
- `omos_cut_test.py` → `test_power_cut.py`
- `omos_eeprom_test.py` → `test_eeprom_backup.py` (+ eepromtest case)
- `omos_hdd_test.py` → `test_hdd_security.py`
- `omos_driver_test.py` → `test_xenium_driver.py`
- `omos_freeze_test.py` → `test_harness.py`
- `omos_boot_time.py` → `tools/bench/omos_boot_time.py` or a full-tier check (§9)
- `tests/titles/eepromhw`, `tests/titles/hddhw` → `tests/hardware/`

**New:** top-level `Makefile` (four targets), `tests/host/check_fatx_names.py`, `tests/host/test_aladdin.cpp`,
`tests/host/test_install.cpp`, `tools/tests/xemu/test_boot.py`, `test_manager.py`, `test_settings.py`, `test_media.py`,
`test_kernel_contract.py`, `test_diag.py`, `test_reproducible.py`, `harness.py`; a rewritten `docs/testing.md`.

**References to update:** README.md (test list, line 55 area), docs/testing.md, docs/decisions.md (new entry; old entries keep their
history), docs/libraries_plan.md, docs/libraries_decisions.md, docs/licensing/public_release_checklist.md,
docs/licensing/inventory.csv and inventory.md, `src/facts/facts.hpp` and `apps/manager/main.cpp` (comments naming omos_m2_test),
`tests/titles/hddtest` and `xenium_driver_test` (Makefile/comments naming their driver scripts), `tests/host/test_eeprom.cpp` and the
eeprom sources (comments naming libprobe: unchanged, the title stays).

Counts: xemu suite and helper files in `tools/` 15 → 14 in `tools/tests/xemu/` (+ 3 product tools unchanged); host files 15 → 18;
test titles 7 → 4 (+ 2 in `tests/hardware/`).

---

## 9. Questions for the owner

1. **boot_time**: a bench tool outside the tiers, or a full-tier check? If a check, what ceiling (today: median cold boot 1.41 s,
   READY 7.66 s in xemu)?
2. **Flash-tool start images**: build them from the tree with a test version number (so `update`/`downgrade` have an older version to
   start from), or rebuild v0.1.0 from its tag in a worktree once builds are reproducible? The first is simpler and works in a fresh clone.
3. **Reproducible builds**: OK to make the XODK change (lld-link `/timestamp`, cxbe, isonator) on a ChrisGPlugs/xodk branch, open an
   upstream PR, and move OMOS's XODK pin?
4. **512 KiB / 1 MiB layout cases** (decision 58): keep them in test_boot on the xemu profile only, as now, until that milestone?
5. **Standard budget**: is ~46 min per merge acceptable, or should the flash-tool core cases run on two profiles (xemu, legacy) in
   standard and all four only in full (saves ~8 min)?
