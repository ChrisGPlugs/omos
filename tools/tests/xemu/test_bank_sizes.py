#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Banks of 256 KiB, 512 KiB and 1 MiB, end to end in xemu-resemu (docs/bank_sizes.md): the manager places an image by its file's size,
moves one image or removes the ones the owner picks, and asks once, NO first. Judged from the whole flash the device saves after the run:
the layout, each bank's bytes, its name and recorded hash, auto-boot, and that nothing outside the user banks and the settings changed. A
bank the manager made then boots, judged by the splash its 2BL copied into RAM. The power cuts are test_bank_power_cut.py's.

usage: test_bank_sizes.py [--tier standard|full] [--profiles ...] [--only add_free,...] [--out DIR] [--no-build] [--window] [--list]

Cases (Xenium only; the 1 MB Aladdin has one bank. "3 4 - -" is slots 3 and 4 used, 5 and 6 free):
  list_layouts      a packer-made image of each of the five layouts: its banks, and each one's SHA-256 as the file's
  add_free          3 - - -: a 256 KiB file goes beside slot 3 (into 4), so that a 512 KiB file fits the free pair (8), which then boots
  add_move          - 4 5 -, auto-boot on 4: a 512 KiB file; NO first changes nothing; YES moves slot 4's image to 6 with its name, hash and
                    auto-boot, and writes the file into 7; after a reset the moved image boots by itself
  add_remove        3 4 5 6: a 1 MiB file: the one choice there is (all four) goes straight to the plan; slot 9 then boots
  add_pick          3 4 5 -: a 512 KiB file: the list of images to remove; START does nothing before enough is picked; slot 5 is picked; 8 boots
  replace           3 4 5 -, auto-boot on 3: replaced by a 256 KiB file (it stays in 3), then by a 512 KiB one (placed by the rules): auto-boot
                    moves to the new image each time, and it boots by itself after a reset
  copy_place        3 - 5 -: COPY finds 4, then 6, then is refused with no room, and nothing is written
  copy_512          7 -: COPY of a 512 KiB bank into 8; VERIFY matches
  split             a 1 MiB image, auto-boot on: a 256 KiB file removes it: slot 3 written, the other banks empty, auto-boot off, also after a reset
  move_unknown      - 4 5 -, neither with a recorded hash: OMOS does not move either: the list names them; leaving it writes nothing
  reuse_unrecorded  PROTECTED (decision 65): after a settings reset, old data in every bank: the plan for a 256 KiB file says which data goes; NO
                    writes nothing; YES erases and writes that bank only
  found_banks       PROTECTED (decision 65): both settings copies damaged: the banks are listed as found; a plan over them names them; NO writes
                    nothing; a found bank boots
