#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS's xemu test harness: everything the xemu suites (tools/tests/xemu/test_*.py) share, in one module (docs/testing.md).

Sections:
  - paths, profiles, builds and the coloured bank images;
  - boot(): a case's run in xemu-resemu (each in its own process, the xemu runner below), with what the judges read off it;
  - helpers for the flash-style cases, judged from the flash the device saves;
  - suite_main(): every suite's command line, tiers and profiles, the run-again-once-when-xemu-froze rule and DIR/summary.txt;
  - the xemu runner (XEMU_DOC), the virtual pad (PAD_DOC), FATX media (MEDIA_DOC) and the coloured bank images (IMAGES_DOC).

usage (the parts that run as programs):
  harness.py xemu IMAGE OUT_DIR [...]       boot a flash image in xemu-resemu and drive it (XEMU_DOC)
  harness.py media disk|unit|read ...       FATX hard disks and memory units (MEDIA_DOC)
  harness.py images OUT_DIR [...]           the coloured OXOS bank images (IMAGES_DOC)
  harness.py build PART [PART ...]          build what the suites use: manager|flashboot|stock|images|flash_tool|diag|
                                            driver_title|hdd_title
"""
import argparse, colorsys, fcntl, hashlib, json, os, re, shutil, signal, socket, struct, subprocess, sys, time, zlib

HERE = os.path.dirname(os.path.abspath(__file__))
HARNESS = os.path.abspath(__file__)
TOOLS = os.path.dirname(os.path.dirname(HERE))
OMOS = os.path.dirname(TOOLS)
WS = os.path.dirname(OMOS)
OXOS = os.path.join(WS, "OXOS")
sys.path.insert(0, TOOLS)
import omos_pack, omos_settings  # noqa: E402

# --- What the suites boot

KERNELS = os.path.join(OXOS, "build", "kernel")
FLASHBOOT_DIR = {"xenium": os.path.join(KERNELS, "flashboot_serial"), "aladdin": os.path.join(KERNELS, "flashboot_aladdin1mb_serial")}
FLASHBOOT = {chip: os.path.join(folder, "bios_256k.bin") for chip, folder in FLASHBOOT_DIR.items()}
# The same boot banks without the serial log. The serial kernel takes IRQ 4 for COM1, which in xemu is the network card's too: a case that uses
# the network runs on these, and is judged by what the network, the flash and the screen say.
QUIET_FLASHBOOT_DIR = {"xenium": os.path.join(KERNELS, "flashboot"), "aladdin": os.path.join(KERNELS, "flashboot_aladdin1mb")}
QUIET_FLASHBOOT = {chip: os.path.join(folder, "bios_256k.bin") for chip, folder in QUIET_FLASHBOOT_DIR.items()}
STOCK_SERIAL_NAME = "omos_stock_serial"  # OXOS/build/kernel/<this>: the stock serial kernel (no FLASHBOOT) the test images repack
STOCK_SERIAL = os.path.join(KERNELS, STOCK_SERIAL_NAME, "bios_256k.bin")
MANAGER_DIR = os.path.join(OMOS, "apps", "manager")
MANAGER_ISO = os.path.join(MANAGER_DIR, "build", "OMOS", "OMOS.iso")  # the usual build, which writes settings (decision 50)
TOOL_DIR = os.path.join(OMOS, "apps", "flash_tool")
TOOL_XBE = os.path.join(TOOL_DIR, "build", "xbox", "default.xbe")
TOOL_ISO = os.path.join(TOOL_DIR, "build", "OMOS_Flash", "OMOS_Flash.iso")
DIAG_DIR = os.path.join(OMOS, "apps", "diag")
DIAG_XBE = os.path.join(DIAG_DIR, "build", "xbox", "default.xbe")
SPLASH = os.path.join(OMOS, "apps", "splash", "omos_splash.svg")
TEST_IMAGES = os.path.join(OMOS, "build", "test_images")  # the coloured bank images (images_main), shared by every suite
CHIP_KEY = {"xenium": "xenium", "aladdin": "aladdin1mb"}  # omos_pack's names
NEW_VERSION = "0.0.9"  # the version the flash-style suites stamp on the build under test (omos_pack --omos-version)

CRASH = re.compile(r"\*\*\* (bug check|unhandled exception|fatal error \d+|double fault|page fault)")
SPLASH_RAM, SPLASH_RECORD = 0xC00000, 0x2380  # where an OXOS 2BL copies its splash, and the record that says so (OXOS kernel/boot/bl.cpp)
BOOTED_STEPS = ["until:cold boot@30", "wait:3", f"mem:splash_record:{SPLASH_RECORD:#x}:16", f"mem:splash:{SPLASH_RAM:#x}:0x40000", "shot:booted"]
LIST_START = ["until:READY@120", "wait:1.5", "shot:list"]
# A bank plan's question (docs/bank_sizes.md), NO first: YES carries it out, NO changes nothing.
ASKED = ["until:OMOS: plan: @30", "wait:0.5"]
YES = ASKED + ["shot:confirm", "press:DOWN", "wait:0.3", "press:A", "until:OMOS: plan: yes@10"]
NO = ASKED + ["shot:refused_plan", "press:A", "until:OMOS: plan: no@10", "wait:0.5"]
# From the browser's list of sources to E:\\OMOS\\BIOS on the hard disk.
TO_FOLDER = ["until:browse: sources@30", "wait:0.5", "press:DOWN", "press:A", "press:A", "press:A", "until:browse E:\\OMOS\\BIOS: @20", "wait:0.5"]
ERROR_STEPS = ["wait:25", "shot:error"]

# --- Profiles: the board a case runs on. The three Xenium ones are modchip-xenium's profile= (OMOS_XENIUM_PROFILE); aladdin1mb is
# the modchip-aladdin device.

PROFILES = ["xemu", "genuine-ice", "openxenium-legacy", "aladdin1mb"]
XENIUM_PROFILES = PROFILES[:3]
ALL = tuple(PROFILES)
XENIUMS = tuple(XENIUM_PROFILES)


def chip_of(profile):
    return "aladdin" if profile == "aladdin1mb" else "xenium"


def profile_env(profile):
    return dict(os.environ, OMOS_XENIUM_PROFILE="" if profile in ("xemu", "aladdin1mb") else profile)


# --- Building

def run(cmd, log, timeout, cwd=None, env=None):
    """Runs cmd with its output appended to log; stops the suite when it fails."""
    os.makedirs(os.path.dirname(log), exist_ok=True)
    with open(log, "ab") as f:
        r = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=timeout, cwd=cwd, env=env)
    if r.returncode != 0:
        sys.exit(f"failed ({r.returncode}): {' '.join(cmd)}; see {log}")


BUILDS = ["manager", "flashboot", "flashboot_quiet", "stock", "images", "flash_tool", "diag", "driver_title", "hdd_title"]


def build(what, log):
    """Builds the parts named in what (BUILDS), in that order, into the tree (make is incremental: what is up to date is not rebuilt)."""
    for part in [p for p in BUILDS if p in what]:
        print(f"building {part} ...", flush=True)
        if part == "manager":
            run(["make", "-C", MANAGER_DIR, f"-j{os.cpu_count()}"], log, 1800)
            run(["make", "-C", MANAGER_DIR, "iso"], log, 900)
        elif part == "flashboot":
            run(["python3", "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), SPLASH], log, 60)
            run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot_serial", f"SPLASH={SPLASH}"], log, 1800)
            run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot_serial", "OMOS_CHIP=aladdin1mb", f"SPLASH={SPLASH}"], log, 1800)
        elif part == "flashboot_quiet":
            run(["python3", "-I", os.path.join(OMOS, "apps", "splash", "make_omos_splash.py"), SPLASH], log, 60)
            run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot", f"SPLASH={SPLASH}"], log, 1800)
            run(["make", "-C", os.path.join(OXOS, "kernel"), "flashboot", "OMOS_CHIP=aladdin1mb", f"SPLASH={SPLASH}"], log, 1800)
        elif part == "stock":
            stock = os.path.dirname(STOCK_SERIAL)
            run(["make", "-C", os.path.join(OXOS, "kernel"), f"BUILD={stock}", "SELFTEST=0", "SERIAL=1", STOCK_SERIAL], log, 1800)
        elif part == "images":
            run(["python3", "-I", HARNESS, "images", TEST_IMAGES, "--build", STOCK_SERIAL_NAME], log, 900)
        elif part == "flash_tool":
            run(["make", "-C", TOOL_DIR, f"-j{os.cpu_count()}"], log, 1800)
            run(["make", "-C", TOOL_DIR, "iso"], log, 600)
        elif part == "diag":
            run(["make", "-C", DIAG_DIR, f"-j{os.cpu_count()}"], log, 1800)
        elif part == "driver_title":
            run(["make", "-C", os.path.join(OMOS, "tests", "titles", "xenium_driver_test"), f"-j{os.cpu_count()}", "iso"], log, 1800)
        elif part == "hdd_title":
            run(["make", "-C", os.path.join(OMOS, "tests", "titles", "hddtest"), "iso"], log, 900)


class Images:
    """The coloured OXOS bank images (images_main) in TEST_IMAGES: slot 0 (pink, the console's own flash), 3-6 (256 KiB), 7-8 (512 KiB), 9 (1 MiB)."""

    def __init__(self):
        path = os.path.join(TEST_IMAGES, "colours.json")
        if not os.path.exists(path):
            run(["python3", "-I", HARNESS, "images", TEST_IMAGES, "--build", STOCK_SERIAL_NAME], os.path.join(TEST_IMAGES + ".log"), 900)
        self.colours = {int(k): v for k, v in json.load(open(path)).items()}

    def file(self, slot):
        return os.path.join(TEST_IMAGES, self.colours[slot]["file"])

    def sha(self, slot):
        return hashlib.sha256(open(self.file(slot), "rb").read()).hexdigest()

    def name(self, slot):
        return self.colours.get(slot, {}).get("name")

    def splash(self, slot):
        """The splash blob ("XKSPLASH" header + scene) in slot's image: what its 2BL copies to RAM."""
        data = open(self.file(slot), "rb").read()
        at = data.find(b"XKSPLASH", 0x40000 if len(data) == 0x80000 else 0)  # a 512 KiB image starts from its upper half
        return data[at:at + 20 + struct.unpack_from("<I", data, at + 12)[0]]


def pack_image(path, chip="xenium", boot=None, title=MANAGER_ISO, banks=None, settings=None, patch=None):
    """A flash image for chip, packed by omos_pack: boot (default: OXOS's FLASHBOOT serial boot bank for chip), title (None: none), banks
    {slot: file}, settings {layout, default, timeout, names} (None: none written), then patch(bytearray) applied."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    args = ["python3", "-I", os.path.join(TOOLS, "omos_pack.py"), "--chip", CHIP_KEY[chip], "--boot", boot or FLASHBOOT[chip], "--out", path]
    args += ["--title", title] if title else ["--no-title"]
    for slot, file in (banks or {}).items():
        args += ["--bank", f"{slot}={file}"]
    if settings is not None:
        args += ["--settings", "--default", str(settings.get("default", 0)), "--timeout", str(settings.get("timeout", 5))]
        if chip == "xenium":
            args += ["--layout", str(settings.get("layout", 0))]
        for slot, text in settings.get("names", {}).items():
            args += ["--name", f"{slot}={text}"]
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, timeout=60)
    if patch:
        data = bytearray(open(path, "rb").read())
        patch(data)
        open(path, "wb").write(data)
    return path


def pack_release(chip, out, boot, title, version):
    """An image as the hand-off makes one (with its .sha256 and manifest), recording version."""
    run(["python3", "-I", os.path.join(TOOLS, "omos_pack.py"), "--chip", CHIP_KEY[chip], "--boot", boot, "--title", title, "--out", out,
         "--omos-version", version, "--allow-small-free"], out + ".log", 300)
    return out


def sha256_of(path):
    """A file's SHA-256, for media a case must leave as they were."""
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def make_disk(path, files, log=None):
    """A FATX hard disk image holding files (["HOST=E:\\FOLDER\\NAME", ...])."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    run(["python3", "-I", HARNESS, "media", "disk", path] + [x for f in files for x in ("--file", f)], log or path + ".log", 300)
    return path


def oxos_exfat():
    """OXOS's exFAT disk builder and checker (OXOS/tests/exfat.py)."""
    folder = os.path.join(OXOS, "tests")
    if folder not in sys.path:
        sys.path.append(folder)
    import exfat
    return exfat


def make_exfat_disk(path, files):
    """An 8 GB hard disk image with one exFAT volume, as OXOS uses it (/E is drive E:), holding files (["HOST=E:\\FOLDER\\NAME", ...])."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    disk = oxos_exfat().Builder(8 << 30)
    for file in files:
        host, _, name = file.partition("=")
        disk.add("/" + name.replace(":", "", 1).replace("\\", "/"), open(host, "rb").read())
    disk.write(path, raw=True)
    return path


def check_exfat_disk(path, work):
    """What is wrong with the exFAT volume on the disk image path, by OXOS's checker and by this PC's fsck.exfat: [] when nothing."""
    x = oxos_exfat()
    volume = x.EXFAT(x.open_image(path))
    problems = [str(p) for p in volume.check()[0]]
    ran = x.fsck_exfat(path, volume.lba, work)
    if ran is None:
        return problems + ["fsck.exfat or qemu-img is not installed (exfatprogs, qemu-utils)"]
    return problems + [f"fsck.exfat: {where} {what}" for where, what in x.fsck_errors(ran[1])]


def read_off_exfat(path, name):
    """The bytes of name ("E:\\FOLDER\\FILE") on the exFAT disk image path."""
    x = oxos_exfat()
    return bytes(x.EXFAT(x.open_image(path)).read_file("/" + name.replace(":", "", 1).replace("\\", "/")))


def make_unit(path, files, log=None):
    """A memory unit image holding files (["HOST=\\FOLDER\\NAME", ...])."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    run(["python3", "-I", HARNESS, "media", "unit", path] + [x for f in files for x in ("--file", f)], log or path + ".log", 300)
    return path


def read_off_disk(disk, path, to):
    """Copies path (E:\\...) off a disk image made by make_disk to the host file to; False when it is not there."""
    r = subprocess.run(["python3", "-I", HARNESS, "media", "read", disk, path, "--to", to], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=120)
    return r.returncode == 0


# --- Running a case in xemu

class Run:
    """One xemu run's results: the runner's exit status, state.json, COM1 (serial.log), xemu's log, and the flash the device saved."""

    def __init__(self, rc, where):
        self.rc, self.where = rc, where
        read = lambda name: open(os.path.join(where, name), "rb").read().decode("latin-1") if os.path.exists(os.path.join(where, name)) else ""
        self.serial, self.xemu = read("serial.log"), read("xemu.log")
        path = os.path.join(where, "state.json")
        self.state = json.load(open(path)) if os.path.exists(path) else {"error": "no state.json"}
        saved = os.path.join(where, "flash_after.bin")
        self.flash = open(saved, "rb").read() if os.path.exists(saved) else b""
        if os.path.exists(saved):
            os.remove(saved)  # judged from memory; flash images are not kept as evidence

    @property
    def verdict(self):
        return self.state.get("diagnosis", {}).get("verdict")


def boot(image, where, steps, profile="xemu", props=(), hold=None, drive=None, disk=None, tsop=None, usb_storage=None, kernel_map=None,
         save_flash=False, window=False, timeout=900, shots=None, chip=None, eeprom=None, dvd=None,
         net=None, serial=True):
    """Boots image in xemu-resemu on profile's board and runs steps (XEMU_DOC); where is emptied first. drive: a -drive argument; disk: a raw
    hard disk image; save_flash: the device saves the flash after the run (Run.flash). kernel_map: the boot kernel's build folder, so each
    shot carries its fatal error and bug check codes. chip: the device, when it is not the profile's (a wrong-chip case). eeprom: the
    console's EEPROM (a synthetic one, never a console's), as where/eeprom.bin, which xemu then uses and changes. dvd: a disc image in the DVD
    drive from power-on. net: "nat:PORT" (host PORT reaches the console's port 80) or "udp:PORT:PEER" (the console's Ethernet frames go to and
    come from 127.0.0.1:PEER). serial: COM1's log."""
    if os.path.exists(where):
        shutil.rmtree(where)
    os.makedirs(where)
    if eeprom is not None:
        open(os.path.join(where, "eeprom.bin"), "wb").write(eeprom)
    chip = chip or chip_of(profile)
    cmd = ["python3", "-I", HARNESS, "xemu", image, where, "--chip", chip] + (["--serial"] if serial else [])
    if net:
        cmd += ["--net", net]
    cmd += ["--shots", shots] if shots else ["--steps", ",".join(steps)]
    if kernel_map:
        cmd += ["--map", os.path.join(kernel_map, "oxoskrnl.map")]
    for prop in props:
        cmd += ["--chip-prop", prop]
    if save_flash:
        cmd += ["--chip-prop", f"save-path={os.path.join(where, 'flash_after.bin')}"]
    if disk:
        drive = f"index=0,media=disk,format=raw,file={disk}"
    if drive:
        cmd += ["--xemu-arg=-drive", f"--xemu-arg={drive}"]
    if tsop:
        cmd += ["--tsop", tsop]
    if dvd:
        cmd += ["--dvd", dvd]
    if usb_storage:
        cmd += ["--usb-storage", usb_storage]
    if hold:
        cmd += ["--hold", hold]
    if window:
        cmd += ["--window"]
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, env=profile_env(profile))
    open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
    time.sleep(0.5)
    return Run(r.returncode, where)


