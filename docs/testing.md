<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Testing

OMOS is tested in four tiers. The host tests are in `tests/host/`, the xemu suites in `tools/tests/xemu/` (one script per feature, sharing
`harness.py`), and the hardware tests are a checklist run by hand. The xemu suites run on OMOS's port to Team Resurgent's ResEmu-X
(ChrisGPlugs/xemu, branch `omos/resemu`, 518cc2dbe7 or later (decision 64), in `xemu-resemu/` beside `omos/`), which models the Xenium (three board profiles) and the 1 MB
Aladdin. There a reset from the host is a power cycle and a changed flash is written back to its file, so the harness resets the console
through the SMC and gives each run its own copy of the start image. The old setup, branch `omos/dev` in `xemu-xenium/`, still works, except for `test_bank_power_cut` on the Aladdin:
`OMOS_XEMU=../xemu-xenium/build/qemu-system-i386 make test-full` (decision 61). Each script lists its cases at the top (`--help`), and
`--list` prints which profiles each case runs on in each tier. Decision 59 records how the tests reached this layout (the test audit,
[testing_audit.md](testing_audit.md)).

## Tiers

| Tier | Command | When | Time | What runs |
|---|---|---|---|---|
| fast | `make test-fast` | every commit | under 1 min | the host tests with the power cuts sampled, the memory-unit test, the three host checks |
| standard | `make test-standard` | before a merge to `dev` | about 1 h | the host tests with every power cut, then each xemu suite once on its standard profiles |
| full | `make test-full` | before each release, with nothing else running | about 3 h 30 min | the host tests, every xemu case on every profile it applies to, every power-cut point, 10 cold boots, the harness checks, the boot time, two clean builds compared byte for byte |
| hardware | `make test-hardware` (prints the checklist) | before each release, and on a new board or kernel | by hand | [the checklist below](#hardware-checklist), on each chip |

**The rule** (decision 67): fast on every commit, standard before a merge, full **alone** before a release. Do not run the tiers back to back: the
full tier runs every case of the standard tier on at least the same profiles, so a release candidate goes from the fast tier straight to the full one.

Each tier writes `out/tests/<tier>_<time>/`: one folder and log per suite and `summary.txt` (each suite's result and time, then
`RESULT: PASSED` or `FAILED`). `tools/tests/run_tier.py <tier> --only boot,manager` runs some suites of a tier; `--no-build` uses
what is built. A failed suite does not stop the tier; a failed build does.

The standard and full tiers build everything once (`harness.py build`: the manager, OXOS's FLASHBOOT kernels for both chips, with and without the serial log,
the stock serial kernel, the coloured bank images, the flash tool, the diagnostic and the driver test title), then run each suite with
`--no-build`.

### Running one suite

```
python3 tools/tests/xemu/test_boot.py --tier standard               # build, then the standard profiles
python3 tools/tests/xemu/test_boot.py --only boot_tsop --profiles aladdin1mb --no-build
python3 tools/tests/xemu/test_power_cut.py --points 2               # two cut points a scenario
make -C tests/host run ARGS=Envelope                                 # host tests whose names contain Envelope
```

Every suite takes `--tier standard|full` (default full), `--profiles`, `--only`, `--out`, `--no-build`, `--window` and `--list`, and
writes `DIR/<profile>/<case>/` (serial.log, xemu.log, screenshots, state.json) and `DIR/summary.txt`.

## Layout

```
tests/host/                    host tests (C++23, no framework): test_xenium, test_aladdin, test_settings, test_settings_backup, test_bank_change,
                               test_records, test_bankplan, test_install, test_eeprom, test_eeprom_service, test_hdd, test_report, test_network, test_memory_units (XODK's
                               memory-unit reader on a fake unit); check_settings_format.py, check_manifest_regions.py, check_logo_shapes.py,
                               check_fatx_names.py
tools/tests/xemu/harness.py    the shared part: paths, builds, profiles, boot() (each run in its own xemu process), the suite runner,
                               the xemu runner and virtual pad, FATX media, the coloured bank images
tools/tests/xemu/test_*.py     boot, manager, settings, media, network (with net_peer.py), bank_sizes, power_cut, bank_power_cut, flash_tool, xenium_driver, eeprom_backup, hdd_security,
                               kernel_contract, diag, harness, boot_time, reproducible
tools/tests/run_tier.py        the tiers (the top-level Makefile's test-* targets)
tests/titles/                  test titles the suites run: xenium_driver_test, libprobe, eepromtest, hddtest
tests/hardware/                titles for real hardware, built and run by hand only: eepromhw, hddhw
```

The host memory-unit test builds XODK's memory-unit code from the XODK checkout beside `omos/` (`XODK_SRC`), at the tag OMOS builds with (v0.1.15).

## Profiles

A profile is the board a case runs on: `xemu`, `genuine-ice` and `openxenium-legacy` are modchip-xenium's board models (the measured
genuine Xenium ICE, with 0x1C0000-0x1DFFFF protected; the measured OpenXenium-style board, which drops the first port access after most
flash reads), and `aladdin1mb` is the modchip-aladdin device. `harness.profile_env()` sets `OMOS_XENIUM_PROFILE` for each run.