Output: DIR/<profile>/<case>/ and DIR/summary.txt; exit status 0 when every case passed.
"""
import hashlib, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402

K256, K512, MB = 0x40000, 0x80000, 0x100000
BANKS = {3: (0, K256), 4: (K256, K256), 5: (2 * K256, K256), 6: (3 * K256, K256), 7: (0, K512), 8: (K512, K512), 9: (0, MB)}
NAMES = {3: "Red OXOS", 4: "Blue OXOS", 5: "Amber OXOS", 6: "Purple OXOS", 7: "Teal 512K", 8: "Orange 512K", 9: "Green 1M"}
ADD = ["tool:ADD A BIOS"] + H.TO_FOLDER
WRITTEN = ["until:settings saved (write): OK@120", "wait:1.5", "shot:written", "press:A", "wait:0.5"]
SAME_FOLDER = ["until:browse E:\\OMOS\\BIOS@30", "wait:0.5"]  # the browser opens again where it was
BACK_TO_LIST = ["press:BACK", "wait:0.5"]
CANCEL = ["press:B", "until:auto-boot cancelled@15"]


def newest(flash):
    """The settings copy a boot uses."""
    copies = [c for c in (omos_settings.read(flash, at) for at in (omos_settings.SLOT_A, omos_settings.SLOT_B)) if c]
    return max(copies, key=lambda c: c["sequence"], default=None)


def digest(data):
    return hashlib.sha256(data).digest()[:omos_settings.HASH_BYTES]


class Start:
    """A case's start: its flash image and its disk. banks {slot: the image's slot number in the test images}, files [(name, slot number)]."""

    def __init__(self, ctx, where, layout=0, banks=None, default=0, timeout=2, files=(), patch=None):
        self.ctx, self.where, im = ctx, where, ctx.images
        os.makedirs(os.path.dirname(where), exist_ok=True)
        banks = banks or {}
        self.path = H.pack_image(where + "_start.bin", banks={slot: im.file(n) for slot, n in banks.items()}, patch=patch,
                                 settings={"layout": layout, "default": default, "timeout": timeout, "names": {s: NAMES[n] for s, n in banks.items()}})
        self.flash = open(self.path, "rb").read()
        self.disk = None
        if files:
            self.disk = H.make_disk(where + "_disk.img", [f"{im.file(n)}=E:\\OMOS\\BIOS\\{name}" for name, n in files],
                                    log=os.path.join(ctx.out, "media.log"))

    def run(self, steps, profile):
        try:
            return H.boot(self.path, self.where, steps, profile, disk=self.disk, save_flash=True, kernel_map=H.FLASHBOOT_DIR["xenium"],
                          window=self.ctx.window, timeout=400)
        finally:
            for path in (self.path, self.disk):
                if path and os.path.exists(path):
                    os.remove(path)


def check(im, start, run, layout, banks, default, saves):
    """What is wrong with the flash after the run, [] when nothing: banks {slot: (image's slot number, name)} are the images there must be;
    every other bank of layout is erased. saves: the settings saves the owner's answers led to."""
    if H.panic(run):
        return [H.panic(run)]
    if len(run.flash) != len(start.flash):
        return ["no flash saved by the device"]
    s, wrong = newest(run.flash), []
    if s is None:
        return ["no settings copy"]
    if (s["layout"], s["default"]) != (layout, default):
        wrong.append(f"layout {s['layout']}, auto-boot {s['default']}")
    if s["sequence"] != 1 + saves:
        wrong.append(f"{s['sequence'] - 1} saves, not {saves}")
    for slot in omos_settings.banks(layout):
        at, size = BANKS[slot]
        held = run.flash[at:at + size]
        if slot in banks:
            n, name = banks[slot]
            whole = open(im.file(n), "rb").read()
            if held != whole:
                wrong.append(f"slot {slot} does not hold {im.name(n)}")
            if s["names"][slot] != name or s["hashes"].get(slot) != digest(whole):
                wrong.append(f"slot {slot} named {s['names'][slot]!r}, its hash {'right' if s['hashes'].get(slot) == digest(whole) else 'wrong'}")
        elif held != b"\xFF" * size or s["names"][slot] or slot in s["hashes"]:
            wrong.append(f"slot {slot} is not an empty bank (named {s['names'][slot]!r}, hash {s['hashes'].get(slot)})")
    for slot in set(s["hashes"]) | {slot for slot, name in s["names"].items() if name}:
        if slot not in omos_settings.banks(layout):
            wrong.append(f"slot {slot}, not in the layout, kept a name or a hash")
    if run.flash[MB:omos_settings.SLOT_A] != start.flash[MB:omos_settings.SLOT_A]:
        wrong.append("bytes outside the user banks and the settings changed")
    return wrong


def verdict(wrong, note):
    return not wrong, "; ".join(wrong) if wrong else note


def splash(im, run, want):
    found = H.splash_slot(im, run.where, im.colours)
    return [] if found == want else [f"the splash in RAM is {im.name(found)}'s, not {im.name(want)}'s"]


def says(run, *texts):
    return [f"the log does not say {text!r}" for text in texts if text not in run.serial]


def list_layouts(ctx, profile, where):
    im, results = ctx.images, []
    for layout in range(5):
        slots = omos_settings.banks(layout)
        start = Start(ctx, os.path.join(where, f"layout_{layout}"), layout, {slot: slot for slot in slots})
        run = start.run(H.LIST_START, profile)
        wrong = [H.panic(run)] if H.panic(run) else []
        shown = {int(s): h for s, h in re.findall(r"OMOS: bank (\d+): OK used sha256 ([0-9a-f]+)", run.serial)}
        if sorted(shown) != sorted(slots) or not all(im.sha(slot).startswith(h) for slot, h in shown.items()):
            wrong.append(f"listed {shown}")
        results.append((f"list_layouts {layout}", *verdict(wrong, f"banks {sorted(shown)}, each SHA-256 as its file's")))
    return results


def add_free(ctx, profile, where):
    start = Start(ctx, where, 0, {3: 3}, files=[("1 blue.bin", 4), ("2 teal.bin", 7)])
    steps = H.LIST_START + ADD + ["shot:folder", "press:A"] + H.YES + WRITTEN + ["tool:ADD A BIOS"] + SAME_FOLDER + ["press:DOWN", "press:A"] + H.YES + WRITTEN + \
        ["until:bank 8: OK used@60", "shot:list_after", "press:DOWN:2", "press:A", "until:boot slot 8@15"] + H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 2, {3: (3, NAMES[3]), 4: (4, "1 blue"), 8: (7, "2 teal")}, 0, 4) + splash(ctx.images, run, 7)
    return verdict(wrong + says(run, "NOTHING IS LOST."), "256 KiB into 4, 512 KiB into the free pair (8), which booted; slot 3 kept")


def add_move(ctx, profile, where):
    start = Start(ctx, where, 0, {4: 4, 5: 5}, default=4, files=[("teal.bin", 7)])
    steps = ["until:auto-boot slot 4@120"] + CANCEL + H.LIST_START + ADD + ["press:A"] + H.NO + ["press:A"] + H.YES + WRITTEN + \
        ["wait:2", "shot:list_after", "reset", "until:auto-boot slot 6@120", "until:boot slot 6@15"] + H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 1, {7: (7, "teal"), 5: (5, NAMES[5]), 6: (4, NAMES[4])}, 6, 3) + splash(ctx.images, run, 4)
    wrong += says(run, 'MOVE "Blue OXOS" FROM SLOT 4 TO SLOT 6. AUTO-BOOT MOVES WITH IT', 'WRITE "teal" INTO SLOT 7', "OMOS: moved 4 -> 6")
    return verdict(wrong, "NO changed nothing; the image moved 4 -> 6 with its name, hash and auto-boot, the file is in 7; the moved image booted by itself")