def progress_stalls(serial, phases, step=0x10000):
    """What is wrong with the progress a title told on COM1 ("...: progress: PHASE [WHERE] DONE/TOTAL"), or None: every phase of phases was
    shown, none went back, and none was told less often than every step bytes."""
    last, seen = None, []
    for m in re.finditer(r": progress: ([A-Z ]+?)(?: ([A-Z ]+: SECTOR \d+ OF \d+|MANAGER|BOOT BANK))? (\d+)/(\d+)", serial):
        phase, where, done, total = m.group(1), m.group(2), int(m.group(3)), int(m.group(4))
        if last and last[0] == phase and last[1] == total and done < last[2] and done != 0:
            return f"{phase} went back from {last[2]} to {done}"
        if step and last and last[0] == phase and last[1] == total and done - last[2] > step:
            return f"{phase} jumped from {last[2]} to {done}"
        last = (phase, total, done)
        seen.append(phase)
    missing = [phase for phase in phases if phase not in seen]
    return f"never shown: {missing}" if missing else None


def crashes(serial):
    """Crash lines: any before a bank boots; after one boots, any but the stock kernel's No HDD error (9)."""
    cut = serial.find("OMOS: boot slot")
    before, after = (serial, "") if cut < 0 else (serial[:cut], serial[cut:])
    found = [m.group(0) for m in CRASH.finditer(before)]
    found += [m.group(0) for m in CRASH.finditer(after) if m.group(0) != "*** fatal error 9"]
    return found


def panic(run):
    """Why a manager run failed outright (the runner, a crash line, a bug check in a shot), or None."""
    if run.rc or "error" in run.state:
        return f"xemu: {run.state.get('error', run.rc)}"
    crash = crashes(run.serial)
    if crash:
        return f"crash: {crash}"
    for shot in run.state.get("shots", []):
        if shot.get("bug_check_code"):
            return f"bug check {shot['bug_check_code']:#x} at shot {shot['png']}"
    return None


