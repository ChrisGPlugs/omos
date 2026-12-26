#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Boot and the FLASHBOOT hand-over, end to end in xemu-resemu: OXOS's FLASHBOOT serial boot bank starts the manager (or shows its error
screen), the manager boots a bank, and the bank survives resets. Each case is judged from the manager's COM1 log, the chip's log in
xemu.log, the kernel's fatal error code and the splash the booted bank's 2BL copied into RAM, with screenshots as the evidence.
(From omos_m1_test.py, omos_m2_test.py and omos_m3_test.py, 2026-12-22; docs/testing.md.)

usage: test_boot.py [--tier standard|full] [--profiles ...] [--only boot_256,...] [--out DIR] [--no-build] [--window] [--list]

Cases (profiles: xemu, genuine-ice, openxenium-legacy are the Xenium's; aladdin1mb the 1 MB Aladdin's):
  boot_256       Xenium: A on slot 3 (256 KiB): 0xEF = 3, a restart, and slot 3's splash in RAM (its 2BL ran)
  boot_512       Xenium: A on slot 8 (512 KiB): slot 8's splash. The packer writes this layout; test_bank_sizes.py boots banks the console made
  boot_1m        Xenium: a 1 MiB layout, A on slot 9 (OXOS's own 1 MiB image): slot 9's splash (as boot_512)
  boot_user      Aladdin: A on slot 3: control register 0x06, a restart into flash 0x080000, and slot 3's splash in RAM
  boot_tsop      A on the console-flash row. Xenium: bank 0 (xemu's tsop-path) boots, and a reset stays on it (OpenXenium's TSOPBOOT latch);
                 Aladdin: control 0x20 (chip off), the console's own flash boots
  restart        after booting slot 3, a second system reset boots slot 3 again: the bank survives resets
  autoboot       a default bank, timeout 3 s, no button: it boots by itself (Xenium slot 4, Aladdin slot 3)
  autoboot_held  the same, with A held from power-on: no boot, the list
  no_manager     the manager's bank erased: the boot kernel's "no OMOS title" error screen (81), the bank register back on the boot bank
  bad_header     the manager's header version changed to 2: error screen 82
  bad_manager    a byte of the packed manager changed: the "title damaged" error screen (83)
  wrong_kernel   the other chip's boot kernel: Xenium (Aladdin kernel) error screen 86, Aladdin (Xenium kernel) error screen 80; no hang
  cold_boots     Xenium: the usual image, cold-booted 3 times (standard) or 10 (full): each reaches the list with the same banks (the
                 same bank lines on COM1 every time) and the 2BL's bank writes 2 then 1
  disk_blank     a blank 10 GB disk attached: the manager still comes up (READY) within 30 s
  disk_slow      the same disk throttled to 2 reads a second: no slower
  disk_hung      PROTECTED (5e09241: the manager hung on a disk whose reads hang): the disk throttled to 1 byte a second: no slower
  disk_control   the hung disk under the stock kernel, which reads it: its boot stops after IDENTIFY (the throttle really hangs reads)
  disc_in_tray   PROTECTED (decision 70): a title's disc in the DVD drive at power-on, and again over a reset: the manager starts, never the disc
  disc_control   the same disc under the stock kernel, with a dashboard on the disk: the disc's title starts (the disc really is one that boots)
Every manager case fails on a kernel panic (bug check, unhandled exception, any fatal error before a bank boots; after a stock OXOS bank
boots with no disk, only its No HDD error 9 is expected). Output: DIR/<profile>/<case>/ and DIR/summary.txt; exit status 0 when every case
passed.
"""
import hashlib, os, re, struct, subprocess, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402

XENIUM_TITLE, ALADDIN_TITLE = 0x100000, 0x000000  # where the manager's bank starts in each chip's flash
TITLE_BANK_SIZE = {"xenium": 0x80000, "aladdin": 0x7E000}
DISK_THROTTLE = {"disk_blank": "", "disk_slow": ",throttling.iops-total=2", "disk_hung": ",throttling.bps-total=1", "disk_control": ",throttling.bps-total=1"}
DISK_READY_LIMIT = 30  # seconds from power-on to the manager's READY with a disk attached (about 8 without one)
NAMES = {3: "Red OXOS", 4: "Blue OXOS", 8: "Orange 512K"}
DISC_TITLE = "OMOS_FLASH: READY"  # the title on the disc cases' disc: the flash tool, which writes nothing by itself
ERROR = {"no_manager": 81, "bad_header": 82, "bad_manager": 83}


def title_at(chip):
    return XENIUM_TITLE if chip == "xenium" else ALADDIN_TITLE


def image(ctx, chip, key):
    """The flash image key for chip, packed once per run."""
    def make():
        path = os.path.join(ctx.out, "images", f"{chip}_{key}.bin")
        im = ctx.images
        title = title_at(chip)
        if chip == "xenium":
            banks = {3: im.file(3), 4: im.file(4), 8: im.file(8)}
            plans = {
                "a": dict(banks=banks, settings={"layout": 2, "names": NAMES}),
                "one_mb": dict(banks={9: im.file(9)}, settings={"layout": 4, "names": {9: "OXOS 1 MB"}}),
                "room": dict(banks={3: im.file(3), 5: im.file(5)}, settings={"names": {3: "Red OXOS", 5: "Amber OXOS"}}),
                "auto": dict(banks=banks, settings={"layout": 2, "default": 4, "timeout": 3, "names": NAMES}),
                "stock": dict(boot=H.STOCK_SERIAL, title=None),
                "wrong_kernel": dict(boot=H.FLASHBOOT["aladdin"]),
            }
        else:
            plans = {
                "a": dict(banks={3: im.file(3)}, settings={"names": {3: "Red OXOS"}}),
                "auto": dict(banks={3: im.file(3)}, settings={"default": 3, "timeout": 3, "names": {3: "Red OXOS"}}),
                "wrong_kernel": dict(boot=H.FLASHBOOT["xenium"], banks={3: im.file(3)}),
            }
        plans["no_manager"] = dict(banks={3: im.file(3)}, title=None)
        plans["bad_header"] = dict(banks={3: im.file(3)}, patch=lambda d: d.__setitem__(title + 4, 2))
        plans["bad_manager"] = dict(banks={3: im.file(3)}, patch=lambda d: d.__setitem__(title + 64 + 0x1000, d[title + 64 + 0x1000] ^ 0x01))
        return H.pack_image(path, chip=chip, **plans[key])
    return ctx.once((chip, key), make)


# --- Steps

def xenium_steps(case):
    if case == "boot_256":
        return "a", H.LIST_START + ["press:A", "until:boot slot 3@15"] + H.BOOTED_STEPS, None
    if case == "boot_512":
        return "a", H.LIST_START + ["press:DOWN:2", "wait:0.5", "shot:slot8", "press:A", "until:boot slot 8@15"] + H.BOOTED_STEPS, None
    if case == "boot_1m":
        return "one_mb", H.LIST_START + ["press:A", "until:boot slot 9@15"] + H.BOOTED_STEPS, None
    if case == "boot_tsop":
        return "a", H.LIST_START + ["press:DOWN:3", "wait:0.5", "shot:tsop_row", "press:A", "until:boot slot 0@15", "until:cold boot@30", "wait:3",
                                    "reset"] + H.BOOTED_STEPS, None
    if case == "restart":
        return "a", H.LIST_START + ["press:A", "until:boot slot 3@15", "until:cold boot@30", "wait:3", "reset"] + H.BOOTED_STEPS, None
    if case == "autoboot":
        return "auto", ["until:auto-boot slot 4@120", "wait:1", "shot:countdown", "until:boot slot 4@15"] + H.BOOTED_STEPS, None
    if case == "autoboot_held":
        return "auto", ["until:auto-boot@120", "until:cancelled@10", "wait:0.5", "up:A"] + H.LIST_START, "A"
    if case in ("disk_blank", "disk_slow", "disk_hung"):
        return "a", [f"until:READY@{DISK_READY_LIMIT}", "shot:list"], None
    if case == "disk_control":
        return "stock", ["wait:40", "shot:stopped"], None
    raise ValueError(case)


def aladdin_steps(case):
    if case == "boot_user":
        return "a", H.LIST_START + ["press:A", "until:boot slot 3@15"] + H.BOOTED_STEPS, None
    if case == "restart":
        return "a", H.LIST_START + ["press:A", "until:boot slot 3@15", "until:cold boot@30", "wait:3", "reset"] + H.BOOTED_STEPS, None
    if case == "boot_tsop":
        return "a", H.LIST_START + ["press:DOWN", "wait:0.5", "shot:tsop_row", "press:A", "until:boot slot 0@15"] + H.BOOTED_STEPS, None
    if case == "autoboot":
        return "auto", ["until:auto-boot slot 3@120", "wait:1", "shot:countdown", "until:boot slot 3@15"] + H.BOOTED_STEPS, None
    if case in ("autoboot_held", "disk_blank", "disk_slow", "disk_hung"):
        return xenium_steps(case)
    raise ValueError(case)


# --- Judges

def judge_common(case, run):
    """The cases judged the same on either chip, or None."""
    serial = run.serial
    if case in ("disk_blank", "disk_slow", "disk_hung"):
        disk = re.search(r"disk: (QEMU HARDDISK)", serial)
        return bool(disk) and "READY" in serial, f"disk {'found' if disk else 'NOT found'}, manager READY within {DISK_READY_LIMIT} s"
    if case == "autoboot_held":
        ok = "auto-boot cancelled by a button" in serial and "OMOS: boot slot" not in serial and "READY" in serial
        return ok, "the held button cancelled the auto-boot; the list is up, nothing booted"
    return None


def judge_xenium(case, im, run):
    why = H.panic(run)
    if why:
        return False, why
    serial, xemu, where = run.serial, run.xemu, run.where
    common = judge_common(case, run)
    if common:
        return common
    if case == "disk_control":
        stopped = "disk: QEMU HARDDISK" in serial and "Blank Hard Disk Found" not in serial
        return stopped, "stock kernel: IDENTIFY answered, then its first read hung (no blank-disk countdown in 40 s)" if stopped else "the reads did not hang"
    if case in ("boot_256", "boot_512", "boot_1m", "autoboot"):
        slot = {"boot_256": 3, "boot_512": 8, "boot_1m": 9, "autoboot": 4}[case]
        found = H.splash_slot(im, where, im.colours)
        r = H.xenium_resets(xemu)
        ok = found == slot and r[-1:] == [str(slot)] and f"OMOS: boot slot {slot}" in serial
        return ok, f"0xEF = {slot}, resets in bank {r}, splash in RAM is slot {found}'s ({im.name(found)})"
    if case == "boot_tsop":
        found = H.splash_slot(im, where, im.colours)
        r = H.xenium_resets(xemu)
        latched = "TSOP boot: the console's own flash from now on" in xemu
        ok = found == 0 and r[-2:] == ["0", "0"] and latched and "OMOS: boot slot 0" in serial
        return ok, (f"0xEF = 0, TSOP latch {'set' if latched else 'NOT set'}, resets in bank {r}; after the second reset the splash in RAM is slot "
                    f"{found}'s ({im.name(found)}): the console's own flash, still")
    if case == "restart":
        found = H.splash_slot(im, where, im.colours)
        r = H.xenium_resets(xemu)
        ok = found == 3 and r[-2:] == ["3", "3"] and serial.count("cold boot") >= 3
        return ok, f"resets in bank {r}; after the second reset the splash in RAM is slot {found}'s: the bank survives a reset"
    raise ValueError(case)


def judge_aladdin(case, im, run):
    why = H.panic(run)
    if why:
        return False, why
    common = judge_common(case, run)
    if common:
        return common
    serial, xemu, where = run.serial, run.xemu, run.where
    found = H.splash_slot(im, where, im.colours)
    r, c = H.aladdin_resets(xemu), H.aladdin_controls(xemu)
    if case in ("boot_user", "autoboot"):
        ok = found == 3 and c[-1:] == [0x06] and r[-1:] == ["80000"] and "OMOS: boot slot 3 (reset)" in serial
        return ok, f"control writes {[hex(v) for v in c]}, resets in flash {r}, splash in RAM is slot {found}'s ({im.name(found)})"
    if case == "restart":
        ok = found == 3 and r[-2:] == ["80000", "80000"] and serial.count("cold boot") >= 3
        return ok, f"resets in flash {r}; after the second reset the splash in RAM is slot {found}'s: the register survives a reset"
    if case == "boot_tsop":
        ok = found == 0 and c[-1:] == [0x20] and r[-1:] == ["off"]
        return ok, f"control writes {[hex(v) for v in c]}, resets {r}, splash in RAM is slot {found}'s ({im.name(found)})"
    raise ValueError(case)


# --- Cases

def manager_case(case):
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        key, steps, hold = (xenium_steps if chip == "xenium" else aladdin_steps)(case)
        drive = None
        if case in DISK_THROTTLE:
            disk = os.path.join(ctx.out, "images", f"blank10g_{profile}.qcow2")
            if os.path.exists(disk):
                os.remove(disk)
            subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", disk, "10G"], check=True, timeout=60)
            drive = f"index=0,media=disk,file={disk}{DISK_THROTTLE[case]}"
        tsop = ctx.images.file(0) if case == "boot_tsop" else None
        kernel = os.path.dirname(H.STOCK_SERIAL) if key == "stock" else H.FLASHBOOT_DIR[chip]  # its map: another's names the wrong variables
        run = H.boot(image(ctx, chip, key), where, steps, profile, hold=hold, drive=drive, tsop=tsop, kernel_map=kernel,
                     window=ctx.window, timeout=300)
        return (judge_xenium if chip == "xenium" else judge_aladdin)(case, ctx.images, run)
    return fn


def error_case(case):
    """An error screen of the boot kernel: the manager missing or damaged, or the other chip's kernel."""
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        other = "aladdin" if chip == "xenium" else "xenium"
        kernel = other if case == "wrong_kernel" else chip
        expected = ERROR.get(case) or (86 if chip == "xenium" else 80)
        run = H.boot(image(ctx, chip, case), where, H.ERROR_STEPS, profile, kernel_map=H.FLASHBOOT_DIR[kernel], window=ctx.window, timeout=300)
        if run.rc or "error" in run.state:
            return False, f"xemu: {run.state.get('error', run.rc)}"
        shots = run.state.get("shots", [])
        if any(s.get("bug_check_code") for s in shots):
            return False, "bug check " + ", ".join(f"{s['bug_check_code']:#x}" for s in shots if s.get("bug_check_code"))
        code = shots[-1].get("fatal_error_code") if shots else None
        others = [m.group(0) for m in H.CRASH.finditer(run.serial) if m.group(0) != f"*** fatal error {expected}"]
        if chip == "xenium":
            writes = H.xenium_writes(run.xemu)
            banks, leds = [v for r, v in writes if r == "EF"], [v for r, v in writes if r == "EE"]
            if case == "wrong_kernel":  # the Aladdin's kernel touches neither chip's registers here
                touched = "aladdin_io_write" in run.xemu or bool(banks)
            else:  # the 2BL looked in the manager's bank (2) and went back to the boot bank (1), nothing else
                touched = banks != [2, 1] or bool(leds)
            registers = f"bank writes {banks}, LED writes {leds}"
        else:
            controls = H.aladdin_controls(run.xemu)
            touched = bool(controls) if case == "wrong_kernel" else controls != [0x04, 0x07]
            registers = f"control writes {[hex(v) for v in controls]}"
        ok = code == expected and not others and not touched
        return ok, f"error screen {code} (expected {expected}), other crash lines {others}, {registers}{' (unexpected)' if touched else ''}"
    return fn


def cold_boots(ctx, profile, where):
    """The usual image cold-booted again and again: the same list every time."""
    count = 10 if ctx.tier == "full" else 3
    results, lists, screens = [], set(), set()
    im = ctx.images
    for n in range(1, count + 1):
        here = os.path.join(where, f"boot_{n:02d}")
        run = H.boot(image(ctx, "xenium", "a"), here, H.LIST_START, profile, kernel_map=H.FLASHBOOT_DIR["xenium"], window=ctx.window, timeout=300)
        why = H.panic(run)
        banks = [v for r, v in H.xenium_writes(run.xemu) if r == "EF"]
        lines = tuple(sorted(re.findall(r"OMOS: bank \d+: [^\r\n]+", run.serial)))
        listed = [H.bank_line(run.serial, s) for s in (3, 4, 8)]
        good = all(line and line[:2] == ("OK", "used") and im.sha(s).startswith(line[2]) for s, line in zip((3, 4, 8), listed))
        ok = why is None and "READY" in run.serial and banks[:2] == [2, 1] and good
        lists.add(lines)
        shot = os.path.join(here, "shot_list.png")
        if os.path.exists(shot):
            screens.add(hashlib.sha256(open(shot, "rb").read()).hexdigest())
        results.append((f"cold_boots {n}/{count}", ok, why or f"READY, banks 3, 4, 8 as their files: {good}, the 2BL's bank writes {banks[:2]}"))
    # The list screen is not byte-stable from boot to boot (2026-12-22: three boots, three different PNGs), so its hash is reported,
    # not judged; the bank lines on COM1 must be the same every time.
    same = len(lists) == 1
    results.append(("cold_boots", same and all(ok for _, ok, _ in results),
                    f"{len(lists)} different bank list(s) over {count} boots ({len(screens)} different list screenshots, not judged)"))
    return results


def disc_in_tray(ctx, profile, where):
    chip = H.chip_of(profile)
    run = H.boot(image(ctx, chip, "a"), where, H.LIST_START + ["wait:5", "reset", "until:READY@120", "wait:5", "shot:after_reset"], profile,
                 dvd=H.TOOL_ISO, kernel_map=H.FLASHBOOT_DIR[chip], window=ctx.window, timeout=300)
    why = H.panic(run)
    if why:
        return False, why
    managers, disc, drive = run.serial.count("OMOS manager "), DISC_TITLE in run.serial, "dvd: drive found" in run.serial
    return managers == 2 and not disc and drive, f"the manager started {managers} of 2 times; the disc's title started: {disc}; DVD drive found: {drive}"


def disc_control(ctx, profile, where):
    """The stock kernel starts the disc in the tray (launch_dvd_at_boot, on by default since OXOS v0.6.11), though the disk has a dashboard."""
    disk, ini = where + "_disk.img", where + "_oxos_settings.ini"
    os.makedirs(os.path.dirname(disk), exist_ok=True)
    open(ini, "wb").write(b"[dashboard]\r\ndashboard_1 = E:\\DASH\\default.xbe\r\n")
    H.make_disk(disk, [f"{H.DIAG_XBE}=E:\\DASH\\default.xbe", f"{ini}=C:\\OXOS\\oxos_settings.ini"], log=os.path.join(ctx.out, "media.log"))
    run = H.boot(image(ctx, "xenium", "stock"), where, [f"until:{DISC_TITLE}@120", "wait:2", "shot:disc"], profile, disk=disk, dvd=H.TOOL_ISO,
                 kernel_map=os.path.dirname(H.STOCK_SERIAL), window=ctx.window, timeout=300)
    for path in (disk, ini):
        os.remove(path)
    return not run.rc and DISC_TITLE in run.serial, f"the disc's title started: {DISC_TITLE in run.serial}"


def size_report(ctx, lines):
    """The manager's size in its bank, from the usual image of each chip packed in this run."""
    for chip in ("xenium", "aladdin"):
        if (chip, "a") in ctx.cache:
            data = open(ctx.cache[(chip, "a")], "rb").read()
            packed = struct.unpack_from("<I", data, title_at(chip) + 8)[0] + 64
            room = TITLE_BANK_SIZE[chip]
            lines.append(f"size: the manager packs to {packed:#x} bytes ({packed / 1024:.0f} KiB) of the {chip}'s {room:#x} "
                         f"({100 * packed / room:.0f}%), {room - packed:#x} free")


X, A, ALL, XEMU, LEGACY = H.XENIUMS, ("aladdin1mb",), H.ALL, ("xemu",), ("openxenium-legacy",)
CASES = [
    H.Case("boot_256", manager_case("boot_256"), standard=X),
    H.Case("boot_512", manager_case("boot_512"), standard=XEMU),
    H.Case("boot_1m", manager_case("boot_1m"), standard=XEMU),
    H.Case("boot_user", manager_case("boot_user"), standard=A),
    H.Case("boot_tsop", manager_case("boot_tsop"), standard=ALL),
    H.Case("restart", manager_case("restart"), standard=ALL),
    H.Case("autoboot", manager_case("autoboot"), standard=ALL),
    H.Case("autoboot_held", manager_case("autoboot_held"), standard=X, full=ALL),
    H.Case("no_manager", error_case("no_manager"), standard=XEMU + A, full=ALL),
    H.Case("bad_header", error_case("bad_header"), standard=XEMU + A, full=ALL),
    H.Case("bad_manager", error_case("bad_manager"), standard=XEMU + A, full=ALL),
    H.Case("wrong_kernel", error_case("wrong_kernel"), standard=XEMU + A, full=ALL),
    H.Case("cold_boots", cold_boots, standard=XEMU + LEGACY, full=X),
    H.Case("disk_blank", manager_case("disk_blank"), standard=XEMU, full=ALL),
    H.Case("disk_slow", manager_case("disk_slow"), standard=XEMU, full=ALL),
    H.Case("disk_hung", manager_case("disk_hung"), standard=XEMU, full=ALL),
    H.Case("disk_control", manager_case("disk_control"), standard=XEMU),
    H.Case("disc_in_tray", disc_in_tray, standard=XEMU + A, full=ALL),
    H.Case("disc_control", disc_control, standard=XEMU),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("boot", __doc__, CASES, ["manager", "flashboot", "stock", "images", "flash_tool", "diag"], extra=size_report))