| Suite | standard | full |
|---|---|---|
| test_boot | the boot cases on the boards they apply to (256 KiB banks on the three Xenium profiles, the user bank on the Aladdin; TSOP, restart and auto-boot on all four); error screens on xemu and aladdin1mb; the disk cases on xemu; 3 cold boots on xemu and openxenium-legacy | every case on every profile it applies to; 10 cold boots on each Xenium profile. boot_512, boot_1m and disk_control stay on xemu: test_bank_sizes boots such banks on all three |
| test_manager | xemu and aladdin1mb (the Aladdin-only cases on the Aladdin); erase_refused on genuine-ice | list, erase and guard on all four; copy_verify on each Xenium profile |
| test_settings | genuine-ice (settings, save_refused, foreign, foreign_change, newer_keep, newer_reset, newer_backup, upgrade_010), openxenium-legacy (rename_default, bad_settings, newer_damaged), aladdin1mb (settings_reset, bad_settings, newer_keep, newer_reset, upgrade_010) | the Xenium manager cases and newer_backup on each Xenium profile, bad_settings, newer_keep, newer_reset and upgrade_010 on all four |
| test_media | xemu (write_hdd, write_mu, stick_fat32, stick_exfat, stick_pulled), aladdin1mb (all but stick_pulled) | write_hdd, write_mu, stick_fat32 and stick_exfat on all four; the memory-unit layout cases and the other stick cases on xemu and aladdin1mb |
| test_bank_sizes | add_free and add_remove on the three Xenium profiles; add_move, split and reuse_unrecorded on genuine-ice; the others on xemu | every case on the three Xenium profiles |
| test_power_cut | genuine-ice, 4 cut points a scenario | genuine-ice every point (23 a scenario); openxenium-legacy 4 a scenario |
| test_bank_power_cut | write_auto on all four, 2 cut points; move (6 cuts, one a step), layout_join and layout_split (4 cuts each) on genuine-ice | write_auto on all four, 4 cut points; move (12 cuts), layout_join and layout_split on the three Xenium profiles |
| test_flash_tool | the 7 core cases (fresh, update, same, wrong_chip, settings, write_fail, backup_keep) on every profile they apply to | all 19 cases (the Xenium-only ones on the three Xenium profiles) |
| test_xenium_driver | the three Xenium profiles | same |
| test_eeprom_backup | genuine-ice; the library title (no modchip) | same |
| test_hdd_security | one run (its own xemu, no OMOS image) | same |
| test_kernel_contract | libprobe (no modchip) | same |
| test_diag | genuine-ice, openxenium-legacy | same |
| test_harness | none | xemu |
| test_boot_time | none | xemu, 5 cold boots: median cold boot at most 5 s, READY at most 25 s (2026-12-22: 1.41 s and 7.66 s) |
| test_reproducible | none | host only: two clean builds, every file's SHA-256 the same, the XBE times holding SOURCE_DATE_EPOCH |

