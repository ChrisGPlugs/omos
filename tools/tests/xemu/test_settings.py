#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The manager's settings, end to end in xemu-resemu: which copy a boot reads, damaged copies, saves into the right slot, refused saves and
another firmware's data. (From omos_m2_test.py, omos_m3_test.py and omos_genuine_test.py, 2026-12-22; docs/testing.md.) The power cuts are
test_power_cut.py's.

usage: test_settings.py [--tier standard|full] [--profiles ...] [--only rename_default,...] [--out DIR] [--no-build] [--window] [--list]

Cases:
  bad_settings    copy A damaged, copy B erased: the defaults (Xenium: four 256 KiB banks; no default bank, no auto-boot)
  newer_damaged   Xenium: copy A good (default slot 4) and copy B newer but damaged: copy A wins, slot 4 auto-boots
  rename_default  PROTECTED (0.0.14, decision 45: slot alternation across a cold boot): X renames slot 3 on the keyboard, Y makes it the
                  default: the two saves land in the two slots in turn (Xenium B 0x1FC000, then A 0x1F8000)
  settings_reset  PROTECTED (as rename_default) Aladdin: the same two saves (0x07F000, 0x07E000); after a system reset the manager reads them
                  back and auto-boots slot 3
  settings        PROTECTED (0.0.9, decision 35: genuine settings did not save, the top-boot sector map) genuine-ice: the two saves land in the
                  settings slots as envelopes and read back; after a reset the manager auto-boots slot 3; nothing else in 0x1C0000-0x1FFFFF
                  changed (the device saves the whole flash)
  save_refused    genuine-ice: copy A newest, an older copy in slot B whose sector will not erase (fail-sector 0x1FC000): the save fails, copy
                  A keeps every byte, and after a reset the manager reads A
  foreign         genuine-ice: copy A OMOS's, slot B another firmware's data: the save stops and asks; B (no) leaves it; after a reset A (yes)
                  replaces it; A keeps every byte and nothing outside B changed
  newer_omos      PROTECTED (decision 63) copy A OMOS's (default slot 3), copy B whole but in a newer format: no auto-boot, Y is not saved, an
                  erase does not start, and the flash keeps every byte
  foreign_change  genuine-ice: as foreign, then banks are erased: the question comes before the bank is touched; slot 4 with B (no) is erased
                  and nothing saved; slot 3 with A (yes) is marked, erased and saved in slot B
