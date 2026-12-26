#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Writes OMOS's boot splash, "ómós", as an SVG in the style of OXOS's own (kernel/splash/oxos_splash.svg): brushed-metal letters with a green outline on
black, the green glowing element fading in last, and a bracketed tagline.

usage: make_omos_splash.py [OUT.svg]        (default: omos_splash.svg beside this script)
       make_omos_splash.py --logo OUT.svg    the manager's logo as a picture: the end picture's letters and tagline on a transparent
                                             640 x 104 strip
       make_omos_splash.py --shapes OUT.hpp  the same logo as outlines (apps/manager/logo_shapes.hpp), which the manager's logo.cpp
                                             has the GPU draw

OXOS builds it into its boot bank: make -C OXOS/kernel flashboot SPLASH=<path to omos_splash.svg> (tools/svg_splash.py turns it into the kernel's vector
scene). Only what that converter supports is used: paths with lines and quadratic curves, polygons, circles, linear gradients, Gaussian-blur glows, strokes.
The animation follows OXOS's (data-oxos-phase): the first picture has the accents in the letters' metal, the last has them green and glowing.

Layout in OXOS's 1280x800 design space (scaled by 0.75 into 640x480, as its splash): letters on a baseline at y 428 with an x-height of 108, the accents
above the two o's, the tagline below.
"""
import math
import os
import re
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
    svg = build()
    svg = svg.replace('<rect width="640" height="480" fill="#000000"/>\n', "")
    svg = re.sub(r'<!-- The start picture.*?</g>\n', "", svg, flags=re.S)
    height = 180.0
    width = height * 640 / 104
    svg = svg.replace('width="640" height="480" viewBox="0 0 640 480"',
                      f'width="640" height="104" viewBox="{320 - width / 2:.2f} 130 {width:.2f} {height:.2f}"', 1)
    return svg.replace('aria-label="OMOS"', 'aria-label="OMOS logo"', 1)


# --- The logo as outlines for the manager

LOGO_SCALE = 0.75 * 104 / 180                # design units to the logo's (640 x 104)
LOGO_TOP = (130 - 240) / 0.75 + 400          # the design y at the logo's top edge
STEPS = 5                                    # chords of a quadratic curve
UNIT = 32                                    # the header's numbers are 32nds of a logo unit


def flatten(d, place):
    """The outlines of an SVG path of M, H, V, L, Q and Z (absolute), each a list of points put through place, and whether it is closed."""
    out, points = [], []
    x = y = 0.0
    for command, rest in re.findall(r"([MHVLQZ])([^MHVLQZ]*)", d):
        n = [float(v) for v in re.findall(r"-?[0-9.]+", rest)]
        if command == "Z":
            if len(points) > 1 and points[-1] == points[0]:
                points.pop()
            out.append((points, True))
            points = []
            continue
        if command == "M":
            if points:
                out.append((points, False))
            points = []
            x, y = n
        elif command == "H":
            x = n[0]
        elif command == "V":
            y = n[0]
        elif command == "L":
            x, y = n
        else:
            for i in range(0, len(n), 4):
                x0, y0 = x, y
                cx, cy, x, y = n[i:i + 4]
                for k in range(1, STEPS):
                    t = k / STEPS
                    points.append(((1 - t) ** 2 * x0 + 2 * t * (1 - t) * cx + t * t * x, (1 - t) ** 2 * y0 + 2 * t * (1 - t) * cy + t * t * y))
                points.append((x, y))
            continue
        points.append((x, y))
    if points:
        out.append((points, False))
    return [([place(px, py) for px, py in line], closed) for line, closed in out]


def halo_profile(steps, reach):
    """The big glow's strength from its middle outwards: a disc of radius 54 blurred by 26 (the SVG's halo), at steps + 1 distances up to reach."""
    radius, sigma, values = 54.0, 26.0, []
    for i in range(steps + 1):
        d, total = reach * i / steps, 0.0
        for a in range(48):
            for b in range(24):
                r, angle = radius * (b + 0.5) / 24, 2 * math.pi * a / 48
                total += r * math.exp(-((r * math.cos(angle) - d) ** 2 + (r * math.sin(angle)) ** 2) / (2 * sigma * sigma))
        values.append(total * (radius / 24) * (2 * math.pi / 48) / (2 * math.pi * sigma * sigma))
    return [max(0.0, v - values[-1]) for v in values]


def build_shapes():
    k = LOGO_SCALE

    def place(x, y):
        return round((320 + (x - 640) * k) * UNIT), round((y - LOGO_TOP) * k * UNIT)

    o1, w_o = letter_o(0.0)
    m, w_m = letter_m(w_o + GAP)
    o2, _ = letter_o(w_o + w_m + 2 * GAP)
    s_x = 2 * w_o + w_m + 3 * GAP
    s_scale = XH / (S_Y1 - S_Y0)
    shift = 640.0 - (s_x + S_W * s_scale) / 2
    letters = [flatten(d, lambda x, y: place(x + shift, y)) for d in (o1, m, o2)]
    letters.append(flatten(OXOS_S, lambda x, y: place(shift + s_x + (x - S_X0) * s_scale, TOP + (y - S_Y0) * s_scale)))
    centres = [shift + w_o / 2, shift + w_o + w_m + 2 * GAP + w_o / 2]
    accents = [[place(*map(float, pair.split(","))) for pair in accent(c).split()] for c in centres]

    text, size = "OPEN MODCHIP OS", 1.1
    width = ((len(text) - 1) * ADVANCE + CELL_W) * size
    x0 = 640.0 - width / 2
    strokes = []
    for i, ch in enumerate(text):
        for stroke in GLYPHS.get(ch, []):
            strokes += flatten(stroke, lambda x, y: place(x0 + (i * ADVANCE + x) * size, 472.0 + y * size))
    left, right, top, bottom, half = x0 - 26, x0 + width + 26, 470.0, 490.6, 0.85
    brackets = [([place(x + 4.6 * way, top + half), place(x + half * way, top + half), place(x + half * way, bottom - half), place(x + 4.6 * way, bottom - half)],
                 False) for x, way in ((left, 1), (right, -1))]

    points, lines = [], []

    def add(outlines):
        start = len(lines)
        for line, closed in outlines:
            lines.append((len(points), len(line), closed))
            points.extend(line)
        return start, len(lines) - start

    groups = [("LETTER", add(letter)) for letter in letters] + [("ACCENT", add([(a, True)])) for a in accents]
    groups += [("TAGLINE", add(strokes)), ("BRACKETS", add(brackets))]
    reach = 116.0
    profile = halo_profile(12, reach)

    def rows(items, per):
        return "\n".join("    " + " ".join(items[i:i + per]) for i in range(0, len(items), per))

    halo = [place(c, TOP - 38) for c in centres]
    return f"""// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's logo as outlines, written by apps/splash/make_omos_splash.py --shapes; edit that, not this. Lengths are in
