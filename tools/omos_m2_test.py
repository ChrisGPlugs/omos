#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS milestone 2, end to end: build the manager, OXOS's FLASHBOOT serial boot bank and coloured OXOS test images, then drive the manager in Team
Resurgent's xemu fork with no hard disk through a virtual pad, judging each case from the manager's COM1 log, xemu's Xenium log, the kernel's fatal error
code and the splash the booted bank's 2BL copied into RAM, with screenshots as the evidence. Ends with the host tests and the milestone 1 suite.

usage: omos_m2_test.py [--out DIR] [--only list,boot_256,...] [--no-build] [--window] [--m1-boots 3]

Cases:
  host           the driver and settings host tests (tests/host: the flash guard, the settings copies) and the Python/C++ settings cross-check
  list           the manager lists slots 3, 4 and 8 with their names, used, and each bank's SHA-256 as the image file's
  boot_256       A on slot 3 (256 KiB): 0xEF = 3, a restart, and slot 3's splash in RAM (its 2BL ran)
  boot_512       A on slot 8 (512 KiB): slot 8's splash
  boot_1m        a 1 MiB layout, A on slot 9 (OXOS's own 1 MiB image): slot 9's splash
  boot_tsop      A on the TSOP row: bank 0, the console's own flash (pink, xemu's tsop-path) boots, and a reset stays on it (OpenXenium's TSOPBOOT
                 latch holds until power-off)
  restart        after booting slot 3, a second system reset boots slot 3 again: the bank survives resets (in xemu)
  autoboot       default slot 4, timeout 3 s, no button: slot 4 boots by itself
  autoboot_held  the same, with A held from power-on: no boot, the list
  bad_settings   copy A damaged, copy B erased: the defaults (four 256 KiB banks, no default bank, no auto-boot)
  newer_damaged  copy A good (sequence 1, default slot 4) and copy B newer (sequence 2) but damaged: copy A wins, slot 4 auto-boots
  copy_verify    copy slot 3 into slot 4, then verify slot 4: it matches its record and slot 3's hash
  erase          erase slot 4: it reads as empty, and A on it refuses to boot it
  guard          the manager's guard check: every erase and program of protected flash refused, the manager's header intact
  rename_default X renames slot 3 on the keyboard, Y makes it the default: settings saved into copy B, sequence 2
  write_hdd      a FATX disk (tools/omos_media.py) holds slot 3's image and a 512 KiB one in E:\\OMOS\\BIOS: the browser refuses the 512 KiB file for
                 slot 4, writes slot 3's image into slot 4 (its hash recorded, the rescan agrees), and slot 4 then boots slot 3's splash
  write_mu       a memory unit in front port 2 holds slot 4's image: the browser finds the unit, writes the image into slot 3, and slot 3 boots slot 4's
  disk_blank     a blank 10 GB disk attached: the manager still comes up (READY) as fast as with none
  disk_slow      the same disk throttled to 2 reads a second: no slower
  disk_hung      the same disk throttled to 1 byte a second (every read hangs): no slower
  disk_control   the hung disk under the stock kernel, which reads it: its boot stops after IDENTIFY (the throttle really hangs reads)
  m1             tools/omos_m1_test.py (every milestone 1 case)
