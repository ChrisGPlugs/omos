#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The kernel services OMOS's libraries rely on (docs/libraries_plan.md, L11): tests/titles/libprobe on OXOS's serial kernel in xemu, through
the workspace's tools/xodk-run.sh (no modchip). It checks the EEPROM read raw and over SMBus, its sections, XcHMAC against the RFC 2202
vectors, the refurb record and the IDENTIFY words. The manager's report uses the libraries, not these calls, so this is the check that a new
OXOS still provides them. (Run by hand until 2026-12-22; docs/testing.md.)

usage: test_kernel_contract.py [--tier standard|full] [--out DIR] [--list]

Cases (listed under the xemu profile):
  libprobe  xodk-run.sh builds and boots the title: exit status 0, RESULT: PASSED in its serial log, no crash line
Output: DIR/xemu/libprobe/ (serial.log, build.log, runner.log) and DIR/summary.txt; exit status 0 when the case passed.
"""
import os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402


def libprobe(ctx, profile, where):
    rc, serial = H.xodk_run(os.path.join(H.OMOS, "tests", "titles", "libprobe"), where)
    crash = H.CRASH.search(serial)
    checks = serial.count(": PASS")
    ok = rc == 0 and "RESULT: PASSED" in serial and not crash
    return ok, f"xodk-run.sh exit {rc}; RESULT: PASSED in serial.log: {'RESULT: PASSED' in serial}; {checks} PASS lines" + (
        f"; {crash.group(0)}" if crash else "")


CASES = [H.Case("libprobe", libprobe, standard=("xemu",), retry=False)]

if __name__ == "__main__":
    sys.exit(H.suite_main("kernel_contract", __doc__, CASES, []))