`test_boot_time.py --bench OUT LABEL=BOOT_BANK ...` times boot banks against each other and judges nothing.

## Power-cut sampling

The host tests cut the power at every write of the settings code (`EnvelopeSaveSurvivesAPowerCutAtEveryWrite` and the three backup
tests) and of a bank's write and erase (the four `Bank…SurvivesAPowerCutAtEveryWrite` tests, on images that program few bytes): most of
the host run. The fast tier keeps all eight tests but runs them at a subset of the cut points (`--sampled`, `tests/host/test.hpp`): the
first 32 and last 32 writes, and every 17th between. 17 is coprime with the 4 cycles of a program and the 6 of an erase, so every phase of
each flash command is still cut somewhere; a stride of 16 would only ever cut the same phase. The standard and full tiers cut at every
write, with one exception: the bank plans (`test_bankplan.cpp`, decision 68). Their move test cuts at every write there too, the replace, join,
split and removal tests at every fifth, which is coprime with 4 and 6. `tests/host/run_shares.py` runs each host test in its own process, up to
eight at a time.

In xemu, `test_power_cut` cuts settings saves and `test_bank_power_cut` cuts the real manager while it writes the
auto-boot bank, moves an image, and joins or splits banks. The Aladdin's cuts need modchip-aladdin's `cut-after-writes` (decision 64).

## Start images

Every flash image a suite boots is built from the current tree by `omos_pack.py`; no image is stored. The flash tool's cases that start
from an older OMOS use the same build with the packer stamping a lower version (`--omos-version 0.0.8`; the downgrade offers 0.0.6).
Until 2026-12-22 they started from a stored 0.0.7 image, which a fresh clone did not have, and whose 2BL predates the primed bank
selection of 0.0.12, so `update` and `write_fail` failed on `openxenium-legacy`. The coloured OXOS images the banks hold are built into
`build/test_images/` (`harness.py images`).

## Layouts written by the tests

`test_boot`'s `boot_512` and `boot_1m`, `test_manager`'s `list` and `test_bank_sizes`' `list_layouts` start from layouts `omos_pack.py --layout`
wrote. `test_bank_sizes` makes such banks with the manager itself and boots them (decision 68).

The coloured 512 KiB images are one OXOS image in the upper half, which the console starts from, and another, in the opposite colour, in the
lower half: a mix-up of the halves shows in the splash or in the byte comparison. They are not native 512 KiB BIOSes. The 1 MiB image is OXOS's own.

## When xemu freezes

xemu sometimes stops outright. The xemu runner diagnoses every run that stopped responding: when QMP no longer answers, xemu itself
froze, and the suite runs that case once more and says so in its summary (`reruns: 1 (… xemu froze, QMP silent)`); a case that freezes
twice fails. A guest that hangs while QMP answers is OMOS's or the kernel's failure and never runs again. `test_harness.py` checks both
diagnoses on real runs. The power-cut, HDD security and kernel contract suites manage their own runs and are not run again.

### One xemu at a time

The tiers run their suites one after another, so only one suite's xemu runs at once. Keep it that way: a tier result counts only from such
a run. A script that runs suites side by side (to compare two xemu builds, say) must run each failed case again alone before the failure
counts, and must not let two runs build the same title at once.

### The network in xemu

The serial kernel takes IRQ 4 for COM1, which in xemu is the network card's too, and the network stalls. `test_network` therefore boots the FLASHBOOT
kernel without a serial log (`harness.py` QUIET_FLASHBOOT) and is judged by the network's answers, the flash afterwards, guest memory and the
screen. Its cases use either xemu's NAT with one forwarded port, or `net_peer.py`, which plays the whole other end of the cable (DHCP, DNS and a
time server) on this PC. No test needs the internet; but any other suite's console has xemu's network off, so it never gets an address.