def splash_slot(images, where, slots):
    """The slot whose splash is the one in RAM (saved by BOOTED_STEPS' mem: steps), or None."""
    path = os.path.join(where, "splash.bin")
    if not os.path.exists(path):
        return None
    ram = open(path, "rb").read()
    record = open(os.path.join(where, "splash_record.bin"), "rb").read()
    size = struct.unpack_from("<I", record, 8)[0]
    for slot in slots:
        blob = images.splash(slot)
        if len(blob) == size and ram[:size] == blob:
            return slot
    return None


def xenium_resets(xemu):
    """The Xenium bank each system reset started in."""
    return re.findall(r"xenium_reset: reset, bank (\d+)", xemu)


def aladdin_resets(xemu):
    """The flash bank each system reset started in: 'c0000' (boot), '80000' (user), '0' (manager), 'off' (the console's own flash)."""
    return [f"{int(m.group(1), 16):x}" if m.group(1) else "off" for m in re.finditer(r"aladdin_reset: reset, (?:flash ([0-9a-f]+)|chip off)", xemu)]


def aladdin_controls(xemu):
    return [int(v, 16) for v in re.findall(r"aladdin_io_write: control 0x([0-9a-f]+)", xemu)]


def xenium_writes(xemu):
    """The Xenium register writes xemu logged, in order: ('EF', value) or ('EE', value)."""
    writes = []
    for line in xemu.splitlines():
        if line.startswith("xenium_io_write: Write 0x"):
            value, register = line.split("Write 0x")[1].split(" to IO register 0x")
            writes.append((register.strip(), int(value, 16)))
    return writes


def bank_line(serial, slot):
    m = re.search(rf"OMOS: bank {slot}: (\w+) (\w+) sha256 ([0-9a-f]+)", serial)
    return m.groups() if m else None


def diagnosis_text(state):
    """The xemu runner's diagnosis of a run that stopped responding, in one line."""
    d = state.get("diagnosis", {})
    parts = [d.get("verdict", "?"), "QMP answers" if d.get("qmp_answers") else "QMP silent"]
    if d.get("qmp_answers"):
        parts += [f"guest {d.get('guest_status')}", "EIP moves" if d.get("eip_moves") else "EIP still",
                  "frames change" if d.get("frames_change") else "picture still"]
    if "xemu_cpu_percent" in d:
        parts.append(f"xemu CPU {d['xemu_cpu_percent']}%")
    return ", ".join(parts)


# --- Flash images for the flash-style cases (judged from the flash the device saves)

def pattern(size, seed):
    return bytes((i * 31 + seed + (i >> 11)) & 0xFF for i in range(size))


def owned(chip):
    return [(o, z) for _, o, z in omos_pack.OWNED[CHIP_KEY[chip]]]


def genuine_image(new, default=0, copy_b=False):
    """The Xenium build new (a path) with the stock serial OXOS in slot 3, patterns in slots 4-6 and the recovery area below the settings,
    and a settings envelope in slot A naming slot 3 with the default given; slot B erased. copy_b adds an older copy in slot B."""
    flash = bytearray(open(new, "rb").read())
    flash[0:0x40000] = open(STOCK_SERIAL, "rb").read()
    flash[0x040000:0x100000] = pattern(0xC0000, 4)
    flash[0x1C0000:0x1F8000] = pattern(0x38000, 9)
    flash[0x1FC000:0x200000] = b"\xFF" * 0x4000
    omos_settings.place(flash, omos_settings.encode(2, 0, default, 1, {3: "STOCK SERIAL"}), omos_settings.SLOT_A)
    if copy_b:
        omos_settings.place(flash, omos_settings.encode(1, 0, 0, 1, {3: "OLDER COPY"}), omos_settings.SLOT_B)
    return bytes(flash)


def changed_ranges(before, after):
    """[(start, end)] of the 4 KiB pieces that differ."""
    out = []
    for a in range(0, len(before), 0x1000):
        if before[a:a + 0x1000] != after[a:a + 0x1000]:
            if out and out[-1][1] == a:
                out[-1] = (out[-1][0], a + 0x1000)
            else:
                out.append((a, a + 0x1000))
    return out


def inside(ranges, allowed):
    return all(any(lo <= a and b <= hi for lo, hi in allowed) for a, b in ranges)


def xodk_run(title_dir, where, passed="RESULT: PASSED", timeout=180):
    """Builds and boots a test title with the workspace's tools/xodk-run.sh (OXOS's serial kernel, no modchip) and copies its logs to where.
    (exit status, serial log)."""
    os.makedirs(where, exist_ok=True)
    r = subprocess.run([os.path.join(WS, "tools", "xodk-run.sh"), title_dir, "--pass", passed, "--timeout", str(timeout)],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout + 900)
    open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
    latest = os.path.join(WS, "logs", "latest")
    serial = ""
    for name in ("serial.log", "build.log"):
        src = os.path.join(latest, name)
        if os.path.exists(src):
            shutil.copy(src, os.path.join(where, name))
    if os.path.exists(os.path.join(where, "serial.log")):
        serial = open(os.path.join(where, "serial.log"), "rb").read().decode("latin-1")
    return r.returncode, serial


# --- The suites' runner

class Case:
    """A case: its function fn(ctx, profile, where) -> (ok, why) or [(label, ok, why), ...], and the profiles it runs on in each tier."""

    def __init__(self, name, fn, standard=(), full=(), retry=True):
        self.name, self.fn, self.standard, self.full, self.retry = name, fn, tuple(standard), tuple(full or standard), retry


class Context:
    """What a suite's cases share in one run: the output folder, the options, the test images and a cache for what they build."""

    def __init__(self, out, tier, window, args=None):
        self.out, self.tier, self.window, self.args = out, tier, window, args
        self.cache = {}
        self._images = None

    @property
    def images(self):
        if self._images is None:
            self._images = Images()
        return self._images

    def once(self, key, make):
        """make()'s result, made the first time key is asked for."""
        if key not in self.cache:
            self.cache[key] = make()
        return self.cache[key]


def suite_main(name, doc, cases, needs, extra=None, options=None):
    """Runs a suite: its cases on their profiles for the tier, a case xemu froze in (QMP silent) once more, then DIR/summary.txt.
    needs: the BUILDS it uses. extra(ctx, lines): summary lines it adds. options(parser): the suite's own options, in ctx.args. Exit status
    0 when every case passed."""
    ap = argparse.ArgumentParser(description=doc, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "tests", f"{name}_{time.strftime('%Y%m%d_%H%M%S')}"))
    ap.add_argument("--tier", choices=["standard", "full"], default="full", help="which profiles and cases (default full: every one)")
    ap.add_argument("--profiles", default=",".join(PROFILES), help="only these profiles (comma-separated)")
    ap.add_argument("--only", help="only these cases (comma-separated)")
    ap.add_argument("--no-build", action="store_true", help="use what is built (make test-* builds once for every suite)")
    ap.add_argument("--window", action="store_true", help="show xemu's window")
    ap.add_argument("--list", action="store_true", help="print the cases and their profiles per tier, and stop")
    if options:
        options(ap)
    a = ap.parse_args()
    if a.list:
        for case in cases:
            print(f"{case.name}: standard {','.join(case.standard) or '-'}; full {','.join(case.full) or '-'}")
        return 0
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        build(needs, os.path.join(out, "build.log"))
    ctx = Context(out, a.tier, a.window, a)
    wanted_profiles = a.profiles.split(",") + ["host"]  # a host-only case (no xemu) runs whatever --profiles says
    wanted_cases = a.only.split(",") if a.only else None
    unknown = [c for c in (wanted_cases or []) if c not in [case.name for case in cases]]
    if unknown:
        sys.exit(f"{name}: no case {', '.join(unknown)}")
    lines, failed, passed, reruns = [], 0, 0, []
    start = time.time()
    for case in cases:
        if wanted_cases and case.name not in wanted_cases:
            continue
        for profile in [p for p in (case.full if a.tier == "full" else case.standard) if p in wanted_profiles]:
            where = os.path.join(out, profile, case.name)
            print(f"{profile} {case.name} ...", flush=True)
            result = case.fn(ctx, profile, where)
            results = result if isinstance(result, list) else [(case.name, *result)]
            frozen = any(not ok for _, ok, _ in results) and _froze(where)
            if frozen and case.retry:
                # xemu itself stopped (QMP no longer answers; OXOS CLAUDE.md): the case runs once more, and the summary says so. A guest
                # that hangs while QMP answers is OMOS's or the kernel's failure and never runs again; a case that freezes twice fails.
                reruns.append(f"{profile} {case.name}")
                shutil.rmtree(where + "_froze", ignore_errors=True)
                shutil.move(where, where + "_froze")
                result = case.fn(ctx, profile, where)
                results = result if isinstance(result, list) else [(case.name, *result)]
                again = _froze(where)
                results = [(label, ok and not again, why + (" (xemu froze twice)" if again and not ok else
                                                            " (run again: xemu froze the first time, see " + os.path.basename(where) + "_froze/)"))
                           for label, ok, why in results]
            for label, ok, why in results:
                line = f"{'PASS' if ok else 'FAIL'} {profile} {label}: {why}"
                print("  " + line, flush=True)
                lines.append(line)
                failed += not ok
                passed += ok
    if extra:
        extra(ctx, lines)
    lines.append(f"{passed}/{passed + failed} passed in {time.time() - start:.0f} s; reruns: {len(reruns)}"
                 + (f" ({', '.join(reruns)}: xemu froze, QMP silent)" if reruns else ""))
    lines.append(f"RESULT: {'PASSED' if not failed and passed else 'FAILED'} ({failed} failure(s))")
    print("\n".join(lines[-2:]))
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print(f"evidence: {out}")
    return 0 if not failed and passed else 1


def _froze(where):
    """True when the xemu runner's diagnosis of the run in where (or of any run below it) says xemu itself froze."""
    for root, _, files in os.walk(where):
        if "state.json" in files:
            try:
                if json.load(open(os.path.join(root, "state.json"))).get("diagnosis", {}).get("verdict") == "xemu froze":
                    return True
            except (OSError, ValueError):
                pass
    return False