def add_remove(ctx, profile, where):
    start = Start(ctx, where, 0, {3: 3, 4: 4, 5: 5, 6: 6}, files=[("green.bin", 9)])
    steps = H.LIST_START + ADD + ["press:A"] + H.YES + WRITTEN + ["until:bank 9: OK used@60", "shot:list_after", "press:A", "until:boot slot 9@15"] + \
        H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 4, {9: (9, "green")}, 0, 2) + splash(ctx.images, run, 9)
    wrong += says(run, "4 IMAGES ARE LOST.", *[f'"{NAMES[slot]}" (SLOT {slot})' for slot in (3, 4, 5, 6)])
    wrong += ["the removal list was shown with one choice"] if "pick what to remove" in run.serial else []
    return verdict(wrong, "the plan named all four images; slot 9 holds the 1 MiB file and booted")


def add_pick(ctx, profile, where):
    start = Start(ctx, where, 0, {3: 3, 4: 4, 5: 5}, files=[("teal.bin", 7)])
    steps = H.LIST_START + ADD + ["press:A", "until:pick what to remove: slots 3@30", "wait:0.5", "shot:pick", "press:START",
                                  "wait:1", "press:DOWN:2", "press:A", "until:picked: slots 5@10", "wait:0.5", "shot:picked",
                                  "press:START"] + H.YES + WRITTEN + \
        ["until:bank 8: OK used@60", "shot:list_after", "press:DOWN:2", "press:A", "until:boot slot 8@15"] + H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 2, {3: (3, NAMES[3]), 4: (4, NAMES[4]), 8: (7, "teal")}, 0, 2) + splash(ctx.images, run, 7)
    early = run.serial.find("OMOS: plan: ADD")
    if not 0 < run.serial.find("OMOS: picked:") < early:
        wrong.append("a plan was shown before enough was picked")
    return verdict(wrong + says(run, "slots 3, 4, 5: PICK 256 KB MORE", "picked: slots 5: ENOUGH ROOM", 'REMOVE "Amber OXOS" (SLOT 5)', "1 IMAGE IS LOST."), "START waited for enough room; slot 5 removed, 3 and 4 kept, 8 booted")