### Known one-off failures

| Case | Seen | xemus at once | Cause |
|---|---|---|---|
| `test_settings` settings, genuine-ice ("guest hung") | 2026-12-21 (twice) and 2026-12-22 | 1 | The runner, not a hang, in the two runs whose logs survive: it took a screenshot while the machine was in reset, could not read its memory and stopped the run. Fixed in `0d6dd54`. The first run's log was overwritten by its rerun; its report looked the same. |
| `test_eeprom_backup` store | 2026-12-21, once | 1 | Unknown. xemu itself froze (QMP silent) after "store OK"; the case passed when run again, which overwrote the log. |
| `test_power_cut` to_b, cut 1626 | 2026-12-23, three times in one side-by-side run of both xemu builds | 5 | Not proven; load is plausible. Once xemu froze (old build, genuine-ice), twice a button press never reached the manager, so the next save was not tried (old build, openxenium-legacy; ResEmu-X build, genuine-ice). The settings themselves were intact in both. Afterwards 40 of 40 runs passed, four at once: 10 for each pairing of the old and new harness with the old and new xemu build. |
| `test_power_cut` to_b, cut 2169, openxenium-legacy; `test_settings` foreign, genuine-ice | 2026-12-24, once each | 1 | xemu froze: the deadlock below. Fixed in the harness. |
| `test_bank_power_cut` copy_auto (a case until decision 68), xemu | 2026-12-24, once | 1 | DOWN counted twice, so ERASE was picked instead of COPY. Real controllers were being swapped on the PC in those seconds; that is very likely the cause. |
| `test_flash_tool` fresh, openxenium-legacy | 2026-12-24, once | 1 | One A press had no effect. No controller was connected near it. Not known. state.json now records each press's time. |
| `test_bank_sizes` copy_place, xemu | 2026-12-25, once, in the full tier alone | 1 | Not proven. The first START had no effect: the tools menu did not open in 15 s, with the manager running and its list on the screen, so nothing was copied. No controller was connected. The case passed on the other two boards in the same tier and then 10 of 10 times alone. The `tool:` step did not record its presses, so whether START was sent late cannot be told; it records them now. |

**The lost presses (found 2026-12-26, decision 71).** xemu works through all waiting input events and then reads the pad once a turn of its
window loop, and XODK keeps only the pad's newest report, so a 0.15 s press and its release within one slow turn leave no trace. That fits the
four above whose press had no effect; their logs cannot prove it, because no title said which presses it took. OMOS's titles do now (`PAD: A`
on COM1), and the harness holds the button until it reads that, or fails the run as `LOST PRESS: A`. `state.json` records each press as
[button, seconds since xemu started, seconds until the title took it]. Checked 2026-12-26 by holding xemu still for 0.4 s around each
press: of 20 presses of 0.15 s none arrived, of 20 held until taken all did.

**The manager stuck after a reset (found 2026-12-26, decision 73).** In the full tier `test_settings` newer_backup (genuine-ice) hung after its
reset: the manager had read its settings and never drew its screen. xemu's reset of the GPU clears the other engines' pending interrupts but not
the 3D engine's, so a reset while one was pending left it waiting for the next title. XODK switches the GPU's interrupt on just before its
handler accepts any, and the processor then sometimes never gets past the repeating interrupt. Forced on purpose, 3 of 37 resets hung with the
OXOS v0.6.11 boot kernel and 4 of 74 with the v0.6.10 one, so it is not the new kernel's. The harness now resets only while no such interrupt is
pending (`pause_between_gpu_interrupts`): 160 of 160 resets then started. A console's reset is a reset of the whole GPU, so this is not
expected there; it was not measured on one.