# --- The xemu runner

XEMU_DOC = """Boot a 2 MiB OpenXenium image in Team Resurgent's xemu fork (-device modchip-xenium), with no hard disk, and save what it shows.

usage: harness.py xemu IMAGE OUT_DIR [--shots 8,30] [--xemu PATH] [--serial] [--mem 64] [--map oxoskrnl.map]
       harness.py xemu IMAGE OUT_DIR --serial --steps 'until:READY,shot:list,press:A,...' [--hold A] [--window]

The fork emulates the Xenium (flash banks on I/O 0xEF, LED on 0xEE) and prints every register access and bank switch on stdout (OUT_DIR/xemu.log). xemu
runs with SDL's offscreen driver (no window). At each time in --shots (seconds from power-on) the screen is read from guest memory as OXOS's
tools/fbshot.py does (the NV2A scan-out surface: right for screens the CPU draws: the boot splash, the kernel's error screens, a title's debug screen) and
saved as OUT_DIR/shot_<seconds>s.png, with EIP and the OXOS 2BL's flash-title record (physical 0x23A0) in OUT_DIR/state.json. --serial writes COM1
(a SERIAL=1 kernel's log, titles' printf) to OUT_DIR/serial.log. --map (the kernel's linker map) adds the kernel's fatal error code to each shot
(user_interface::FatalErrorCode: 0, or the error screen's code) and its last bug check (core::LastBugCheckCode: 0, or the panic's code). No MCPX boot ROM is used: OXOS needs none.

--steps runs a script instead of --shots, comma-separated, each step after the one before (the virtual pad (the pad section below), on controller port 1, presses
the buttons: A B X Y WHITE BLACK BACK START LT RT UP DOWN LEFT RIGHT):
  wait:S          wait S seconds
  until:TEXT[@S]  wait (at most S seconds, default 90) until serial.log has TEXT after the last text found; not found: exit status 3
  shot:NAME       save the screen as OUT_DIR/shot_NAME.png
  grab:NAME       with --window: save xemu's window (ffmpeg x11grab) as OUT_DIR/grab_NAME.png: the screen as shown, at any video mode
                  (shot: reads a 640 x 480 surface from guest memory, so a 720p frame comes out scrambled)
  press:B[:N]     press button B (N times);  down:B / up:B  hold it / let go
  tool:NAME       the manager's list: START, then the tools menu's entry NAME (exit status 3 when the menu does not have it)
  mem:NAME:ADDRESS:SIZE  save guest physical memory as OUT_DIR/NAME.bin
  reset           the console's own reset, asked of the SMC over the SMBus as a kernel does: the chip keeps its bank (Qmp.warm_reset)
  file:NAME[@S]   wait until OUT_DIR/NAME exists (a suite's test that runs beside the console)
  exits:S         wait until xemu ends by itself (the console powered off); nothing may follow it
  sigstop         stop xemu's process (SIGSTOP): every thread waits, as when xemu freezes; test_harness.py checks the diagnosis with it
--chip aladdin boots IMAGE (1 MiB) in the fork's modchip-aladdin device (the 1 MB Aladdin, OMOS docs/aladdin.md) instead of the Xenium; --chip-prop
KEY=VALUE sets one of its properties (wp=off, tbl=off, pad-bt=on, ...). --hold B holds button B from before power-on (until an up:B step). --usb-storage IMAGE plugs a raw memory unit image (harness.py media unit) into
front port 2 as a USB mass-storage device once QMP answers (as xemu plugs in its own memory units; xemu crashes when the device is on its command line). --window shows xemu's window (SDL on X11) instead of running offscreen.

--hdd IMAGE and --dvd ISO set xemu's own hard disk and DVD drive (hdd_path, dvd_path); a title on the DVD boots when the
flash's kernel runs none (the stock kernel from --tsop with --chip-prop boot-bank=0, for example).
Exit status 0 when xemu ran to the last shot or step, 3 when an until: step timed out, 5 when xemu died or froze.

When xemu stops answering (a QMP command times out) or an until: step times out, the run is diagnosed before xemu is stopped, and state.json's
"diagnosis" says what was still alive: whether QMP answers a probe within PROBE_TIMEOUT s, the guest's run state, whether EIP moves, whether the picture on
screen changes (frames), and xemu's CPU use. Its "verdict" is "xemu froze" only when QMP no longer answers: xemu itself stopped (OXOS CLAUDE.md). When QMP
still answers, the emulator works and whatever stopped is the guest: "guest hung" (EIP and picture still) or "guest running, no progress"; neither is a
freeze, so a test must count it as a failure, never run it again.
"""

# The ResEmu-X port (ChrisGPlugs/xemu, branch omos/resemu). OMOS_XEMU names another build, such as the old setup's (omos/dev, in xemu-xenium/).
DEFAULT_XEMU = os.path.abspath(os.environ.get("OMOS_XEMU") or os.path.join(WS, "xemu-resemu", "build", "qemu-system-i386"))
QMP_TIMEOUT = 60  # seconds without an answer: xemu froze (as OXOS's tests; with a window xemu sometimes answers after 15 s)
GPU_DRAIN = 0.1  # seconds between pausing the guest and reading its picture (take_shot)
PGRAPH_INTR = 0xFD400100  # the NV2A 3D engine's pending interrupts
PROBE_TIMEOUT = 15  # seconds the diagnosis waits for QMP to answer its probe


class Qmp:
    def __init__(self, path, deadline):
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX)
                self.sock.settimeout(QMP_TIMEOUT)
                self.sock.connect(path)
                break
            except OSError:
                self.sock.close()
                if time.time() > deadline:
                    raise TimeoutError("xemu's QMP socket never opened")
                time.sleep(0.2)
        self.f = self.sock.makefile("rw")
        self.resets = 0  # RESET events seen so far
        self.f.readline()
        self.cmd("qmp_capabilities")

    next_id = 0  # each command's id: an answer that comes late, after its command timed out, is told apart from the next one's

    def cmd(self, name, **args):
        Qmp.next_id += 1
        ident = Qmp.next_id
        message = {"execute": name, "id": ident}
        if args:
            message["arguments"] = args
        self.f.write(json.dumps(message) + "\n")
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise TimeoutError("xemu closed QMP")
            r = json.loads(line)
            if r.get("event") == "RESET":
                self.resets += 1
            if ("return" in r or "error" in r) and r.get("id", ident) == ident:
                return r

    def probe(self, seconds):
        """The guest's run state ("running", "paused", ...) if QMP answers query-status within seconds, else None."""
        self.sock.settimeout(seconds)
        try:
            return self.cmd("query-status").get("return", {}).get("status", "?")
        except (OSError, TimeoutError, ValueError):
            return None
        finally:
            self.sock.settimeout(QMP_TIMEOUT)

    def hmp(self, line):
        return self.cmd("human-monitor-command", **{"command-line": line}).get("return", "")

    def pause_between_gpu_interrupts(self):
        """Pauses the guest while the 3D engine has no interrupt pending. xemu's reset of the GPU clears the other engines' pending interrupts
        and not this one's (a console's reset clears them all), and XODK switches the GPU's interrupt on before its handler takes any: a title
        started after such a reset sometimes never gets past that (decision 73: 7 of 111 resets made at such a moment, on two
        boot kernels)."""
        deadline = time.time() + 10
        while True:
            self.cmd("stop")
            time.sleep(GPU_DRAIN)  # the engine finishes what it was given, which may raise one
            if self.words(PGRAPH_INTR, 1)[0] == 0:
                return
            if time.time() > deadline:
                raise RuntimeError("the 3D engine's interrupt stayed pending for 10 s")
            self.cmd("cont")
            time.sleep(0.005)

    def warm_reset(self):
        """The SMC's reset (its register 2 = 1, SMBus address 0x10), through the SMBus controller's ports at 0xC000. Not QMP's system_reset:
        ResEmu-X takes a reset from the host for a power cycle, which clears the chip's bank. The guest is stopped meanwhile, so its own SMBus
        cycles do not mix in."""
        before = self.resets
        self.pause_between_gpu_interrupts()
        # The device's address (write), its register, the value, then the start of a byte-data cycle.
        for port, value in ((0xC004, 0x20), (0xC008, 0x02), (0xC006, 0x01), (0xC002, 0x0A)):
            self.hmp(f"o /b {port:#x} {value:#x}")
        deadline = time.time() + 10
        while self.resets == before:
            if time.time() > deadline:
                raise RuntimeError("the SMC's reset did not reset the machine")
            time.sleep(0.05)
            self.cmd("query-status")  # reads the events that came before its answer
        self.cmd("cont")

    def words(self, address, count):
        """count 32-bit words of guest physical memory. Raises Unreadable when the monitor does not give them (it answers "Cannot access
        memory" while the machine resets, for example)."""
        out = self.hmp(f"xp/{count}wx {address:#x}")
        return self._hex_words(out, count, f"xp {address:#x}")

    def virtual_word(self, address):
        """One 32-bit word at a guest virtual address (paging on), or Unreadable."""
        return self._hex_words(self.hmp(f"x/1wx {address:#x}"), 1, f"x {address:#x}")[0]

    @staticmethod
    def _hex_words(out, count, what):
        try:
            words = [int(w, 16) for row in out.splitlines() if ":" in row for w in row.split(":")[1].split()]
        except ValueError:
            words = []
        if len(words) < count:
            raise Unreadable(f"{what}: {out.strip()[:80]}")
        return words


def png(path, data, w=640, h=480, pitch=640 * 4):
    raw = bytearray()
    for y in range(h):
        raw += b"\0"
        row = data[y * pitch:y * pitch + w * 4]
        for x in range(w):
            raw += bytes((row[4 * x + 2], row[4 * x + 1], row[4 * x]))

    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
                + chunk(b"IEND", b""))


