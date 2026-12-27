#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Builds the flash images to hand over for a console, one number per build.

Every image that may be flashed carries OMOS's version (the repository's VERSION file) in its file name
(omos_xenium_2mb_v0.0.4.bin) and on the manager's screen ("OMOS 0.0.4"), so a photo or a file says which build it is.
A number is never built twice: when out/flash already holds images of VERSION, the build stops; --bump moves VERSION
on first (0.0.4 -> 0.0.5). Betas start at 0.1.0 (--set 0.1.0).

Steps: OXOS's release FLASHBOOT boot bank for each chip (make flashboot OMOS_CHIP=..., the OMOS splash), the manager's
disc image (against OMOS_XODK_SDK, as apps/manager/Makefile picks it), then omos_pack.py for each chip into out/flash, with
OUT.sha256 and the manifest (OUT without .bin, .manifest.json) beside each image, and the flash tool (flash_tool/,
against the same SDK) as out/flash/omos_flash_vX.Y.Z.xbe with its .sha256, which carries the same version. A row goes
into docs/flash_builds.md: the version, the date, both SHA-256s and the omos and OXOS commits. The omos tree must be
committed (--allow-dirty for trying things out), so a number always names one commit.

    python3 -I tools/omos_handoff.py --bump        the next number, built
    python3 -I tools/omos_handoff.py               VERSION as it is (first build of a number set by hand)

Every build writes the Xenium's settings and offers the EEPROM backup (decision 50). Earlier numbers had separate
settings-test builds, named ..._vX.Y.Z_st.bin; a number used by one is still taken.
"""
import argparse, datetime, hashlib, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(HERE)
WORKSPACE = os.path.dirname(OMOS)
OXOS = os.path.join(WORKSPACE, "OXOS")
VERSION_FILE = os.path.join(OMOS, "VERSION")
FLASH = os.path.join(OMOS, "out", "flash")
LOG = os.path.join(OMOS, "docs", "flash_builds.md")
# Chip: (OXOS's OMOS_CHIP, its build folder, the image's name before the version).
CHIPS = {
    "xenium": ("xenium", "flashboot", "omos_xenium_2mb"),
    "aladdin1mb": ("aladdin1mb", "flashboot_aladdin1mb", "omos_aladdin_1mb"),
}
LOG_HEAD = """<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Flash builds

Every image handed over for flashing, newest last (`tools/omos_handoff.py` adds the rows). The manager shows the
version at the top right (until 0.1.4: in the bottom-right corner).