**A crash code read from the wrong kernel (2026-12-26).** `test_boot` disk_control starts the stock kernel, but its crash code was looked up in the
OMOS boot kernel's map, and there lay log text ("s", a new line, "ha"). It uses the stock kernel's map now.

**The hard disk security test without its title (2026-12-26).** `test_hdd_security` failed in the standard tier (8 of 12 checks): the tier never
built its title, and had passed on a disc image left from an earlier build. The tier builds it now (`hdd_title`).

**The deadlock (found 2026-12-24).** The harness reads the screen with QMP's `pmemsave`, which holds xemu's global lock and waits for the GPU
thread to copy the picture back. If that thread is still working through its queue and wants the same lock (`pgraph.c`,
`NV097_NO_OPERATION`), both wait for ever. Pausing the guest does not stop that thread. The code is ResEmu-X's own, unchanged by OMOS. It needs
no power cut, so it is not a race with the power-cut shutdown. Every freeze above with a surviving log, cut 1626's included, stopped at
such a read. Without a pause for the GPU thread xemu froze after 163 and 464 reads; with 0.1 s (`GPU_DRAIN`) it did not in 2,387.

**Keep real controllers unplugged, and do not swap them, while a tier runs.**

If one of these comes back in a run with one xemu, it is not load: keep its folder before running it again, and investigate.

### The move to ResEmu-X (2026-12-23)

| Harness | xemu build | Full tier | Failures |
|---|---|---|---|
| before `be99705` | old (`omos/dev`) | 16 of 16 steps | none |
| before `be99705` | ResEmu-X (`omos/resemu`) | 13 of 15 steps | 9 cases: restart (4) and boot_tsop (3), as a host reset is a power cycle there; rename_default (2), as a changed flash was written back to a shared start image. `be99705` fixes both. |
| `be99705` | both, side by side | 35 of 42 suite runs | cut 1626 (3 runs, above); eeprom_backup library (2) and hdd_security (2), mistakes of the comparison script, which passed when run again. |
| `be99705`, at `68fca8e` | ResEmu-X, alone (2026-12-24) | 16 of 16 steps, 109.6 min | none, and no reruns; cut 1626 passed on both boards |

## PROTECTED tests

A PROTECTED test is the regression test for a bug found on real hardware (or a real regression found otherwise). **A PROTECTED test is
never removed or weakened without a decision entry in [decisions.md](decisions.md) that names where its coverage goes.** A new hardware
bug gets a regression test in the lowest tier that can reproduce it, marked PROTECTED here with its build or decision.