def map_address(path, symbol):
    """The address of a variable in an OXOS kernel's lld-link map (the "Address" column of its symbol lines)."""
    for line in open(path):
        parts = line.split()
        if len(parts) >= 4 and parts[1] == symbol:
            return int(parts[2], 16)
    return None


class Unreadable(Exception):
    """The monitor did not return the memory asked for."""


def shot(q, out, seconds, fatal_at=None, bugcheck_at=None):
    """A screenshot and the state beside it. When the machine is resetting, memory cannot be read: the shot then records why
    ("unreadable") and has no picture, and the run goes on (a judge that needs the picture fails on its own)."""
    try:
        return take_shot(q, out, seconds, fatal_at, bugcheck_at)
    except Unreadable as e:
        return {"seconds": seconds, "png": None, "unreadable": str(e)}


def take_shot(q, out, seconds, fatal_at, bugcheck_at):
    start = q.words(0xFD600800, 1)[0] & 0x03FFFFFF  # NV2A PCRTC start address: the surface on screen
    dump = os.path.join(out, f"fb_{seconds}.bin")
    # The guest is paused while its picture is read, and xemu's GPU thread, which a pause does not stop, gets time to finish its queue. pmemsave
    # holds xemu's global lock and waits for that thread to copy the picture back; if the thread then wants the lock (pgraph.c,
    # NV097_NO_OPERATION), both wait for ever: "xemu froze" (2026-12-24, by the stacks of all threads; docs/testing.md).
    q.cmd("stop")
    time.sleep(GPU_DRAIN)
    try:
        q.cmd("pmemsave", val=start, size=640 * 4 * 480, filename=dump)
    finally:
        q.cmd("cont")
    for _ in range(50):  # pmemsave writes the file before it answers; allow a slow disk
        if os.path.exists(dump) and os.path.getsize(dump) >= 640 * 4 * 480:
            break
        time.sleep(0.1)
    data = open(dump, "rb").read()
    os.remove(dump)
    name = f"shot_{seconds}s.png" if isinstance(seconds, int) else f"shot_{seconds}.png"
    png(os.path.join(out, name), data)
    regs = q.hmp("info registers")
    eip = next((t.split("=")[1] for t in regs.split() if t.startswith("EIP=")), "?")
    record = q.words(0x23A0, 4)
    result = {"seconds": seconds, "png": name, "surface": f"{start:#x}", "eip": eip, "flash_title_record": [f"{v:#010x}" for v in record]}
    if fatal_at:
        result["fatal_error_code"] = q.virtual_word(fatal_at)
    if bugcheck_at:
        result["bug_check_code"] = q.virtual_word(bugcheck_at)
    return result


class StepTimeout(Exception):
    pass


def cpu_seconds(pid):
    """xemu's CPU time so far (all its threads), from /proc, or None."""
    try:
        fields = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
    except (OSError, IndexError, ValueError):
        return None


def diagnose(q, p, seconds=3.0):
    """What still works once a run stopped responding: QMP, the guest CPU, the picture, xemu's own CPU use (see the docstring)."""
    d = {"xemu_running": p.poll() is None}
    before, began = cpu_seconds(p.pid), time.time()
    d["qmp_answers"] = False
    status = q.probe(PROBE_TIMEOUT) if q else None
    if status is not None:
        d["qmp_answers"], d["guest_status"] = True, status
        eips, frames = set(), set()
        for _ in range(4):
            try:
                regs = q.hmp("info registers")
                eips.add(next((t.split("=")[1] for t in regs.split() if t.startswith("EIP=")), "?"))
            except (OSError, TimeoutError, ValueError):
                break
            try:
                start = q.words(0xFD600800, 1)[0] & 0x03FFFFFF
                # The picture's top quarter, by its address and a sample of its words: a flip or a redraw changes it.
                frames.add((start, tuple(q.words(start, 64)), tuple(q.words(start + 640 * 4 * 120, 64))))
            except Unreadable:
                frames.add("unreadable")  # a machine in reset has no picture to read; its EIP is still sampled
            except (OSError, TimeoutError, ValueError):
                break
            time.sleep(seconds / 4)
        d["eip_moves"], d["frames_change"] = len(eips) > 1, len(frames) > 1
        d["eips"] = sorted(eips)
    else:
        time.sleep(seconds)
    after = cpu_seconds(p.pid)
    if before is not None and after is not None:
        d["xemu_cpu_percent"] = round(100 * (after - before) / max(time.time() - began, 0.1), 1)  # one host core is 100
    if not d["xemu_running"]:
        d["verdict"] = "xemu died"
    elif not d["qmp_answers"]:
        d["verdict"] = "xemu froze"
    elif d.get("eip_moves") or d.get("frames_change"):
        d["verdict"] = "guest running, no progress"
    else:
        d["verdict"] = "guest hung"
    return d


def grab_window(pid, path):
    """Saves the X11 window of xemu process pid (the one titled "xemu ...") as a PNG with ffmpeg; False when none is found."""
    tree = subprocess.run(["xwininfo", "-root", "-tree"], capture_output=True, text=True, timeout=30).stdout
    for line in tree.splitlines():
        words = line.split()
        if len(words) < 2 or not words[0].startswith("0x") or '"xemu' not in line:
            continue
        owner = subprocess.run(["xprop", "-id", words[0], "_NET_WM_PID"], capture_output=True, text=True, timeout=30).stdout
        if owner.strip().endswith(f"= {pid}"):
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-window_id", words[0], "-i", os.environ.get("DISPLAY", ":0"),
                            "-frames:v", "1", path], timeout=60, check=False)
            return os.path.exists(path)
    return False


PRESS = 0.15         # seconds a button is held at least, and let go before the next
PRESS_LIMIT = 10     # seconds a button is held for a title that reports its presses


def run_steps(q, p, out, steps, pad, fatal_at, bugcheck_at, state, t0):
    serial_path = os.path.join(out, "serial.log")
    cursor = 0  # serial.log is searched from here: after the text the last until: step found

    reported_from = 0  # serial.log from the last reset: what was running before it reports no press

    def serial():
        return open(serial_path, "rb").read().decode("latin-1") if os.path.exists(serial_path) else ""

    def press(button):
        """Presses button. OMOS's titles say which presses they took (src/pad_log), so the button is held until its own was: xemu samples the
        pad once a turn of its window loop, and a press and release within one slow turn never reached the console (decision 71). One not taken
        in PRESS_LIMIT is a lost press, and fails the run as one. Other titles get a plain press."""
        start = time.time()
        record = [button, round(start - t0, 2)]  # since xemu started; then how long until the title took it
        state.setdefault("presses", []).append(record)
        log = serial()
        if log.rfind("PAD: on", reported_from) <= log.rfind("PAD: off", reported_from):
            pad.press(button)
            return
        # The same button again: only once the title saw it up. Busy since (reading a folder), it would take both presses for one long one.
        presses = [m.start() for m in re.finditer(rf"PAD: {button}[\r\n]", log) if m.start() > log.rfind("PAD: on")]
        down, up = presses[-1] if presses else -1, f"PAD: {button} up"
        while down >= 0 and up not in log[down:] and time.time() - start < PRESS_LIMIT and p.poll() is None:
            time.sleep(0.02)
            log = serial()
        start = time.time()
        mark, line, taken = len(log), re.compile(rf"PAD: {button}[\r\n]"), False
        pad.set(button, True)
        while not taken and time.time() - start < PRESS_LIMIT and p.poll() is None:
            time.sleep(0.02)
            taken = bool(line.search(serial(), mark))
        record.append(round(time.time() - start, 2) if taken else None)
        time.sleep(max(0, start + PRESS - time.time()))
        pad.set(button, False)
        time.sleep(PRESS)
        if not taken:
            raise StepTimeout(f"LOST PRESS: {button}, held {PRESS_LIMIT} s, was not taken by the title")

    for step in steps:
        kind, _, arg = step.partition(":")
        if p.poll() is not None:
            raise RuntimeError(f"xemu exited ({p.returncode}) before step {step}")
        if kind == "wait":
            time.sleep(float(arg))
        elif kind == "until":
            text, _, limit = arg.partition("@")
            deadline = time.time() + float(limit or 90)
            while True:
                log = open(serial_path, "rb").read().decode("latin-1") if os.path.exists(serial_path) else ""
                found = log.find(text, cursor)
                if found >= 0:
                    cursor = found + len(text)
                    state.setdefault("found", []).append({"text": text, "seconds": round(time.time() - t0, 2)})  # since xemu started
                    break
                if time.time() > deadline:
                    raise StepTimeout(f"until:{text}: not in serial.log after {float(limit or 90):.0f} s")
                if p.poll() is not None:
                    raise RuntimeError(f"xemu exited ({p.returncode}) during {step}")
                time.sleep(0.25)
        elif kind == "shot":
            result = shot(q, out, arg, fatal_at, bugcheck_at)
            state["shots"].append(result)
        elif kind == "grab":
            if not grab_window(p.pid, os.path.join(out, f"grab_{arg}.png")):
                print(f"grab:{arg}: xemu's window not found (needs --window and an X display)")
        elif kind == "press":
            button, _, count = arg.partition(":")
            for _ in range(int(count or 1)):
                press(button.upper())
        elif kind == "tool":  # START, then the entry by its name: the menu's entries depend on the row
            press("START")
            deadline = time.time() + 15
            while True:
                log = open(serial_path, "rb").read().decode("latin-1")
                m = re.compile(r"OMOS: tools: ([^\r\n]*)[\r\n]").search(log, cursor)
                if m:
                    break
                if time.time() > deadline:
                    raise StepTimeout(f"tool:{arg}: the tools menu did not open")
                time.sleep(0.1)
            cursor = m.end()
            entries = m.group(1).split(", ")
            if arg not in entries:
                raise StepTimeout(f"tool:{arg}: not in the menu ({m.group(1)})")
            time.sleep(0.3)
            for _ in range(entries.index(arg)):
                press("DOWN")
            shot(q, out, "tools", fatal_at, bugcheck_at)
            press("A")
        elif kind == "mem":
            name, address, size = arg.split(":")
            dump = os.path.join(out, f"{name}.bin")
            q.cmd("pmemsave", val=int(address, 0), size=int(size, 0), filename=dump)
            for _ in range(50):
                if os.path.exists(dump) and os.path.getsize(dump) >= int(size, 0):
                    break
                time.sleep(0.1)
        elif kind == "reset":
            q.warm_reset()
            reported_from = len(serial())
        elif kind == "file":  # until OUT_DIR has this file: the suite, which talks to the console meanwhile, says when to go on
            name, _, limit = arg.partition("@")
            deadline = time.time() + float(limit or 90)
            while not os.path.exists(os.path.join(out, name)):
                if time.time() > deadline:
                    raise StepTimeout(f"file:{name}: not made after {float(limit or 90):.0f} s")
                if p.poll() is not None:
                    raise RuntimeError(f"xemu exited ({p.returncode}) during {step}")
                time.sleep(0.05)
        elif kind == "exits":  # xemu ends by itself: the console was powered off
            try:
                p.wait(float(arg))
            except subprocess.TimeoutExpired:
                raise StepTimeout(f"exits: xemu still ran after {arg} s")
            state["powered_off"] = True
        elif kind == "pause":  # the guest, for good: a title that takes no press
            q.cmd("stop")
        elif kind == "unplug":  # the --usb-storage device, pulled out
            q.cmd("device_del", id="usb_unit")
        elif kind == "sigstop":
            p.send_signal(signal.SIGSTOP)
        elif kind in ("down", "up"):
            pad.set(arg.upper(), kind == "down")
        else:
            raise ValueError(f"unknown step {step}")
        state["steps_done"] = state.get("steps_done", 0) + 1


