#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The manager's logo outlines (apps/manager/logo_shapes.hpp) are what apps/splash/make_omos_splash.py --shapes writes now."""
import os
import subprocess
import sys
import tempfile

OMOS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
with tempfile.TemporaryDirectory() as tmp:
    made = os.path.join(tmp, "logo_shapes.hpp")
    subprocess.run([sys.executable, "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), "--shapes", made], check=True,
                   stdout=subprocess.DEVNULL, timeout=60)
    same = open(made).read() == open(os.path.join(OMOS, "apps", "manager", "logo_shapes.hpp")).read()
print("logo shapes: as the script writes them" if same else "FAIL logo_shapes.hpp differs: run apps/splash/make_omos_splash.py --shapes apps/manager/logo_shapes.hpp")
sys.exit(0 if same else 1)
