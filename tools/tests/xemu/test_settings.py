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
  newer_keep      PROTECTED (decision 63) copy A OMOS's (default slot 3), copy B whole but saved by a newer OMOS: a message names it; KEEP (the
                  first answer): no auto-boot, every change refused with a notice, the flash the same byte for byte, and the bank boots
  newer_reset     PROTECTED (decision 63) the same chip: RESET asks again with NO first (nothing written), a restart asks again, YES: the settings
                  are the defaults, only TSOP is listed, after a restart too (decision 65), and every byte outside the settings is kept
  newer_backup    PROTECTED (decisions 48 and 63) Xenium: as newer_reset, with an EEPROM backup this OMOS can read: the reset keeps it byte for byte
  upgrade_010     PROTECTED (decision 63) 0.1.0's settings byte for byte: its auto-boot, banks, names, hashes and layout, before and after a save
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


def newer_copy(flash, eeprom=None):
    """A whole settings copy in slot B as OMOS "0.3.0" might write it, auto-boot on: envelope version 2 (Xenium, layout 2) or record version 2.
    eeprom: record version 2 in a version 1 envelope that holds this backup."""
    _, slot, _, envelope = omos_settings.sectors(len(flash))
    record = bytearray(omos_settings.encode(9, 2 if envelope else 0, 3, 1, {3: "NEWER"}))
    record[20:25] = b"0.3.0"
    if eeprom or not envelope:
        record[4] = 2
    record[12:16] = struct.pack("<I", zlib.crc32(bytes(record[16:])))
    omos_settings.place(flash, bytes(record), slot, eeprom=eeprom)
    if envelope and not eeprom:
        flash[slot + 4] = 2
        struct.pack_into("<I", flash, slot + 0x3C, zlib.crc32(bytes(flash[slot:slot + 0x3C])))


NEWER_ASKED = "OMOS: settings: saved by omos 0.3.0: asking"


def newer_case(case):
    """PROTECTED (decision 63): settings of a newer OMOS on the chip, beside an older copy that names an auto-boot bank."""
    def fn(ctx, profile, where):
        chip, im = H.chip_of(profile), ctx.images
        banks = {3: im.file(3), 4: im.file(4), 8: im.file(8)} if chip == "xenium" else {3: im.file(3)}
        eeprom = omos_settings.synthetic_eeprom(1) if case == "newer_backup" else None
        start = H.pack_image(where + "_start.bin", chip=chip, banks=banks, patch=lambda flash: newer_copy(flash, eeprom),
                             settings={"layout": 2 if chip == "xenium" else 0, "default": 3, "timeout": 1, "names": {3: "Red"}})
        before = open(start, "rb").read()
        if case == "newer_keep":
            # A on the first answer; then each change is refused with a notice; then the bank boots.
            steps = H.LIST_START + ["press:A", "until:the newer OMOS's settings are kept@10", "wait:0.5", "shot:kept",
                                    "press:Y", "until:AUTO-BOOT refused@10", "wait:0.5", "shot:refused", "press:A", "wait:0.5",
                                    "press:X", "until:RENAME refused@10", "wait:0.5", "press:A", "wait:0.5",
                                    "tool:ERASE THIS BANK", "until:ERASE THIS BANK refused@10", "wait:0.5", "press:A", "wait:0.5",
                                    "tool:ADD A BIOS", "until:ADD A BIOS refused@10", "wait:0.5", "press:A", "wait:0.5",
                                    "press:A", "until:boot slot 3@15"] + H.BOOTED_STEPS
        else:
            # RESET; the second question's first answer is NO; then again (a restart asks again), and YES.
            ask = ["press:DOWN", "wait:0.5", "press:A", "until:reset: asking again@10", "wait:0.5"]
            steps = H.LIST_START + ask + ["shot:sure", "press:A", "until:the newer OMOS's settings are kept@10", "wait:1",
                                          "reset", "until:asking@120", "until:READY@120", "wait:1.5"] + ask + \
                ["press:DOWN", "wait:0.5", "press:A", "until:settings reset: OK@60", "wait:1.5", "shot:reset", "press:A", "wait:1", "shot:list_after",
                 "reset", "until:READY@120", "wait:1.5", "shot:list_after_reset"]
        run = H.boot(start, where, steps, profile, save_flash=True, kernel_map=H.FLASHBOOT_DIR[chip], window=ctx.window, timeout=300)
        os.remove(start)
        if H.panic(run):
            return False, H.panic(run)
        serial, after = run.serial, run.flash
        a, b, size, _ = omos_settings.sectors(len(before))
        asked = serial.count(NEWER_ASKED)
        shown = sorted({int(s) for s in re.findall(r"OMOS: bank (\d+): OK used", serial)})
        silent = "auto-boot slot" not in serial and "auto-boot: off, the settings are from a newer OMOS" in serial
        listed = shown == ([3, 4, 8] if chip == "xenium" else [3])
        if case == "newer_keep":
            kept, found = after == before, H.splash_slot(im, where, im.colours)
            ok = asked == 1 and silent and listed and kept and found == 3 and "settings saved" not in serial and "OMOS: erase" not in serial
            return ok, f"asked {asked}, no auto-boot {silent}, banks {shown}; every change refused, the whole flash kept {kept}; slot {found} booted"
        no_first = serial.find("settings reset:") > serial.rfind(NEWER_ASKED) > serial.find("the newer OMOS's settings are kept") > 0
        outside = after[:a] == before[:a] and after[b + size:] == before[b + size:]
        copies = [omos_settings.read(after, at) for at in (a, b)]
        good = [c for c in copies if c]
        erased = [after[at:at + size] == b"\xFF" * size for at in (a, b)]
        clean = sum(erased) == 1 and len(good) == 1
        hidden = {slot: omos_settings.NO_RECORD_MARK for slot in ([3, 4, 5, 6] if chip == "xenium" else [3])}
        defaults = all(c["layout"] == 0 and c["default"] == 0 and not any(c["names"].values()) and c["hashes"] == hidden for c in good)
        # Only TSOP is listed (decision 65), at once and after a restart: no bank is read again.
        only_tsop = "OMOS: bank " not in serial[serial.find("settings reset: OK"):] and serial.count("READY") == 3
        # The backup: kept byte for byte when it can be read, else no byte of one in the slots.
        area = [after[at + 0x3E00:at + 0x3F00] for at in (a, b)] if chip == "xenium" else []
        backup = sorted(area) == sorted([eeprom or b"\xFF" * 256, b"\xFF" * 256]) if area else True
        flags = all(bool(c["flags"] & omos_settings.FLAG_EEPROM) == bool(eeprom) for c in good if chip == "xenium")
        ok = asked == 2 and silent and no_first and only_tsop and outside and clean and defaults and backup and flags
        return ok, (f"asked at both starts {asked == 2}, NO first kept them {no_first}; reset: defaults only {clean and defaults}, only TSOP listed {only_tsop}; every byte outside the "
                    f"settings kept {outside}; the backup {'kept' if eeprom else 'gone'} as asked {backup and flags}")
    return fn