def set_hd_flags(path):
    """Turns on 480p, 720p and widescreen in an EEPROM xemu made (a synthetic one, never a console's): the user section's video flags at 0x94, then
    the section's checksum at 0x60 (the complement of the 32-bit sum of the section's words, carries added back). Without the file, xemu makes one
    this run: run again for the flags."""
    if not os.path.exists(path):
        print("--hd: no EEPROM in OUT_DIR yet; xemu makes one now: run again for the HD flags")
        return
    data = bytearray(open(path, "rb").read())
    flags = struct.unpack_from("<I", data, 0x94)[0] | 0x00010000 | 0x00020000 | 0x00080000
    struct.pack_into("<I", data, 0x94, flags)
    struct.pack_into("<I", data, 0x60, 0)
    total = 0
    for i in range(0x60, 0xC0, 4):
        total += struct.unpack_from("<I", data, i)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", data, 0x60, ~total & 0xFFFFFFFF)
    open(path, "wb").write(data)


def net_toml(net):
    """xemu.toml's network lines for --net, or none: xemu's network is off then."""
    if not net:
        return ""
    kind, port, *peer = net.split(":")
    if kind == "nat":
        return f"\n[net]\nenable = true\nbackend = 'nat'\n[net.nat]\nforward_ports = [{{host = {port}, guest = 80, protocol = 'tcp'}}]\n"
    return f"\n[net]\nenable = true\nbackend = 'udp'\n[net.udp]\nbind_addr = '127.0.0.1:{port}'\nremote_addr = '127.0.0.1:{peer[0]}'\n"


def xemu_main(argv=None):
    ap = argparse.ArgumentParser(description=XEMU_DOC.split("\n\n")[0])
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--shots", default="8,30", help="seconds from power-on, comma-separated")
    ap.add_argument("--xemu", default=DEFAULT_XEMU)
    ap.add_argument("--serial", action="store_true")
    ap.add_argument("--mem", default="64", choices=["64", "128"])
    ap.add_argument("--map", help="the kernel's linker map (oxoskrnl.map), to read its fatal error code")
    ap.add_argument("--steps", help="a script of steps instead of --shots (see above)")
    ap.add_argument("--hold", help="a button held from before power-on")
    ap.add_argument("--window", action="store_true", help="show xemu's window")
    ap.add_argument("--tsop", help="the console's own flash image (256 KiB-1 MiB), which Xenium bank 0 boots")
    ap.add_argument("--xemu-arg", action="append", default=[], help="an argument added to xemu's command line (repeat), e.g. a -drive")
    ap.add_argument("--hdd", help="a hard disk image (xemu's hdd_path): xemu's own drive, so a -drive for it is not needed")
    ap.add_argument("--dvd", help="an ISO in the DVD drive (xemu's dvd_path), which the kernel boots when the flash runs no title")
    ap.add_argument("--usb-storage", help="a raw memory unit image plugged into front port 2")
    ap.add_argument("--chip", default="xenium", choices=["xenium", "aladdin"], help="the modchip device IMAGE is flashed to")
    ap.add_argument("--net", help="the network: nat:PORT forwards host PORT to the console's port 80; udp:PORT:PEER exchanges its frames with a peer")
    ap.add_argument("--hd", action="store_true", help="the HDTV AV pack and, in an EEPROM already in OUT_DIR, 480p, 720p and widescreen on")
    ap.add_argument("--chip-prop", action="append", default=[], help="KEY=VALUE, a property of the chip's device (repeat)")
    a = ap.parse_args(argv)
    image, out = os.path.abspath(a.image), os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    # xemu runs on a copy: ResEmu-X writes a flash the guest changed back to its rom-path, and cases share their start images.
    rom = shutil.copyfile(image, os.path.join(out, "start_image.bin"))
    sock = f"/tmp/omos-qmp-{os.getpid()}.sock"  # Unix socket paths are limited to 107 characters
    with open(os.path.join(out, "xemu.toml"), "w") as f:
        f.write("[general]\nshow_welcome = false\nskip_boot_anim = true\n\n[display.window]\nvsync = false\n\n"
                f"[sys]\nmem_limit = '{a.mem}'\n" + ("avpack = 'hdtv'\n" if a.hd else "") + f"\n[sys.files]\nbootrom_path = ''\nflashrom_path = '{rom}'\n"
                f"eeprom_path = '{os.path.join(out, 'eeprom.bin')}'\nhdd_path = '{os.path.abspath(a.hdd) if a.hdd else ''}'\n"
                f"dvd_path = '{os.path.abspath(a.dvd) if a.dvd else ''}'\n"
                + net_toml(a.net) + (binding_toml() if a.steps or a.hold else ""))
    if a.hd:
        set_hd_flags(os.path.join(out, "eeprom.bin"))
    pad = Pad() if a.steps or a.hold else None  # before xemu starts, so xemu binds it to port 1
    if pad and a.hold:
        pad.set(a.hold.upper(), True)
    # OMOS_XENIUM_PROFILE (the xemu fork's profile= of modchip-xenium: genuine-ice, openxenium-legacy) runs any suite on that
    # board model; those profiles refuse the old genuine=on, which their own protection map replaces, so it is dropped.
    props = list(a.chip_prop)
    profile = os.environ.get("OMOS_XENIUM_PROFILE", "")
    if a.chip == "xenium" and profile:
        props = [prop for prop in props if not prop.startswith("genuine=")] + [f"profile={profile}"]
    state_profile = profile if a.chip == "xenium" else ""
    cmd = ["stdbuf", "-o0", "-e0", os.path.abspath(a.xemu), "-config_path", os.path.join(out, "xemu.toml"),
           "-qmp", f"unix:{sock},server,nowait", "-device", f"modchip-{a.chip},rom-path={rom}" + (f",tsop-path={os.path.abspath(a.tsop)}" if a.tsop else "")
           + "".join("," + prop for prop in props)]
    cmd += a.xemu_arg
    if a.serial:
        cmd += ["-device", "lpc47m157", "-serial", f"file:{os.path.join(out, 'serial.log')}"]  # the SuperIO carries COM1
    # x11: SDL's Wayland window shows nothing here; background events: the pad still reaches xemu when its window has no focus.
    # Real controllers plugged in or pulled out during a run have spoiled presses (2026-12-24): SDL leaves them alone, except an Xbox 360
    # pad, whose IDs the test pad uses: keep controllers unplugged while a tier runs.
    env = dict(os.environ, SDL_VIDEODRIVER="x11" if a.window else "offscreen", SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS="1",
               SDL_JOYSTICK_HIDAPI="0", SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=f"{VENDOR:#06x}/{PRODUCT:#06x}")
    shots = sorted(int(s) for s in a.shots.split(","))
    fatal_at = map_address(a.map, "?FatalErrorCode@user_interface@xk@@3KC") if a.map else None
    bugcheck_at = map_address(a.map, "?LastBugCheckCode@core@xk@@3KC") if a.map else None
    log = open(os.path.join(out, "xemu.log"), "w")
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=out)
    open(os.path.join(out, "xemu.pid"), "w").write(str(p.pid))
    state, status = {"image": image, "shots": [], "xenium_profile": state_profile}, 0
    q = None
    try:
        q = Qmp(sock, t0 + 30)
        if a.usb_storage:
            # Front port 2 is port 4 of the hub xemu keeps on the controller's root port 1.
            answers = [q.hmp(f"drive_add 0 if=none,id=memory_unit,format=raw,file={os.path.abspath(a.usb_storage)}"),
                       q.hmp("device_add usb-storage,drive=memory_unit,id=usb_unit,port=1.4")]
            state["usb_storage"] = [answer.strip() for answer in answers]
            if any("rror" in answer for answer in answers):
                raise RuntimeError(f"the memory unit was not plugged in: {answers}")
        if a.steps:
            shots = []
            run_steps(q, p, out, a.steps.split(","), pad, fatal_at, bugcheck_at, state, t0)
        for s in shots:
            wait = t0 + s - time.time()
            if wait > 0:
                if p.poll() is not None:
                    raise RuntimeError(f"xemu exited ({p.returncode})")
                time.sleep(wait)
            if p.poll() is not None:
                raise RuntimeError(f"xemu exited ({p.returncode})")
            state["shots"].append(shot(q, out, s, fatal_at, bugcheck_at))
    except StepTimeout as e:
        state["error"] = str(e)
        status = 3
        state["diagnosis"] = diagnose(q, p)
        if state["diagnosis"]["qmp_answers"]:
            try:
                state["shots"].append(shot(q, out, "timeout", fatal_at, bugcheck_at))
            except (OSError, TimeoutError, ValueError):
                pass
    except (OSError, TimeoutError, RuntimeError, ValueError) as e:
        state["error"] = str(e)
        status = 5
        if q is not None:
            state["diagnosis"] = diagnose(q, p)
    finally:
        if pad:
            pad.close()
        if p.poll() is None:
            p.send_signal(signal.SIGCONT)  # after a sigstop step: a stopped process never handles SIGTERM
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait(10)
        log.close()
        os.remove(rom)
        if os.path.exists(sock):
            os.remove(sock)
    with open(os.path.join(out, "state.json"), "w") as f:
        json.dump(state, f, indent=1)
    print(json.dumps(state, indent=1))
    return status




