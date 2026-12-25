#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""PROTECTED (decision 62). The power goes while the auto-boot bank is being written, end to end in xemu-resemu: at the next start OMOS must
not boot the half-written bank by itself. OMOS 0.1.0 did: it wrote the bank first and the settings after, and only checked that the
auto-boot bank was not empty. The devices' cut-after-writes takes the power at one flash write cycle of the operation: the cycle lost, or
with cut-tear half applied. The flash as it was at the cut is then cold-started. The host tests cut at every write cycle of the same code,
erases included (tests/host/test_bank_change.cpp); this suite cuts the real manager on the emulated chips.

usage: test_bank_power_cut.py [--tier standard|full] [--profiles ...] [--only write_auto,move,...] [--points N] [--out DIR] [--no-build]
                              [--window] [--list]

Cases:
  write_auto    slot 3 holds an image and is the auto-boot bank: another image is written over it from the hard disk (REPLACE THIS BIOS)
  move          Xenium, docs/bank_sizes.md section 4: slots 4 (auto-boot) and 5 used, a 512 KiB file added: slot 4's image moves to 6, the file
                goes into 7. One cut in each of the six steps: the first save, the move, the switch, the erase, the write, the last save
  layout_join   Xenium: four used 256 KiB banks (auto-boot on 3) give way to a 1 MiB file: cuts in the first save, the erase, the write, the last save
  layout_split  Xenium: a 1 MiB image with auto-boot gives way to a 256 KiB file: the same four cuts
A first run without a cut counts the operation's write cycles, and checks its result.
write_auto: standard 2 points and full 4 points (--points N: N), the last on the operation's very last cycle. After each cut:
  - slot 3 half-written, or not recorded as finished: the manager does not auto-boot it, A does not boot it, Y does not make it the
    auto-boot bank, and writing it again finishes it, after which Y does;
  - the operation finished: slot 3 holds the whole new image and auto-boots;
  - every other user bank is unchanged.
The others: one cut in the middle of each step, its cycle lost or half applied in turn (full, move: both). The flash after the cut says which
step it struck. Then:
  - every bank in the list is whole with its own hash, empty, or marked not finished; nothing outside the user banks and the settings changed;
  - move: slot 4's image is listed once, whole, with its name, and it is what auto-boot points at: it boots by itself from the cut flash;
  - join, split: auto-boot is off, or (the first save) still on the old, whole image. After the cut in the write, adding the file again
    finishes the job.
Output: DIR/<profile>/<case>/calibrate, .../cut_<N>/{cut,boot}/ and DIR/summary.txt; exit status 0 when every cut passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402
import test_bank_sizes as B  # noqa: E402

BANK = {"xenium": 0x000000, "aladdin": 0x080000}  # where slot 3 starts
SIZE = 0x40000
CYCLES = re.compile(r"(?:xenium|aladdin)_flash: (\d+) write cycles")
CUT = re.compile(r"(?:xenium|aladdin)_flash: power cut at write cycle (\d+) \((\w+) = (\w+), (\w+)\)")
CANCEL = ["until:auto-boot slot 3@120", "press:B", "until:auto-boot cancelled@15"]
DO = ["tool:REPLACE THIS BIOS"] + H.TO_FOLDER + ["press:A"] + H.YES
AGAIN = ["tool:ADD A BIOS"] + H.TO_FOLDER + ["press:A"] + H.YES  # onto the unfinished bank: it is the only free one
DONE = ["until:write 3 from@120", "until:settings saved (write)@60", "wait:2", "shot:done", "press:A"]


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


