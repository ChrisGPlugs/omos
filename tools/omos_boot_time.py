#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Times OMOS's cold boot to the bank manager in xemu: from xemu's start to the manager's READY line on COM1, for one or more boot banks.

usage: omos_boot_time.py OUT_DIR LABEL=BOOT_BANK [LABEL=BOOT_BANK ...] [--boots 5] [--title manager.iso]

Each BOOT_BANK (a FLASHBOOT=1 SERIAL=1 bios_256k.bin, e.g. OXOS's build/kernel/flashboot_serial) is packed with the manager (omos_pack.py, no banks, no
settings) and booted --boots times in turn (the banks alternate, so a busy PC slows them alike). Prints each boot's seconds to the kernel's "cold boot"
line (the kernel started) and to READY, then the median of each per bank, and writes OUT_DIR/boot_time.json.
"""
import argparse, json, os, statistics, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(HERE)
MANAGER_ISO = os.path.join(OMOS, "apps", "manager", "build", "OMOS", "OMOS.iso")
MARKS = ["cold boot", "READY"]  # serial.log texts timed, in order


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out")
    ap.add_argument("banks", nargs="+", help="LABEL=BOOT_BANK")
    ap.add_argument("--boots", type=int, default=5)
    ap.add_argument("--title", default=MANAGER_ISO)
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    images = {}
    for spec in a.banks:
        label, _, bank = spec.partition("=")
        images[label] = os.path.join(out, f"{label}.bin")
        subprocess.run(["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--boot", bank, "--title", a.title, "--out", images[label]],
                       check=True, stdout=subprocess.DEVNULL, timeout=60)
    times = {label: [] for label in images}
    for n in range(1, a.boots + 1):
        for label, image in images.items():
            where = os.path.join(out, f"{label}_{n:02d}")
            steps = ",".join(f"until:{m}@120" for m in MARKS)
            r = subprocess.run(["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, where, "--serial", "--steps", steps],
                               stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, timeout=400)
            state = json.load(open(os.path.join(where, "state.json")))
            found = {f["text"]: f["seconds"] for f in state.get("found", [])}
            times[label].append(found)
            print(f"{label} boot {n}: exit {r.returncode}, " + ", ".join(f"{m} {found.get(m, '-')} s" for m in MARKS), flush=True)
    summary = {}
    for label, runs in times.items():
        summary[label] = {m: statistics.median([r[m] for r in runs if m in r]) if any(m in r for r in runs) else None for m in MARKS}
        print(f"{label}: median " + ", ".join(f"{m} {summary[label][m]} s" for m in MARKS))
    json.dump({"boots": times, "median": summary}, open(os.path.join(out, "boot_time.json"), "w"), indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
