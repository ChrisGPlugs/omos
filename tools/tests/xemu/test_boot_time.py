#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS's cold boot time to the bank manager in xemu: from xemu's start to the kernel's "cold boot" line and to the manager's READY line
on COM1. A full-tier check with a generous limit, and a benchmark that only measures. (Was omos_boot_time.py, 2026-12-22; docs/testing.md.)

usage: test_boot_time.py [--tier full] [--boots 5] [--out DIR] [--no-build] [--list]
       test_boot_time.py --bench OUT_DIR LABEL=BOOT_BANK [LABEL=BOOT_BANK ...] [--boots 5] [--title manager.iso]

Check (xemu profile, full tier):
  cold_boot  the manager alone (no banks, no settings) behind OXOS's FLASHBOOT serial kernel, booted --boots times: the median "cold boot"
             is at most COLD_BOOT_LIMIT s and the median READY at most READY_LIMIT s (2026-12-22: 1.41 s and 7.66 s; the limits leave room
             for a busy PC, they catch a boot that got several times slower)
--bench: each BOOT_BANK (a FLASHBOOT=1 SERIAL=1 bios_256k.bin) is packed with the manager and booted --boots times in turn (the banks
alternate, so a busy PC slows them alike); prints each boot's seconds and the medians, writes OUT_DIR/boot_time.json, judges nothing.
"""
import argparse, json, os, statistics, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402

MARKS = ["cold boot", "READY"]  # serial.log texts timed, in order
COLD_BOOT_LIMIT, READY_LIMIT = 5.0, 25.0
STEPS = [f"until:{m}@120" for m in MARKS]


def time_boots(images, out, boots):
    """{label: [{mark: seconds}]} over boots rounds of the images {label: path}, in turn."""
    times = {label: [] for label in images}
    for n in range(1, boots + 1):
        for label, path in images.items():
            run = H.boot(path, os.path.join(out, f"{label}_{n:02d}"), STEPS, "xemu", timeout=400)
            found = {f["text"]: f["seconds"] for f in run.state.get("found", [])}
            times[label].append(found)
            print(f"    {label} boot {n}: exit {run.rc}, " + ", ".join(f"{m} {found.get(m, '-')} s" for m in MARKS), flush=True)
    return times


def medians(runs):
    return {m: statistics.median([r[m] for r in runs if m in r]) if any(m in r for r in runs) else None for m in MARKS}


def cold_boot(ctx, profile, where):
    path = ctx.once("manager_only", lambda: H.pack_image(os.path.join(ctx.out, "images", "manager_only.bin")))
    runs = time_boots({"manager": path}, where, ctx.args.boots)["manager"]
    m = medians(runs)
    json.dump({"boots": runs, "median": m}, open(os.path.join(where, "boot_time.json"), "w"), indent=1)
    complete = all(all(mark in r for mark in MARKS) for r in runs)
    ok = complete and m["cold boot"] <= COLD_BOOT_LIMIT and m["READY"] <= READY_LIMIT
    return ok, (f"median cold boot {m['cold boot']} s (limit {COLD_BOOT_LIMIT}), READY {m['READY']} s (limit {READY_LIMIT}) over "
                f"{len(runs)} boots; every boot reached READY: {complete}")


def bench(argv):
    ap = argparse.ArgumentParser(prog="test_boot_time.py --bench", description="times boot banks against each other; judges nothing")
    ap.add_argument("out")
    ap.add_argument("banks", nargs="+", help="LABEL=BOOT_BANK")
    ap.add_argument("--boots", type=int, default=5)
    ap.add_argument("--title", default=H.MANAGER_ISO)
    a = ap.parse_args(argv)
    out = os.path.abspath(a.out)
    images = {}
    for spec in a.banks:
        label, _, bank = spec.partition("=")
        images[label] = H.pack_image(os.path.join(out, f"{label}.bin"), boot=bank, title=a.title)
    times = time_boots(images, out, a.boots)
    summary = {label: medians(runs) for label, runs in times.items()}
    for label, m in summary.items():
        print(f"{label}: median " + ", ".join(f"{mark} {m[mark]} s" for mark in MARKS))
    json.dump({"boots": times, "median": summary}, open(os.path.join(out, "boot_time.json"), "w"), indent=1)
    return 0


CASES = [H.Case("cold_boot", cold_boot, full=("xemu",))]

if __name__ == "__main__":
    if sys.argv[1:2] == ["--bench"]:
        sys.exit(bench(sys.argv[2:]))
    options = lambda ap: ap.add_argument("--boots", type=int, default=5, help="cold boots timed (default 5)")
    sys.exit(H.suite_main("boot_time", __doc__, CASES, ["manager", "flashboot"], options=options))
