#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""PROTECTED (docs/testing.md): file names that do not fit FATX. Build 0.0.13 was withdrawn because its files' names were longer
than FATX's 42 characters: the console cut them, and the flash tool could not pair an image with its .sha256 and manifest
(docs/flash_builds.md, 0.0.13 and 0.0.14; omos-archive commit f6a4700 added the guards). This checks both guards:
  - tools/omos_pack.py refuses an --out whose image, .sha256 or manifest name is longer than 42 characters, before it reads
    anything, and takes a name of exactly 42;
  - tools/omos_handoff.py names every file a build hands over (both images, their .sha256 and manifests, the flash tool and its
    .sha256), and refuses any longer than 42: the current version's names fit, 0.0.13's did not.
usage: check_fatx_names.py      prints PASS/FAIL lines and RESULT: PASSED or FAILED"""
import os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.join(HERE, "..", "..", "tools")
sys.path.insert(0, TOOLS)
import omos_handoff  # noqa: E402
import omos_pack  # noqa: E402

failures = 0


def check(ok, what):
    global failures
    print(("PASS " if ok else "FAIL ") + what)
    failures += 0 if ok else 1


def pack(out):
    """Runs the packer with inputs that do not exist: only the name check can pass or stop it."""
    missing = os.path.join(tempfile.gettempdir(), "omos_check_fatx_names_missing")
    r = subprocess.run([sys.executable, "-I", os.path.join(TOOLS, "omos_pack.py"), "--chip", "xenium", "--boot", missing, "--title", missing,
                        "--out", out], capture_output=True, text=True, timeout=60)
    return r.returncode, r.stdout + r.stderr


check(omos_pack.FATX_NAME_MAX == 42 and omos_handoff.FATX_NAME_MAX == 42, "both tools take FATX's longest name as 42 characters")

with tempfile.TemporaryDirectory() as folder:
    # The manifest's name is the longest of the three: the image's without .bin, plus .manifest.json (10 characters more).
    fits = os.path.join(folder, "x" * 28 + ".bin")      # manifest: 42 characters
    over = os.path.join(folder, "x" * 29 + ".bin")      # manifest: 43
    code, text = pack(fits)
    check(code != 0 and "FATX" not in text, "omos_pack: an image whose manifest name is 42 characters passes the name check")
    code, text = pack(over)
    check(code != 0 and "FATX" in text and "x" * 29 + ".manifest.json" in text,
          "omos_pack: an image whose manifest name is 43 characters is refused, and the refusal names it")
    code, text = pack(os.path.join(folder, "y" * 36 + ".bin"))  # .sha256: 47; the image itself: 40
    check(code != 0 and "y" * 36 + ".bin.sha256" in text, "omos_pack: an image whose .sha256 name is too long is refused")
    long_folder = os.path.join(folder, "z" * 60)
    os.makedirs(long_folder)
    code, text = pack(os.path.join(long_folder, "short.bin"))
    check(code != 0 and "FATX" not in text, "omos_pack: only the file's own name counts, not its folder's")

with open(os.path.join(HERE, "..", "..", "VERSION")) as f:
    current = f.read().strip()
names = omos_handoff.handed_names(current)
check(len(names) == 8 and not omos_handoff.too_long_for_fatx(names), f"omos_handoff: the 8 files {current} hands over all fit FATX")
check(all(not omos_handoff.too_long_for_fatx(omos_handoff.handed_names(v)) for v in ("9.99.99", "0.1.100")),
      "omos_handoff: versions up to 9.99.99 and 0.1.100 still fit")
long = omos_handoff.too_long_for_fatx(omos_handoff.handed_names("0.0.13", "_settings_test"))
check("omos_aladdin_1mb_v0.0.13_settings_test.manifest.json" in long and "omos_xenium_2mb_v0.0.13_settings_test.bin.sha256" in long,
      "omos_handoff: 0.0.13's test names are refused (the withdrawn build)")
check(omos_handoff.too_long_for_fatx(["a" * 42]) == [] and omos_handoff.too_long_for_fatx(["a" * 43]) == ["a" * 43],
      "omos_handoff: 42 characters fit, 43 do not")

print(f"RESULT: {'FAILED' if failures else 'PASSED'}")
sys.exit(1 if failures else 0)