Every manager case fails on a kernel panic (bug check, unhandled exception, any fatal error before a bank boots; after a stock OXOS bank boots with no
disk, only its No HDD error 9 is expected). Output: DIR/<case>/ and DIR/summary.txt. Exit status 0 when every case passed.
"""
import argparse, hashlib, json, os, re, shutil, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(HERE)
WS = os.path.dirname(OMOS)
OXOS = os.path.join(WS, "OXOS")
sys.path.insert(0, HERE)
import omos_settings  # noqa: E402

FLASHBOOT_BUILD = os.path.join(OXOS, "build", "kernel", "flashboot_serial")
STOCK_SERIAL = "omos_stock_serial"  # OXOS/build/kernel/<this>: the stock serial kernel the test images repack
# The suites run the usual build, which writes the settings sectors (src/omos.mk OMOS_SETTINGS_WRITES, decision 50).
MANAGER_ISO = os.path.join(OMOS, "apps", "manager", "build", "OMOS", "OMOS.iso")
SPLASH = os.path.join(OMOS, "apps", "splash", "omos_splash.svg")
SPLASH_RAM, SPLASH_RECORD = 0xC00000, 0x2380  # where an OXOS 2BL copies its splash, and the record that says so (OXOS kernel/boot/bl.cpp)
TITLE_BANK, TITLE_BANK_SIZE = 0x100000, 0x80000
CRASH = re.compile(r"\*\*\* (bug check|unhandled exception|fatal error \d+|double fault|page fault)")
CASES = ["host", "list", "boot_256", "boot_512", "boot_1m", "boot_tsop", "restart", "autoboot", "autoboot_held", "bad_settings", "newer_damaged", "copy_verify",
         "erase", "guard", "rename_default", "write_hdd", "write_mu", "disk_blank", "disk_slow", "disk_hung", "disk_control", "m1"]
DISK_THROTTLE = {"disk_blank": "", "disk_slow": ",throttling.iops-total=2", "disk_hung": ",throttling.bps-total=1", "disk_control": ",throttling.bps-total=1"}
DISK_READY_LIMIT = 30  # seconds from power-on to the manager's READY with a disk attached (about 8 without one)


def run(cmd, log, timeout, cwd=None):
    with open(log, "w") as f:
        r = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=timeout, cwd=cwd)
    if r.returncode:
        sys.exit(f"failed ({r.returncode}): {' '.join(cmd)}; see {log}")


def build(out):
    print("building the manager, OXOS's FLASHBOOT serial boot bank, the stock serial kernel and the test images ...", flush=True)
    run(["make", "-C", os.path.join(OMOS, "apps", "manager"), "iso"], os.path.join(out, "build_manager.log"), 900)
    run(["python3", "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), SPLASH], os.path.join(out, "build_splash.log"), 60)
    run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot_serial", f"SPLASH={SPLASH}"], os.path.join(out, "build_flashboot.log"), 1800)
    stock = os.path.join(OXOS, "build", "kernel", STOCK_SERIAL)
    run(["make", "-C", os.path.join(OXOS, "kernel"), f"BUILD={stock}", "SELFTEST=0", "SERIAL=1", os.path.join(stock, "bios_256k.bin")],
        os.path.join(out, "build_stock.log"), 1800)
    run(["python3", "-I", os.path.join(HERE, "omos_test_images.py"), os.path.join(out, "bank_images"), "--build", STOCK_SERIAL],
        os.path.join(out, "build_images.log"), 900)


class Images:
    """The coloured OXOS images (omos_test_images.py) and the flash images packed from them."""

    def __init__(self, out):
        self.out = out
        self.dir = os.path.join(out, "bank_images")
        self.colours = {int(k): v for k, v in json.load(open(os.path.join(self.dir, "colours.json"))).items()}

    def file(self, slot):
        return os.path.join(self.dir, self.colours[slot]["file"])

    def sha(self, slot):
        return hashlib.sha256(open(self.file(slot), "rb").read()).hexdigest()

    def splash(self, slot):
        """The splash blob ("XKSPLASH" header + scene) in slot's image: what its 2BL copies to RAM."""
        data = open(self.file(slot), "rb").read()
        at = data.find(b"XKSPLASH")
        return data[at:at + 20 + struct.unpack_from("<I", data, at + 12)[0]]

    def pack(self, name, banks, settings=None, patch=None):
        path = os.path.join(self.out, "images", f"{name}.bin")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        args = ["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--boot", os.path.join(FLASHBOOT_BUILD, "bios_256k.bin"), "--title", MANAGER_ISO,
                "--out", path]
        for slot in banks:
            args += ["--bank", f"{slot}={self.file(slot)}"]
        if settings is not None:
            args += ["--settings", "--layout", str(settings.get("layout", 0)), "--default", str(settings.get("default", 0)),
                     "--timeout", str(settings.get("timeout", 5))]
            for slot, name_ in settings.get("names", {}).items():
                args += ["--name", f"{slot}={name_}"]
        subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=60)
        if patch:
            data = bytearray(open(path, "rb").read())
            patch(data)
            open(path, "wb").write(data)
        return path


def boot(image, out, steps, window, hold=None, timeout=300, drive=None, tsop=None, usb_storage=None):
    if os.path.exists(out):
        shutil.rmtree(out)
    cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, out, "--serial", "--steps", ",".join(steps),
           "--map", os.path.join(FLASHBOOT_BUILD, "oxoskrnl.map")]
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


