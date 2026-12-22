#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS milestone 3, end to end: the 1 MB Aladdin. Builds OXOS's FLASHBOOT serial boot bank for the Aladdin (OMOS_CHIP=aladdin1mb), the manager and the
coloured OXOS test images, packs 1 MiB Aladdin images (omos_pack.py --chip aladdin1mb), and drives the manager in the xemu fork's modchip-aladdin device
with a virtual pad. Each case is judged from the manager's COM1 log, the device's log in xemu.log, the kernel's fatal error code and the splash the booted
bank's 2BL copied into RAM, with screenshots as the evidence. Ends with the host tests; the m1 and m2 suites (Xenium) run separately.

usage: omos_m3_test.py [--out DIR] [--only list,boot_user,...] [--no-build] [--window]

Cases (no hard disk unless the case says so):
  host            the driver and settings host tests (the Aladdin simulation included)
  list            the manager finds the Aladdin and lists its one user bank (slot 3) with its name and the image file's SHA-256
  about           LT from the BANKS tab shows the ABOUT tab, with the Aladdin's credits
  boot_user       A on slot 3: control register 0x06, a restart into flash 0x080000, and slot 3's splash in RAM (its 2BL ran)
  restart         a second system reset boots the user bank again: the register survives a reset
  boot_tsop       A on the console flash row: control 0x20 (chip off), the console's own flash (xemu's tsop-path) boots
  autoboot        default slot 3, timeout 3 s, no button: slot 3 boots by itself
  verify          verify slot 3: it matches the hash its settings recorded
  copy_hidden     the tools menu leaves COPY out (one user bank); nothing written
  erase           erase slot 3: it reads as empty, and A on it refuses to boot it
  guard           the guard check: every erase and program of the manager's bank (but the settings sectors) and the boot bank refused, header intact
  wp_refused      the flash's WP# pin low (xemu wp=off): a write into slot 3 is refused by the chip and reported cleanly, nothing hangs, the bank unchanged
  settings_reset  X renames slot 3, Y makes it the default; after a system reset the manager reads the saved settings back and auto-boots slot 3
  bad_settings    copy A damaged, copy B erased: the defaults (no default bank, no auto-boot)
  no_manager      the manager's bank erased: the boot kernel's "no OMOS title" error screen (81)
  bad_manager     a byte of the packed manager changed: the "title damaged" error screen (83)
  write_hdd       a FATX disk holds a 512 KiB file and slot 4's image in E:\\OMOS\\BIOS: the 512 KiB file is refused, slot 4's image is written into slot 3,
                  its hash recorded, and slot 3 then boots slot 4's splash
  write_mu        a memory unit in front port 2 holds slot 5's image: written into slot 3, which then boots slot 5's splash
  mu_other_layout a memory unit whose 8 MB volume sits on a 64 MB device (another formatter's layout): found, listed, written from
  mu_leftover     a memory unit formatted over another file system: 33 slots of its top folder hold that file system's bytes, the
                  entries follow them: listed (the slots skipped, with a note), written from
  mu_damaged      a memory unit whose top folder's first entry has bytes no FATX name has, and no folder elsewhere: the browser says why
  xenium_on_aladdin  the Xenium's boot kernel in the Aladdin's boot bank: its "No Xenium Found" screen (80), no hang
  aladdin_on_xenium  the Aladdin's boot kernel in the Xenium's boot bank (xemu's modchip-xenium): its "No Aladdin Found" screen (86), no hang
Every manager case fails on a kernel panic (bug check, unhandled exception, any fatal error before a bank boots; after a stock OXOS bank boots with no
disk only its No HDD error 9 is expected). Output: DIR/<case>/ and DIR/summary.txt. Exit status 0 when every case passed.
"""
import argparse, hashlib, json, os, re, shutil, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import omos_settings  # noqa: E402
from omos_m2_test import (CRASH, MANAGER_ISO, OMOS, OXOS, SPLASH, SPLASH_RAM, SPLASH_RECORD, STOCK_SERIAL, Images, crashes, diagnosis_text,  # noqa: E402
                          run, splash_slot)

ALADDIN_BUILD = os.path.join(OXOS, "build", "kernel", "flashboot_aladdin1mb_serial")
XENIUM_BUILD = os.path.join(OXOS, "build", "kernel", "flashboot_serial")
TITLE_BANK_SIZE = 0x7E000  # the manager's room in the Aladdin's 512 KiB bank, below the settings
CASES = ["host", "list", "about", "boot_user", "restart", "boot_tsop", "autoboot", "verify", "copy_hidden", "erase", "guard", "wp_refused", "settings_reset",
         "bad_settings", "no_manager", "bad_manager", "write_hdd", "write_mu", "mu_other_layout", "mu_leftover", "mu_damaged", "xenium_on_aladdin", "aladdin_on_xenium"]
HDD_CASES = ("write_hdd",)


def build(out):
    print("building the manager, OXOS's FLASHBOOT serial boot banks (Aladdin and Xenium), the stock serial kernel and the test images ...", flush=True)
    run(["make", "-C", os.path.join(OMOS, "apps", "manager"), "iso"], os.path.join(out, "build_manager.log"), 900)
    run(["python3", "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), SPLASH], os.path.join(out, "build_splash.log"), 60)
    run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot_serial", "OMOS_CHIP=aladdin1mb", f"SPLASH={SPLASH}"],
        os.path.join(out, "build_flashboot_aladdin.log"), 1800)
    run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot_serial", f"SPLASH={SPLASH}"], os.path.join(out, "build_flashboot_xenium.log"), 1800)
    stock = os.path.join(OXOS, "build", "kernel", STOCK_SERIAL)
    run(["make", "-C", os.path.join(OXOS, "kernel"), f"BUILD={stock}", "SELFTEST=0", "SERIAL=1", os.path.join(stock, "bios_256k.bin")],
        os.path.join(out, "build_stock.log"), 1800)
    run(["python3", "-I", os.path.join(HERE, "omos_test_images.py"), os.path.join(out, "bank_images"), "--build", STOCK_SERIAL],
        os.path.join(out, "build_images.log"), 900)


def pack(images, name, chip="aladdin1mb", boot=None, bank=None, settings=None, title=True, patch=None):
    """A flash image: the Aladdin's (1 MiB) by default, with slot bank's coloured image in its user bank (slot 3)."""
    path = os.path.join(images.out, "images", f"{name}.bin")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    boot = boot or os.path.join(ALADDIN_BUILD, "bios_256k.bin")
    args = ["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--chip", chip, "--boot", boot, "--out", path]
    args += ["--title", MANAGER_ISO] if title else ["--no-title"]
    if bank is not None:
        args += ["--bank", f"3={images.file(bank)}"]
    if settings is not None:
        args += ["--settings", "--default", str(settings.get("default", 0)), "--timeout", str(settings.get("timeout", 5))]
        for slot, text in settings.get("names", {}).items():
            args += ["--name", f"{slot}={text}"]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=60)
    if patch:
        data = bytearray(open(path, "rb").read())
        patch(data)
        open(path, "wb").write(data)
    return path


def boot(image, out, steps, window, chip="aladdin", props=(), hold=None, timeout=300, drive=None, tsop=None, usb_storage=None, kernel_map=None):
    if os.path.exists(out):
        shutil.rmtree(out)
    cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, out, "--serial", "--steps", ",".join(steps), "--chip", chip,
           "--map", os.path.join(kernel_map or ALADDIN_BUILD, "oxoskrnl.map")]
    for prop in props:
        cmd += ["--chip-prop", prop]
    if drive:
        cmd += ["--xemu-arg=-drive", f"--xemu-arg={drive}"]
    if tsop:
        cmd += ["--tsop", tsop]
    if usb_storage:
        cmd += ["--usb-storage", usb_storage]
    if hold:
        cmd += ["--hold", hold]
    if window:
        cmd += ["--window"]
    r = subprocess.run(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, timeout=timeout)
    state = json.load(open(os.path.join(out, "state.json")))
    serial = open(os.path.join(out, "serial.log"), "rb").read().decode("latin-1") if os.path.exists(os.path.join(out, "serial.log")) else ""
    xemu = open(os.path.join(out, "xemu.log"), errors="replace").read()
    return r.returncode, state, serial, xemu


def resets(xemu):
    """The flash bank each system reset started in: 'c0000' (boot), '80000' (user), '0' (manager), 'off' (the console's own flash)."""
    out = []
    for m in re.finditer(r"aladdin_reset: reset, (?:flash ([0-9a-f]+)|chip off)", xemu):
        out.append(f"{int(m.group(1), 16):x}" if m.group(1) else "off")
    return out


def controls(xemu):
    return [int(v, 16) for v in re.findall(r"aladdin_io_write: control 0x([0-9a-f]+)", xemu)]


BOOTED_STEPS = ["until:cold boot@30", "wait:3", f"mem:splash_record:{SPLASH_RECORD:#x}:16", f"mem:splash:{SPLASH_RAM:#x}:0x40000", "shot:booted"]
LIST_START = ["until:READY@120", "wait:1.5", "shot:list"]
ERROR_STEPS = ["wait:25", "shot:error"]
# The 1 MB Aladdin's tools menu, from its first entry: WRITE, ERASE, VERIFY, GUARD (no COPY: one user bank).
TOOLS = {"write": [], "erase": ["press:DOWN"], "verify": ["press:DOWN:2"], "guard": ["press:UP"]}


def case_plan(case):
    """(image key, steps, chip props, held button)."""
    if case == "list":
        return "a", LIST_START, (), None
    if case == "about":
        return "a", LIST_START + ["press:LT", "until:OMOS: tab about@10", "wait:1", "shot:about", "press:RT", "until:OMOS: tab banks@10", "wait:0.5", "shot:closed"], (), None
    if case == "boot_user":
        return "a", LIST_START + ["press:A", "until:boot slot 3@15"] + BOOTED_STEPS, (), None
    if case == "restart":
        return "a", LIST_START + ["press:A", "until:boot slot 3@15", "until:cold boot@30", "wait:3", "reset"] + BOOTED_STEPS, (), None
    if case == "boot_tsop":
        return "a", LIST_START + ["press:DOWN", "wait:0.5", "shot:tsop_row", "press:A", "until:boot slot 0@15"] + BOOTED_STEPS, (), None
    if case == "autoboot":
        return "auto", ["until:auto-boot slot 3@120", "wait:1", "shot:countdown", "until:boot slot 3@15"] + BOOTED_STEPS, (), None
    if case == "verify":
        return "a", LIST_START + ["press:START"] + TOOLS["verify"] + ["press:A", "wait:0.5", "shot:confirm", "press:A", "until:verify 3@120", "wait:1",
                                                                     "shot:verified", "press:A"], (), None
    if case == "copy_hidden":
        return "a", LIST_START + ["press:START", "until:OMOS: tools:@10", "wait:0.5", "shot:tools", "press:B"], (), None
    if case == "erase":
        return "a", LIST_START + ["press:START"] + TOOLS["erase"] + ["press:A", "wait:0.5", "shot:confirm", "press:A", "until:erase 3@120",
                                                                    "until:settings saved@30", "wait:1", "shot:erased", "press:A",
                                                                    "until:bank 3: OK empty@60", "wait:1", "shot:list_after", "press:A", "wait:1",
                                                                    "shot:refused"], (), None
    if case == "guard":
        return "a", LIST_START + ["press:START"] + TOOLS["guard"] + ["press:A", "press:A", "until:manager header@60", "wait:1", "shot:guard"], (), None
    if case == "wp_refused":
        return "a", LIST_START + ["press:START", "press:A", "until:browse: sources@30", "press:DOWN", "press:A", "press:A", "press:A",
                                  "until:browse E:\\OMOS\\BIOS: 2 items@20", "press:DOWN", "press:A", "wait:0.5", "shot:confirm", "press:A",
                                  "until:write 3 from@120", "wait:2", "shot:refused", "press:A", "until:bank 3:@60", "wait:1", "shot:list_after"], \
            ("wp=off",), None
    if case == "settings_reset":
        return "a", LIST_START + ["press:X", "wait:0.5", "press:A", "press:RIGHT", "press:A", "wait:0.5", "shot:keyboard", "press:START",
                                  "until:settings saved (rename)@30", "press:Y", "until:settings saved (default)@30", "wait:1", "shot:list_after", "reset",
                                  "until:auto-boot slot 3@120", "wait:1", "shot:countdown_after_reset", "until:boot slot 3@15"] + BOOTED_STEPS, (), None
    if case == "bad_settings":
        return "bad", LIST_START, (), None
    if case == "no_manager":
        return "no_manager", ERROR_STEPS, (), None
    if case == "bad_manager":
        return "bad_manager", ERROR_STEPS, (), None
    if case == "write_hdd":
        return "a", LIST_START + ["press:START", "wait:0.5", "shot:tools", "press:A", "until:browse: sources@30", "wait:0.5", "shot:sources",
                                  "press:DOWN", "press:A", "press:A", "press:A", "until:browse E:\\OMOS\\BIOS: 2 items@20", "wait:0.5", "shot:folder",
                                  "press:A", "until:is 524288 bytes@10", "wait:0.5", "shot:wrong_size", "press:DOWN", "press:A", "wait:0.5",
                                  "shot:confirm", "press:A", "until:write 3 from@120", "until:settings saved (write)@30", "wait:1", "shot:written",
                                  "press:A", "until:bank 3: OK used@60", "wait:1", "shot:list_after", "press:A", "until:boot slot 3@15"] + BOOTED_STEPS, \
            (), None
    if case in ("write_mu", "mu_other_layout", "mu_leftover"):
        return "a", LIST_START + ["press:START", "press:A", "until:sources MEMORY UNIT@30", "wait:0.5", "shot:sources", "press:A", "press:A", "press:A",
                                  "until:\\OMOS\\BIOS: 1 items@20", "wait:0.5", "shot:folder", "press:A", "wait:0.5", "shot:confirm", "press:A",
                                  "until:write 3 from@120", "until:settings saved (write)@30", "wait:1", "shot:written", "press:A",
                                  "until:bank 3: OK used@60", "wait:1", "shot:list_after", "press:A", "until:boot slot 3@15"] + BOOTED_STEPS, (), None
    if case == "mu_damaged":
        return "a", LIST_START + ["press:START", "press:A", "until:sources MEMORY UNIT@30", "press:A", "until:is not a FATX folder@30", "wait:0.5",
                                  "shot:damaged", "press:BACK"], (), None
    if case == "xenium_on_aladdin":
        return "xenium_kernel", ERROR_STEPS, (), None
    if case == "aladdin_on_xenium":
        return "aladdin_kernel_xenium", ERROR_STEPS, (), None
    raise ValueError(case)


def judge(case, images, rc, state, serial, xemu, out):
    if rc or "error" in state:
        return False, f"xemu: {state.get('error', rc)}"
    for shot in state["shots"]:
        if shot.get("bug_check_code"):
            return False, f"bug check {shot['bug_check_code']:#x} at shot {shot['png']}"
    code = state["shots"][-1].get("fatal_error_code") if state["shots"] else None
    if case in ("no_manager", "bad_manager", "xenium_on_aladdin", "aladdin_on_xenium"):
        expected = {"no_manager": 81, "bad_manager": 83, "xenium_on_aladdin": 80, "aladdin_on_xenium": 86}[case]
        others = [m.group(0) for m in CRASH.finditer(serial) if m.group(0) != f"*** fatal error {expected}"]
        if case == "aladdin_on_xenium":
            touched = "aladdin_io_write" in xemu or re.search(r"xenium_io_write: Write 0x\w+ to IO register 0xEF", xemu)
        elif case == "xenium_on_aladdin":
            touched = controls(xemu)
        else:  # the 2BL looked in the manager's bank and went back to the boot bank, nothing else
            touched = controls(xemu) != [0x04, 0x07]
        ok = code == expected and not others and not touched
        return ok, f"error screen {code} (expected {expected}), other crash lines {others}, bank register writes other than expected: {bool(touched)}"
    crash = crashes(serial)
    if crash:
        return False, f"crash: {crash}"

    def bank_line(slot):
        m = re.search(rf"OMOS: bank {slot}: (\w+) (\w+) sha256 ([0-9a-f]+)", serial)
        return m.groups() if m else None
    shown = sorted({int(s) for s in re.findall(r"OMOS: bank (\d+):", serial)})
    aladdin = re.search(r"OMOS: aladdin 1mb \(0xF70F reads 0x11\); flash bf/5b OK, 256 sectors", serial) is not None
    if case == "list":
        line = bank_line(3)
        ok = aladdin and shown == [3] and line is not None and line[:2] == ("OK", "used") and images.sha(3).startswith(line[2]) \
            and "settings OK from A" in serial and set(controls(xemu)) <= {0x04, 0x06, 0x07} and controls(xemu)[-1:] == [0x07]
        return ok, f"aladdin found: {aladdin}; banks {shown}; slot 3 {line}, file sha256 {images.sha(3)[:16]}; register values " \
                   f"{sorted(hex(v) for v in set(controls(xemu)))}, the last back on the boot bank: {controls(xemu)[-1:] == [0x07]}"
    if case == "about":
        ok = "OMOS: tab about" in serial and "OMOS: tab banks" in serial and "OMOS: aladdin 1mb" in serial
        return ok, "the ABOUT tab opened on the ALADDIN 1MB and RT went back to BANKS (screenshot about.png)"
    if case in ("boot_user", "autoboot"):
        found = splash_slot(images, out, images.colours)
        r, c = resets(xemu), controls(xemu)
        ok = found == 3 and c[-1:] == [0x06] and r[-1:] == ["80000"] and "OMOS: boot slot 3 (reset)" in serial
        return ok, f"control writes {[hex(v) for v in c]}, resets in flash {r}, splash in RAM is slot {found}'s ({images.colours.get(found, {}).get('name')})"
    if case == "restart":
        found = splash_slot(images, out, images.colours)
        r = resets(xemu)
        ok = found == 3 and r[-2:] == ["80000", "80000"] and serial.count("cold boot") >= 3
        return ok, f"resets in flash {r}; after the second reset the splash in RAM is slot {found}'s: the register survives a reset"
    if case == "boot_tsop":
        found = splash_slot(images, out, images.colours)
        r, c = resets(xemu), controls(xemu)
        ok = found == 0 and c[-1:] == [0x20] and r[-1:] == ["off"]
        return ok, f"control writes {[hex(v) for v in c]}, resets {r}, splash in RAM is slot {found}'s ({images.colours.get(found, {}).get('name')})"
    if case == "verify":
        v = re.search(r"OMOS: verify 3: ([A-Z ]+) \(sha256 ([0-9a-f]+)", serial)
        ok = bool(v) and v.group(1) == "MATCHES ITS RECORD" and images.sha(3).startswith(v.group(2))
        return ok, f"verify: {v.groups() if v else None}"
    if case == "copy_hidden":
        menu = re.search(r"OMOS: tools: (.*)", serial)
        shown = menu.group(1).strip() if menu else None
        ok = shown == "WRITE FROM A FILE, ERASE THIS BANK, VERIFY AGAINST ITS RECORD, CHECK THE FLASH GUARD" and "aladdin_flash" not in xemu
        return ok, f"tools menu: {shown}; nothing erased or programmed"
    if case == "erase":
        ok = "OMOS: erase 3: OK" in serial and bank_line(3) is not None and re.search(r"OMOS: bank 3: OK empty sha256", serial) is not None \
            and "OMOS: boot slot" not in serial
        erases = re.findall(r"aladdin_flash: (\w+) erase ([0-9a-f]+)", xemu)
        outside = [e for e in erases if not (0x80000 <= int(e[1], 16) < 0xC0000 or 0x7E000 <= int(e[1], 16) < 0x80000)]
        return ok and not outside, f"erase 3 OK, rescan empty, A booted nothing; erases outside the user bank and settings: {outside}"
    if case == "guard":
        lines = re.findall(r"OMOS: guard: (.+)", serial)
        ok = any("6 of 6 refused, manager header intact" in line for line in lines) and "aladdin_flash" not in xemu
        return ok, "; ".join(lines[-1:]) + f" ({len(lines) - 1} attempts logged); flash operations in xemu: {'aladdin_flash' in xemu}"
    if case == "wp_refused":
        m = re.search(r"OMOS: write 3 from E:\\OMOS\\BIOS\\blue\.bin: ([A-Z ]+) sha256", serial)
        refused = "refused (WP# low)" in xemu
        line = bank_line(3)
        unchanged = line is not None and images.sha(3).startswith(line[2])
        ok = bool(m) and m.group(1) == "PROTECTED BY THE CHIP" and refused and "READY" in serial and unchanged
        return ok, f"write: {m.group(1) if m else None}; the device refused it: {refused}; slot 3 still slot 3's image: {unchanged} ({line})"
    if case == "settings_reset":
        saves = re.findall(r"settings saved \((\w+)\): (\w+), sector (0x\w+), sequence (\d+)", serial)
        after = serial[serial.rfind("OMOS manager"):]
        loaded = re.search(r"OMOS: settings OK from (\w+) .*default 3", after)
        found = splash_slot(images, out, images.colours)
        ok = 'rename 3: "Red OXOSAB"' in serial and bool(loaded) and all(s[1] == "OK" and s[2] in ("0x07e000", "0x07f000") for s in saves) \
            and len(saves) == 2 and found == 3 and serial.count("OMOS manager") == 2
        return ok, f"saves {saves}; after the reset: {loaded.group(0) if loaded else None}; then slot {found}'s splash"
    if case == "bad_settings":
        ok = "from DEFAULTS (A bad, B bad)" in serial and "layout 0 default 0" in serial and shown == [3] and "auto-boot" not in serial
        return ok, f"settings from the defaults (copy A damaged): banks {shown}, no auto-boot"
    if case == "mu_leftover":
        note = "33 folder slots hold no FATX entry (left by an earlier use) and are not shown" in serial
        ok, why = judge("write_mu", images, rc, state, serial, xemu, out)
        return ok and note, f"skipped slots noted: {note}; " + why
    if case == "mu_other_layout":
        note = re.search(r"FATX layout found by search: data at sector 16 \(computed \d+\), 16-bit table, 32 sectors a cluster \(superblock says 4\)", serial)
        note = note is not None
        ok, why = judge("write_mu", images, rc, state, serial, xemu, out)
        return ok and note, f"layout note logged: {note}; " + why
    if case in ("write_hdd", "write_mu"):
        source = 4 if case == "write_hdd" else 5
        path = r"E:\\OMOS\\BIOS\\blue\.bin" if case == "write_hdd" else r"MU\d+:\\OMOS\\BIOS\\\w+\.bin"
        m = re.search(rf"OMOS: write 3 from {path}: (\w+) sha256 ([0-9a-f]+)", serial)
        rescans = re.findall(r"OMOS: bank 3: OK used sha256 ([0-9a-f]+)", serial)
        written = bool(m) and m.group(1) == "OK" and images.sha(source).startswith(m.group(2)) and rescans[-1:] == [m.group(2)]
        refused = case == "write_mu" or "OMOS: write 3: E:\\OMOS\\BIOS\\big 512.bin is 524288 bytes" in serial
        found = splash_slot(images, out, images.colours)
        booted = found == source and resets(xemu)[-1:] == ["80000"]
        return written and refused and booted, (f"write: {m.groups() if m else None}, slot {source}'s sha256 {images.sha(source)[:16]}, rescan "
                                                f"{rescans[-1:]}; 512 KiB file refused: {refused}; slot 3 boots slot {found}'s splash")
    if case == "mu_damaged":
        m = re.search(r"OMOS: memory unit \d+ \\: (.*)", serial)
        ok = bool(m) and "the top folder (sector 16) is not a FATX folder (first entry name length 4)" in m.group(1) and "aladdin_flash" not in xemu
        return ok, f"browser: {m.group(1) if m else None}"
    raise ValueError(case)


def damage_a(data):
    data[omos_settings.ALADDIN_SECTOR_A + 40] ^= 0x5A  # a name byte: the CRC no longer matches


def damage_manager(data):
    data[64 + 0x1000] ^= 0x01  # a byte of the packed manager: its SHA-256 no longer matches


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "m3_" + time.strftime("%Y%m%d_%H%M%S")))
    ap.add_argument("--only", help="comma-separated cases")
    ap.add_argument("--no-build", action="store_true", help="use the builds already made (and the test images in --out)")
    ap.add_argument("--window", action="store_true", help="show xemu's window")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    cases = a.only.split(",") if a.only else CASES
    if not a.no_build:
        build(out)
    elif not os.path.exists(os.path.join(out, "bank_images", "colours.json")):
        run(["python3", "-I", os.path.join(HERE, "omos_test_images.py"), os.path.join(out, "bank_images"), "--build", STOCK_SERIAL],
            os.path.join(out, "build_images.log"), 900)
    lines, failed, reruns = [], 0, []

    def report(case, ok, why):
        nonlocal failed
        line = f"{case}: {'PASS' if ok else 'FAIL'}: {why}"
        print(line, flush=True)
        lines.append(line)
        failed += not ok

    images = Images(out)
    names = {3: "Red OXOS"}
    packers = {
        "a": lambda: pack(images, "a", bank=3, settings={"names": names}),
        "auto": lambda: pack(images, "auto", bank=3, settings={"default": 3, "timeout": 3, "names": names}),
        "bad": lambda: pack(images, "bad", bank=3, settings={"default": 3, "names": names}, patch=damage_a),
        "no_manager": lambda: pack(images, "no_manager", bank=3, title=False),
        "bad_manager": lambda: pack(images, "bad_manager", bank=3, patch=damage_manager),
        "xenium_kernel": lambda: pack(images, "xenium_kernel", boot=os.path.join(XENIUM_BUILD, "bios_256k.bin"), bank=3),
        "aladdin_kernel_xenium": lambda: pack(images, "aladdin_kernel_xenium", chip="xenium"),
    }
    made = {}
    for case in cases:
        if case == "host":
            r = subprocess.run(["make", "-C", os.path.join(OMOS, "tests", "host")], capture_output=True, text=True, timeout=900)
            checks = re.findall(r"(\d+) checks, (\d+) failures", r.stdout)
            tests = len(re.findall(r"^PASS Aladdin", r.stdout, re.M))
            report("host", r.returncode == 0, f"{checks[-1][0] if checks else '?'} checks ({tests} Aladdin tests), settings cross-check "
                   f"{'FAILED' if 'RESULT: FAILED' in r.stdout or r.stdout.count('RESULT: PASSED') < 2 else 'PASSED'}")
            continue
        key, steps, props, hold = case_plan(case)
        if key not in made:
            made[key] = packers[key]()
        where = os.path.join(out, case)
        chip = "xenium" if case == "aladdin_on_xenium" else "aladdin"
        kernel_map = XENIUM_BUILD if case == "xenium_on_aladdin" else ALADDIN_BUILD
        drive = usb_storage = None
        if case in ("write_hdd", "wp_refused"):
            media = os.path.join(out, "images", "write_disk.img")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "disk", media, "--file", f"{images.file(4)}=E:\\OMOS\\BIOS\\blue.bin",
                            "--file", f"{images.file(8)}=E:\\OMOS\\BIOS\\big 512.bin"], check=True, timeout=120)
            drive = f"index=0,media=disk,format=raw,file={media}"
        if case == "write_mu":
            usb_storage = os.path.join(out, "images", "write_unit.img")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "unit", usb_storage, "--file", f"{images.file(5)}=\\OMOS\\BIOS\\green.bin"],
                           check=True, timeout=120)
        if case == "mu_other_layout":
            usb_storage = os.path.join(out, "images", "other_layout_unit.img")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "unit", usb_storage, "--file", f"{images.file(5)}=\\OMOS\\BIOS\\green.bin"],
                           check=True, timeout=120)
            # The unit reports 64 MB, but its volume was laid out for 8 MB: the usual layout for 64 MB misses the top folder.
            os.truncate(usb_storage, 64 * 1024 * 1024)
        if case == "mu_leftover":
            usb_storage = os.path.join(out, "images", "leftover_unit.img")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "unit", usb_storage, "--file", f"{images.file(5)}=\\OMOS\\BIOS\\green.bin"],
                           check=True, timeout=120)
            with open(usb_storage, "r+b") as unit:
                # The top folder is cluster 1, at sector 16 of an 8 MB unit (16 KiB). 33 slots of a 16-bit table (0x0801,
                # 0x0802, ...), as a 1 GB stick the console formatted over a PC file system had, go before its entries.
                unit.seek(16 * 512)
                folder = unit.read(16384)
                leftover = b"".join((0x0801 + i).to_bytes(2, "little") for i in range(33 * 32))
                unit.seek(16 * 512)
                unit.write((leftover + folder)[:16384])
        if case == "mu_damaged":
            usb_storage = os.path.join(out, "images", "damaged_unit.img")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "unit", usb_storage, "--file", f"{images.file(5)}=\\OMOS\\BIOS\\green.bin"],
                           check=True, timeout=120)
            with open(usb_storage, "r+b") as unit:
                # The top folder is cluster 1, at sector 16 of an 8 MB unit: its first entry's name gets bytes no FATX name has.
                unit.seek(16 * 512 + 2)
                unit.write(b"\x01\xb0")
        tsop = images.file(0) if case == "boot_tsop" else None
        args = dict(chip=chip, props=props, hold=hold, drive=drive, tsop=tsop, usb_storage=usb_storage, kernel_map=kernel_map)
        rc, state, serial, xemu = boot(made[key], where, steps, a.window, **args)
        ok, why = judge(case, images, rc, state, serial, xemu, where)
        verdict = state.get("diagnosis", {}).get("verdict")
        if not ok and verdict == "xemu froze":
            # xemu itself stopped (QMP silent): once more, and say so; a guest that hangs while QMP answers is never run again.
            reruns.append(case)
            shutil.move(where, where + "_froze")
            rc, state, serial, xemu = boot(made[key], where, steps, a.window, **args)
            ok, why = judge(case, images, rc, state, serial, xemu, where)
            if state.get("diagnosis", {}).get("verdict") == "xemu froze":
                ok, why = False, "xemu froze twice (" + diagnosis_text(state) + ")"
            else:
                why += " (run again: xemu froze the first time, see " + os.path.basename(where) + "_froze/)"
        elif not ok and verdict:
            why += f" [{diagnosis_text(state)}: not run again]"
        report(case, ok, why)
    image = os.path.join(out, "images", "a.bin")
    if os.path.exists(image):
        data = open(image, "rb").read()
        packed = struct.unpack_from("<I", data, 8)[0] + 64
        lines.append(f"size: the manager packs to {packed:#x} bytes ({packed / 1024:.0f} KiB) of the Aladdin's {TITLE_BANK_SIZE:#x} "
                     f"({100 * packed / TITLE_BANK_SIZE:.0f}%), {TITLE_BANK_SIZE - packed:#x} free; image sha256 {hashlib.sha256(data).hexdigest()[:16]}")
        print(lines[-1])
    lines.append(f"reruns: {len(reruns)}" + (f" ({', '.join(reruns)}: xemu froze, QMP silent)" if reruns else ""))
    print(lines[-1])
    lines.append(f"RESULT: {'PASSED' if not failed else 'FAILED'} ({failed} failure(s))")
    print(lines[-1])
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print(f"evidence: {out}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