Output: DIR/<profile>/<case>/ and DIR/summary.txt; exit status 0 when every case passed.
"""
import os, re, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402

NAMES = {3: "Red OXOS", 4: "Blue OXOS", 8: "Orange 512K"}
SETTINGS = [(omos_settings.SLOT_A, omos_settings.SLOT_A + omos_settings.SLOT_SIZE),
            (omos_settings.SLOT_B, omos_settings.SLOT_B + omos_settings.SLOT_SIZE)]
FAIL_SECTOR = {"save_refused": 0x1FC000}
RENAME = ["press:X", "wait:0.5", "press:A", "press:RIGHT", "press:A", "wait:0.5", "shot:keyboard", "press:START", "until:settings saved (rename)@30",
          "press:Y", "until:settings saved (default)@30", "wait:1", "shot:list_after"]


def damage_xenium_a(data):
    data[omos_settings.SLOT_A + omos_settings.ENVELOPE_PAYLOAD + 40] ^= 0x5A  # a name byte: the payload CRC no longer matches


def newer_damaged(data):
    record = omos_settings.encode(sequence=2, layout=2, default_slot=3, timeout=3, names={3: "newer"})
    omos_settings.place(data, record, omos_settings.SLOT_B)
    data[omos_settings.SLOT_B + omos_settings.ENVELOPE_PAYLOAD + 300] ^= 0x01  # damage it


def damage_aladdin_a(data):
    data[omos_settings.ALADDIN_SECTOR_A + 40] ^= 0x5A  # a name byte: the CRC no longer matches


def image(ctx, chip, key):
    def make():
        im = ctx.images
        path = os.path.join(ctx.out, "images", f"settings_{chip}_{key}.bin")
        if chip == "xenium":
            banks = {3: im.file(3), 4: im.file(4), 8: im.file(8)}
            plans = {"a": dict(settings={"layout": 2, "names": NAMES}),
                     "bad": dict(settings={"layout": 2, "default": 4, "names": NAMES}, patch=damage_xenium_a),
                     "newer": dict(settings={"layout": 2, "default": 4, "timeout": 3, "names": NAMES}, patch=newer_damaged)}
        else:
            banks = {3: im.file(3)}
            plans = {"a": dict(settings={"names": {3: "Red OXOS"}}),
                     "bad": dict(settings={"default": 3, "names": {3: "Red OXOS"}}, patch=damage_aladdin_a)}
        return H.pack_image(path, chip=chip, banks=banks, **plans[key])
    return ctx.once(("settings", chip, key), make)


def manager_case(case):
    """A case judged from the manager's log (the chip's flash is not saved)."""
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        im = ctx.images
        if case == "bad_settings":
            key, steps = "bad", H.LIST_START
        elif case == "newer_damaged":
            key, steps = "newer", ["until:auto-boot slot 4@120", "until:boot slot 4@15"] + H.BOOTED_STEPS
        elif case == "rename_default":
            key, steps = "a", H.LIST_START + RENAME
        else:  # settings_reset
            key, steps = "a", H.LIST_START + RENAME + ["reset", "until:auto-boot slot 3@120", "wait:1", "shot:countdown_after_reset",
                                                       "until:boot slot 3@15"] + H.BOOTED_STEPS
        run = H.boot(image(ctx, chip, key), where, steps, profile, kernel_map=H.FLASHBOOT_DIR[chip], window=ctx.window, timeout=300)
        why = H.panic(run)
        if why:
            return False, why
        serial = run.serial
        shown = sorted({int(s) for s in re.findall(r"OMOS: bank (\d+):", serial)})
        if case == "bad_settings":
            want = [3, 4, 5, 6] if chip == "xenium" else [3]
            ok = "from DEFAULTS (A bad, B bad)" in serial and "layout 0 default 0" in serial and shown == want and "auto-boot" not in serial
            return ok, f"settings from the defaults (copy A damaged): layout 0, banks {shown}, no auto-boot"
        if case == "newer_damaged":
            found = H.splash_slot(im, where, im.colours)
            r = H.xenium_resets(run.xemu)
            ok = found == 4 and r[-1:] == ["4"] and "OMOS: boot slot 4" in serial and "settings OK from A (A good, B bad)" in serial
            return ok, f"0xEF = 4, resets in bank {r}, splash in RAM is slot {found}'s ({im.name(found)}), settings from copy A (B damaged)"
        saves = re.findall(r"settings saved \((\w+)\): (\w+), sector (0x\w+), sequence (\d+)", serial)
        if case == "rename_default":
            # A fresh image holds copy A (sequence 1): the rename goes to B, the default back to A.
            ok = 'rename 3: "Red OXOSAB"' in serial and "default bank 3" in serial and [s[2] for s in saves] == ["0x1fc000", "0x1f8000"] \
                and all(s[1] == "OK" for s in saves)
            return ok, f"saves {saves}"
        after = serial[serial.rfind("OMOS manager"):]
        loaded = re.search(r"OMOS: settings OK from (\w+) .*default 3", after)
        found = H.splash_slot(im, where, im.colours)
        ok = 'rename 3: "Red OXOSAB"' in serial and bool(loaded) and [s[2] for s in saves] == ["0x07f000", "0x07e000"] \
            and all(s[1] == "OK" for s in saves) and found == 3 and serial.count("OMOS manager") == 2
        return ok, f"saves {saves}; after the reset: {loaded.group(0) if loaded else None}; then slot {found}'s splash"
    return fn


def genuine_steps(case):
    if case == "settings":
        # The countdown is 1 s (genuine_image's timeout): the shot comes right after its line, or it lands on the restart into slot 3.
        return H.LIST_START + RENAME + ["reset", "until:auto-boot slot 3@120", "shot:countdown_after_reset", "until:auto-boot: booting@15"]
    if case == "save_refused":
        return H.LIST_START + ["press:Y", "until:settings saved (default)@60", "wait:1.5", "shot:refused", "press:A", "wait:1", "shot:list_after",
                               "reset", "until:READY@120", "wait:1.5", "shot:list_after_reset"]
    asked = "until:settings saved (default): ANOTHER FIRMWARE'S DATA IS THERE@60"
    return H.LIST_START + ["press:Y", asked, "wait:1", "shot:question", "press:B", "wait:1", "shot:refused", "reset", "until:READY@120",
                           "wait:1.5", "press:Y", asked, "wait:1", "press:A", "until:settings saved (replace): OK@60", "wait:1.5", "shot:replaced"]


def genuine_start(new, case):
    if case == "save_refused":
        return H.genuine_image(new, copy_b=True)
    if case == "foreign":
        flash = bytearray(H.genuine_image(new))
        omos_settings.place(flash, omos_settings.encode(2, 0, 0, 1, {3: "STOCK SERIAL"}), omos_settings.SLOT_A, other_slot_omos=False)
        flash[omos_settings.SLOT_B:omos_settings.SLOT_B + omos_settings.SLOT_SIZE] = H.pattern(omos_settings.SLOT_SIZE, 10)
        return bytes(flash)
    return H.genuine_image(new)


def flash_case(case):
    """A case judged from the whole flash the device saved after the run, against the image it started from."""
    def fn(ctx, profile, where):
        new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"),
                                                                H.FLASHBOOT["xenium"], H.MANAGER_ISO, H.NEW_VERSION))
        before = genuine_start(new, case)
        start = where + "_start.bin"
        os.makedirs(os.path.dirname(start), exist_ok=True)
        open(start, "wb").write(before)
        props = (f"fail-sector={FAIL_SECTOR[case]:#x}",) if case in FAIL_SECTOR else ()
        run = H.boot(start, where, genuine_steps(case), profile, props=props, save_flash=True, window=ctx.window)
        os.remove(start)
        after, serial = run.flash, run.serial
        if len(after) != len(before):
            return False, "no flash saved by the device"
        cut = serial.find("OMOS: auto-boot: booting")
        checked = serial if cut < 0 else serial[:cut]
        if H.CRASH.search(checked):
            return False, "a crash on COM1: " + H.CRASH.search(checked).group(0)
        if run.rc != 0:
            return False, f"the steps stopped (exit {run.rc}); see serial.log"
        changes = H.changed_ranges(before, after)
        open(os.path.join(where, "regions.txt"), "w").write("".join(f"changed {a:#08x}-{b:#08x}\n" for a, b in changes) or "nothing changed\n")
        a_kept = after[SETTINGS[0][0]:SETTINGS[0][1]] == before[SETTINGS[0][0]:SETTINGS[0][1]]
        if case == "settings":
            saves = re.findall(r"settings saved \((\w+)\): ([A-Z ]+), sector (0x\w+), sequence (\d+)", serial)
            renamed = re.search(r'OMOS: rename 3: "([^"]*)"', serial)
            copies = [r for r in (omos_settings.read(after, omos_settings.SLOT_A), omos_settings.read(after, omos_settings.SLOT_B)) if r]
            newest = max(copies, key=lambda r: r["sequence"], default=None)
            loaded = re.search(r"OMOS: settings OK from (\w+) .*default 3", serial[serial.rfind("OMOS manager"):])
            ok = (len(saves) == 2 and all(s[1] == "OK" and s[2] in ("0x1f8000", "0x1fc000") for s in saves) and saves[0][2] != saves[1][2]
                  and renamed is not None and newest is not None and newest["default"] == 3 and newest["names"][3] == renamed.group(1)
                  and loaded is not None and H.inside(changes, SETTINGS) and serial.count("OMOS manager") == 2)
            return ok, (f"saves {saves}; the newest record names slot 3 \"{newest['names'][3] if newest else None}\", default "
                        f"{newest['default'] if newest else None}; after the reset: {loaded.group(0) if loaded else None}; changed {changes}")
        if case == "save_refused":
            line = re.search(r"OMOS: settings saved \(default\): ([A-Z ]+), sector", serial)
            loaded = re.search(r"OMOS: settings OK from A .*default 0", serial[serial.rfind("OMOS manager"):])
            ok = line is not None and line.group(1) != "OK" and a_kept and H.inside(changes, [SETTINGS[1]]) and loaded is not None
            return ok, (f"{line.group(0) if line else 'no save line'}; copy A kept: {a_kept}; changed {changes or 'nothing'}; after the reset: "
                        f"{loaded.group(0) if loaded else None}")
        refused = serial.count("settings saved (default): ANOTHER FIRMWARE'S DATA IS THERE")
        told = serial.count("slot B holds another firmware's data")
        agreed = "the owner agreed to replace another firmware's data" in serial and "settings saved (replace): OK" in serial
        b = omos_settings.read(after, omos_settings.SLOT_B)
        ok = refused == 2 and told == 2 and agreed and b is not None and b["sequence"] == 3 and b["default"] == 3 and a_kept \
            and H.inside(changes, [SETTINGS[1]])
        return ok, (f"asked {refused} times, told at boot {told} times, agreed and saved {agreed}; slot B now "
                    f"{'generation %d default %d' % (b['sequence'], b['default']) if b else 'no OMOS copy'}; copy A kept {a_kept}; changed {changes}")
    return fn


def newer_copy(flash):
    """A whole settings copy in slot B as a newer OMOS might write it: envelope version 2 (Xenium) or record version 2 (Aladdin)."""
    _, slot, size, envelope = omos_settings.sectors(len(flash))
    record = bytearray(omos_settings.encode(9, 0, 0, 1, {3: "NEWER"}))
    omos_settings.place(flash, bytes(record), slot)
    struct.pack_into("<H", flash, slot + 4, 2)
    if envelope:
        struct.pack_into("<I", flash, slot + 0x3C, zlib.crc32(bytes(flash[slot:slot + 0x3C])))


def newer_omos(ctx, profile, where):
    chip = H.chip_of(profile)
    start = H.pack_image(where + "_start.bin", chip=chip, banks={3: ctx.images.file(3)}, settings={"default": 3, "timeout": 1, "names": {3: "Red"}},
                         patch=newer_copy)
    before = open(start, "rb").read()
    to_erase = ["press:START", "wait:0.5"] + ["press:DOWN"] * (2 if chip == "xenium" else 1) + ["press:A", "wait:0.5", "shot:confirm", "press:A"]
    steps = H.LIST_START + ["press:Y", "until:settings saved (default): SETTINGS FROM A NEWER OMOS@30", "wait:0.5", "shot:refused", "press:A", "wait:0.5"] \
        + to_erase + ["until:bank 3: before the change: SETTINGS FROM A NEWER OMOS@30", "wait:1.5", "shot:erase_refused"]
    run = H.boot(start, where, steps, profile, save_flash=True, window=ctx.window, timeout=300)
    os.remove(start)
    if H.panic(run):
        return False, H.panic(run)
    kept = run.flash == before
    told = "from a newer OMOS (0: not); nothing is saved over them" in run.serial and "auto-boot: off, the settings are from a newer OMOS" in run.serial
    ok = kept and told and "auto-boot slot" not in run.serial and "OMOS: erase" not in run.serial
    return ok, f"told and no auto-boot {told}; Y and ERASE refused; the whole flash kept {kept}"


def foreign_change(ctx, profile, where):
    new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"),
                                                            H.FLASHBOOT["xenium"], H.MANAGER_ISO, H.NEW_VERSION))
    before = genuine_start(new, "foreign")
    start = where + "_start.bin"
    os.makedirs(os.path.dirname(start), exist_ok=True)
    open(start, "wb").write(before)
    erase = ["press:START", "wait:0.5", "press:DOWN", "press:DOWN", "press:A", "wait:0.5", "press:A"]
    steps = H.LIST_START + ["press:DOWN"] + erase + [
        "until:bank 4: before the change: ANOTHER FIRMWARE'S DATA IS THERE@30", "wait:1", "shot:question", "press:B",
        "until:bank 4: before the change: OK@30", "until:erase 4: OK@60", "until:settings not saved (erase)@10", "wait:1", "press:A",
        "until:bank 4: OK empty@30", "wait:0.5", "press:UP"] + erase + [
        "until:bank 3: before the change: ANOTHER FIRMWARE'S DATA IS THERE@30", "wait:1", "press:A",
        "until:bank 3: before the change: OK@30", "until:erase 3: OK@60", "until:settings saved (erase): OK@30", "wait:1.5"]
    run = H.boot(start, where, steps, profile, save_flash=True, window=ctx.window, timeout=300)
    os.remove(start)
    if H.panic(run):
        return False, H.panic(run)
    after = run.flash
    copies = [omos_settings.read(after, slot) for slot, _ in SETTINGS]
    erased = after[:0x80000] == b"\xFF" * 0x80000 and after[0x80000:0x1F8000] == before[0x80000:0x1F8000]
    clean = [c for c in copies if c and omos_settings.UNFINISHED_MARK not in c["hashes"].values()]
    newest = max((c for c in copies if c), key=lambda c: c["sequence"], default=None)
    marks = ["bank 4: before the change: OK, not marked" in run.serial, "bank 3: before the change: OK, marked not finished" in run.serial]
    ok = all(marks) and erased and newest is not None and newest in clean and newest["names"][3] == "" and all(copies)
    return ok, f"slots 3 and 4 erased, the rest kept {erased}; the newest copy is generation {newest['sequence'] if newest else None}, no mark left"


X, A, GENUINE, LEGACY = H.XENIUMS, ("aladdin1mb",), ("genuine-ice",), ("openxenium-legacy",)
CASES = [
    H.Case("bad_settings", manager_case("bad_settings"), standard=LEGACY + A, full=H.ALL),
    H.Case("newer_damaged", manager_case("newer_damaged"), standard=LEGACY, full=X),
    H.Case("rename_default", manager_case("rename_default"), standard=LEGACY, full=X),
    H.Case("settings_reset", manager_case("settings_reset"), standard=A),
    H.Case("settings", flash_case("settings"), standard=GENUINE),
    H.Case("save_refused", flash_case("save_refused"), standard=GENUINE),
    H.Case("foreign", flash_case("foreign"), standard=GENUINE),
    H.Case("newer_omos", newer_omos, standard=GENUINE + A, full=H.ALL),
    H.Case("foreign_change", foreign_change, standard=GENUINE),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("settings", __doc__, CASES, ["manager", "flashboot", "stock", "images"]))