def upgrade_010(ctx, profile, where):
    """PROTECTED (decision 63): 0.1.0's settings, byte for byte (tests/host/settings_010.hpp), under this OMOS: auto-boot, every bank, and after
    a save (a rename of slot 3 to the same name) every name, hash and the layout as they were."""
    chip, im = H.chip_of(profile), ctx.images
    source = open(os.path.join(H.OMOS, "tests", "host", "settings_010.hpp")).read()
    golden = {name: bytes(int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})\b", body))
              for name, body in re.findall(r"uint8_t (\w+)\[\d+\] = \{(.*?)\};", source, re.S)}
    record = golden["RECORD_010_XENIUM" if chip == "xenium" else "RECORD_010_ALADDIN"]

    def place(flash):
        a, b, size, envelope = omos_settings.sectors(len(flash))
        flash[a:a + size] = flash[b:b + size] = b"\xFF" * size
        if envelope:
            flash[a:a + 64], flash[a + 64:a + 64 + 512], flash[a + size - 1] = golden["ENVELOPE_010_HEADER"], record, 0
        else:
            flash[a:a + 512] = record

    banks = {3: im.file(3), 4: im.file(4), 8: im.file(8)} if chip == "xenium" else {3: im.file(3)}
    start = H.pack_image(where + "_start.bin", chip=chip, banks=banks, patch=place, settings={"layout": 2} if chip == "xenium" else {})
    before, default = open(start, "rb").read(), 4 if chip == "xenium" else 3
    steps = [f"until:auto-boot slot {default} in 9 s@120", "press:B", "until:auto-boot cancelled@15"] + H.LIST_START + [
        "press:X", "wait:0.5", "press:START", "until:settings saved (rename): OK@60", "wait:1", "shot:renamed"]
    run = H.boot(start, where, steps, profile, save_flash=True, window=ctx.window, timeout=300)
    os.remove(start)
    if H.panic(run):
        return False, H.panic(run)
    a, b, _, _ = omos_settings.sectors(len(before))
    old, new = omos_settings.read(before, a), omos_settings.read(run.flash, b)
    same = bool(old and new) and all(old[k] == new[k] for k in ("layout", "default", "timeout", "names", "hashes")) and new["sequence"] == 8
    shown = sorted({int(s) for s in re.findall(r"OMOS: bank (\d+): OK used", run.serial)})
    untouched = run.flash[:b] == before[:b]
    ok = same and shown == sorted(banks) and untouched and "asking" not in run.serial and "Red OXOS" in old["names"][3]
    return ok, f"auto-boot slot {default} offered; banks {shown}; names, hashes, layout and auto-boot kept by a save {same}; the banks untouched {untouched}"


def foreign_change(ctx, profile, where):
    new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"),
                                                            H.FLASHBOOT["xenium"], H.MANAGER_ISO, H.NEW_VERSION))
    before = genuine_start(new, "foreign")
    start = where + "_start.bin"
    os.makedirs(os.path.dirname(start), exist_ok=True)
    open(start, "wb").write(before)
    erase = ["tool:ERASE THIS BANK"] + H.YES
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
    H.Case("newer_keep", newer_case("newer_keep"), standard=GENUINE + A, full=H.ALL),
    H.Case("newer_reset", newer_case("newer_reset"), standard=GENUINE + A, full=H.ALL),
    H.Case("newer_backup", newer_case("newer_backup"), standard=GENUINE, full=H.XENIUMS),
    H.Case("upgrade_010", upgrade_010, standard=GENUINE + A, full=H.ALL),
    H.Case("foreign_change", foreign_change, standard=GENUINE),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("settings", __doc__, CASES, ["manager", "flashboot", "stock", "images"]))