| Version | Built | Xenium image SHA-256 | Aladdin 1 MB image SHA-256 | omos | OXOS | Notes |
|---|---|---|---|---|---|---|
"""


def run(command, cwd, **kwargs):
    print("+", " ".join(command), flush=True)
    return subprocess.run(command, cwd=cwd, check=True, timeout=3600, **kwargs)


def git(repo, *args):
    return subprocess.run(["git", *args], cwd=repo, check=True, capture_output=True, text=True, timeout=60).stdout.strip()


def parse(version):
    m = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)", version)
    if not m:
        sys.exit(f"omos_handoff: {version!r} is not a version like 0.0.4")
    return tuple(int(part) for part in m.groups())


FATX_NAME_MAX = 42  # the console's longest file name (tests/host/check_fatx_names.py; the withdrawn 0.0.13's names were longer)


def handed_names(version, suffix=""):
    """Every file a build of VERSION hands over: each chip's image, its .sha256 and its manifest, and the flash tool and its .sha256.
    Each must keep its name on the console (FATX), or the flash tool cannot pair them."""
    images = [f"{base}_v{version}{suffix}.bin" for _, _, base in CHIPS.values()]
    return (images + [n + ".sha256" for n in images] + [n[:-4] + ".manifest.json" for n in images]
            + [f"omos_flash_v{version}{suffix}.xbe", f"omos_flash_v{version}{suffix}.xbe.sha256"])


def too_long_for_fatx(names):
    """The names in NAMES that FATX would cut."""
    return [n for n in names if len(n) > FATX_NAME_MAX]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--bump", action="store_true", help="move VERSION to the next patch number first")
    ap.add_argument("--set", metavar="X.Y.Z", help="set VERSION first (higher than the current one), e.g. 0.1.0 for the first beta")
    ap.add_argument("--note", default="", help="what changed, for docs/flash_builds.md")
    ap.add_argument("--allow-dirty", action="store_true", help="build from uncommitted changes (the row says so)")
    a = ap.parse_args()

    current = open(VERSION_FILE).read().strip()
    parse(current)
    version = current
    if a.bump and a.set:
        sys.exit("omos_handoff: --bump or --set, not both")
    if a.bump:
        major, minor, patch = parse(current)
        version = f"{major}.{minor}.{patch + 1}"
    if a.set:
        if parse(a.set) <= parse(current):
            sys.exit(f"omos_handoff: {a.set} is not higher than {current}")
        version = a.set
    suffix = ""
    names = {chip: f"{base}_v{version}{suffix}.bin" for chip, (_, _, base) in CHIPS.items()}
    long = too_long_for_fatx(handed_names(version, suffix))
    if long:
        sys.exit(f"omos_handoff: longer than FATX's {FATX_NAME_MAX} characters: {', '.join(long)}")
    taken = [f"{base}_v{version}{s}.bin" for _, _, base in CHIPS.values() for s in ("", "_st", "_settings_test")
             if os.path.exists(os.path.join(FLASH, f"{base}_v{version}{s}.bin"))]
    if taken:
        sys.exit(f"omos_handoff: {', '.join(taken)} already built; a number is built once: use --bump")
    dirty = git(OMOS, "status", "--porcelain", "--untracked-files=no")
    if dirty and not a.allow_dirty:
        sys.exit("omos_handoff: the omos tree has uncommitted changes (commit them, or --allow-dirty):\n" + dirty)
    if version != current:
        with open(VERSION_FILE, "w") as f:
            f.write(version + "\n")
        print(f"VERSION {current} -> {version} (commit it with the build's row)")
    try:
        build(version, names, dirty, a.note, suffix)
    except BaseException:
        if version != current:
            with open(VERSION_FILE, "w") as f:
                f.write(current + "\n")
            print(f"the build failed: VERSION is {current} again", file=sys.stderr)
        raise


def build(version, names, dirty, note, suffix=""):
    splash = os.path.join(OMOS, "apps", "splash", "omos_splash.svg")
    for omos_chip, _, _ in CHIPS.values():
        run(["make", "flashboot", f"OMOS_CHIP={omos_chip}", f"SPLASH={splash}"], os.path.join(OXOS, "kernel"))
    flag = []
    out_dir = "build"
    run(["make", "iso", *flag], os.path.join(OMOS, "apps", "manager"))  # the Makefile picks the memory-unit SDK (OMOS_XODK_SDK)
    run(["make", *flag], os.path.join(OMOS, "apps", "flash_tool"))

    os.makedirs(FLASH, exist_ok=True)
    sums = {}
    for chip, (_, build, _) in CHIPS.items():
        out = os.path.join(FLASH, names[chip])
        run([sys.executable, "-I", os.path.join(HERE, "omos_pack.py"), "--chip", chip, "--boot", os.path.join(OXOS, "build", "kernel", build, "bios_256k.bin"),
             "--title", os.path.join(OMOS, "apps", "manager", out_dir, "OMOS", "OMOS.iso"), "--out", out], OMOS)
        sums[chip] = open(out + ".sha256").read().split()[0]
    tool = os.path.join(FLASH, f"omos_flash_v{version}{suffix}.xbe")
    shutil.copy(os.path.join(OMOS, "apps", "flash_tool", out_dir, "xbox", "default.xbe"), tool)
    with open(tool + ".sha256", "w") as f:
        f.write(f"{hashlib.sha256(open(tool, 'rb').read()).hexdigest()}  {os.path.basename(tool)}\n")

    omos_commit = git(OMOS, "rev-parse", "--short", "HEAD") + (" + changes" if dirty else "")
    oxos_commit = git(OXOS, "rev-parse", "--short", "HEAD") + (" + changes" if git(OXOS, "status", "--porcelain", "--untracked-files=no") else "")
    if not os.path.exists(LOG):
        with open(LOG, "w") as f:
            f.write(LOG_HEAD)
    with open(LOG, "a") as f:
        f.write(f"| {version} | {datetime.date.today().isoformat()} | `{sums['xenium']}` | `{sums['aladdin1mb']}` | {omos_commit} | {oxos_commit} | "
                f"{note} |\n")
    print(f"\nOMOS {version}:")
    for chip in CHIPS:
        print(f"  out/flash/{names[chip]}  sha256 {sums[chip]}")
    print(f"  out/flash/omos_flash_v{version}{suffix}.xbe")
    print("added to docs/flash_builds.md; commit it with VERSION")


if __name__ == "__main__":
    main()
