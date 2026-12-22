#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The Xenium driver's guest test (OMOS's Xenium spec v0.1, 4.4) in xemu-xenium: tests/titles/xenium_driver_test runs as the flash title
under OXOS's FLASHBOOT serial kernel, once per modchip-xenium profile, and prints its checks on COM1.

usage: omos_driver_test.py [--out DIR] [--profiles xemu,genuine-ice,openxenium-legacy] [--no-build]

Each profile passes when the title prints RESULT: PASSED and what depends on the board model is as measured (spec 2.3, 2.7):
  xemu               the first port read after a flash read is answered; no sector protected
  genuine-ice        the first read answered; sectors 0x1C0000 and 0x1D0000 protected, the rest not
  openxenium-legacy  the first read refused (the stale nibble); no sector protected
and the flash saved after the run is the image that was booted, byte for byte (the title's test sector, slot 6's 0x0C0000, starts and ends
erased). Output: DIR/<profile>/ (serial.log, xemu.log) and DIR/summary.txt. Exit status 0 when every profile passed.
"""
import argparse, os, re, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import omos_flash_test as flash_test  # noqa: E402

OMOS = flash_test.OMOS
TITLE_DIR = os.path.join(OMOS, "tests", "titles", "xenium_driver_test")
TITLE_ISO = os.path.join(TITLE_DIR, "build", "driver_test", "OMOS_Driver_Test", "OMOS_Driver_Test.iso")
PROFILES = ["xemu", "genuine-ice", "openxenium-legacy"]
FIRST_READ = {"xemu": "GOOD", "genuine-ice": "GOOD", "openxenium-legacy": "STALE"}
PROTECTED = {"genuine-ice": {0x1C0000, 0x1D0000}}
TEST_SECTOR = (0x0C0000, 0x0D0000)


def judge(profile, serial, before, after, rc):
    if flash_test.CRASH.search(serial):
        return False, "a crash on COM1: " + flash_test.CRASH.search(serial).group(0)
    checks = re.findall(r"XDT: (\w+): (PASS|FAIL) ([^\r\n]*)", serial)
    failed = [f"{name} ({detail})" for name, verdict, detail in checks if verdict == "FAIL"]
    result = re.search(r"RESULT: (PASSED|FAILED)", serial)
    if rc != 0 or result is None:
        return False, f"no RESULT line (runner exit {rc}); failed checks: {failed or 'none'}"
    first = re.search(r"XDT: detect: \w+ first read after flash: ([^\r\n]+)", serial)
    first = first.group(1).strip() if first else "?"
    want_first = FIRST_READ[profile]
    protection = {int(a, 16): v for a, v in re.findall(r"XDT: protection ([0-9a-f]{6}) (\S+)", serial)}
    want = {a: "01" if a in PROTECTED.get(profile, set()) else "00" for a in protection}
    erased = before[TEST_SECTOR[0]:TEST_SECTOR[1]] == b"\xff" * (TEST_SECTOR[1] - TEST_SECTOR[0])
    ok = (result.group(1) == "PASSED" and not failed and len(checks) >= 11 and want_first in first.upper() and len(protection) == 35
          and protection == want and erased and after == before)
    wrong = sorted(f"{a:06x}={v}" for a, v in protection.items() if want.get(a) != v)
    return ok, (f"{result.group(0)}, {len(checks)} checks, failed: {failed or 'none'}; first read: {first}; protection: {len(protection)} sectors, "
                f"unexpected: {wrong or 'none'}; flash unchanged: {after == before}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "driver"))
    ap.add_argument("--profiles", default=",".join(PROFILES))
    ap.add_argument("--no-build", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        print("building the driver test title ...", flush=True)
        flash_test.run(["make", "-C", TITLE_DIR, "-j8", "iso"], os.path.join(out, "build.log"), 1800)
    image = os.path.join(out, "driver_test.bin")
    subprocess.run(["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--boot", flash_test.FLASHBOOT["xenium"], "--title", TITLE_ISO, "--out", image],
                   check=True, stdout=subprocess.DEVNULL, timeout=120)
    before = open(image, "rb").read()
    results = []
    for profile in a.profiles.split(","):
        where = os.path.join(out, profile)
        shutil.rmtree(where, ignore_errors=True)
        os.makedirs(where)
        saved = os.path.join(where, "flash_after.bin")
        cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, where, "--serial", "--chip", "xenium", "--steps", "until:RESULT:@240,wait:1",
               "--chip-prop", f"save-path={saved}"]
        env = dict(os.environ, OMOS_XENIUM_PROFILE="" if profile == "xemu" else profile)
        print(f"{profile} ...", flush=True)
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=900, env=env)
        open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
        time.sleep(1)
        serial_path = os.path.join(where, "serial.log")
        serial = open(serial_path, "rb").read().decode("latin-1") if os.path.exists(serial_path) else ""
        after = open(saved, "rb").read() if os.path.exists(saved) else b""
        ok, why = judge(profile, serial, before, after, r.returncode)
        if os.path.exists(saved):
            os.remove(saved)
        results.append((profile, ok, why))
        print(f"  {'PASS' if ok else 'FAIL'} {profile}: {why}", flush=True)
    lines = [f"{'PASS' if ok else 'FAIL'} {p}: {why}" for p, ok, why in results]
    passed = sum(1 for r in results if r[1])
    lines.append(f"{passed}/{len(results)} passed")
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print(lines[-1])
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