| Bug | From | PROTECTED tests | Tier |
|---|---|---|---|
| Memory-unit short reads (the unit returned fewer bytes than asked) | build 0.0.4 | host `test_memory_units`: MemoryUnitShortReadsAreSentAgainAndTheFileComesWhole, MemoryUnitThatAlwaysComesUpShortFailsTheReadWithAReason, MemoryUnitShortSectorReadLeavesTheCallersBufferAlone | fast |
| FATX names over 42 characters | 0.0.13 (withdrawn) | host `check_fatx_names.py` | fast |
| 4 KiB-cluster units counted wrongly | 0.0.6 | `test_media` write_mu | standard |
| Another formatter's layout not found | 0.0.5, 0.0.7 | `test_media` mu_other_layout | standard |
| A PC-formatted stick is never written to (a rule, no bug) | decision 75 | `test_media` stick_*, `test_flash_tool` stick | standard |
| A damaged PC-formatted stick: no endless read, none outside the stick, no shorter file (a rule, no bug) | decision 75 | `check_pc_volumes.py` | fast (sampled), standard |
| Nothing listens while the web server is off (a rule, no bug) | decision 75 | `test_network` web_off | standard |
| No request of another web site, malformed or refused one changes the flash (a rule, no bug) | decision 75 | host OtherSitesPagesAreRefused; `test_network` origin, refuse, in_use: the whole flash compared | fast, standard |
| The state a browser gets holds no EEPROM, serial number, MAC address or key (a rule, no bug) | decision 75 | `test_network` page: exactly the known fields | standard |
| An upload that is cut off writes nothing (a rule, no bug) | decision 75 | `test_network` cut | standard |
| A power cut during a write that a browser started leaves no bank that boots half-written (a rule, no bug) | decisions 62 and 75 | `test_network` power_cut | standard |
| OMOS never waits for the network (a rule, no bug) | decision 75 | `test_network` no_dhcp; `test_boot` disk_hung | standard |
| Leftover slots | 0.0.8 | `test_media` mu_leftover | standard |
| Garbled folder names | 0.0.4 | `test_media` mu_damaged | standard |
| Genuine Xenium settings not saving (top-boot sector map) | 0.0.9, decision 35 | host TakesTheSectorLayoutFromCfiTopBootReversed, XeniumTakesTheKnownMapWhateverTheBootFlag, XeniumAcceptsTheDescriptorsInEitherOrder, XeniumRefusesContradictoryOrMissingGeometry; `test_xenium_driver` (genuine-ice); `test_settings` settings | fast, standard |
| Legacy OpenXenium stale-nibble bank selection | decision 34, fixed in 0.0.12 | host XeniumDetectsEachProfileAndItsFirstRead, XeniumSimulatorBitesUnprimedAccess, XeniumSelectsEveryBankWithReadback, XeniumLostBankWriteIsReportedAndStopsTheOperation, XeniumRestoresOnceMoreThenStops, XeniumReadsTheWholeFlashInEveryProfile; `test_xenium_driver`, `test_boot`, `test_settings`, `test_flash_tool` and `test_diag` on openxenium-legacy | fast, standard |
| Genuine protection map (0x1C0000-0x1DFFFF) | decision 36 | host XeniumReportsTheMeasuredProtection, XeniumTreatsOddProtectionAsUnknown, XeniumKeepsTheRecoveryAreaAndUnqualifiedSettings; `test_xenium_driver` and `test_diag` on genuine-ice | fast, standard |
| Settings slot alternation across a cold boot | 0.0.14, decision 45 | host EnvelopeLoadTakesTheNewestGoodCopyAndWritesNothing, EnvelopeKeepsEveryRule; `test_settings` settings, rename_default, settings_reset | fast, standard |
| Power cut during a settings save | decision 42 | host EnvelopeSaveSurvivesAPowerCutAtEveryWrite and the three Backup…SurvivesAPowerCutAtEveryWrite tests; `test_power_cut` to_a, to_b | fast (sampled), standard |
| A half-written auto-boot bank booted by itself after a power cut (0.1.0, found by review, reproduced in xemu) | decision 62, fixed in 0.1.1 | host BankWriteSurvivesAPowerCutAtEveryWriteXenium / Aladdin, BankEraseSurvivesAPowerCutAtEveryWriteXenium / Aladdin; `test_bank_power_cut` write_auto (copy_auto until decision 68, which says where its cover went) | fast (sampled), standard |
| No image is lost or left half-written and unmarked by a move or a change of bank sizes (found in design, before any release) | decision 68 | host MoveSurvivesAPowerCut…, and the replace, join, split and removal tests in test_bankplan; `test_bank_power_cut` move, layout_join, layout_split | fast (sampled), standard |
| A reset leaves only TSOP and erases nothing; missing settings leave found banks; old data is never erased unsaid | decision 65 | host ResetLeavesOnlyTsop…, PlanTextNamesWhatItTouches; `test_settings` newer_reset; `test_bank_sizes` reuse_unrecorded, found_banks | fast, standard |
| Settings from a newer OMOS were overwritten (0.1.0, found by review) | decision 63, fixed in 0.1.1 | host NewerSettingsAreNeverOverwritten, NewerSettingsResetSurvivesAPowerCut; `test_settings` newer_keep, newer_reset | fast, standard |
| A reset must keep a readable EEPROM backup | decisions 48 and 63 | host NewerSettingsResetSurvivesAPowerCut; `test_settings` newer_backup | fast, standard |
| An upgrade must keep 0.1.0's banks, names and auto-boot | decision 63 | host SettingsOf010KeepEveryBank; `test_settings` upgrade_010 (0.1.0's bytes, tests/host/settings_010.hpp) | fast, standard |
| HDD lock must survive a power cycle | L7, L14, L28 | host hdd_operation_b_and_power_cycle, hdd_pending_check; `test_hdd_security` lock_unlock; hardware checklist 8 | fast, standard, hardware |
| HDD serial with leading spaces; word 128's extra bits | L13 | host hdd_parse_identify, hdd_password, hdd_pending_check | fast |
| The manager hung on a disk whose reads hang | 5e09241 | `test_boot` disk_hung (and disk_control, which proves the throttle really hangs reads) | standard |
| A disc in the tray must never start in place of OMOS (OXOS v0.6.11 starts discs by default) | decision 70 | `test_boot` disc_in_tray, at power-on and over a reset (and disc_control, which proves the disc does start under the stock kernel) | standard |
| The driver took stale data for a program | decision 31 | host XeniumDoesNotTakeStaleDataForAProgram, XeniumStopsWhenTheFlashDoesNotReturnToItsData | fast |

