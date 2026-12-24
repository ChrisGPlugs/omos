#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""PROTECTED (decision 62). The power goes while the auto-boot bank is being written, end to end in xemu-resemu: at the next start OMOS must
not boot the half-written bank by itself. OMOS 0.1.0 did: it wrote the bank first and the settings after, and only checked that the
auto-boot bank was not empty. The devices' cut-after-writes takes the power at one flash write cycle of the operation: the cycle lost, or
with cut-tear half applied. The flash as it was at the cut is then cold-started. The host tests cut at every write cycle of the same code,
erases included (tests/host/test_bank_change.cpp); this suite cuts the real manager on the emulated chips.

usage: test_bank_power_cut.py [--tier standard|full] [--profiles ...] [--only write_auto,copy_auto] [--points N] [--out DIR] [--no-build]
                              [--window] [--list]

Cases (slot 3 holds an image and is the auto-boot bank):
  write_auto  another image is written over slot 3 from the hard disk (START, WRITE)
  copy_auto   Xenium: slot 4 is copied over slot 3
A first run without a cut counts the operation's write cycles, and checks that auto-boot is back on slot 3 at the end. The cuts then fall
inside it: standard 2 points and full 4 points a case (--points N: N), the last on the operation's very last cycle. After each cut:
  - slot 3 half-written, or not recorded as finished: the manager does not auto-boot it, A does not boot it, Y does not make it the
    auto-boot bank, and writing it again (write_auto) or copying it again (copy_auto) finishes it, after which Y does;
  - the operation finished: slot 3 holds the whole new image and auto-boots;
  - every other user bank is unchanged.
Output: DIR/<profile>/<case>/calibrate, .../cut_<N>/{cut,boot}/ and DIR/summary.txt; exit status 0 when every cut passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402

BANK = {"xenium": 0x000000, "aladdin": 0x080000}  # where slot 3 starts
SIZE = 0x40000
CYCLES = re.compile(r"(?:xenium|aladdin)_flash: (\d+) write cycles")
CUT = re.compile(r"(?:xenium|aladdin)_flash: power cut at write cycle (\d+) \((\w+) = (\w+), (\w+)\)")
CANCEL = ["until:auto-boot slot 3@120", "press:B", "until:auto-boot cancelled@15"]
DO = {"write_auto": ["press:START", "wait:0.5", "press:A", "until:browse: sources@30", "wait:0.5", "press:DOWN", "press:A", "press:A", "press:A",
                     "until:browse E:\\OMOS\\BIOS: 1 items@20", "wait:0.5", "press:A", "wait:0.5", "shot:confirm", "press:A"],
      "copy_auto": ["press:DOWN", "press:START", "wait:0.5", "press:DOWN", "press:A", "wait:0.5", "press:A", "wait:0.5", "shot:confirm", "press:A"]}
DONE = {"write_auto": ["until:write 3 from@120", "until:settings saved (write)@60", "wait:2", "shot:done", "press:A"],
        "copy_auto": ["until:copy 4 -> 3@120", "until:settings saved (copy)@60", "wait:2", "shot:done", "press:A"]}


READY = ["until:READY@120", "wait:1.5"]  # printed once every bank was read: the reads' flash cycles come before the operation's


def settings_now(flash):
    a_at, b_at, _, _ = omos_settings.sectors(len(flash))
    a, b = omos_settings.read(flash, a_at), omos_settings.read(flash, b_at)
    if a and b:
        d = (b["sequence"] - a["sequence"]) & 0xFFFFFFFF
        return b if d != 0 and d < 0x80000000 else a
    return a or b


def bank(flash, chip):
    return flash[BANK[chip]:BANK[chip] + SIZE]


def others(flash, chip):
    """The other user banks (the Aladdin has none)."""
    return flash[SIZE:0x100000] if chip == "xenium" else b""