def replace(ctx, profile, where):
    start = Start(ctx, where, 0, {3: 3, 4: 4, 5: 5}, default=3, files=[("1 purple.bin", 6), ("2 teal.bin", 7)])
    tool = ["tool:REPLACE THIS BIOS"]
    steps = ["until:auto-boot slot 3@120"] + CANCEL + H.LIST_START + tool + H.TO_FOLDER + ["press:A"] + H.YES + ["until:write 3 from@120"] + WRITTEN + \
        ["until:bank 3: OK used@60"] + tool + SAME_FOLDER + ["press:DOWN", "press:A"] + H.YES + ["until:write 7 from@120"] + WRITTEN + \
        ["wait:2", "shot:list_after", "reset", "until:auto-boot slot 7@120", "until:boot slot 7@15"] + H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 1, {7: (7, "2 teal"), 5: (5, NAMES[5]), 6: (4, NAMES[4])}, 7, 5) + splash(ctx.images, run, 7)
    if run.serial.count("AUTO-BOOT MOVES TO THE NEW IMAGE.") != 2:
        wrong.append("the plans do not both say that auto-boot moves to the new image")
    if not re.search(r"write 3 from .*\r?\n.*settings saved \(write\): OK.*default 3", run.serial):
        wrong.append("auto-boot was not on slot 3 after the first replacement")
    return verdict(wrong, "the same size stayed in 3, the 512 KiB file went into 7 (slot 4's image moved to 6); auto-boot followed both times and booted")


def copy_place(ctx, profile, where):
    start = Start(ctx, where, 0, {3: 3, 5: 5})
    copy = ["tool:COPY THIS BIOS"] + H.YES
    steps = H.LIST_START + copy + ["until:copy 3 -> 4: OK@120", "until:settings saved (copy): OK@30", "wait:1", "press:A", "until:bank 4: OK used@60"] + \
        copy + ["until:copy 3 -> 6: OK@120", "until:settings saved (copy): OK@30", "wait:1", "press:A", "until:bank 6: OK used@60"] + \
        ["tool:COPY THIS BIOS", "until:copy: no room for slot 3@10", "wait:1", "shot:refused", "press:A", "wait:1"]
    run = start.run(steps, profile)
    red = (3, NAMES[3])
    wrong = check(ctx.images, start, run, 0, {3: red, 4: red, 5: (5, NAMES[5]), 6: red}, 0, 4)
    return verdict(wrong, "copied into 4, then 6; refused with no room, nothing written")


def copy_512(ctx, profile, where):
    start = Start(ctx, where, 1, {7: 7})
    steps = H.LIST_START + ["tool:COPY THIS BIOS"] + H.YES + ["until:copy 7 -> 8: OK@120", "until:settings saved (copy): OK@30", "wait:1", "press:A",
                                                              "until:bank 8: OK used@60", "press:DOWN", "tool:VERIFY AGAINST ITS RECORD", "wait:0.5",
                                                              "press:A", "until:verify 8: MATCHES ITS RECORD@60", "wait:1", "shot:verified", "press:A"]
    run = start.run(steps, profile)
    return verdict(check(ctx.images, start, run, 3, {7: (7, NAMES[7]), 8: (7, NAMES[7])}, 0, 2), "512 KiB copied into 8 whole, VERIFY matches")


def split(ctx, profile, where):
    start = Start(ctx, where, 4, {9: 9}, default=9, files=[("blue.bin", 4)])
    steps = ["until:auto-boot slot 9@120"] + CANCEL + H.LIST_START + ADD + ["press:A"] + H.YES + WRITTEN + \
        ["until:bank 6: OK empty@60", "shot:list_after", "reset", "until:READY@120", "wait:5", "shot:after_reset"]
    run = start.run(steps, profile)
    wrong = check(ctx.images, start, run, 0, {3: (4, "blue")}, 0, 2)
    wrong += says(run, 'AUTO-BOOT WAS ON "Green 1M" (SLOT 9): IT IS TURNED OFF.', "1 IMAGE IS LOST.")
    wrong += ["it booted after the reset"] if "OMOS: boot slot" in run.serial else []
    return verdict(wrong, "slot 3 written, 4, 5 and 6 empty, auto-boot off, nothing boots by itself after a reset")


def move_unknown(ctx, profile, where):
    def no_hashes(flash):
        omos_settings.place(flash, omos_settings.encode(1, 0, 0, 2, {4: NAMES[4]}), omos_settings.SLOT_A)

    start = Start(ctx, where, 0, {4: 4, 5: 5}, files=[("teal.bin", 7)], patch=no_hashes)
    steps = H.LIST_START + ADD + ["press:A", "until:pick what to remove: slots 4@30", "wait:0.5", "shot:pick", "press:START", "wait:1", "press:B",
                                  "until:pick: left@10", "wait:0.5"] + BACK_TO_LIST + ["shot:list_after"]
    run = start.run(steps, profile)
    wrong = [H.panic(run)] if H.panic(run) else []
    wrong += ["the flash changed"] if run.flash and run.flash != start.flash else []
    wrong += says(run, 'SLOT 4 "Blue OXOS"', "SLOT 5 (NO NAME)", "MAY BE HALF OF A LARGER IMAGE, SO OMOS DOES NOT MOVE IT")
    wrong += ["a plan was shown"] if "OMOS: plan: " in run.serial else []
    return verdict(wrong, "neither image was offered to move; the list named both; leaving it wrote nothing")


