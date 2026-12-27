#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Runs one of OMOS's test tiers (docs/testing.md) and writes a summary: what ran, how long it took, and whether it passed.

usage: run_tier.py fast|standard|full [--out DIR] [--only SUITE,...] [--no-build] [--stop]

  fast      the host tests with the power cuts sampled, and the host checks (no xemu): every commit, under a minute
  standard  the host tests with every power cut, then each xemu suite on its standard profiles: before a merge to dev, about an hour
  full      the host tests, then each xemu suite with every case on every profile, the harness checks, the boot time and two clean builds
            compared byte for byte: before each release, about 3 h 30 min
The standard and full tiers build everything once (harness.py build), then run each suite with --no-build. Output: DIR (default
out/tests/<tier>_<time>/) with one folder and log per suite and DIR/summary.txt. Exit status 0 when every suite passed. A failed suite
does not stop the tier (--stop: it does); the summary lists it. A failed build always stops it.
"""
import argparse, os, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(os.path.dirname(HERE))
XEMU_DIR = os.path.join(HERE, "xemu")
# In the order they run: the quick ones first, so a broken build shows within minutes.
STANDARD = ["xenium_driver", "boot", "manager", "settings", "media", "network", "bank_sizes", "diag", "eeprom_backup", "hdd_security", "kernel_contract", "flash_tool",
            "power_cut", "bank_power_cut"]
FULL = STANDARD + ["harness", "boot_time", "reproducible"]
BUILD = ["manager", "flashboot", "flashboot_quiet", "stock", "images", "flash_tool", "diag", "driver_title", "hdd_title"]


def run(name, cmd, out, cwd=OMOS, timeout=7200):
    """Runs one step with its output in out/<name>.log; (passed, seconds)."""
    print(f"== {name}", flush=True)
    start = time.time()
    with open(os.path.join(out, f"{name}.log"), "wb") as log:
        try:
            rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, cwd=cwd, timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            rc = "timeout"
    seconds = time.time() - start
    tail = open(os.path.join(out, f"{name}.log"), "rb").read().decode("latin-1").strip().splitlines()[-1:]
    print(f"   {'PASS' if rc == 0 else 'FAIL'} in {seconds:.0f} s ({tail[0] if tail else 'no output'})", flush=True)
    return rc == 0, seconds


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("tier", choices=["fast", "standard", "full"])
    ap.add_argument("--out")
    ap.add_argument("--only", help="only these xemu suites (comma-separated), after the host tests")
    ap.add_argument("--no-build", action="store_true", help="use what is built")
    ap.add_argument("--stop", action="store_true", help="stop at the first failed step")
    a = ap.parse_args()
    out = os.path.abspath(a.out or os.path.join(OMOS, "out", "tests", f"{a.tier}_{time.strftime('%Y%m%d_%H%M%S')}"))
    os.makedirs(out, exist_ok=True)
    steps = [("host", ["make", "-C", "tests/host", "fast" if a.tier == "fast" else "run"])]
    if a.tier != "fast":
        if not a.no_build:
            steps.append(("build", ["python3", "-I", os.path.join(XEMU_DIR, "harness.py"), "build"] + BUILD))
        suites = FULL if a.tier == "full" else STANDARD
        if a.only:
            suites = [s for s in suites if s in a.only.split(",")]
        for suite in suites:
            steps.append((suite, ["python3", "-I", os.path.join(XEMU_DIR, f"test_{suite}.py"), "--tier", a.tier, "--no-build",
                                  "--out", os.path.join(out, suite)]))
    lines, failed, start = [], 0, time.time()
    for name, cmd in steps:
        ok, seconds = run(name, cmd, out)
        lines.append(f"{'PASS' if ok else 'FAIL'} {name} {seconds:.0f} s")
        failed += not ok
        if not ok and (a.stop or name == "build"):
            break
    lines.append(f"{a.tier} tier: {len(lines) - failed}/{len(lines)} steps passed in {(time.time() - start) / 60:.1f} min")
    lines.append(f"RESULT: {'PASSED' if not failed else 'FAILED'}")
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print("\n".join(lines[-2:]) + f"\nevidence: {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