def points(total, count):
    """count cut points in the operation's total write cycles: spread through it, then its last cycle."""
    return [total * i // count for i in range(1, count)] + [total]


def judge_unfinished(case, run, start, new, chip):
    s = run.serial
    booted = re.search(r"OMOS: auto-boot(?:: booting)? slot 3.*", s)
    if booted:
        return False, f"AUTO-BOOTED A BANK WHOSE WRITE DID NOT FINISH ({booted.group(0).strip()!r})"
    if H.panic(run):
        return False, H.panic(run)
    refused = "OMOS: boot slot 3 refused: not finished" in s and "OMOS: default bank 3 refused: not finished" in s
    after = settings_now(run.flash)
    whole = bank(run.flash, chip) == new and after is not None and after["default"] == 3 and after["hashes"].get(3) == H.hashlib.sha256(new).digest()[:16]
    kept = others(run.flash, chip) == others(start, chip)
    return refused and whole and kept, (f"no auto-boot; A and Y refused {refused}; done again, whole, recorded and auto-boot again by Y {whole}; "
                                        f"other banks kept {kept}")


def power_case(case):
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        im = ctx.images
        banks = {3: im.file(3), 4: im.file(4), 5: im.file(5), 6: im.file(6)} if chip == "xenium" else {3: im.file(3)}
        os.makedirs(where, exist_ok=True)
        start = H.pack_image(os.path.join(where, "start.bin"), chip=chip, banks=banks,
                             settings={"default": 3, "timeout": 5, "names": {3: "Red OXOS"}})
        base = open(start, "rb").read()
        new = open(im.file(4), "rb").read()
        disk = None
        if case == "write_auto":
            disk = H.make_disk(where + "_disk.img", [f"{im.file(4)}=E:\\OMOS\\BIOS\\blue.bin"], log=os.path.join(ctx.out, "media.log"))
        run = lambda image, folder, steps, props=(): H.boot(image, os.path.join(where, folder), steps, profile, props=props, disk=disk,
                                                            save_flash=True, window=ctx.window, timeout=300,
                                                            kernel_map=H.FLASHBOOT_DIR[chip])
        results = []
        try:
            cal = run(start, "calibrate", CANCEL + READY + DO[case] + DONE[case], ("report-writes=on",))
            counts = sorted({int(c) for c in CYCLES.findall(cal.xemu)})
            now = settings_now(cal.flash) if cal.flash else None
            ok = H.panic(cal) is None and len(counts) > 1 and bank(cal.flash, chip) == new and now is not None and now["default"] == 3 \
                and now["hashes"].get(3) == H.hashlib.sha256(new).digest()[:16] and others(cal.flash, chip) == others(base, chip)
            # The operation's first cycle comes after the last count reported before its first long run of writes.
            before = max((c for c in counts if c < counts[-1] - SIZE), default=0)
            total = counts[-1] - before if counts else 0
            results.append((f"{case} without a cut", ok, f"{H.panic(cal) or 'ran'}; cycles {before + 1}-{counts[-1] if counts else 0}; slot 3 whole "
                                                          f"{bool(cal.flash) and bank(cal.flash, chip) == new}, auto-boot {now['default'] if now else None}"))
            if not ok:
                return results
            for i, k in enumerate(points(total, ctx.args.points or (4 if ctx.tier == "full" else 2))):
                tear = i % 2 == 1
                folder = f"cut_{k:07d}"
                cut = run(start, os.path.join(folder, "cut"), CANCEL + READY + DO[case] + DONE[case][:1] + ["wait:30"],
                          [f"cut-after-writes={before + k}"] + (["cut-tear=on"] if tear else []))
                m = CUT.search(cut.xemu)
                if not m or not cut.flash:
                    results.append((f"{case} cut {k}", False, f"no power cut in xemu.log (exit {cut.rc})"))
                    continue
                held = bank(cut.flash, chip)
                state = "old" if held == bank(base, chip) else "new" if held == new else "half-written"
                left = settings_now(cut.flash)
                finished = state == "new" and left is not None and left["default"] == 3 and left["hashes"].get(3) == H.hashlib.sha256(new).digest()[:16]
                image = os.path.join(where, folder, "flash_cut.bin")
                open(image, "wb").write(cut.flash)
                if finished:
                    again = run(image, os.path.join(folder, "boot"), ["until:auto-boot slot 3@120", "until:boot slot 3@30"] + H.BOOTED_STEPS)
                    found = H.splash_slot(im, again.where, im.colours)
                    ok, why = H.panic(again) is None and found == 4, f"auto-boots slot 3, whole: slot {found}'s splash"
                else:
                    steps = READY + ["wait:6", "shot:list", "press:A", "until:boot slot 3 refused: not finished@10", "wait:0.5", "shot:refused",
                                           "press:A", "wait:0.5", "press:Y", "until:default bank 3 refused: not finished@10", "wait:0.5", "press:A",
                                           "wait:0.5"]
                    steps += DO[case] + DONE[case] + ["wait:0.5"] + (["press:UP"] if case == "copy_auto" else []) + ["press:Y", "until:settings saved (default)@60", "wait:2", "shot:list_after"]
                    again = run(image, os.path.join(folder, "boot"), steps)
                    ok, why = judge_unfinished(case, again, base, new, chip)
                os.remove(image)
                results.append((f"{case} cut {k}", ok, f"cycle {m.group(1)} ({m.group(4)}): slot 3 {state}, auto-boot "
                                                       f"{left['default'] if left else None}; {why}"))
                print(f"    {'PASS' if ok else 'FAIL'} {results[-1][0]}: {results[-1][2]}", flush=True)
        finally:
            for path in (start, disk):
                if path and os.path.exists(path):
                    os.remove(path)
        return results
    return fn


CASES = [
    H.Case("write_auto", power_case("write_auto"), standard=H.ALL, full=H.ALL, retry=False),
    H.Case("copy_auto", power_case("copy_auto"), standard=("genuine-ice",), full=H.XENIUMS, retry=False),
]

if __name__ == "__main__":
    options = lambda ap: ap.add_argument("--points", type=int, help="cut points a case on every profile")
    sys.exit(H.suite_main("bank_power_cut", __doc__, CASES, ["manager", "flashboot", "stock", "images"], options=options))