def reuse_unrecorded(ctx, profile, where):
    hidden = {slot: omos_settings.NO_RECORD_MARK for slot in (3, 4, 5, 6)}

    def as_reset(flash):
        omos_settings.place(flash, omos_settings.encode(1, 0, 0, 2, {}, hidden), omos_settings.SLOT_A)

    start = Start(ctx, where, 0, {3: 3, 4: 4, 5: 5, 6: 6}, files=[("orange.bin", 8), ("purple.bin", 6)], patch=as_reset)
    steps = H.LIST_START + ADD + ["press:DOWN", "press:A"] + H.NO + ["press:A"] + H.YES + WRITTEN + ["until:bank 3: OK used@60", "shot:list_after"]
    run = start.run(steps, profile)
    if H.panic(run):
        return False, H.panic(run)
    s, wrong = newest(run.flash), []
    before_add = run.serial[:run.serial.find("OMOS: tools:")]
    wrong += ["a bank was listed after the reset"] if re.search(r"OMOS: bank \d", before_add) else []
    im = open(ctx.images.file(6), "rb").read()
    wrong += [] if run.flash[:K256] == im else ["slot 3 does not hold the file"]
    wrong += [] if run.flash[K256:omos_settings.SLOT_A] == start.flash[K256:omos_settings.SLOT_A] else ["bytes outside slot 3 changed"]
    want = {**{slot: omos_settings.NO_RECORD_MARK for slot in (4, 5, 6)}, 3: digest(im)}
    wrong += [] if s and s["sequence"] == 3 and s["hashes"] == want and s["names"][3] == "purple" else [f"settings {s}"]
    wrong += says(run, "THIS SPACE HOLDS DATA OMOS HAS NO RECORD OF; IT WILL BE ERASED: SLOT 3")
    return verdict(wrong, "only TSOP listed; the plan named slot 3's old data; NO wrote nothing, YES wrote slot 3 only; 4-6 still unlisted, unchanged")


def found_banks(ctx, profile, where):
    def damage(flash):
        flash[omos_settings.SLOT_A + omos_settings.ENVELOPE_PAYLOAD + 40] ^= 0x5A

    start = Start(ctx, where, 0, {3: 3, 4: 4}, default=4, files=[("green.bin", 9)], patch=damage)
    steps = H.LIST_START + ADD + ["press:A"] + H.NO + BACK_TO_LIST + ["press:DOWN", "press:A", "until:boot slot 4@15"] + H.BOOTED_STEPS
    run = start.run(steps, profile)
    wrong = ([H.panic(run)] if H.panic(run) else []) + splash(ctx.images, run, 4)
    wrong += ["the flash changed"] if run.flash and run.flash != start.flash else []
    wrong += ["auto-boot without settings"] if "auto-boot slot" in run.serial else []
    wrong += says(run, "bank 3: OK used", "bank 4: OK used", "SLOT 3 (FOUND, NO RECORD) WILL BE ERASED.", "SLOT 4 (FOUND, NO RECORD) WILL BE ERASED.")
    return verdict(wrong, "both banks listed as found, named by the plan; NO wrote nothing; slot 4 booted")


X, XEMU, GENUINE = H.XENIUMS, ("xemu",), ("genuine-ice",)
CASES = [
    H.Case("list_layouts", list_layouts, standard=XEMU, full=X),
    H.Case("add_free", add_free, standard=X),
    H.Case("add_move", add_move, standard=GENUINE, full=X),
    H.Case("add_remove", add_remove, standard=X),
    H.Case("add_pick", add_pick, standard=XEMU, full=X),
    H.Case("replace", replace, standard=XEMU, full=X),
    H.Case("copy_place", copy_place, standard=XEMU, full=X),
    H.Case("copy_512", copy_512, standard=XEMU, full=X),
    H.Case("split", split, standard=GENUINE, full=X),
    H.Case("move_unknown", move_unknown, standard=XEMU, full=X),
    H.Case("reuse_unrecorded", reuse_unrecorded, standard=GENUINE, full=X),
    H.Case("found_banks", found_banks, standard=XEMU, full=X),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("bank_sizes", __doc__, CASES, ["manager", "flashboot", "stock", "images"]))