# --- The virtual pad

PAD_DOC = """A virtual game pad for driving xemu in tests: a Linux uinput device that SDL takes for an Xbox 360 pad (USB 045e:028e),
bound to xemu's controller port 1 by the xemu.toml lines binding_toml() gives.

Written from the Linux input API (linux/uinput.h, linux/input-event-codes.h) and SDL's joystick GUID layout (bus, CRC-16
of the name, vendor, product and version as little-endian 16-bit words, each followed by a zero word).
"""

EV_SYN, EV_KEY, EV_ABS, SYN_REPORT = 0x00, 0x01, 0x03, 0
# Buttons: Linux key codes of a game pad (BTN_SOUTH ...).
KEYS = {"A": 0x130, "B": 0x131, "X": 0x133, "Y": 0x134, "WHITE": 0x136, "BLACK": 0x137, "BACK": 0x13A, "START": 0x13B}
# Axes: (code, minimum, maximum). The triggers and the d-pad (a hat) are axes on this pad.
AXES = {"LX": (0x00, -32768, 32767), "LY": (0x01, -32768, 32767), "LT": (0x02, 0, 255), "RX": (0x03, -32768, 32767),
        "RY": (0x04, -32768, 32767), "RT": (0x05, 0, 255), "HAT0X": (0x10, -1, 1), "HAT0Y": (0x11, -1, 1)}
# Buttons that are axes: name -> (axis, value pressed).
AXIS_BUTTONS = {"LT": ("LT", 255), "RT": ("RT", 255), "UP": ("HAT0Y", -1), "DOWN": ("HAT0Y", 1), "LEFT": ("HAT0X", -1), "RIGHT": ("HAT0X", 1)}
BUTTONS = sorted(set(KEYS) | set(AXIS_BUTTONS))

UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT = 0x40045564, 0x40045565, 0x40045567
UI_DEV_CREATE, UI_DEV_DESTROY = 0x5501, 0x5502
BUS_USB, VENDOR, PRODUCT, VERSION = 0x03, 0x045E, 0x028E, 0x0114
NAME = f"OMOS test pad {os.getpid()}"  # its own name per process, so its own SDL GUID: another test's xemu never binds it


def sdl_guid(name=NAME):
    crc = 0
    for byte in name.encode():
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return struct.pack("<8H", BUS_USB, crc, VENDOR, 0, PRODUCT, 0, VERSION, 0).hex()


def binding_toml():
    """xemu.toml lines putting this pad on port 1, nothing else anywhere, and no automatic binding (a real pad stays out)."""
    return ("\n[input]\nauto_bind = false\n\n[input.bindings]\nport1_driver = 'usb-xbox-gamepad'\n"
            f"port1 = '{sdl_guid()}'\nport2 = ''\nport3 = ''\nport4 = ''\n")


class Pad:
    def __init__(self):
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_ABS)
        for code in KEYS.values():
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, code)
        low, high = [0] * 64, [0] * 64
        for code, lo, hi in AXES.values():
            fcntl.ioctl(self.fd, UI_SET_ABSBIT, code)
            low[code], high[code] = lo, hi
        # struct uinput_user_dev: name[80], input_id (bus, vendor, product, version), ff_effects_max, absmax, absmin, absfuzz, absflat.
        dev = struct.pack("80sHHHHi", NAME.encode(), BUS_USB, VENDOR, PRODUCT, VERSION, 0)
        dev += struct.pack("64i", *high) + struct.pack("64i", *low) + bytes(4 * 64 * 2)
        os.write(self.fd, dev)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)
        time.sleep(0.5)

    def _send(self, kind, code, value):
        os.write(self.fd, struct.pack("llHHi", 0, 0, kind, code, value))

    def set(self, button, down):
        if button in KEYS:
            self._send(EV_KEY, KEYS[button], 1 if down else 0)
        else:
            axis, value = AXIS_BUTTONS[button]
            self._send(EV_ABS, AXES[axis][0], value if down else 0)
        self._send(EV_SYN, SYN_REPORT, 0)

    def press(self, button, seconds=0.15):
        self.set(button, True)
        time.sleep(seconds)
        self.set(button, False)
        time.sleep(0.15)

    def close(self):
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        finally:
            os.close(self.fd)


# --- FATX media

MEDIA_DOC = """Make the media the manager's write-from-file tests read BIOS images from: a hard disk or a memory unit, as raw images with FATX volumes, holding
the files given.

usage: harness.py media disk OUT.img [--file HOST=E:\\FOLDER\\NAME ...]
       harness.py media unit OUT.img [--file HOST=\\FOLDER\\NAME ...]
       harness.py media read DISK.img E:\\FOLDER\\NAME [--to HOST]   (a file back off a disk this tool made, after a run wrote it)

disk: a sparse raw image of a retail 8 GB disk (0xEE8AB0 sectors, so no F:), with empty FATX volumes on C: and E: at the retail partitions' places
(https://xboxdevwiki.net/Xbox_Hard_Drive) and the cache partitions left blank. unit: an 8 MB memory unit, one FATX volume from its first byte. Each
volume is laid out as the dashboard formats one (https://xboxdevwiki.net/FATX): a 4 KiB superblock, the cluster table (16-bit entries below 65520
clusters, else 32-bit) rounded up to 4 KiB, then 16 KiB clusters numbered from 1, the top folder in cluster 1. Folders on the way to a file are made.
xemu takes the disk as -drive index=0,media=disk,format=raw,file=OUT.img and the unit as a usb-storage device (harness.py xemu --usb-storage).
"""

SECTOR = 512
CLUSTER = 16384
DISK_SECTORS = 0xEE8AB0
# The retail partitions the kernel mounts: drive -> (first sector, bytes).
DISK_PARTITIONS = {"E": (0x55F400, 0x1312D6000), "C": (0x465400, 0x1F400000)}
UNIT_BYTES = 8 * 1024 * 1024
ENTRY = 64
DIRECTORY = 0x10
STAMP = ((2026 - 2000) << 9 | 12 << 5 | 13) << 16 | 12 << 11  # 2026-12-13 12:00, date in the high word, year from 2000


