#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Open OXOS BIOS images for OMOS's user banks, each with its own splash colour, so a screenshot shows which bank booted.

usage: omos_test_images.py OUT_DIR [--oxos ../../OXOS] [--build serial]

Repacks the kernel OXOS already built (OXOS/build/kernel/BUILD: oxoskrnl.exe, kernel_modules.exe, boot/) with OXOS's own
tools/mkbios.py, giving each image OXOS's boot splash with its colours turned to another hue. Nothing from Microsoft is
used: these are OXOS's open images (mkbios.py --open). Writes into OUT_DIR:
  slot0_256k.bin                    256 KiB, pink: the console's own flash (TSOP) for xemu's bank 0 (omos_xemu.py --tsop)
  slot3_256k.bin .. slot6_256k.bin  256 KiB images: red, blue, amber, purple
  slot7_512k.bin, slot8_512k.bin    512 KiB: a 256 KiB image twice (teal, orange)
  slot9_1m.bin                      1 MiB: OXOS's own 1 MiB image, its splash unchanged (green)
and colours.json (slot: the colour's name and its RGB, which the tests look for in the screenshots).
"""
import argparse, colorsys, json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
# slot: (name, hue in degrees, size). OXOS's splash green (#8BE31F) has a hue of about 87 degrees.
IMAGES = {0: ("pink", 320, "256K"), 3: ("red", 0, "256K"), 4: ("blue", 220, "256K"), 5: ("amber", 42, "256K"), 6: ("purple", 285, "256K"),
          7: ("teal", 175, "512K"), 8: ("orange", 25, "512K"), 9: ("green", None, "1M")}
GREEN = (0x8B, 0xE3, 0x1F)


def rehue(svg, hue):
    """svg with every #RRGGBB colour of some saturation turned to hue (degrees), keeping its lightness and saturation."""
    def turn(m):
        r, g, b = (int(m.group(1)[i:i + 2], 16) / 255 for i in (0, 2, 4))
        h, l, s = colorsys.rgb_to_hls(r, g, b)
        if s < 0.15:
            return m.group(0)
        r, g, b = colorsys.hls_to_rgb(hue / 360, l, s)
        return "#%02X%02X%02X" % (round(r * 255), round(g * 255), round(b * 255))
    return re.sub(r"#([0-9A-Fa-f]{6})\b", turn, svg)


def turned(rgb, hue):
    h, l, s = colorsys.rgb_to_hls(*(c / 255 for c in rgb))
    return [round(c * 255) for c in colorsys.hls_to_rgb(hue / 360, l, s)]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("out")
    ap.add_argument("--oxos", default=os.path.join(HERE, "..", "..", "OXOS"))
    ap.add_argument("--build", default="serial", help="the OXOS kernel build to repack (build/kernel/BUILD)")
    a = ap.parse_args()
    oxos = os.path.abspath(a.oxos)
    build = os.path.join(oxos, "build", "kernel", a.build)
    for need in ("oxoskrnl.exe", "kernel_modules.exe", "boot/xcodes.bin", "boot/bl.bin", "boot/reset.bin"):
        if not os.path.exists(os.path.join(build, need)):
            sys.exit(f"{build}/{need} missing: build OXOS first (make -C kernel {a.build})")
    os.makedirs(a.out, exist_ok=True)
    splash = open(os.path.join(oxos, "kernel", "splash", "oxos_splash.svg")).read()
    colours = {}
    for slot, (name, hue, size) in IMAGES.items():
        svg_path = os.path.join(a.out, f"splash_{name}.svg")
        with open(svg_path, "w") as f:
            f.write(splash if hue is None else rehue(splash, hue))
        made = os.path.join(a.out, f"made_{slot}.bin")
        cmd = [sys.executable, "-I", os.path.join(oxos, "tools", "mkbios.py"), "--open", "--xcodes", f"{build}/boot/xcodes.bin",
               "--loader", f"{build}/boot/bl.bin", "--reset", f"{build}/boot/reset.bin", "--cromwell", os.path.join(oxos, "third_party", "cromwell"),
               "--kernel", f"{build}/oxoskrnl.exe", "--out", made, "--splash", svg_path, "--kernel-modules", f"{build}/kernel_modules.exe",
               "--version-text", f"OMOS-{name}", "--size", "1M" if size == "1M" else "256K"]
        if size == "1M":
            cmd += ["--flat-kernel", os.path.join(a.out, "oxoskrnl.flat.exe")]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, timeout=300)
        data = open(made, "rb").read()
        os.remove(made)
        if size == "512K":
            data *= 2
        out = os.path.join(a.out, f"slot{slot}_{size.lower()}.bin")
        with open(out, "wb") as f:
            f.write(data)
        colours[slot] = {"name": name, "rgb": list(GREEN) if hue is None else turned(GREEN, hue), "file": os.path.basename(out), "size": len(data)}
        print(f"{out}: {len(data):#x} bytes, {name} splash")
    with open(os.path.join(a.out, "colours.json"), "w") as f:
        json.dump(colours, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
