#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Cross-check: the regions the packer's manifests list (tools/omos_pack.py, OWNED and NEVER_WRITE) are the drivers' own
(src/<chip>, OwnedRegions and SettingsSlots), so the flash tool and the manifest agree on what an install may write."""
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import omos_pack  # noqa: E402

lines = subprocess.run([sys.argv[1], "--regions"], capture_output=True, text=True, timeout=30, check=True).stdout.splitlines()
failures = 0
for chip in omos_pack.OWNED:
    owned = sorted((int(f[-2], 16), int(f[-1], 16)) for f in (l.split() for l in lines) if f[0] == chip and f[1] == "owned")
    packer = sorted((o, z) for _, o, z in omos_pack.OWNED[chip])
    settings = sorted((int(f[2], 16), int(f[3], 16)) for f in (l.split() for l in lines) if f[0] == chip and f[1] == "settings")
    never = [(o, z) for n, o, z in omos_pack.NEVER_WRITE[chip] if n.startswith("settings")]
    for what, ok in ((f"{chip}: owned regions", owned == packer), (f"{chip}: settings slots are never written", sorted(never) == settings)):
        print(("PASS " if ok else "FAIL ") + what + ("" if ok else f" (driver {owned} {settings}, packer {packer} {never})"))
        failures += 0 if ok else 1
    for _, o, z in omos_pack.NEVER_WRITE[chip]:
        clash = [n for n, oo, zz in omos_pack.OWNED[chip] if o < oo + zz and oo < o + z]
        print(("PASS " if not clash else "FAIL ") + f"{chip}: never-write {o:#x}+{z:#x} overlaps no owned region" + (f" ({clash})" if clash else ""))
        failures += 1 if clash else 0
print(f"RESULT: {'FAILED' if failures else 'PASSED'}")
sys.exit(1 if failures else 0)