def crashes(serial):
    """Crash lines: any before a bank boots; after one boots, any but the stock kernel's No HDD error (9)."""
    cut = serial.find("OMOS: boot slot")
    before, after = (serial, "") if cut < 0 else (serial[:cut], serial[cut:])
    found = [m.group(0) for m in CRASH.finditer(before)]
    found += [m.group(0) for m in CRASH.finditer(after) if m.group(0) != "*** fatal error 9"]
    return found


def splash_slot(images, out, slots):
    """The slot whose splash is the one in RAM (saved by the mem: steps), or None."""
    path = os.path.join(out, "splash.bin")
    if not os.path.exists(path):
        return None
    ram = open(path, "rb").read()
    record = open(os.path.join(out, "splash_record.bin"), "rb").read()
    size = struct.unpack_from("<I", record, 8)[0]
    for slot in slots:
        blob = images.splash(slot)
        if len(blob) == size and ram[:size] == blob:
            return slot
    return None


def diagnosis_text(state):
    """omos_xemu.py's diagnosis of a run that stopped responding, in one line."""
    d = state.get("diagnosis", {})
    parts = [d.get("verdict", "?"), "QMP answers" if d.get("qmp_answers") else "QMP silent"]
    if d.get("qmp_answers"):
        parts += [f"guest {d.get('guest_status')}", "EIP moves" if d.get("eip_moves") else "EIP still",
                  "frames change" if d.get("frames_change") else "picture still"]
    if "xemu_cpu_percent" in d:
        parts.append(f"xemu CPU {d['xemu_cpu_percent']}%")
    return ", ".join(parts)


def resets(xemu):
    return re.findall(r"xenium_reset: reset, bank (\d+)", xemu)


BOOTED_STEPS = ["until:cold boot@30", "wait:3", f"mem:splash_record:{SPLASH_RECORD:#x}:16", f"mem:splash:{SPLASH_RAM:#x}:0x40000", "shot:booted"]
LIST_START = ["until:READY@120", "wait:1.5", "shot:list"]


def expect(text, serial):
    return text in serial


