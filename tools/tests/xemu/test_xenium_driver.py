#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The Xenium driver's guest test (OMOS's Xenium spec v0.1, 4.4) in xemu-xenium: tests/titles/xenium_driver_test runs as the flash title
under OXOS's FLASHBOOT serial kernel, once per modchip-xenium profile, and prints its checks on COM1. (Was omos_driver_test.py, 2026-12-22;
docs/testing.md.)

usage: test_xenium_driver.py [--tier standard|full] [--profiles xemu,genuine-ice,openxenium-legacy] [--out DIR] [--no-build] [--list]

One case, checks, on each Xenium profile. It passes when the title prints RESULT: PASSED and what depends on the board model is as measured
(spec 2.3, 2.7):
  xemu               the first port read after a flash read is answered; no sector protected
  genuine-ice        the first read answered; sectors 0x1C0000 and 0x1D0000 protected, the rest not
  openxenium-legacy  the first read refused (the stale nibble); no sector protected
and the flash saved after the run is the image that was booted, byte for byte (the title's test sector, slot 6's 0x0C0000, starts and ends
erased). Output: DIR/<profile>/checks/ (serial.log, xemu.log) and DIR/summary.txt; exit status 0 when every profile passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402

TITLE_DIR = os.path.join(H.OMOS, "tests", "titles", "xenium_driver_test")
TITLE_ISO = os.path.join(TITLE_DIR, "build", "driver_test", "OMOS_Driver_Test", "OMOS_Driver_Test.iso")
FIRST_READ = {"xemu": "GOOD", "genuine-ice": "GOOD", "openxenium-legacy": "STALE"}
PROTECTED = {"genuine-ice": {0x1C0000, 0x1D0000}}
TEST_SECTOR = (0x0C0000, 0x0D0000)


def checks(ctx, profile, where):
    image = ctx.once("driver_image", lambda: H.pack_image(os.path.join(ctx.out, "images", "driver_test.bin"), title=TITLE_ISO))
    before = open(image, "rb").read()
    run = H.boot(image, where, ["until:RESULT:@240", "wait:1"], profile, save_flash=True)
    serial, after = run.serial, run.flash
    if H.CRASH.search(serial):
        return False, "a crash on COM1: " + H.CRASH.search(serial).group(0)
    found = re.findall(r"XDT: (\w+): (PASS|FAIL) ([^\r\n]*)", serial)
    failed = [f"{name} ({detail})" for name, verdict, detail in found if verdict == "FAIL"]
    result = re.search(r"RESULT: (PASSED|FAILED)", serial)
    if run.rc != 0 or result is None:
        return False, f"no RESULT line (runner exit {run.rc}); failed checks: {failed or 'none'}"
    first = re.search(r"XDT: detect: \w+ first read after flash: ([^\r\n]+)", serial)
    first = first.group(1).strip() if first else "?"
    protection = {int(a, 16): v for a, v in re.findall(r"XDT: protection ([0-9a-f]{6}) (\S+)", serial)}
    want = {a: "01" if a in PROTECTED.get(profile, set()) else "00" for a in protection}
    erased = before[TEST_SECTOR[0]:TEST_SECTOR[1]] == b"\xff" * (TEST_SECTOR[1] - TEST_SECTOR[0])
    ok = (result.group(1) == "PASSED" and not failed and len(found) >= 11 and FIRST_READ[profile] in first.upper() and len(protection) == 35
          and protection == want and erased and after == before)
    wrong = sorted(f"{a:06x}={v}" for a, v in protection.items() if want.get(a) != v)
    return ok, (f"{result.group(0)}, {len(found)} checks, failed: {failed or 'none'}; first read: {first}; protection: {len(protection)} sectors, "
                f"unexpected: {wrong or 'none'}; flash unchanged: {after == before}")


CASES = [H.Case("checks", checks, standard=H.XENIUMS)]

if __name__ == "__main__":
    sys.exit(H.suite_main("xenium_driver", __doc__, CASES, ["flashboot", "driver_title"]))