// 1/{UNIT} of a unit on the logo's 640 x 104 strip.

#pragma once

#include <cstdint>

namespace omos::logo::shapes {{

constexpr float UNIT = 1.0f / {UNIT};

struct Point {{
    int16_t x, y;
}};

struct Line {{
    uint16_t first;  // in POINTS
    uint8_t count;
    bool closed;
}};

enum class Part : uint8_t {{ LETTER, ACCENT, TAGLINE, BRACKETS }};

struct Group {{
    Part part;
    uint8_t first, count;  // in LINES
}};

constexpr Point POINTS[] = {{
{rows([f"{{{x}, {y}}}," for x, y in points], 10)}
}};

constexpr Line LINES[] = {{
{rows([f"{{{a}, {n}, {'true' if c else 'false'}}}," for a, n, c in lines], 8)}
}};

constexpr Group GROUPS[] = {{
{rows([f"{{Part::{part}, {a}, {n}}}," for part, (a, n) in groups], 4)}
}};

// The gradients' ends, top and bottom, in units: the letters' metal and the accents' green.
constexpr float METAL_TOP = {(TOP - 66 - LOGO_TOP) * k:.3f}f, METAL_BOTTOM = {(BASE - LOGO_TOP) * k:.3f}f;
constexpr float GREEN_TOP = {(TOP - 62 - LOGO_TOP) * k:.3f}f, GREEN_BOTTOM = {(TOP - 14 - LOGO_TOP) * k:.3f}f;

// The outlines' and strokes' widths, and the accents' own glow (its blur), in units.
constexpr float OUTLINE_WIDTH = {2 * k:.3f}f, TAGLINE_WIDTH = {1.75 * size * k:.3f}f, BRACKET_WIDTH = {2 * half * k:.3f}f, GLOW_BLUR = {7 * k:.3f}f;

// The big glow behind each accent: its middles, how far it reaches, and its strength at even steps outwards.
constexpr Point HALOS[] = {{{{{halo[0][0]}, {halo[0][1]}}}, {{{halo[1][0]}, {halo[1][1]}}}}};
constexpr float HALO_REACH = {reach * k:.3f}f, HALO_ALPHA = 0.38f;
constexpr float HALO_PROFILE[] = {{{", ".join(f"{v:.3f}f" for v in profile)}}};

}}  // namespace omos::logo::shapes
"""


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "--logo":
        out, text = sys.argv[2], build_logo()
    elif len(sys.argv) == 3 and sys.argv[1] == "--shapes":
        out, text = sys.argv[2], build_shapes()
    else:
        out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "omos_splash.svg")
        text = build()
    with open(out, "w") as f:
        f.write(text)
    print(out)


if __name__ == "__main__":
    main()
