#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Power cuts during a settings save on the Xenium, end to end in xemu-xenium (settings addendum v0.2, section 6). The manager (the usual
build, which writes settings) saves its settings (Y: slot 3 becomes the default) and modchip-xenium's cut-after-writes takes the power at one
flash write cycle of that save: the cycle lost, or with cut-tear half applied (a program's low four bits, an erase's first half). The flash as
it was at the cut is then cold-started.

Each cut must leave: the old copy or the new one winning (never the defaults, never a mix), the active slot unchanged byte for byte, the
manager reading the same winner, and its next save working.

usage: omos_cut_test.py [--out DIR] [--only to_b,to_a] [--points N] [--no-build]

Scenarios (profile genuine-ice):
  to_b   slot A holds the newest copy (generation 2): the save goes to slot B, one 16 KiB erase at 0x1FC000
  to_a   slot B holds the newest copy (generation 3), A an older one: the save goes to slot A, two 8 KiB erases (0x1F8000, 0x1FA000)
A first run without a cut counts the save's write cycles (report-writes); the cuts then fall on the save's first cycles (protection queries
and the erases), spread through its programs, and on its last cycles (the commit byte). Cuts alternate lost and torn.
Output: DIR/<scenario>/calibrate, DIR/<scenario>/cut_<N>/{cut,boot}/ and DIR/summary.txt. Exit status 0 when every cut passed.
"""
import argparse, os, re, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import omos_flash_test as flash_test  # noqa: E402
import omos_genuine_test as genuine  # noqa: E402
import omos_settings  # noqa: E402

SAVE = genuine.LIST_START + ["press:Y", "until:settings saved (default)@60", "wait:2"]
BOOT = ["until:READY@120", "wait:1.5"] + ["press:Y", "until:settings saved (default)@60", "wait:2"]
CYCLES = re.compile(r"xenium_flash: (\d+) write cycles")
CUT = re.compile(r"xenium_flash: power cut at write cycle (\d+) \((\w+) = (\w+), (\w+)\)")
LOADED = re.compile(r"OMOS: settings OK from (\w+)")


def base_image(made, scenario):
    flash = bytearray(genuine.image(made))  # A: generation 2, slot 3 named, no default; B erased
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


def xemu(start, where, steps, props):
    os.makedirs(where, exist_ok=True)
    cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), start, where, "--serial", "--chip", "xenium", "--steps", ",".join(steps)]
    for p in props:
        cmd += ["--chip-prop", p]
    env = dict(os.environ, OMOS_XENIUM_PROFILE="genuine-ice")
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=900, env=env)
    open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
    time.sleep(0.5)
    read = lambda name: open(os.path.join(where, name), "rb").read().decode("latin-1") if os.path.exists(os.path.join(where, name)) else ""
    return r.returncode, read("serial.log"), read("xemu.log")


def cut_points(total, count):
    head = list(range(1, 25, 2))  # protection queries and erase commands come first
    spread = [total * i // 8 for i in range(1, 8)]
    tail = [total - 5, total - 3, total - 1, total]  # the commit byte's program is the last four cycles
    points = sorted({p for p in head + spread + tail if 1 <= p <= total})
    if count and count < len(points):
        step = len(points) / count
        points = sorted({points[int(i * step)] for i in range(count)} | {total})
    return points


def run_scenario(made, scenario, out, count):
    results = []
    where = os.path.join(out, scenario)
    shutil.rmtree(where, ignore_errors=True)
    os.makedirs(where)
    base = base_image(made, scenario)
    start = os.path.join(where, "start.bin")
    open(start, "wb").write(base)
    active, old = winner(base)
    target = omos_settings.SLOT_B if active == "A" else omos_settings.SLOT_A
    keep = omos_settings.SLOT_A if active == "A" else omos_settings.SLOT_B
    # Calibration: the save's write cycles.
    saved = os.path.join(where, "calibrate", "flash_after.bin")
    rc, serial, log = xemu(start, os.path.join(where, "calibrate"), SAVE, [f"save-path={saved}", "report-writes=on"])
    counts = [int(c) for c in CYCLES.findall(log)]
    distinct = sorted(set(counts))
    if rc != 0 or "settings saved (default): OK" not in serial or len(distinct) < 2:
        return [(f"{scenario} calibrate", False, f"exit {rc}; counts {distinct}; save line: {'OK' in serial}")]
    before, total_at = distinct[-2], distinct[-1]
    total = total_at - before
    after = open(saved, "rb").read()
    new_slot, new = winner(after)
    ok = new_slot != active and new and new["sequence"] == old["sequence"] + 1 and new["default"] == 3
    results.append((f"{scenario} calibrate", bool(ok), f"save = cycles {before + 1}-{total_at} ({total}); new copy in {new_slot}"))
    if not ok:
        return results
    for i, k in enumerate(cut_points(total, count)):
        tear = i % 2 == 1
        here = os.path.join(where, f"cut_{k:05d}")
        cut_flash = os.path.join(here, "flash_cut.bin")
        props = [f"save-path={cut_flash}", f"cut-after-writes={before + k}"] + (["cut-tear=on"] if tear else [])
        rc, serial, log = xemu(start, os.path.join(here, "cut"), SAVE[:-1], props)  # xemu shuts down at the cut, before the line
        m = CUT.search(log)
        if not m or not os.path.exists(cut_flash):
            results.append((f"{scenario} cut {k}", False, f"no power cut in xemu.log (exit {rc})"))
            continue
        flash = open(cut_flash, "rb").read()
        slot, got = winner(flash)
        is_old = slot == active and got == old
        is_new = slot != "DEFAULTS" and got is not None and got["sequence"] == old["sequence"] + 1 and got["default"] == 3
        kept = flash[keep:keep + omos_settings.SLOT_SIZE] == base[keep:keep + omos_settings.SLOT_SIZE]
        outside = flash[:omos_settings.SLOT_A] == base[:omos_settings.SLOT_A]
        # Cold start from the flash as the cut left it; the manager must read that winner, and save again.
        final = os.path.join(here, "flash_final.bin")
        rc2, serial2, _ = xemu(cut_flash, os.path.join(here, "boot"), BOOT, [f"save-path={final}"])
        loaded = LOADED.search(serial2)
        resaved = "settings saved (default): OK" in serial2 and not flash_test.CRASH.search(serial2)
        after_slot, after_copy = winner(open(final, "rb").read()) if os.path.exists(final) else ("NONE", None)
        advanced = after_copy is not None and after_copy["sequence"] == got["sequence"] + 1 if got else False
        ok = (is_old or is_new) and kept and outside and loaded is not None and loaded.group(1) == slot and resaved and advanced and rc2 == 0
        results.append((f"{scenario} cut {k}", ok,
                        f"cycle {m.group(1)} {m.group(2)}={m.group(3)} {m.group(4)}: {'old' if is_old else 'new' if is_new else 'NEITHER'} copy "
                        f"in {slot}; active slot kept {kept}; outside kept {outside}; manager read "
                        f"{loaded.group(1) if loaded else None}; next save OK {resaved}, generation advanced {advanced} ({after_slot})"))
        print(f"  {'PASS' if ok else 'FAIL'} {results[-1][0]}: {results[-1][2]}", flush=True)
    return results


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(genuine.OMOS, "out", "cut"))
    ap.add_argument("--only", default="to_b,to_a")
    ap.add_argument("--points", type=int, default=0, help="at most this many cuts per scenario (0: all of the default points)")
    ap.add_argument("--no-build", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        print("building the manager ...", flush=True)
        manager = os.path.join(genuine.OMOS, "apps", "manager")
        flash_test.run(["make", "-C", manager, "-j8"], os.path.join(out, "build.log"), 1800)
        flash_test.run(["make", "-C", manager, "iso"], os.path.join(out, "build.log"), 600)
    images = os.path.join(out, "images")
    os.makedirs(images, exist_ok=True)

    class Made:
        new = flash_test.pack("xenium", os.path.join(images, "omos_xenium_2mb.bin"), flash_test.FLASHBOOT["xenium"], flash_test.MANAGER_ISO,
                              flash_test.NEW_VERSION)

    results = []
    for scenario in a.only.split(","):
        print(f"{scenario} ...", flush=True)
        results += run_scenario(Made, scenario, out, a.points)
    lines = [f"{'PASS' if ok else 'FAIL'} {name}: {why}" for name, ok, why in results]
    passed = sum(1 for r in results if r[1])
    lines.append(f"{passed}/{len(results)} passed")
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