def case_steps(case):
    """(image key, steps, held button)."""
    if case == "list":
        return "a", LIST_START, None
    if case in ("disk_blank", "disk_slow", "disk_hung"):
        return "a", [f"until:READY@{DISK_READY_LIMIT}", "shot:list"], None
    if case == "disk_control":
        return "stock", ["wait:40", "shot:stopped"], None
    if case == "boot_256":
        return "a", LIST_START + ["press:A", "until:boot slot 3@15"] + BOOTED_STEPS, None
    if case == "boot_512":
        return "a", LIST_START + ["press:DOWN:2", "wait:0.5", "shot:slot8", "press:A", "until:boot slot 8@15"] + BOOTED_STEPS, None
    if case == "boot_1m":
        return "one_mb", LIST_START + ["press:A", "until:boot slot 9@15"] + BOOTED_STEPS, None
    if case == "boot_tsop":
        return "a", LIST_START + ["press:DOWN:3", "wait:0.5", "shot:tsop_row", "press:A", "until:boot slot 0@15", "until:cold boot@30", "wait:3",
                                  "reset"] + BOOTED_STEPS, None
    if case == "restart":
        return "a", LIST_START + ["press:A", "until:boot slot 3@15", "until:cold boot@30", "wait:3", "reset"] + BOOTED_STEPS, None
    if case == "autoboot":
        return "auto", ["until:auto-boot slot 4@120", "wait:1", "shot:countdown", "until:boot slot 4@15"] + BOOTED_STEPS, None
    if case == "autoboot_held":
        return "auto", ["until:auto-boot@120", "until:cancelled@10", "wait:0.5", "up:A"] + LIST_START, "A"
    if case == "bad_settings":
        return "bad", LIST_START, None
    if case == "newer_damaged":
        return "newer", ["until:auto-boot slot 4@120", "until:boot slot 4@15"] + BOOTED_STEPS, None
    if case == "copy_verify":
        return "a", LIST_START + ["press:START", "press:DOWN", "wait:0.5", "shot:tools", "press:A", "wait:0.5", "shot:target", "press:A", "wait:0.5",
                                  "shot:confirm", "press:A", "until:copy 3 -> 4@120", "until:settings saved@30", "wait:1", "shot:copied", "press:A",
                                  "press:DOWN", "press:START", "press:DOWN:3", "press:A", "press:A", "until:verify 4@120", "wait:1", "shot:verified",
                                  "press:A"], None
    if case == "erase":
        return "a", LIST_START + ["press:DOWN", "press:START", "press:DOWN:2", "press:A", "wait:0.5", "shot:confirm", "press:A", "until:erase 4@120",
                                  "until:settings saved@30", "wait:1", "shot:erased", "press:A", "until:bank 4: OK empty@60", "wait:1", "shot:list_after",
                                  "press:A", "wait:1", "shot:refused"], None
    if case == "guard":
        return "a", LIST_START + ["press:START", "press:UP", "press:A", "press:A", "until:manager header@60", "wait:1", "shot:guard"], None
    if case == "rename_default":
        return "a", LIST_START + ["press:X", "wait:0.5", "press:A", "press:RIGHT", "press:A", "wait:0.5", "shot:keyboard", "press:START",
                                  "until:settings saved (rename)@30", "press:Y", "until:settings saved (default)@30", "wait:1", "shot:list_after"], None
    if case == "write_hdd":
        return "a", LIST_START + ["press:DOWN", "press:START", "wait:0.5", "shot:tools", "press:A", "until:browse: sources@30", "wait:0.5", "shot:sources",
                                  "press:DOWN", "press:A", "press:A", "press:A", "until:browse E:\\OMOS\\BIOS: 2 items@20", "wait:0.5", "shot:folder",
                                  "press:A", "until:is 524288 bytes@10", "wait:0.5", "shot:wrong_size", "press:DOWN", "press:A", "wait:0.5",
                                  "shot:confirm", "press:A", "until:write 4 from@120", "until:settings saved (write)@30", "wait:1", "shot:written",
                                  "press:A", "until:bank 4: OK used@60", "wait:1", "shot:list_after", "press:A", "until:boot slot 4@15"] + BOOTED_STEPS, None
    if case == "write_mu":
        return "a", LIST_START + ["press:START", "press:A", "until:sources MEMORY UNIT@30", "wait:0.5", "shot:sources", "press:A", "press:A", "press:A",
                                  "until:\\OMOS\\BIOS: 1 items@20", "wait:0.5", "shot:folder", "press:A", "wait:0.5", "shot:confirm", "press:A",
                                  "until:write 3 from@120", "until:settings saved (write)@30", "wait:1", "shot:written", "press:A",
                                  "until:bank 3: OK used@60", "wait:1", "shot:list_after", "press:A", "until:boot slot 3@15"] + BOOTED_STEPS, None
    raise ValueError(case)


