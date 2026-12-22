#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""PROTECTED (settings addendum v0.2, section 6; decision 45). Power cuts during a settings save on the Xenium, end to end in xemu-xenium.
The manager (the usual build, which writes settings) saves its settings (Y: slot 3 becomes the default) and modchip-xenium's cut-after-writes
takes the power at one flash write cycle of that save: the cycle lost, or with cut-tear half applied (a program's low four bits, an erase's
first half). The flash as it was at the cut is then cold-started. (Was omos_cut_test.py, 2026-12-22; docs/testing.md.) The host tests cut
at every write of the settings code (tests/host/test_settings.cpp); this suite cuts the real manager on the emulated chip.

Each cut must leave: the old copy or the new one winning (never the defaults, never a mix), the active slot unchanged byte for byte, the
manager reading the same winner, and its next save working.

usage: test_power_cut.py [--tier standard|full] [--profiles ...] [--only to_b,to_a] [--points N] [--out DIR] [--no-build] [--list]

Scenarios:
  to_b   slot A holds the newest copy (generation 2): the save goes to slot B, one 16 KiB erase at 0x1FC000
  to_a   slot B holds the newest copy (generation 3), A an older one: the save goes to slot A, two 8 KiB erases (0x1F8000, 0x1FA000)
A first run without a cut counts the save's write cycles (report-writes); the cuts then fall on the save's first cycles (protection queries
and the erases), spread through its programs, and on its last cycles (the commit byte): 23 points a scenario. Cuts alternate lost and
torn. Points: standard 4 a scenario (8) on genuine-ice; full every point on genuine-ice and 4 a scenario on openxenium-legacy; --points N
sets the count for every profile (0: every point).
Output: DIR/<profile>/<scenario>/calibrate, .../cut_<N>/{cut,boot}/ and DIR/summary.txt; exit status 0 when every cut passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402

SAVE = H.LIST_START + ["press:Y", "until:settings saved (default)@60", "wait:2"]
BOOT = ["until:READY@120", "wait:1.5"] + ["press:Y", "until:settings saved (default)@60", "wait:2"]
CYCLES = re.compile(r"xenium_flash: (\d+) write cycles")
CUT = re.compile(r"xenium_flash: power cut at write cycle (\d+) \((\w+) = (\w+), (\w+)\)")
LOADED = re.compile(r"OMOS: settings OK from (\w+)")
SAMPLED = 4  # cut points a scenario where the tier samples


def points_for(ctx, profile):
    if ctx.args.points is not None:
        return ctx.args.points
    return 0 if ctx.tier == "full" and profile == "genuine-ice" else SAMPLED


def base_image(new, scenario):
    flash = bytearray(H.genuine_image(new))  # A: generation 2, slot 3 named, no default; B erased
    if scenario == "to_a":
        omos_settings.place(flash, omos_settings.encode(3, 0, 0, 1, {3: "NEWER COPY"}), omos_settings.SLOT_B)
    return bytes(flash)


def winner(flash):
    a, b = omos_settings.read(flash, omos_settings.SLOT_A), omos_settings.read(flash, omos_settings.SLOT_B)
    if a and b:
        d = (b["sequence"] - a["sequence"]) & 0xFFFFFFFF  # wrap-safe; equal generations: A
        newer_b = d != 0 and d < 0x80000000
        return ("B", b) if newer_b else ("A", a)
    return ("A", a) if a else ("B", b) if b else ("DEFAULTS", None)


