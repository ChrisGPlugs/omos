#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Writing a bank from a file, end to end in xemu-resemu: the manager's file browser on a FATX hard disk and on memory units in a front
port, the wrong-size refusal, and the memory-unit layouts other formatters leave. (From omos_m2_test.py and omos_m3_test.py, 2026-12-22;
docs/testing.md.) The fast host test of short memory-unit reads is tests/host/test_memory_units.cpp.

usage: test_media.py [--tier standard|full] [--profiles ...] [--only write_hdd,...] [--out DIR] [--no-build] [--window] [--list]

Cases (Xenium: the image with slots 3, 4 and 8; Aladdin: its one user bank, slot 3):
  write_hdd        a FATX disk holds an image and a file no bank takes (Xenium: 300 KiB; Aladdin: 512 KiB) in E:\\OMOS\\BIOS: that file is refused, the
                   image is written (Xenium: slot 3's image into slot 4; Aladdin: slot 4's into slot 3), its hash recorded, the rescan reads it,
                   and the bank then boots the image's splash
  write_exfat_hdd  the same from an exFAT hard disk, which the kernel shows as the same drives; OXOS's checker and fsck.exfat find the disk whole afterwards
  write_mu         a memory unit in front port 2 holds an image (Xenium: slot 4's; Aladdin: slot 5's): written into slot 3, which then boots its
                   splash
  mu_other_layout  a memory unit whose 8 MB volume sits on a 64 MB device (another formatter's layout): found by search, listed, written from
  mu_leftover      a memory unit formatted over another file system: 33 slots of its top folder hold that file system's bytes before the
                   entries: listed (the slots skipped, with a note), written from
  mu_damaged       a memory unit whose top folder's first entry has bytes no FATX name has, and no folder elsewhere: the browser says why,
                   nothing written
  stick_fat32, stick_exfat, stick_fat16  a stick formatted as a PC does (an MBR; exFAT: a GPT) in the same port, with the image scattered (FAT) or in
                   one piece (exFAT): listed, written from, booted; the stick keeps every byte
  stick_ntfs       a stick with NTFS: the browser says to use FAT32 or exFAT, nothing written
  stick_pulled     a stick pulled out while its 512 KiB image is read: an error, nothing written, and the manager goes on
Output: DIR/<profile>/<case>/ and DIR/summary.txt; exit status 0 when every case passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import harness as H  # noqa: E402
import pc_sticks  # noqa: E402
from test_boot import image  # noqa: E402

# Per chip: (the bank written, the slot whose image the disk holds, its file name, a file no bank takes and its size), and the memory unit's (bank, slot, name).
HDD = {"xenium": (4, 3, "red.bin", "odd 300.bin", 300 * 1024), "aladdin": (3, 4, "blue.bin", "big 512.bin", 512 * 1024)}
MU = {"xenium": (3, 4, "blue.bin"), "aladdin": (3, 5, "green.bin")}
BOOTED = {"xenium": lambda slot: [str(slot)], "aladdin": lambda slot: ["80000"]}


def hdd_steps(chip):
    target, size = HDD[chip][0], HDD[chip][4]
    to_bank = ["press:DOWN"] if target == 4 else []
    return H.LIST_START + to_bank + [
        "tool:REPLACE THIS BIOS", "until:browse: sources@30", "wait:0.5", "shot:sources", "press:DOWN", "press:A",
        "press:A", "press:A", "until:browse E:\\OMOS\\BIOS: 2 items@20", "wait:0.5", "shot:folder", "press:A", f"until:is {size} bytes@10",
        "wait:0.5", "shot:wrong_size", "press:DOWN", "press:A"] + H.YES + [f"until:write {target} from@120",
        "until:settings saved (write)@30", "wait:1", "shot:written", "press:A", f"until:bank {target}: OK used@60", "wait:1", "shot:list_after",
        "press:A", f"until:boot slot {target}@15"] + H.BOOTED_STEPS


MU_STEPS = H.LIST_START + [
    "tool:REPLACE THIS BIOS", "until:sources MEMORY UNIT@30", "wait:0.5", "shot:sources", "press:A", "press:A", "press:A",
    "until:\\OMOS\\BIOS: 1 items@20", "wait:0.5", "shot:folder", "press:A"] + H.YES + ["until:write 3 from@120",
    "until:settings saved (write)@30", "wait:1", "shot:written", "press:A", "until:bank 3: OK used@60", "wait:1", "shot:list_after", "press:A",
    "until:boot slot 3@15"] + H.BOOTED_STEPS
DAMAGED_STEPS = H.LIST_START + ["tool:ADD A BIOS", "until:sources MEMORY UNIT@30", "press:A", "until:is not a FATX folder@30", "wait:0.5",
                                "shot:damaged", "press:BACK"]

STICK_STEPS = [s.replace("MEMORY UNIT", "USB STICK") for s in MU_STEPS]
NTFS_STEPS = H.LIST_START + ["tool:ADD A BIOS", "until:sources USB STICK@30", "press:A", "until:use FAT32 or exFAT@30", "wait:0.5", "shot:ntfs", "press:BACK"]
PULLED_STEPS = H.LIST_START + ["tool:ADD A BIOS", "until:sources USB STICK@30", "press:A", "press:A", "press:A", "until:\\OMOS\\BIOS: 1 items@20",
                               "press:A", "unplug", "until:: not read (@60", "wait:1", "shot:pulled", "press:A", "wait:1", "shot:after", "press:BACK"]


def stick(ctx, chip, case, where):
    """The PC-formatted stick for case."""
    _, slot, name = MU[chip]
    path = where + "_stick.img"
    if case == "stick_ntfs":
        pc_sticks.make_stick(path, "fat32", {}, "mbr", cluster=512)
        with open(path, "r+b") as f:
            f.seek(pc_sticks.PART_START * pc_sticks.SECTOR + 3)
            f.write(b"NTFS    ")
        return path
    data = open(ctx.images.file(slot), "rb").read()
    if case == "stick_pulled":
        data = data * 2 if chip == "xenium" else data
    name = "OMOS/BIOS/" + name
    if case == "stick_exfat":
        return pc_sticks.make_stick(path, "exfat", {name: data}, "gpt")
    kind, size, cluster = ("fat16", 32, 2048) if case == "stick_fat16" else ("fat32", 300, 4096)
    return pc_sticks.make_stick(path, kind, {name: data}, "mbr", size, cluster=cluster, scatter=(name,))


def unit(ctx, chip, case, where):
    """The memory unit for case: the dashboard's 8 MB layout holding MU[chip]'s image, then changed as the case says."""
    _, slot, name = MU[chip]
    path = os.path.join(where + "_unit.img")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    H.make_unit(path, [f"{ctx.images.file(slot)}=\\OMOS\\BIOS\\{name}"], log=os.path.join(ctx.out, "media.log"))
    if case == "mu_other_layout":
        # The unit reports 64 MB, but its volume was laid out for 8 MB: the usual layout for 64 MB misses the top folder.
        os.truncate(path, 64 * 1024 * 1024)
    elif case == "mu_leftover":
        with open(path, "r+b") as f:
            # The top folder is cluster 1, at sector 16 of an 8 MB unit (16 KiB). 33 slots of a 16-bit table (0x0801, 0x0802, ...), as a
            # 1 GB stick the console formatted over a PC file system had, go before its entries.
            f.seek(16 * 512)
            folder = f.read(16384)
            leftover = b"".join((0x0801 + i).to_bytes(2, "little") for i in range(33 * 32))
            f.seek(16 * 512)
            f.write((leftover + folder)[:16384])
    elif case == "mu_damaged":
        with open(path, "r+b") as f:
            # The top folder's first entry's name gets bytes no FATX name has.
            f.seek(16 * 512 + 2)
            f.write(b"\x01\xb0")
    return path


def judge_write(chip, case, im, run):
    serial = run.serial
    if case == "write_hdd":
        target, source, name, big, size = HDD[chip]
        path = r"E:\\OMOS\\BIOS\\" + re.escape(name)
        refused = f"OMOS: add: E:\\OMOS\\BIOS\\{big} is {size} bytes: no bank of this size" in serial
    else:
        target, source, _ = MU[chip]
        path = r"(?:MU|USB)\d+:\\OMOS\\BIOS\\\w+\.bin"
        refused = True
    m = re.search(rf"OMOS: write {target} from {path}: (\w+) sha256 ([0-9a-f]+)", serial)
    rescans = re.findall(rf"OMOS: bank {target}: OK used sha256 ([0-9a-f]+)", serial)
    written = bool(m) and m.group(1) == "OK" and im.sha(source).startswith(m.group(2)) and rescans[-1:] == [m.group(2)]
    found = H.splash_slot(im, run.where, im.colours)
    resets = H.xenium_resets(run.xemu) if chip == "xenium" else H.aladdin_resets(run.xemu)
    booted = found == source and resets[-1:] == BOOTED[chip](target)
    sources = re.findall(r"OMOS: browse: sources (.+)", serial)
    return written and refused and booted, (f"sources {sources[-1:]}; write: {m.groups() if m else None}, slot {source}'s sha256 "
                                            f"{im.sha(source)[:16]}, rescan {rescans[-1:]}; the file of another size refused: {refused}; slot {target} boots "
                                            f"slot {found}'s splash, resets {resets[-2:]}")


def media_case(case):
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        disk = usb = None
        if case in ("write_hdd", "write_exfat_hdd"):
            target, source, name, big, size = HDD[chip]
            odd = os.path.join(where + "_odd.bin")
            os.makedirs(os.path.dirname(odd), exist_ok=True)
            open(odd, "wb").write(H.pattern(size, 7))
            files = [f"{ctx.images.file(source)}=E:\\OMOS\\BIOS\\{name}", f"{odd}=E:\\OMOS\\BIOS\\{big}"]
            disk = where + "_disk.img"
            if case == "write_hdd":
                H.make_disk(disk, files, log=os.path.join(ctx.out, "media.log"))
            else:
                H.make_exfat_disk(disk, files)
            os.remove(odd)
            steps = hdd_steps(chip)
        elif case.startswith("stick_"):
            usb = stick(ctx, chip, case, where)
            steps = {"stick_ntfs": NTFS_STEPS, "stick_pulled": PULLED_STEPS}.get(case, STICK_STEPS)
        else:
            usb = unit(ctx, chip, case, where)
            steps = DAMAGED_STEPS if case == "mu_damaged" else MU_STEPS
        before = H.sha256_of(usb) if usb else None
        run = H.boot(image(ctx, chip, "a"), where, steps, profile, disk=disk, usb_storage=usb, kernel_map=H.FLASHBOOT_DIR[chip],
                     window=ctx.window, timeout=300)
        same = usb is None or H.sha256_of(usb) == before
        problems = H.check_exfat_disk(disk, os.path.dirname(disk)) if case == "write_exfat_hdd" else []
        for media in (disk, usb):
            if media and os.path.exists(media):
                os.remove(media)
        why = H.panic(run)
        if why:
            return False, why
        serial = run.serial
        if case == "mu_damaged":
            m = re.search(r"OMOS: memory unit \d+ \\: (.*)", serial)
            ok = bool(m) and "the top folder (sector 16) is not a FATX folder (first entry name length 4)" in m.group(1) \
                and "OMOS: write" not in serial and "aladdin_flash" not in run.xemu
            return ok, f"browser: {m.group(1) if m else None}; nothing written"
        if problems:
            return False, f"the exFAT disk is damaged: {problems[:4]}"
        if usb and not same:
            return False, "the stick was written to"
        if case in ("stick_ntfs", "stick_pulled"):
            said = re.search(r"OMOS: usb stick \d+ .*" if case == "stick_pulled" else r"OMOS: usb stick \d+ \\: NTFS cannot be read here; use FAT32 or exFAT", serial)
            untouched = "OMOS: write" not in serial and "aladdin_flash" not in run.xemu
            return bool(said) and untouched and run.rc == 0, f"browser: {said and said.group(0)}; nothing written: {untouched}; steps ended with {run.rc}"
        ok, why = judge_write(chip, "write_hdd" if disk else "write_mu", ctx.images, run)
        if case == "mu_leftover":
            note = "33 folder slots hold no FATX entry (left by an earlier use) and are not shown" in serial
            return ok and note, f"skipped slots noted: {note}; " + why
        if case == "mu_other_layout":
            note = re.search(r"FATX layout found by search: data at sector 16 \(computed \d+\), 16-bit table, 32 sectors a cluster "
                             r"\(superblock says 4\)", serial) is not None
            return ok and note, f"layout note logged: {note}; " + why
        return ok, why
    return fn


XEMU, A = ("xemu",), ("aladdin1mb",)
CASES = [
    H.Case("write_hdd", media_case("write_hdd"), standard=XEMU + A, full=H.ALL),
    H.Case("write_exfat_hdd", media_case("write_exfat_hdd"), standard=XEMU, full=XEMU + A),
    H.Case("write_mu", media_case("write_mu"), standard=XEMU + A, full=H.ALL),
    H.Case("mu_other_layout", media_case("mu_other_layout"), standard=A, full=XEMU + A),
    H.Case("mu_leftover", media_case("mu_leftover"), standard=A, full=XEMU + A),
    H.Case("mu_damaged", media_case("mu_damaged"), standard=A, full=XEMU + A),
    H.Case("stick_fat32", media_case("stick_fat32"), standard=XEMU + A, full=H.ALL),
    H.Case("stick_exfat", media_case("stick_exfat"), standard=XEMU + A, full=H.ALL),
    H.Case("stick_fat16", media_case("stick_fat16"), standard=A, full=XEMU + A),
    H.Case("stick_ntfs", media_case("stick_ntfs"), standard=A, full=XEMU + A),
    H.Case("stick_pulled", media_case("stick_pulled"), standard=XEMU, full=XEMU + A),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("media", __doc__, CASES, ["manager", "flashboot", "stock", "images"]))