def write_auto(ctx, profile, where):
    case = "write_auto"
    chip = H.chip_of(profile)
    im = ctx.images
    banks = {3: im.file(3), 4: im.file(4), 5: im.file(5), 6: im.file(6)} if chip == "xenium" else {3: im.file(3)}
    os.makedirs(where, exist_ok=True)
    start = H.pack_image(os.path.join(where, "start.bin"), chip=chip, banks=banks,
                         settings={"default": 3, "timeout": 5, "names": {3: "Red OXOS"}})
    base = open(start, "rb").read()
    new = open(im.file(4), "rb").read()
    disk = H.make_disk(where + "_disk.img", [f"{im.file(4)}=E:\\OMOS\\BIOS\\blue.bin"], log=os.path.join(ctx.out, "media.log"))
    run = lambda image, folder, steps, props=(): H.boot(image, os.path.join(where, folder), steps, profile, props=props, disk=disk,
                                                        save_flash=True, window=ctx.window, timeout=300,
                                                        kernel_map=H.FLASHBOOT_DIR[chip])
    results = []
    try:
        cal = run(start, "calibrate", CANCEL + READY + DO + DONE, ("report-writes=on",))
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
            cut = run(start, os.path.join(folder, "cut"), CANCEL + READY + DO + DONE[:1] + ["wait:30"],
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
                steps += AGAIN + DONE + ["wait:0.5", "press:Y", "until:settings saved (default)@60", "wait:2", "shot:list_after"]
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


# --- A plan's steps (docs/bank_sizes.md): one cut in the middle of each

PLANS = {  # layout, banks, the auto-boot bank, the file; then the bank it goes into
    "move": dict(layout=0, banks={4: 4, 5: 5}, default=4, file=7, target=7),
    "layout_join": dict(layout=0, banks={3: 3, 4: 4, 5: 5, 6: 6}, default=3, file=9, target=9),
    "layout_split": dict(layout=4, banks={9: 9}, default=9, file=4, target=3),
}


def programmed(data):
    """The write cycles that program data: four for each byte that is not FF."""
    return 4 * (len(data) - data.count(0xFF))


def step_points(case, im, first, total, flash):
    """{step: the write cycle in its middle}, counted back from the operation's last cycle: an erase command takes 6 cycles a sector, a
    program 4 a byte. flash: after the operation; its settings slots hold the last two saves, and the first is as long as they are."""
    a, b = (flash[at:at + omos_settings.SLOT_SIZE] for at in (omos_settings.SLOT_A, omos_settings.SLOT_B))
    newest_is_a = settings_now(flash) == omos_settings.read(flash, omos_settings.SLOT_A)
    last, before = (a, b) if newest_is_a else (b, a)
    plan = PLANS[case]
    size = B.BANKS[plan["target"]][1]
    cost = {"last save": programmed(last) + 12, "write": programmed(open(im.file(plan["file"]), "rb").read()), "erase": size // 0x10000 * 6}
    if case == "move":
        cost["switch"], cost["move"] = programmed(before) + 12, programmed(open(im.file(4), "rb").read())
    points, end = {}, total
    for step, cycles in cost.items():
        points[step] = end - cycles // 2
        end -= cycles
    points["first save"] = (first + end) // 2
    return dict(sorted(points.items(), key=lambda p: p[1]))


def struck(case, im, start, flash):
    """The step the power went in, told from the flash it left."""
    plan, now = PLANS[case], settings_now(flash)
    at, size = B.BANKS[plan["target"]]
    held, new = flash[at:at + size], open(im.file(plan["file"]), "rb").read()
    saves = now["sequence"] - 1
    if saves == 0:
        return "first save"
    if case == "move":
        moved = flash[B.BANKS[6][0]:B.BANKS[6][0] + B.K256] == open(im.file(4), "rb").read()
        if saves == 1:
            return "switch" if moved else "move"
        saves -= 1
    if saves > 1:
        return "done"
    if held == new:
        return "last save"
    # Erasing: every 64 KiB sector is the old one, or erased (a torn erase: its first half).
    old = start[at:at + size]
    return "erase" if all(held[o:o + 0x8000] in (old[o:o + 0x8000], b"\xFF" * 0x8000) and held[o + 0x8000:o + 0x10000] in
                          (old[o + 0x8000:o + 0x10000], b"\xFF" * 0x8000) for o in range(0, size, 0x10000)) else "write"


def whole_or_marked(case, im, start, flash):
    """What is wrong with the banks a cut left, [] when nothing."""
    now, wrong = settings_now(flash), []
    if now is None:
        return ["no settings copy"]
    listed = {}
    for slot in omos_settings.banks(now["layout"]):
        at, size = B.BANKS[slot]
        held, recorded = flash[at:at + size], now["hashes"].get(slot)
        if recorded == omos_settings.UNFINISHED_MARK:
            listed[slot] = "not finished"
        elif recorded is None and held == b"\xFF" * size:
            listed[slot] = "empty"
        elif recorded == B.digest(held):
            listed[slot] = "whole"
        else:
            wrong.append(f"SLOT {slot} IS NEITHER WHOLE, EMPTY NOR MARKED")
    default = now["default"]
    if default and listed.get(default) != "whole":
        wrong.append(f"AUTO-BOOT POINTS AT SLOT {default}: {listed.get(default)}")
    if flash[B.MB:omos_settings.SLOT_A] != start[B.MB:omos_settings.SLOT_A]:
        wrong.append("bytes outside the user banks and the settings changed")
    if case == "move":
        blue, amber = B.digest(open(im.file(4), "rb").read()), B.digest(open(im.file(5), "rb").read())
        places = [slot for slot, state in listed.items() if state == "whole" and now["hashes"][slot] == blue]
        if len(places) != 1 or now["names"][places[0]] != B.NAMES[4] or default != places[0]:
            wrong.append(f"the image to move is in {places}, auto-boot on {default}")
        if listed.get(5) != "whole" or now["hashes"][5] != amber or now["names"][5] != B.NAMES[5]:
            wrong.append("slot 5 changed")
    return wrong


def plan_case(case):
    def fn(ctx, profile, where):
        im, plan = ctx.images, PLANS[case]
        source = B.Start(ctx, os.path.join(where, "plan"), plan["layout"], plan["banks"], plan["default"], 3, [("new.bin", plan["file"])])
        base, results = source.flash, []
        run = lambda image, folder, steps, props=(): H.boot(image, os.path.join(where, folder), steps, profile, props=props, disk=source.disk,
                                                            save_flash=True, window=ctx.window, timeout=300, kernel_map=H.FLASHBOOT_DIR["xenium"])
        cancel = [f"until:auto-boot slot {plan['default']}@120", "press:B", "until:auto-boot cancelled@15"]
        add = ["tool:ADD A BIOS"] + H.TO_FOLDER + ["press:A"] + H.YES
        done = ["until:settings saved (write): OK@180", "wait:1.5", "shot:done"]
        new = open(im.file(plan["file"]), "rb").read()
        at, size = B.BANKS[plan["target"]]

        def finished(flash):
            now = settings_now(flash) if flash else None
            return now is not None and flash[at:at + size] == new and now["hashes"].get(plan["target"]) == B.digest(new) \
                and now["names"][plan["target"]] == "new" and now["default"] == (6 if case == "move" else 0) and not whole_or_marked(case, im, base, flash)

        try:
            cal = run(source.path, "calibrate", cancel + READY + add + done, ("report-writes=on",))
            counts = sorted({int(c) for c in CYCLES.findall(cal.xemu)})
            ok = H.panic(cal) is None and len(counts) > 1 and finished(cal.flash)
            before = max((c for c in counts if c < 100), default=0)  # the start's few cycles
            results.append((f"{case} without a cut", ok, f"{H.panic(cal) or 'ran'}; cycles {before + 1}-{counts[-1] if counts else 0}"))
            if not ok:
                return results
            points = step_points(case, im, before, counts[-1], cal.flash)
            tears = [False, True] if case == "move" and ctx.tier == "full" else [None]
            for i, (step, k) in enumerate((step, k) for step, k in points.items()):
                for tear in tears:
                    tear = i % 2 == 1 if tear is None else tear
                    folder = f"cut_{i + 1}_{step.replace(' ', '_')}" + ("_torn" if tear else "")
                    label = f"{case} cut in the {step}{' (torn)' if tear else ''}"
                    for _ in range(2):
                        cut = run(source.path, os.path.join(folder, "cut"), cancel + READY + add + done[:1] + ["wait:30"],
                                  [f"cut-after-writes={k}"] + (["cut-tear=on"] if tear else []))
                        hit = CUT.search(cut.xemu)
                        if step != "erase" or not hit or not cut.flash or struck(case, im, base, cut.flash) != "write":
                            break
                        # The erase takes under 100 cycles, less than the count's error: aim again from the byte of the write that was struck.
                        k -= programmed(new[:int(hit.group(2), 16) + 1]) + size // 0x10000 * 3
                    if not CUT.search(cut.xemu) or not cut.flash:
                        results.append((label, False, f"no power cut in xemu.log (exit {cut.rc})"))
                        continue
                    wrong, where_cut = whole_or_marked(case, im, base, cut.flash), struck(case, im, base, cut.flash)
                    wrong += [f"the cut struck the {where_cut}"] if where_cut != step else []
                    default = (settings_now(cut.flash) or {"default": 0})["default"]
                    image = os.path.join(where, folder, "flash_cut.bin")
                    open(image, "wb").write(cut.flash)
                    if step == "write":  # the file added again finishes the job
                        steps = ([f"until:auto-boot slot {default}@120", "press:B", "until:auto-boot cancelled@15"] if default else []) + READY + \
                            ["shot:list"] + add + done
                        again = run(image, os.path.join(folder, "boot"), steps)
                        wrong += [] if H.panic(again) is None and finished(again.flash) else [f"not finished by adding the file again ({H.panic(again)})"]
                        after = "adding the file again finished it"
                    elif default:
                        again = run(image, os.path.join(folder, "boot"), [f"until:auto-boot slot {default}@120", f"until:boot slot {default}@30"] + H.BOOTED_STEPS)
                        want = plan["banks"][plan["default"]]
                        wrong += [H.panic(again)] if H.panic(again) else B.splash(im, again, want)
                        after = f"slot {default} booted by itself"
                    else:
                        again = run(image, os.path.join(folder, "boot"), READY + ["wait:6", "shot:list"])
                        wrong += [H.panic(again)] if H.panic(again) else ["IT BOOTED BY ITSELF"] if "OMOS: boot slot" in again.serial else []
                        after = "nothing booted by itself"
                    os.remove(image)
                    results.append((label, not wrong, "; ".join(wrong) if wrong else f"cycle {k}: every bank whole, empty or marked; {after}"))
                    print(f"    {'PASS' if results[-1][1] else 'FAIL'} {label}: {results[-1][2]}", flush=True)
        finally:
            for path in (source.path, source.disk):
                if path and os.path.exists(path):
                    os.remove(path)
        return results
    return fn


CASES = [
    H.Case("write_auto", write_auto, standard=H.ALL, full=H.ALL, retry=False),
    H.Case("move", plan_case("move"), standard=("genuine-ice",), full=H.XENIUMS, retry=False),
    H.Case("layout_join", plan_case("layout_join"), standard=("genuine-ice",), full=H.XENIUMS, retry=False),
    H.Case("layout_split", plan_case("layout_split"), standard=("genuine-ice",), full=H.XENIUMS, retry=False),
]

if __name__ == "__main__":
    options = lambda ap: ap.add_argument("--points", type=int, help="write_auto's cut points on every profile")
    sys.exit(H.suite_main("bank_power_cut", __doc__, CASES, ["manager", "flashboot", "stock", "images"], options=options))
