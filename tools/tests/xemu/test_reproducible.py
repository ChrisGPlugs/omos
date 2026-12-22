#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Reproducible builds (full tier, host only): OMOS's titles and flash images built twice from clean trees are byte-identical. XODK stamps
SOURCE_DATE_EPOCH, which src/omos.mk sets to the last commit's time, instead of the clock (lld-link's -timestamp:, cxbe's XBE times,
isonator's volume time), so the release's SHA-256s can be checked by anyone who builds the same commit. (New 2026-12-22; docs/testing.md.)

usage: test_reproducible.py [--tier full] [--out DIR] [--list]

Cases (listed under the host profile):
  builds  the manager (default.xbe and its ISO), the flash tool and the diagnostic, each `make clean` then built twice; the two flash
          images per chip packed from each build; every file's SHA-256 the same both times. The XBEs' time fields are checked to hold
          SOURCE_DATE_EPOCH, so a build that ignored it fails even if two runs fell in the same second
Output: DIR/host/builds/ (build logs, sha256 lists of both builds) and DIR/summary.txt; exit status 0 when the builds matched.
"""
import hashlib, os, struct, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402

TITLES = {"manager": (H.MANAGER_DIR, ["build/xbox/default.xbe", "build/OMOS/OMOS.iso"]),
          "flash_tool": (H.TOOL_DIR, ["build/xbox/default.xbe", "build/OMOS_Flash/OMOS_Flash.iso"]),
          "diag": (H.DIAG_DIR, ["build/xbox/default.xbe"])}


def sha(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def build_once(where, n):
    """Cleans and builds every title, packs the flash images; {name: sha256}."""
    log = os.path.join(where, f"build_{n}.log")
    hashes = {}
    for name, (folder, outputs) in TITLES.items():
        H.run(["make", "-C", folder, "clean"], log, 600)
        H.run(["make", "-C", folder, f"-j{os.cpu_count()}"], log, 1800)
        if any(o.endswith(".iso") for o in outputs):
            H.run(["make", "-C", folder, "iso"], log, 900)
        for o in outputs:
            hashes[f"{name}/{o}"] = sha(os.path.join(folder, o))
    for chip in ("xenium", "aladdin"):
        image = H.pack_release(chip, os.path.join(where, f"build_{n}", f"omos_{chip}.bin"), H.FLASHBOOT[chip], H.MANAGER_ISO, H.NEW_VERSION)
        hashes[f"image/{chip}"] = sha(image)
        os.remove(image)
    with open(os.path.join(where, f"sha256_{n}.txt"), "w") as f:
        f.writelines(f"{h}  {name}\n" for name, h in sorted(hashes.items()))
    return hashes


def builds(ctx, profile, where):
    os.makedirs(where, exist_ok=True)
    epoch = int(subprocess.check_output(["git", "-C", H.OMOS, "log", "-1", "--format=%ct"]).strip())
    first, second = build_once(where, 1), build_once(where, 2)
    differ = sorted(name for name in first if first[name] != second.get(name))
    stamped = []
    for name, (folder, outputs) in TITLES.items():
        data = open(os.path.join(folder, "build/xbox/default.xbe"), "rb").read()
        times = {struct.unpack_from("<I", data, 0x114)[0], struct.unpack_from("<I", data, struct.unpack_from("<I", data, 0x118)[0] -
                                                                              struct.unpack_from("<I", data, 0x104)[0] + 4)[0]}
        if times != {epoch}:
            stamped.append(f"{name}: {sorted(times)}")
    ok = not differ and not stamped
    return ok, (f"{len(first)} files, differing: {differ or 'none'}; XBE times hold SOURCE_DATE_EPOCH {epoch}: "
                f"{'yes' if not stamped else stamped}")


CASES = [H.Case("builds", builds, full=("host",), retry=False)]

if __name__ == "__main__":
    sys.exit(H.suite_main("reproducible", __doc__, CASES, ["flashboot"]))