def judge(case, images, rc, state, serial, xemu, out):
    if rc or "error" in state:
        return False, f"xemu: {state.get('error', rc)}"
    crash = crashes(serial)
    if crash:
        return False, f"crash: {crash}"
    for shot in state["shots"]:
        if shot.get("bug_check_code"):
            return False, f"bug check {shot['bug_check_code']:#x} at shot {shot['png']}"
    def bank_line(slot):
        m = re.search(rf"OMOS: bank {slot}: (\w+) (\w+) sha256 ([0-9a-f]+)", serial)
        return m.groups() if m else None
    if case in ("disk_blank", "disk_slow", "disk_hung"):
        disk = re.search(r"disk: (QEMU HARDDISK)", serial)
        return bool(disk) and "READY" in serial, f"disk {'found' if disk else 'NOT found'}, manager READY within {DISK_READY_LIMIT} s"
    if case == "disk_control":
        stopped = "disk: QEMU HARDDISK" in serial and "Blank Hard Disk Found" not in serial
        return stopped, "stock kernel: IDENTIFY answered, then its first read hung (no blank-disk countdown in 40 s)" if stopped else "the reads did not hang"
    if case == "list":
        problems = []
        for slot in (3, 4, 8):
            line = bank_line(slot)
            if not line or line[0] != "OK" or line[1] != "used" or not images.sha(slot).startswith(line[2]):
                problems.append(f"slot {slot}: {line}")
        shown = sorted(int(s) for s in re.findall(r"OMOS: bank (\d+):", serial))
        ok = not problems and shown == [3, 4, 8] and "settings OK from A" in serial
        return ok, f"banks {shown}, sha-256 as the files: {not problems} {problems or ''}"
    if case in ("boot_256", "boot_512", "boot_1m", "autoboot", "newer_damaged"):
        slot = {"boot_256": 3, "boot_512": 8, "boot_1m": 9, "autoboot": 4, "newer_damaged": 4}[case]
        found = splash_slot(images, out, images.colours)
        r = resets(xemu)
        ok = found == slot and r[-1:] == [str(slot)] and f"OMOS: boot slot {slot}" in serial
        extra = ""
        if case == "newer_damaged":
            ok = ok and "settings OK from A (A good, B bad)" in serial
            extra = ", settings from copy A (B damaged)"
        return ok, f"0xEF = {slot}, resets in bank {r}, splash in RAM is slot {found}'s ({images.colours.get(found, {}).get('name')}){extra}"
    if case == "boot_tsop":
        found = splash_slot(images, out, images.colours)
        r = resets(xemu)
        latched = "TSOP boot: the console's own flash from now on" in xemu
        ok = found == 0 and r[-2:] == ["0", "0"] and latched and "OMOS: boot slot 0" in serial
        return ok, f"0xEF = 0, TSOP latch {'set' if latched else 'NOT set'}, resets in bank {r}; after the second reset the splash in RAM is slot " \
                   f"{found}'s ({images.colours.get(found, {}).get('name')}): the console's own flash, still"
    if case == "restart":
        found = splash_slot(images, out, images.colours)
        r = resets(xemu)
        ok = found == 3 and r[-2:] == ["3", "3"] and serial.count("cold boot") >= 3
        return ok, f"resets in bank {r}; after the second reset the splash in RAM is slot {found}'s: the bank survives a reset"
    if case == "autoboot_held":
        ok = "auto-boot cancelled by a button" in serial and "OMOS: boot slot" not in serial and "READY" in serial
        return ok, "the held button cancelled the auto-boot; the list is up, nothing booted"
    if case == "bad_settings":
        shown = sorted(int(s) for s in re.findall(r"OMOS: bank (\d+):", serial))
        ok = "from DEFAULTS (A bad, B bad)" in serial and "layout 0 default 0" in serial and shown == [3, 4, 5, 6] and "auto-boot" not in serial
        return ok, f"settings from the defaults (copy A damaged): layout 0, banks {shown}, no auto-boot"
    if case == "copy_verify":
        m = re.search(r"OMOS: copy 3 -> 4: (\w+) sha256 ([0-9a-f]+)", serial)
        v = re.search(r"OMOS: verify 4: ([A-Z ]+) \(sha256 ([0-9a-f]+)", serial)
        ok = bool(m and v) and m.group(1) == "OK" and v.group(1) == "MATCHES ITS RECORD" and images.sha(3).startswith(m.group(2)) \
            and m.group(2) == v.group(2)
        return ok, f"copy: {m.groups() if m else None}; verify: {v.groups() if v else None}; slot 3 sha256 {images.sha(3)[:16]}"
    if case == "erase":
        ok = "OMOS: erase 4: OK" in serial and re.search(r"OMOS: bank 4: OK empty sha256", serial) is not None and "OMOS: boot slot" not in serial
        return ok, "erase 4 OK, the rescan reads slot 4 as empty, A on it booted nothing"
    if case == "guard":
        lines = re.findall(r"OMOS: guard: (.+)", serial)
        ok = any("8 of 8 refused, manager header intact" in line for line in lines)
        return ok, "; ".join(lines[-1:]) + f" ({len(lines) - 1} attempts logged)"
    if case in ("write_hdd", "write_mu"):
        slot, source = (4, 3) if case == "write_hdd" else (3, 4)
        path = r"E:\\OMOS\\BIOS\\red\.bin" if case == "write_hdd" else r"MU\d+:\\OMOS\\BIOS\\blue\.bin"
        m = re.search(rf"OMOS: write {slot} from {path}: (\w+) sha256 ([0-9a-f]+)", serial)
        rescans = re.findall(rf"OMOS: bank {slot}: OK used sha256 ([0-9a-f]+)", serial)
        written = bool(m) and m.group(1) == "OK" and images.sha(source).startswith(m.group(2)) and rescans[-1:] == [m.group(2)]
        refused = case == "write_mu" or "OMOS: write 4: E:\\OMOS\\BIOS\\orange 512.bin is 524288 bytes" in serial
        found = splash_slot(images, out, images.colours)
        r = resets(xemu)
        booted = found == source and r[-1:] == [str(slot)]
        sources = re.findall(r"OMOS: browse: sources (.+)", serial)
        return written and refused and booted, (f"sources {sources[-1:]}; write: {m.groups() if m else None}, slot {source}'s sha256 "
                                                f"{images.sha(source)[:16]}, rescan {rescans[-1:]}; 512 KiB file refused: {refused}; slot {slot} boots "
                                                f"slot {found}'s splash, resets in bank {r}")
    if case == "rename_default":
        ok = 'rename 3: "Red OXOSAB"' in serial and "default bank 3" in serial and re.search(r"settings saved \(default\): OK, sector 0x1f[8c]000", serial)
        saves = re.findall(r"settings saved \((\w+)\): (\w+), sector (0x\w+), sequence (\d+)", serial)
        return bool(ok), f"saves {saves}"
    raise ValueError(case)


