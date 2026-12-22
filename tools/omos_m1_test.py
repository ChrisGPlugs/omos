#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS milestone 1, end to end: build the test title and OXOS's FLASHBOOT boot bank, pack the test images and boot each in Team Resurgent's xemu fork with
no hard disk, judging each boot from xemu's Xenium log and the kernel's fatal error code, with screenshots as the evidence.

usage: omos_m1_test.py [--out DIR] [--boots 10] [--only good,empty,...] [--no-build]

Cases (each a 2 MiB image, tools/omos_pack.py):
  baseline     stock OXOS boot bank (no FLASHBOOT), bank 2 erased: the splash, then OXOS's own No HDD error (9)
  good         FLASHBOOT boot bank + the test title: the 2BL switches 0xEF to bank 2 and back to 1, the title writes 0x04 to 0xEE, no error
  corrupt      one byte of the packed title flipped: error screen 83 (SHA-256), no LED write
  bad_header   header version 2: error screen 82
  empty        FLASHBOOT boot bank, bank 2 erased: error screen 81
  cold_boots   the good image, --boots times: each passes and shows the same screen (pixel for pixel)
Paths default to the XODK workspace layout (omos/, OXOS/, xemu-xenium/, sdk/current/xodk/ side by side). Output: DIR/<case>/ (screenshots, xemu.log,
state.json) and DIR/summary.txt. Exit status 0 when every case passed.
"""
import argparse, hashlib, json, os, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(HERE)
WS = os.path.dirname(OMOS)
OXOS = os.path.join(WS, "OXOS")
FLASHBOOT_BUILD = os.path.join(OXOS, "build", "kernel", "flashboot")
STOCK_BUILD = os.path.join(OXOS, "build", "kernel", "omos_stock")
TITLE_ISO = os.path.join(OMOS, "tests", "titles", "m1_test", "build", "OMOS_Test", "OMOS_Test.iso")
SPLASH = os.path.join(OMOS, "apps", "splash", "omos_splash.svg")  # OMOS's boot splash (apps/splash/make_omos_splash.py)
TITLE_BANK, HEADER = 0x100000, 64
SHOTS = "3,30"  # the splash, then what the boot settled on
BASELINE_SHOTS = "1,30"  # stock OXOS reaches its No HDD error within 3 s: the splash is earlier
CASES = ["baseline", "good", "corrupt", "bad_header", "empty", "cold_boots"]


def run(cmd, log, timeout):
    with open(log, "w") as f:
        r = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=timeout)
    if r.returncode:
        sys.exit(f"failed ({r.returncode}): {' '.join(cmd)}; see {log}")


def build(out):
    print("building the test title, OXOS's FLASHBOOT boot bank and its stock boot bank ...", flush=True)
    run(["make", "-C", os.path.join(OMOS, "tests", "titles", "m1_test"), "iso"], os.path.join(out, "build_title.log"), 900)
    run(["python3", "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), SPLASH], os.path.join(out, "build_splash.log"), 60)
    run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot", f"SPLASH={SPLASH}"], os.path.join(out, "build_flashboot.log"), 1800)
    run(["make", "-C", os.path.join(OXOS, "kernel"), f"BUILD={STOCK_BUILD}", "SELFTEST=0", os.path.join(STOCK_BUILD, "bios_256k.bin")],
        os.path.join(out, "build_stock.log"), 1800)


def pack(out, name, boot, title=True, patch=None):
    path = os.path.join(out, "images", f"{name}.bin")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    args = ["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--boot", boot, "--out", path]
    args += ["--title", TITLE_ISO] if title else ["--no-title"]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=60)
    if patch:
        data = bytearray(open(path, "rb").read())
        patch(data)
        open(path, "wb").write(data)
    return path


def flip_payload_byte(data):
    data[TITLE_BANK + HEADER + 0x1000] ^= 0xFF


def bump_version(data):
    data[TITLE_BANK + 4] = 2


def boot(image, out, kernel_map, shots=SHOTS):
    if os.path.exists(out):
        shutil.rmtree(out)
    cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, out, "--shots", shots, "--map", kernel_map]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, timeout=180)
    state = json.load(open(os.path.join(out, "state.json")))
    log = open(os.path.join(out, "xemu.log"), errors="replace").read()
    return r.returncode, state, log


def xenium_writes(log):
    """The Xenium register writes xemu logged, in order: ('EF', value) or ('EE', value)."""
    writes = []
    for line in log.splitlines():
        if line.startswith("xenium_io_write: Write 0x"):
            value, register = line.split("Write 0x")[1].split(" to IO register 0x")
            writes.append((register.strip(), int(value, 16)))
    return writes


def judge(case, rc, state, log):
    """(passed, reason)."""
    if rc or "error" in state:
        return False, f"xemu: {state.get('error', rc)}"
    last = state["shots"][-1]
    code, writes = last.get("fatal_error_code"), xenium_writes(log)
    if last.get("bug_check_code"):
        return False, f"kernel panic: bug check {last['bug_check_code']:#x}"
    banks = [v for r, v in writes if r == "EF"]
    leds = [v for r, v in writes if r == "EE"]
    if case == "baseline":
        ok = code == 9 and not banks
        return ok, f"fatal error {code} (OXOS's No HDD error expected: 9), bank writes {banks}"
    if case in ("good", "cold_boots"):
        ok = code == 0 and banks == [2, 1] and leds == [4]
        return ok, f"fatal error {code}, bank writes {banks}, LED writes {leds}"
    expected = {"corrupt": 83, "bad_header": 82, "empty": 81}[case]
    ok = code == expected and banks == [2, 1] and not leds
    return ok, f"error screen {code} (expected {expected}), bank writes {banks}, LED writes {leds}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "m1_" + time.strftime("%Y%m%d_%H%M%S")))
    ap.add_argument("--boots", type=int, default=10)
    ap.add_argument("--only", help="comma-separated cases")
    ap.add_argument("--no-build", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    cases = a.only.split(",") if a.only else CASES
    if not a.no_build:
        build(out)
    flash_map, stock_map = os.path.join(FLASHBOOT_BUILD, "oxoskrnl.map"), os.path.join(STOCK_BUILD, "oxoskrnl.map")
    fb_boot, stock_boot = os.path.join(FLASHBOOT_BUILD, "bios_256k.bin"), os.path.join(STOCK_BUILD, "bios_256k.bin")
    images = {
        "baseline": (lambda: pack(out, "baseline", stock_boot, title=False), stock_map),
        "good": (lambda: pack(out, "good", fb_boot), flash_map),
        "corrupt": (lambda: pack(out, "corrupt", fb_boot, patch=flip_payload_byte), flash_map),
        "bad_header": (lambda: pack(out, "bad_header", fb_boot, patch=bump_version), flash_map),
        "empty": (lambda: pack(out, "empty", fb_boot, title=False), flash_map),
    }
    lines, failed = [], 0
    reruns = []  # the boots run again because xemu froze (omos_xemu.py's diagnosis: QMP silent), counted in the summary
    for case in cases:
        runs = a.boots if case == "cold_boots" else 1
        make, kernel_map = images["good" if case == "cold_boots" else case]
        image = make()
        screens = set()
        for n in range(1, runs + 1):
            where = os.path.join(out, case if runs == 1 else f"{case}/boot_{n:02d}")
            rc, state, log = boot(image, where, kernel_map, BASELINE_SHOTS if case == "baseline" else SHOTS)
            ok, why = judge(case, rc, state, log)
            if not ok and state.get("diagnosis", {}).get("verdict") == "xemu froze":
                # xemu itself stopped: once more, and a second freeze fails. A guest hang (QMP still answers) is never run again.
                reruns.append(where[len(out) + 1:])
                if os.path.exists(where + "_froze"):
                    shutil.rmtree(where + "_froze")
                shutil.move(where, where + "_froze")
                rc, state, log = boot(image, where, kernel_map, BASELINE_SHOTS if case == "baseline" else SHOTS)
                ok, why = judge(case, rc, state, log)
                if state.get("diagnosis", {}).get("verdict") == "xemu froze":
                    ok, why = False, "xemu froze twice (QMP silent both times)"
                else:
                    why += " (run again: xemu froze the first time)"
            elif not ok and state.get("diagnosis"):
                why += f" [{state['diagnosis'].get('verdict')}, QMP {'answers' if state['diagnosis'].get('qmp_answers') else 'silent'}: not run again]"
            if ok and state["shots"]:
                screens.add(hashlib.sha256(open(os.path.join(where, state["shots"][-1]["png"]), "rb").read()).hexdigest())
            label = case if runs == 1 else f"{case} {n}/{runs}"
            line = f"{label}: {'PASS' if ok else 'FAIL'}: {why}"
            print(line, flush=True)
            lines.append(line)
            failed += not ok
        if runs > 1:
            same = len(screens) == 1
            line = f"{case}: {'PASS' if same and not failed else 'FAIL'}: {len(screens)} different final screen(s) over {runs} boots"
            print(line, flush=True)
            lines.append(line)
            failed += not same
    lines.append(f"reruns: {len(reruns)}" + (f" ({', '.join(reruns)}: xemu froze)" if reruns else ""))
    print(lines[-1])
    lines.append(f"RESULT: {'PASSED' if not failed else 'FAILED'} ({failed} failure(s))")
    print(lines[-1])
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print(f"evidence: {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