def cut_points(total, count):
    head = list(range(1, 25, 2))  # protection queries and erase commands come first
    spread = [total * i // 8 for i in range(1, 8)]
    tail = [total - 5, total - 3, total - 1, total]  # the commit byte's program is the last four cycles
    points = sorted({p for p in head + spread + tail if 1 <= p <= total})
    if count and count < len(points):
        step = len(points) / count
        points = sorted({points[int(i * step)] for i in range(count)} | {total})
    return points


def scenario_case(scenario):
    def fn(ctx, profile, where):
        new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"),
                                                                H.FLASHBOOT["xenium"], H.MANAGER_ISO, H.NEW_VERSION))
        os.makedirs(where, exist_ok=True)
        base = base_image(new, scenario)
        start = os.path.join(where, "start.bin")
        open(start, "wb").write(base)
        active, old = winner(base)
        keep = omos_settings.SLOT_A if active == "A" else omos_settings.SLOT_B
        results = []
        # Calibration: the save's write cycles.
        cal = H.boot(start, os.path.join(where, "calibrate"), SAVE, profile, props=("report-writes=on",), save_flash=True)
        distinct = sorted({int(c) for c in CYCLES.findall(cal.xemu)})
        if cal.rc != 0 or "settings saved (default): OK" not in cal.serial or len(distinct) < 2:
            os.remove(start)
            return [(f"{scenario} calibrate", False, f"exit {cal.rc}; counts {distinct}; save line: {'OK' in cal.serial}")]
        before, total_at = distinct[-2], distinct[-1]
        total = total_at - before
        new_slot, new_copy = winner(cal.flash)
        ok = new_slot != active and new_copy and new_copy["sequence"] == old["sequence"] + 1 and new_copy["default"] == 3
        results.append((f"{scenario} calibrate", bool(ok), f"save = cycles {before + 1}-{total_at} ({total}); new copy in {new_slot}"))
        if not ok:
            os.remove(start)
            return results
        for i, k in enumerate(cut_points(total, points_for(ctx, profile))):
            tear = i % 2 == 1
            here = os.path.join(where, f"cut_{k:05d}")
            props = [f"cut-after-writes={before + k}"] + (["cut-tear=on"] if tear else [])
            cut = H.boot(start, os.path.join(here, "cut"), SAVE[:-1], profile, props=props, save_flash=True)  # xemu stops at the cut
            m = CUT.search(cut.xemu)
            if not m or not cut.flash:
                results.append((f"{scenario} cut {k}", False, f"no power cut in xemu.log (exit {cut.rc})"))
                continue
            flash = cut.flash
            slot, got = winner(flash)
            is_old = slot == active and got == old
            is_new = slot != "DEFAULTS" and got is not None and got["sequence"] == old["sequence"] + 1 and got["default"] == 3
            kept = flash[keep:keep + omos_settings.SLOT_SIZE] == base[keep:keep + omos_settings.SLOT_SIZE]
            outside = flash[:omos_settings.SLOT_A] == base[:omos_settings.SLOT_A]
            # Cold start from the flash as the cut left it; the manager must read that winner, and save again.
            cut_image = os.path.join(here, "flash_cut.bin")
            open(cut_image, "wb").write(flash)
            again = H.boot(cut_image, os.path.join(here, "boot"), BOOT, profile, save_flash=True)
            os.remove(cut_image)
            loaded = LOADED.search(again.serial)
            resaved = "settings saved (default): OK" in again.serial and not H.CRASH.search(again.serial)
            after_slot, after_copy = winner(again.flash) if again.flash else ("NONE", None)
            advanced = after_copy is not None and after_copy["sequence"] == got["sequence"] + 1 if got else False
            ok = (is_old or is_new) and kept and outside and loaded is not None and loaded.group(1) == slot and resaved and advanced and again.rc == 0
            results.append((f"{scenario} cut {k}", ok,
                            f"cycle {m.group(1)} {m.group(2)}={m.group(3)} {m.group(4)}: {'old' if is_old else 'new' if is_new else 'NEITHER'} copy "
                            f"in {slot}; active slot kept {kept}; outside kept {outside}; manager read "
                            f"{loaded.group(1) if loaded else None}; next save OK {resaved}, generation advanced {advanced} ({after_slot})"))
            print(f"    {'PASS' if ok else 'FAIL'} {results[-1][0]}: {results[-1][2]}", flush=True)
        os.remove(start)
        return results
    return fn


CASES = [H.Case(s, scenario_case(s), standard=("genuine-ice",), full=("genuine-ice", "openxenium-legacy"), retry=False) for s in ("to_b", "to_a")]

if __name__ == "__main__":
    options = lambda ap: ap.add_argument("--points", type=int, help="cut points a scenario on every profile (0: every point)")
    sys.exit(H.suite_main("power_cut", __doc__, CASES, ["manager", "flashboot", "stock"], options=options))