## Hardware checklist

Hardware tests are run by hand, never by a script; flash work counts as done only after it ran on a console. For each chip (OpenXenium,
genuine Xenium-ICE, Aladdin 1 MB), with the release images:

1. **Flash** with the flash tool from a disk: it identifies the chip, shows only OMOS's regions changing, verifies. Look for: no write
   outside OMOS's regions; the restart comes up in the manager.
2. **Boot** each user bank and the TSOP (console flash) row; a reset returns to the same bank. Look for: on the OpenXenium, every bank
   boots the first time (stale nibble, decision 34).
   **Not tested on any console yet: booting the TSOP** (as of 2026-12-27; no test console is set up for it). It is covered in xemu only
   (`test_boot` boot_tsop); release notes must say so until it has run on hardware.
3. **Settings**: rename a bank, set a default, cold-boot (power off at the wall), check both survived; repeat once (slot alternation,
   decision 45). On the genuine Xenium-ICE this is the 0.0.9 bug (decision 35).
4. **Memory units**: write a bank from each of the 8 MB, 1 GB and 4 GB units (one formatted by a dashboard, one by another formatter,
   one with leftover slots). Look for: the unit is listed, the bank's SHA-256 matches the file after writing (short reads, 0.0.4; 4 KiB
   clusters, 0.0.6; leftover slots, 0.0.8).
5. **Diagnostic** on each Xenium: board type and protection as expected (genuine: 0x1C0000-0x1DFFFF protected), the flash unchanged.
6. **libprobe** once per new OXOS kernel: RESULT: PASSED.
7. **eepromhw** (`tests/hardware/eepromhw`, `STEP=backup`, `edit`, `restore`, one run each): the chip equals the backup at the end.
8. **hddhw** on an expendable drive only (`tests/hardware/hddhw`, `STEP=a`, power cycle, `STEP=b`, cold boot, `STEP=verify`): the
   kernel unlocks the drive after the power cycle (L7, L14, L28).
