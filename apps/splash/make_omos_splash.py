#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Writes OMOS's boot splash, "ómós", as an SVG in the style of OXOS's own (kernel/splash/oxos_splash.svg): brushed-metal letters with a green outline on
black, the green glowing element fading in last, and a bracketed tagline.

usage: make_omos_splash.py [OUT.svg]        (default: omos_splash.svg beside this script)
       make_omos_splash.py --logo OUT.svg  the manager's logo: the end picture's letters and tagline on a transparent
                                           640 x 104 strip (drawn into PNG files at 640 x 104 and 960 x 156 for the manager)

OXOS builds it into its boot bank: make -C OXOS/kernel flashboot SPLASH=<path to omos_splash.svg> (tools/svg_splash.py turns it into the kernel's vector
scene). Only what that converter supports is used: paths with lines and quadratic curves, polygons, circles, linear gradients, Gaussian-blur glows, strokes.
The animation follows OXOS's (data-oxos-phase): the first picture has the accents in the letters' metal, the last has them green and glowing.

Layout in OXOS's 1280x800 design space (scaled by 0.75 into 640x480, as its splash): letters on a baseline at y 428 with an x-height of 108, the accents
above the two o's, the tagline below.
"""
import os
import sys

BASE, XH = 428.0, 108.0          # baseline, x-height
TOP = BASE - XH
STEM = 34.0                       # letter stroke
GAP = 30.0                        # between letters
R_OUT, R_IN = 16.0, 9.0           # corner radii outside and in the counters


def rounded_rect(x, y, w, h, r):
    """A closed rounded rectangle (clockwise), corners as quadratic curves."""
    return (f"M{x + r:.1f} {y:.1f}H{x + w - r:.1f}Q{x + w:.1f} {y:.1f} {x + w:.1f} {y + r:.1f}V{y + h - r:.1f}Q{x + w:.1f} {y + h:.1f} {x + w - r:.1f} "
            f"{y + h:.1f}H{x + r:.1f}Q{x:.1f} {y + h:.1f} {x:.1f} {y + h - r:.1f}V{y + r:.1f}Q{x:.1f} {y:.1f} {x + r:.1f} {y:.1f}Z")


def letter_o(x, w=118.0):
    inner_y = 26.0  # the counter's top and bottom wall, thinner than the sides as OXOS's O
    return rounded_rect(x, TOP, w, XH, R_OUT) + rounded_rect(x + STEM, TOP + inner_y, w - 2 * STEM, XH - 2 * inner_y, R_IN), w


def letter_m(x, w=172.0):
    t, iy, r, ri = STEM, 26.0, R_OUT, R_IN
    g = (w - 3 * t) / 2  # the two counters' width
    y, b = TOP, BASE
    p = (f"M{x:.1f} {b:.1f}V{y + r:.1f}Q{x:.1f} {y:.1f} {x + r:.1f} {y:.1f}H{x + w - r:.1f}Q{x + w:.1f} {y:.1f} {x + w:.1f} {y + r:.1f}V{b:.1f}"
         f"H{x + w - t:.1f}V{y + iy + ri:.1f}Q{x + w - t:.1f} {y + iy:.1f} {x + w - t - ri:.1f} {y + iy:.1f}H{x + 2 * t + g + ri:.1f}"
         f"Q{x + 2 * t + g:.1f} {y + iy:.1f} {x + 2 * t + g:.1f} {y + iy + ri:.1f}V{b:.1f}H{x + t + g:.1f}V{y + iy + ri:.1f}"
         f"Q{x + t + g:.1f} {y + iy:.1f} {x + t + g - ri:.1f} {y + iy:.1f}H{x + t + ri:.1f}Q{x + t:.1f} {y + iy:.1f} {x + t:.1f} {y + iy + ri:.1f}"
         f"V{b:.1f}Z")
    return p, w


# OXOS's S (kernel/splash/oxos_splash.svg), scaled to the x-height: its own outline, so the families match.
OXOS_S = ("M883.8 398.4Q935.8 401.3 954.2 401.3Q958.6 401.3 961.2 398.7Q963.8 396.2 963.8 391.8V374.7H920.1Q900.1 374.7 891.1 365.7Q882.1 356.6 882.1 "
          "336.7V331Q882.1 311.1 891.1 302Q900.1 293 920.1 293H986.7V319.6H927.6Q916.2 319.6 916.2 331V334.8Q916.2 346.2 927.6 346.2H961.9Q980.5 346.2 "
          "989.2 354.9Q998 363.7 998 382.3V391.8Q998 410.4 989.2 419.2Q980.5 427.9 961.9 427.9Q952.2 427.9 941.3 427.5L923.9 426.8Q904.5 425.8 883.8 "
          "424.1Z")
S_X0, S_Y0, S_Y1, S_W = 882.1, 293.0, 427.9, 998.0 - 882.1


def letter_s(x):
    k = XH / (S_Y1 - S_Y0)
    return f'transform="translate({x:.1f} {TOP:.1f}) scale({k:.4f}) translate({-S_X0} {-S_Y0})"', S_W * k


def accent(cx):
    """An acute accent over a letter centred at cx: a slanted bar, its foot a little right of centre."""
    y0, y1 = TOP - 14.0, TOP - 62.0
    return f"{cx - 22:.1f},{y0:.1f} {cx + 6:.1f},{y0:.1f} {cx + 44:.1f},{y1:.1f} {cx + 16:.1f},{y1:.1f}"


# --- The tagline: a small stroked font on a 7x14 grid (strokes become outlines in the converter), squared like OXOS's tagline.
GLYPHS = {
    "O": ["M1 0H6L7 1V13L6 14H1L0 13V1Z"],
    "P": ["M0 14V0H6L7 1V6L6 7H0"],
    "E": ["M7 0H0V14H7", "M0 7H5.5"],
    "N": ["M0 14V0L7 14V0"],
    "M": ["M0 14V0L3.5 7L7 0V14"],
    "D": ["M0 0H5.5L7 1.5V12.5L5.5 14H0Z"],
    "C": ["M7 0H1L0 1V13L1 14H7"],
    "H": ["M0 0V14", "M7 0V14", "M0 7H7"],
    "I": ["M1.5 0H5.5", "M3.5 0V14", "M1.5 14H5.5"],
    "S": ["M7 0H1L0 1V6L1 7H6L7 8V13L6 14H0"],
    "W": ["M0 0L1.5 14L3.5 6L5.5 14L7 0"],
    "R": ["M0 14V0H6L7 1V6L6 7H0", "M3.5 7L7 14"],
    "B": ["M0 0H5.5L6.5 1V5.5L5.5 7H0Z", "M0 7H6L7 8V13L6 14H0Z"],
    "Y": ["M0 0L3.5 7L7 0", "M3.5 7V14"],
    "X": ["M0 0L7 14", "M7 0L0 14"],
}
ADVANCE = 13.2   # one character cell (OXOS's tagline spaces its letters widely)
CELL_W = 7.0


def tagline(text, x_center, top, scale):
    width = (len(text) - 1) * ADVANCE + CELL_W
    x0 = x_center - width * scale / 2
    parts = []
    for i, ch in enumerate(text):
        for stroke in GLYPHS.get(ch, []):
            parts.append(f'<path transform="translate({x0 + i * ADVANCE * scale:.2f} {top:.2f}) scale({scale})" d="{stroke}"/>')
    return "\n".join(parts), width * scale


def build():
    letters = []
    x = 0.0
    o1, w = letter_o(x); letters.append(("o1", "d", o1)); o1c = x + w / 2; x += w + GAP
    m, w = letter_m(x); letters.append(("m", "d", m)); x += w + GAP
    o2, w = letter_o(x); letters.append(("o2", "d", o2)); o2c = x + w / 2; x += w + GAP
    s_tf, w = letter_s(x); x += w
    total = x
    shift = 640.0 - total / 2  # centred on the design space's middle (x 640)
    o1c, o2c = o1c + shift, o2c + shift

    def place(d):
        return f'transform="translate({shift:.1f} 0)" d="{d}"'

    tag, tag_w = tagline("OPEN MODCHIP OS", 640.0, 472.0, 1.1)
    by_line, _ = tagline("POWERED BY OXOS", 640.0, 524.0, 0.8)
    bl, br, bt, bb = 640.0 - tag_w / 2 - 26, 640.0 + tag_w / 2 + 26, 470.0, 490.6
    halo = "".join(f'<circle cx="{c:.1f}" cy="{TOP - 38:.1f}" r="54" fill="#8BE31F" opacity="0.38" filter="url(#bigGlow)" data-oxos-phase="end"/>\n'
                   for c in (o1c, o2c))
    accents_metal = "\n".join(f'<polygon points="{accent(c)}"/>' for c in (o1c, o2c))
    accents_green = "\n".join(f'<polygon points="{accent(c)}"/>' for c in (o1c, o2c))
    return f'''<svg xmlns="http://www.w3.org/2000/svg" width="640" height="480" viewBox="0 0 640 480" role="img" aria-label="OMOS">
<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
<!-- OMOS's boot splash, written by omos/apps/splash/make_omos_splash.py (GPL-2.0-or-later); edit that, not this. -->
<defs>
<linearGradient id="metal" x1="0" y1="{TOP - 66:.0f}" x2="0" y2="{BASE:.0f}" gradientUnits="userSpaceOnUse">
<stop offset="0" stop-color="#C9D3C2"/><stop offset="0.56" stop-color="#5E6B58"/><stop offset="0.6" stop-color="#2A3326"/><stop offset="1" stop-color="#6F7D67"/>
</linearGradient>
<linearGradient id="green" x1="0" y1="{TOP - 62:.0f}" x2="0" y2="{TOP - 14:.0f}" gradientUnits="userSpaceOnUse">
<stop offset="0" stop-color="#F4FFE6"/><stop offset="0.5" stop-color="#C9F58A"/><stop offset="0.5" stop-color="#8BE31F"/><stop offset="1" stop-color="#3C7A0C"/>
</linearGradient>
<filter id="glow" x="-50%" y="-50%" width="200%" height="200%">
<feGaussianBlur stdDeviation="7" result="b"/><feMerge><feMergeNode in="b"/><feMergeNode in="SourceGraphic"/></feMerge>
</filter>
<filter id="bigGlow" x="-80%" y="-80%" width="260%" height="260%"><feGaussianBlur stdDeviation="26"/></filter>
</defs>
<rect width="640" height="480" fill="#000000"/>
<g transform="translate(320 240) scale(0.75) translate(-640 -400)">
{halo}<g id="letters" fill="url(#metal)" stroke="#8BE31F" stroke-width="2" stroke-opacity="0.8" fill-rule="evenodd">
<path id="o1" {place(o1)}/>
<path id="m" {place(m)}/>
<path id="o2" {place(o2)}/>
<g transform="translate({shift:.1f} 0)"><path id="s_shape" {s_tf} d="{OXOS_S}"/></g>
</g>
<!-- The start picture: the accents in the letters' metal. -->
<g id="accents-metal" data-oxos-phase="start" fill="url(#metal)" stroke="#8BE31F" stroke-width="2" stroke-opacity="0.8">
{accents_metal}
</g>
<!-- The end picture: the accents green and glowing (OXOS's X, here). -->
<g id="accents" data-oxos-phase="end" fill="url(#green)" stroke="#0B1F04" stroke-width="2" stroke-linejoin="round" filter="url(#glow)">
{accents_green}
</g>
<g id="tagline" fill="none" stroke-linejoin="miter" stroke-linecap="butt">
<path id="tag_brackets" fill="#8BE31F" stroke="none" d="M{bl + 4.6:.2f} {bt:.2f}V{bt + 1.65:.2f}H{bl + 1.76:.2f}V{bb - 1.65:.2f}H{bl + 4.6:.2f}V{bb:.2f}H{bl:.2f}V{bt:.2f}Z M{br - 1.76:.2f} {bb - 1.65:.2f}V{bt + 1.65:.2f}H{br - 4.6:.2f}V{bt:.2f}H{br:.2f}V{bb:.2f}H{br - 4.6:.2f}V{bb - 1.65:.2f}Z"/>
<g id="tag_text" stroke="#C9E6B2" stroke-width="1.75">
{tag}
</g>
<g id="tag_by" stroke="#5E6B58" stroke-width="2.4">
{by_line}
</g>
</g>
</g>
</svg>
'''


def build_logo():
    """The splash's end picture, cropped to the letters and the tagline (screen y 130-310), on a 640 x 104 strip."""
    import re
    svg = build()
    svg = svg.replace('<rect width="640" height="480" fill="#000000"/>\n', "")
    svg = re.sub(r'<!-- The start picture.*?</g>\n', "", svg, flags=re.S)
    height = 180.0
    width = height * 640 / 104
    svg = svg.replace('width="640" height="480" viewBox="0 0 640 480"',
                      f'width="640" height="104" viewBox="{320 - width / 2:.2f} 130 {width:.2f} {height:.2f}"', 1)
    return svg.replace('aria-label="OMOS"', 'aria-label="OMOS logo"', 1)


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--logo":
        out, text = sys.argv[2], build_logo()
    else:
        out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "omos_splash.svg")
        text = build()
    with open(out, "w") as f:
        f.write(text)
    print(out)


if __name__ == "__main__":
    main()