def stock_image(out):
    """The stock serial kernel's boot bank alone (bank 2 erased): an OXOS that reads the disk at boot."""
    path = os.path.join(out, "images", "stock.bin")
    subprocess.run(["python3", "-I", os.path.join(HERE, "omos_pack.py"), "--boot", os.path.join(OXOS, "build", "kernel", STOCK_SERIAL, "bios_256k.bin"),
                    "--no-title", "--out", path], check=True, stdout=subprocess.DEVNULL, timeout=60)
    return path


def damage_a(data):
    data[omos_settings.SLOT_A + omos_settings.ENVELOPE_PAYLOAD + 40] ^= 0x5A  # a name byte: the payload CRC no longer matches


def newer_damaged(data):
    record = omos_settings.encode(sequence=2, layout=2, default_slot=3, timeout=3, names={3: "newer"})
    omos_settings.place(data, record, omos_settings.SLOT_B)
    data[omos_settings.SLOT_B + omos_settings.ENVELOPE_PAYLOAD + 300] ^= 0x01  # damage it


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "m2_" + time.strftime("%Y%m%d_%H%M%S")))
    ap.add_argument("--only", help="comma-separated cases")
    ap.add_argument("--no-build", action="store_true", help="use the builds already made (and the test images in --out)")
    ap.add_argument("--window", action="store_true", help="show xemu's window")
    ap.add_argument("--m1-boots", type=int, default=3, help="the m1 suite's cold boots")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    cases = a.only.split(",") if a.only else CASES
    if not a.no_build:
        build(out)
    elif not os.path.exists(os.path.join(out, "bank_images", "colours.json")):  # the test images are quick: make them from the kernel already built
        run(["python3", "-I", os.path.join(HERE, "omos_test_images.py"), os.path.join(out, "bank_images"), "--build", STOCK_SERIAL],
            os.path.join(out, "build_images.log"), 900)
    lines, failed = [], 0
    reruns = []  # the cases run again because xemu froze (counted in the summary)

    def report(case, ok, why):
        nonlocal failed
        line = f"{case}: {'PASS' if ok else 'FAIL'}: {why}"
        print(line, flush=True)
        lines.append(line)
        failed += not ok

    manager_cases = [c for c in cases if c not in ("host", "m1")]
    if manager_cases:
        images = Images(out)
        names = {3: "Red OXOS", 4: "Blue OXOS", 8: "Orange 512K"}
        packers = {
            "a": lambda: images.pack("a", [3, 4, 8], {"layout": 2, "names": names}),
            "one_mb": lambda: images.pack("one_mb", [9], {"layout": 4, "names": {9: "OXOS 1 MB"}}),
            "auto": lambda: images.pack("auto", [3, 4, 8], {"layout": 2, "default": 4, "timeout": 3, "names": names}),
            "bad": lambda: images.pack("bad", [3, 4, 8], {"layout": 2, "default": 4, "names": names}, patch=damage_a),
            "newer": lambda: images.pack("newer", [3, 4, 8], {"layout": 2, "default": 4, "timeout": 3, "names": names}, patch=newer_damaged),
            "stock": lambda: stock_image(out),
        }
        disk = os.path.join(out, "images", "blank10g.qcow2")
        made = {}
        manager_size = os.path.getsize(MANAGER_ISO)
        for case in cases:
            if case == "host":
                r = subprocess.run(["make", "-C", os.path.join(OMOS, "tests", "host")], capture_output=True, text=True, timeout=900)
                checks = re.findall(r"(\d+) checks, (\d+) failures", r.stdout)
                report("host", r.returncode == 0, f"{checks[-1][0] if checks else '?'} checks, settings cross-check "
                       f"{'FAILED' if 'RESULT: FAILED' in r.stdout or r.stdout.count('RESULT: PASSED') < 2 else 'PASSED'}")
                continue
            if case == "m1":
                r = subprocess.run(["python3", "-I", os.path.join(HERE, "omos_m1_test.py"), "--out", os.path.join(out, "m1"), "--boots", str(a.m1_boots)]
                                   + (["--no-build"] if a.no_build else []), capture_output=True, text=True, timeout=3600)
                results = [line for line in r.stdout.splitlines() if ": PASS" in line or ": FAIL" in line]
                report("m1", r.returncode == 0, f"{sum(': PASS' in x for x in results)} passed, {sum(': FAIL' in x for x in results)} failed "
                       f"(out/m1/summary.txt)")
                continue
            key, steps, hold = case_steps(case)
            if key not in made:
                made[key] = packers[key]()
            where = os.path.join(out, case)
            drive = None
            if case in DISK_THROTTLE:
                if os.path.exists(disk):
                    os.remove(disk)
                subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", disk, "10G"], check=True, timeout=60)
                drive = f"index=0,media=disk,file={disk}{DISK_THROTTLE[case]}"
            tsop = images.file(0) if case == "boot_tsop" else None
            usb_storage = None
            if case == "write_hdd":
                media = os.path.join(out, "images", "write_disk.img")
                subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "disk", media, "--file", f"{images.file(3)}=E:\\OMOS\\BIOS\\red.bin",
                                "--file", f"{images.file(8)}=E:\\OMOS\\BIOS\\orange 512.bin"], check=True, timeout=120)
                drive = f"index=0,media=disk,format=raw,file={media}"
            if case == "write_mu":
                usb_storage = os.path.join(out, "images", "write_unit.img")
                subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "unit", usb_storage, "--file",
                                f"{images.file(4)}=\\OMOS\\BIOS\\blue.bin"], check=True, timeout=120)
            rc, state, serial, xemu = boot(made[key], where, steps, a.window, hold, drive=drive, tsop=tsop, usb_storage=usb_storage)
            ok, why = judge(case, images, rc, state, serial, xemu, where)
            verdict = state.get("diagnosis", {}).get("verdict")
            if not ok and verdict == "xemu froze":
                # xemu itself stopped (QMP no longer answers; OXOS CLAUDE.md): run the case once more and say so. A guest that hangs while QMP
                # answers is OMOS's or the kernel's failure and is never run again; a case that freezes twice fails.
                reruns.append(case)
                shutil.move(where, where + "_froze")
                rc, state, serial, xemu = boot(made[key], where, steps, a.window, hold, drive=drive, tsop=tsop, usb_storage=usb_storage)
                ok, why = judge(case, images, rc, state, serial, xemu, where)
                if state.get("diagnosis", {}).get("verdict") == "xemu froze":
                    ok, why = False, "xemu froze twice (" + diagnosis_text(state) + "), see " + os.path.basename(where) + "_froze/ and " + case + "/"
                else:
                    why += " (run again: xemu froze the first time, see " + os.path.basename(where) + "_froze/)"
            elif not ok and verdict:
                why += f" [{diagnosis_text(state)}: not run again]"
            report(case, ok, why)
    else:
        for case in cases:
            if case == "host":
                r = subprocess.run(["make", "-C", os.path.join(OMOS, "tests", "host")], capture_output=True, text=True, timeout=900)
                report("host", r.returncode == 0, "tests/host")
            elif case == "m1":
                r = subprocess.run(["python3", "-I", os.path.join(HERE, "omos_m1_test.py"), "--out", os.path.join(out, "m1"), "--boots", str(a.m1_boots)]
                                   + (["--no-build"] if a.no_build else []), capture_output=True, text=True, timeout=3600)
                report("m1", r.returncode == 0, "out/m1/summary.txt")
    if os.path.exists(MANAGER_ISO):
        data = open(os.path.join(out, "images", "a.bin"), "rb").read() if os.path.exists(os.path.join(out, "images", "a.bin")) else None
        if data:
            packed = struct.unpack_from("<I", data, TITLE_BANK + 8)[0] + 64
            lines.append(f"size: the manager packs to {packed:#x} bytes ({packed / 1024:.0f} KiB) of bank 2's {TITLE_BANK_SIZE:#x} "
                         f"({100 * packed / TITLE_BANK_SIZE:.0f}%), {TITLE_BANK_SIZE - packed:#x} free")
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