class Volume:
    """A FATX volume of LENGTH bytes at BASE in the image file: files added in memory, written by finish()."""

    def __init__(self, image, base, length, header_sector=SECTOR):
        self.image, self.base, self.header_sector = image, base, header_sector
        self.count = length // CLUSTER + 1  # table entries, the reserved first one included
        self.wide = self.count >= 0xFFF0
        self.end = 0xFFFFFFFF if self.wide else 0xFFFF
        self.table_bytes = (self.count * (4 if self.wide else 2) + 4095) // 4096 * 4096
        self.data = base + 4096 + self.table_bytes
        self.table = {0: 0xFFFFFFF8 if self.wide else 0xFFF8, 1: self.end}
        self.folders = {"": (1, [])}  # lower-case path -> (first cluster, entries)
        self.next = 2

    def allocate(self, count):
        clusters = list(range(self.next, self.next + count))
        self.next += count
        if self.next > self.count:
            sys.exit("the files do not fit")
        for i, c in enumerate(clusters):
            self.table[c] = clusters[i + 1] if i + 1 < len(clusters) else self.end
        return clusters

    def write_at(self, cluster, data):
        self.image.seek(self.data + (cluster - 1) * CLUSTER)
        self.image.write(data)

    def folder(self, path):
        key = path.lower()
        if key not in self.folders:
            parent, _, name = path.rpartition("\\")
            self.folder(parent)
            cluster = self.allocate(1)[0]
            self.folders[key] = (cluster, [])
            self.folders[parent.lower()][1].append((name, DIRECTORY, cluster, 0))
        return self.folders[key][0]

    def add(self, path, data):
        folder, _, name = path.strip("\\").rpartition("\\")
        self.folder(folder)
        clusters = self.allocate(max(1, -(-len(data) // CLUSTER)))
        self.write_at(clusters[0], data)  # allocated in a row: one write
        self.folders[folder.lower()][1].append((name, 0, clusters[0], len(data)))

    def finish(self):
        self.image.seek(self.base)
        header = struct.pack("<4sIII", b"FATX", 0x4F4D4F53, CLUSTER // self.header_sector, 1)
        self.image.write(header + b"\xff" * (4096 - len(header)))
        last = max(self.table)
        packed = struct.pack(f"<{last + 1}{'I' if self.wide else 'H'}", *(self.table.get(i, 0) for i in range(last + 1)))
        self.image.write(packed)  # the rest of the table stays zero (free) in the sparse file
        for cluster, entries in self.folders.values():
            block = bytearray(b"\xff" * CLUSTER)
            for i, (name, attributes, first, size) in enumerate(entries):
                encoded = name.encode("ascii")
                if not 0 < len(encoded) <= 42:
                    sys.exit(f"a FATX name has 1 to 42 characters: {name}")
                block[i * ENTRY:(i + 1) * ENTRY] = struct.pack("<BB42sIIIII", len(encoded), attributes, encoded.ljust(42, b"\xff"), first, size,
                                                               STAMP, STAMP, STAMP)
            self.write_at(cluster, bytes(block))


def read_file(image_path, path):
    """The bytes of PATH (E:\\FOLDER\\NAME) on a disk image laid out as Volume lays one out, following the cluster table, so files the console
    wrote after the image was made read too. None when it is not there."""
    drive, _, rest = path.partition(":")
    first, length = DISK_PARTITIONS[drive.upper()]
    base = first * SECTOR
    count = length // CLUSTER + 1
    wide = count >= 0xFFF0
    table_bytes = (count * (4 if wide else 2) + 4095) // 4096 * 4096
    data = base + 4096 + table_bytes
    with open(image_path, "rb") as f:
        def entry(cluster):
            size = 4 if wide else 2
            f.seek(base + 4096 + cluster * size)
            value = int.from_bytes(f.read(size), "little")
            return value if value < (0xFFFFFFF0 if wide else 0xFFF0) else None

        def chain(cluster):
            seen = []
            while cluster is not None and cluster not in seen and len(seen) < count:
                seen.append(cluster)
                cluster = entry(cluster)
            return seen

        def read(cluster):
            f.seek(data + (cluster - 1) * CLUSTER)
            return f.read(CLUSTER)

        cluster, size = 1, None
        for name in [n for n in rest.split("\\") if n]:
            found = None
            for folder_cluster in chain(cluster):
                block = read(folder_cluster)
                for i in range(0, CLUSTER, ENTRY):
                    length_byte = block[i]
                    if length_byte in (0x00, 0xFF):
                        break
                    if length_byte == 0xE5 or length_byte > 42:
                        continue
                    if block[i + 2:i + 2 + length_byte].decode("latin-1").lower() == name.lower():
                        found = struct.unpack_from("<II", block, i + 44)
                        break
                if found:
                    break
            if not found:
                return None
            cluster, size = found
        return b"".join(read(c) for c in chain(cluster))[:size] if size is not None else None


def media_main(argv=None):
    parser = argparse.ArgumentParser(description=MEDIA_DOC, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("kind", choices=["disk", "unit", "read"])
    parser.add_argument("out")
    parser.add_argument("path", nargs="?", help="read: the file on the disk (E:\\...)")
    parser.add_argument("--file", action="append", default=[], help="HOST=PATH on the medium (E:\\... on a disk)")
    parser.add_argument("--to", help="read: write the file here instead of to standard output")
    a = parser.parse_args(argv)
    if a.kind == "read":
        data = read_file(a.out, a.path)
        if data is None:
            sys.exit(f"{a.path}: not on {a.out}")
        if a.to:
            with open(a.to, "wb") as f:
                f.write(data)
        else:
            sys.stdout.buffer.write(data)
        return 0
    with open(a.out, "wb") as image:
        image.truncate(DISK_SECTORS * SECTOR if a.kind == "disk" else UNIT_BYTES)
        if a.kind == "disk":
            volumes = {drive: Volume(image, first * SECTOR, length) for drive, (first, length) in DISK_PARTITIONS.items()}
        else:
            # A memory unit's superblock counts clusters in 4 KiB sectors (4 for 16 KiB), as the console formats one.
            volumes = {"": Volume(image, 0, UNIT_BYTES, header_sector=4096)}
        for spec in a.file:
            host, _, path = spec.partition("=")
            drive, _, rest = path.rpartition(":") if a.kind == "disk" else ("", "", path)
            if drive.upper() not in volumes:
                sys.exit(f"no volume for {path}")
            with open(host, "rb") as f:
                volumes[drive.upper()].add(rest, f.read())
        for volume in volumes.values():
            volume.finish()
    return 0




# --- The coloured bank images

IMAGES_DOC = """Open OXOS BIOS images for OMOS's user banks, each with its own splash colour, so a screenshot shows which bank booted.

usage: harness.py images OUT_DIR [--oxos ../../OXOS] [--build serial]

Repacks the kernel OXOS already built (OXOS/build/kernel/BUILD: oxoskrnl.exe, kernel_modules.exe, boot/) with OXOS's own
tools/mkbios.py, giving each image OXOS's boot splash with its colours turned to another hue. Nothing from Microsoft is
used: these are OXOS's open images (mkbios.py --open). Writes into OUT_DIR:
  slot0_256k.bin                    256 KiB, pink: the console's own flash (TSOP) for xemu's bank 0 (harness.py xemu --tsop)
  slot3_256k.bin .. slot6_256k.bin  256 KiB images: red, blue, amber, purple
  slot7_512k.bin, slot8_512k.bin    512 KiB: a 256 KiB image (teal, orange) in the upper half, which the console starts from, and
                                    another one, its hue turned by 180 degrees, in the lower: a mix-up of the halves shows
  slot9_1m.bin                      1 MiB: OXOS's own 1 MiB image, its splash unchanged (green)
and colours.json (slot: the colour's name and its RGB, which the tests look for in the screenshots).
"""

# slot: (name, hue in degrees, size). OXOS's splash green (#8BE31F) has a hue of about 87 degrees.
IMAGES = {0: ("pink", 320, "256K"), 3: ("red", 0, "256K"), 4: ("blue", 220, "256K"), 5: ("amber", 42, "256K"), 6: ("purple", 285, "256K"),
          7: ("teal", 175, "512K"), 8: ("orange", 25, "512K"), 9: ("green", None, "1M")}
GREEN = (0x8B, 0xE3, 0x1F)


def rehue(svg, hue):
    """svg with every #RRGGBB colour of some saturation turned to hue (degrees), keeping its lightness and saturation."""
    def turn(m):
        r, g, b = (int(m.group(1)[i:i + 2], 16) / 255 for i in (0, 2, 4))
        h, l, s = colorsys.rgb_to_hls(r, g, b)
        if s < 0.15:
            return m.group(0)
        r, g, b = colorsys.hls_to_rgb(hue / 360, l, s)
        return "#%02X%02X%02X" % (round(r * 255), round(g * 255), round(b * 255))
    return re.sub(r"#([0-9A-Fa-f]{6})\b", turn, svg)


def turned(rgb, hue):
    h, l, s = colorsys.rgb_to_hls(*(c / 255 for c in rgb))
    return [round(c * 255) for c in colorsys.hls_to_rgb(hue / 360, l, s)]


def images_main(argv=None):
    ap = argparse.ArgumentParser(description=IMAGES_DOC.split("\n\n")[0])
    ap.add_argument("out")
    ap.add_argument("--oxos", default=OXOS)
    ap.add_argument("--build", default="serial", help="the OXOS kernel build to repack (build/kernel/BUILD)")
    a = ap.parse_args(argv)
    oxos = os.path.abspath(a.oxos)
    build = os.path.join(oxos, "build", "kernel", a.build)
    for need in ("oxoskrnl.exe", "kernel_modules.exe", "boot/xcodes.bin", "boot/bl.bin", "boot/reset.bin"):
        if not os.path.exists(os.path.join(build, need)):
            sys.exit(f"{build}/{need} missing: build OXOS first (make -C kernel {a.build})")
    os.makedirs(a.out, exist_ok=True)
    splash = open(os.path.join(oxos, "kernel", "splash", "oxos_splash.svg")).read()
    colours = {}
    for slot, (name, hue, size) in IMAGES.items():
        def made(hue, label):
            svg_path = os.path.join(a.out, f"splash_{label}.svg")
            with open(svg_path, "w") as f:
                f.write(splash if hue is None else rehue(splash, hue))
            path = os.path.join(a.out, f"made_{slot}.bin")
            cmd = [sys.executable, "-I", os.path.join(oxos, "tools", "mkbios.py"), "--open", "--xcodes", f"{build}/boot/xcodes.bin",
                   "--loader", f"{build}/boot/bl.bin", "--reset", f"{build}/boot/reset.bin", "--cromwell", os.path.join(oxos, "third_party", "cromwell"),
                   "--kernel", f"{build}/oxoskrnl.exe", "--out", path, "--splash", svg_path, "--kernel-modules", f"{build}/kernel_modules.exe",
                   "--version-text", f"OMOS-{label}", "--size", "1M" if size == "1M" else "256K"]
            if size == "1M":
                cmd += ["--flat-kernel", os.path.join(a.out, "oxoskrnl.flat.exe")]
            subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, timeout=300)
            image = open(path, "rb").read()
            os.remove(path)
            return image

        data = made(hue, name)
        if size == "512K":
            data = made((hue + 180) % 360, name[:4] + "-lo") + data
        out = os.path.join(a.out, f"slot{slot}_{size.lower()}.bin")
        with open(out, "wb") as f:
            f.write(data)
        colours[slot] = {"name": name, "rgb": list(GREEN) if hue is None else turned(GREEN, hue), "file": os.path.basename(out), "size": len(data)}
        print(f"{out}: {len(data):#x} bytes, {name} splash")
    with open(os.path.join(a.out, "colours.json"), "w") as f:
        json.dump(colours, f, indent=1)
    return 0




def main():
    commands = {"xemu": xemu_main, "media": media_main, "images": images_main}
    if len(sys.argv) >= 2 and sys.argv[1] in commands:
        return commands[sys.argv[1]](sys.argv[2:])
    if len(sys.argv) >= 3 and sys.argv[1] == "build" and all(p in BUILDS for p in sys.argv[2:]):
        build(sys.argv[2:], os.path.join(OMOS, "out", "tests", "build.log"))
        return 0
    sys.exit(__doc__)


if __name__ == "__main__":
    sys.exit(main())