9. **Bank sizes** (OpenXenium and genuine Xenium-ICE; decision 68), with GPL images only, after a full backup of the flash:
   a. Add a 512 KiB image with a pair of banks free. The other banks are unchanged (VERIFY). Boot it, then power off and on.
      **Then read the whole bank back and compare it with the file.** The image is OXOS's 256 KiB BIOS with a different, marked lower half, so
      only the read-back proves that the lower half is there. *It is not a native 512 KiB BIOS*: it starts from its upper half alone.
   b. Fill the banks so that 3 and 6 are free, with auto-boot on the image in 4. Add the 512 KiB image: the plan says the image moves to 6. NO:
      nothing changed. YES: it moved, verifies, and auto-boots after a power-off at the wall.
   c. Add a 1 MiB image over used banks. Answer NO once: nothing changed. Then YES: the plan names the right images. Boot it.
   d. Set the 1 MiB bank as auto-boot, power off at the wall, and check that it starts.
   e. Add a 256 KiB image and remove the 1 MiB one. The other three banks are empty, and auto-boot is off.
   f. Pull the power while an image is being moved, then again while a 1 MiB image is being written. The manager starts, the moved image is there
      and boots, and unfinished banks say NOT FINISHED. Add the file again and boot it.
   g. Note how long a move and the 512 KiB and 1 MiB writes take, for the README.
   h. Genuine only: the diagnostic reports 0x1C0000-0x1DFFFF protected and every other sector not (decision 36).

10. **Network, restart and power off**: [`network.md`](network.md) section 9. **PC-formatted sticks**: [`usb_sticks.md`](usb_sticks.md).

The diagnostic (steps 5 and 9h) is not part of a numbered build: use the last one built (`omos_diag_v0.1.2.xbe`), and build a new one only
when `apps/diag` or the chip code it reports with changes.

   Step f is worth doing on a chip that can be reflashed externally.

## Coverage map

Where each behaviour is tested. Decision 59 lists where each test of the old layout went.

| Behaviour | Host (fast) | xemu |
|---|---|---|
| Chip detection, sector layouts, guards | test_xenium, test_aladdin | test_xenium_driver; test_manager guard |
| Bank selection, boot, restart, TSOP, auto-boot | test_xenium (bank selection) | test_boot |
| FLASHBOOT error screens (no manager, bad header, damaged manager, the other chip's kernel) | | test_boot |
| Banks list, copy, verify, erase, refusals | test_xenium, test_aladdin | test_manager |
| Settings format, envelope, slots, damage, a newer format | test_settings, test_bank_change, check_settings_format.py | test_settings |
| Power cuts during saves | test_settings, test_settings_backup | test_power_cut |
| Power cuts while a bank is written or erased | test_bank_change | test_bank_power_cut write_auto |
| The network: the web server, the page's requests, the clock | test_network (SNTP, HTTP, other sites) | test_network |
| A 1 MiB image sent from a browser, and the memory left while it is held | | test_network send_1m |
| The network's settings, restart and power off | test_network (record version 2) | test_manager net_menu, restart, power_cycle, power_off |
| Bank sizes: where an image goes, moves, removals, the question's text | test_bankplan | test_bank_sizes |
| Power cuts in a move, a join and a split | test_bankplan | test_bank_power_cut move, layout_join, layout_split |
| Writing a bank from a disk or memory unit | test_memory_units (short reads) | test_media |
| An exFAT hard disk: a bank written from it, an EEPROM copy written to it, the disk whole afterwards | | test_media write_exfat_hdd, test_eeprom_backup to_exfat |
| Writing a bank from a PC-formatted stick | check_pc_volumes.py (every format, damaged sticks) | test_media stick_*, test_flash_tool stick |
| The flash tool's install, manifest and refusals | test_install, check_manifest_regions.py, check_fatx_names.py | test_flash_tool |
| EEPROM library and backup | test_eeprom, test_eeprom_service, test_settings_backup | test_eeprom_backup |
| HDD security library | test_hdd | test_hdd_security |
| The manager's console report | test_report | test_manager list |
| Kernel services the libraries use | | test_kernel_contract |
| The read-only diagnostic | | test_diag |
| The harness's freeze diagnosis; presses taken, and a lost one reported | | test_harness |
| The progress bars keep moving | test_install, test_bank_change (ABankWriteKeepsItsProgressMoving) | test_flash_tool, test_manager copy_verify |
| Boot time | | test_boot_time |
| Reproducible builds | | test_reproducible |
