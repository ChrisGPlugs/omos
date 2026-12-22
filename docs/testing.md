<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Testing notes

The xemu suites are in `tools/` (`omos_*_test.py`) and the host tests in `tests/host/` (`make -C tests/host`). They run on the
xemu-xenium fork (ChrisGPlugs/xemu). Each suite's cases are listed at the top of its script. This file records what a suite needs that
the repository does not hold, and the issues known as of the pre-public gate (2026-12-21,
[public_release_checklist.md](licensing/public_release_checklist.md), item 7).

## Baseline (2026-12-21)
Every suite passes except flash_legacy, at 17/19 (the known issue below). That holds both in a fresh clone of `omos/licensing` and in
the working repository.

## Start images not in the repository
The flash suites (`tools/omos_flash_test.py`, with any `OMOS_XENIUM_PROFILE`) start every case from images built by earlier OMOS
versions:
- `out/flash/omos_xenium_2mb_v0.0.7.bin`
- `out/flash/omos_aladdin_1mb_v0.0.7.bin`

`out/` is ignored, so a fresh clone does not have them, and the suite stops at its first case with FileNotFoundError. These images are
not published. Until the test audit (below), the suite runs only where those images were built.

## Layouts written by the tests
The m2 cases `list`, `boot_512` and `boot_1m` boot Xenium banks of 512 KiB (slot 8) and 1 MiB (slot 9). The test builds their start
images with `omos_pack.py --settings --layout …`, writing a layout into the settings that the console cannot make: in 0.1.0 the manager
only reads the layout, and every bank a user can write is 256 KiB (decision 58). These cases cover the driver and the manager's handling
of those layouts, not a feature available on hardware. The `write_hdd` cases (m2 and m3) check the refusal of a 512 KiB file for a
256 KiB bank.

## Known issue: flash_legacy `update` and `write_fail`
Under `OMOS_XENIUM_PROFILE=openxenium-legacy`, these two cases fail. They start from the 0.0.7 image, whose FLASHBOOT 2BL predates the
bank-selection fix of 0.0.12 (primed bank selection, OXOS `b27a198`). The profile deliberately reproduces the legacy OpenXenium's dropped
first port write, so the old 2BL fails ("80 No Xenium Found", an empty serial log) before the flash tool runs. The `settings` case
passes because it puts a stock OXOS in the boot bank.

This is a stale test setup, not a driver problem: the current driver and 2BL passed on real OpenXenium hardware with 0.0.12.

## Test audit (to do)
- Build the start images from the current tree, instead of reading old builds from `out/flash`. That fixes the fresh-clone gap and the
  flash_legacy known issue (start `update` and `write_fail` from a primed image).
- Investigate the one-off freezes seen in the fresh-clone run of 2026-12-21 and the 0.1.0 run of 2026-12-22:
  - eeprom `store`: xemu froze (QMP stopped answering) after "eeprom backup: store OK";
  - genuine `settings`: the guest hung after the reset (eip stuck at `fffffecc`); it hung the same way in the 0.1.0 run (eip
    `fffffebd`), so it recurs;
  - flash_genuine `downgrade`: the tool offered 0.0.6, but the downgrade warning step timed out after 180 s;
  - flash_legacy `backup_residual` (0.1.0 run, 2026-12-22): xemu froze (QMP stopped answering) after the tool's checks.

  Each passed when run again on its own.
