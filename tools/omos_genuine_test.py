#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Settings on a genuine Xenium, refused writes, and the read-only diagnostic, end to end in xemu-xenium. Each case picks the board model with
modchip-xenium's profile (genuine-ice: the measured genuine Xenium ICE, sectors 0x1C0000 and 0x1D0000 protected; openxenium-legacy: the
measured OpenXenium-style board, nothing protected and the first port access after most flash reads dropped), whatever OMOS_XENIUM_PROFILE says;
fail-sector makes one sector refuse to erase; save-path saves the whole flash after the run, so each case also checks what changed. The manager
is the usual build, which writes settings (decision 50).

usage: omos_genuine_test.py [--out DIR] [--only settings,save_refused,...] [--no-build] [--window]

Cases:
  settings        genuine-ice: X renames slot 3, Y makes it the default; both saves land in the settings slots (A 0x1F8000-0x1FBFFF,
                  B 0x1FC000-0x1FFFFF, which the genuine chip reports unprotected) as envelopes and read back; after a reset the manager
                  reads them and auto-boots slot 3; nothing else in 0x1C0000-0x1FFFFF changed
  save_refused    genuine-ice, copy A newest in slot A, an older copy in slot B whose sector (0x1FC000) will not erase (fail-sector): Y's
                  save fails, copy A keeps every byte, and after a reset the manager reads A
  foreign         genuine-ice, copy A OMOS's, slot B another firmware's data (a pattern, as its settings and EEPROM backup would be): Y's
                  save stops and asks; B (no) leaves it; after a reset Y asks again and A (yes) replaces B with OMOS's copy; A keeps every
                  byte and nothing outside B changed
  erase_refused   genuine-ice, a sector of slot 4 that will not erase (0x050000): the manager's erase of slot 4 fails; only slot 4 changed
  diag_genuine    genuine-ice: the diagnostic (from the hard disk, as a dashboard starts it) reports 0x1C0000-0x1DFFFF protected and the rest
                  not, takes the board for a genuine Xenium, selects every bank and puts the bank back; the flash keeps every byte
  diag_open       openxenium-legacy: nothing reported protected, the board taken for an OpenXenium-style one; the flash keeps every byte
Output: DIR/<case>/ (serial.log, screenshots, regions.txt, report.txt for the diagnostic, omos_diag.log read off the disk) and DIR/summary.txt.
Exit status 0 when every case passed.
"""
import argparse, os, re, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import omos_flash_test as flash_test  # noqa: E402
import omos_settings  # noqa: E402

OMOS = flash_test.OMOS
DIAG_DIR = os.path.join(OMOS, "apps", "diag")
DIAG_XBE = os.path.join(DIAG_DIR, "build", "xbox", "default.xbe")
DIAG_FOLDER = "E:\\OMOSDIAG"
CASES = ["settings", "save_refused", "foreign", "erase_refused", "diag_genuine", "diag_open"]
PROFILE = {"diag_open": "openxenium-legacy"}  # every other case: genuine-ice
FAIL_SECTOR = {"save_refused": 0x1FC000, "erase_refused": 0x050000}
RECOVERY = (0x1C0000, 0x200000)
SETTINGS = [(omos_settings.SLOT_A, omos_settings.SLOT_A + omos_settings.SLOT_SIZE),
            (omos_settings.SLOT_B, omos_settings.SLOT_B + omos_settings.SLOT_SIZE)]
LIST_START = ["until:READY@120", "wait:1.5", "shot:list"]


def image(made, default=0, copy_b=False):
    """The new build with the stock serial OXOS in slot 3, patterns in slots 4-6 and the recovery area below the settings, and a settings
    envelope in slot A naming slot 3 with the default given; slot B erased. copy_b adds an older copy in slot B."""
    flash = bytearray(open(made.new, "rb").read())
    flash[0:0x40000] = open(flash_test.STOCK_SERIAL, "rb").read()
    flash[0x040000:0x100000] = flash_test.pattern(0xC0000, 4)
    flash[0x1C0000:0x1F8000] = flash_test.pattern(0x38000, 9)
    flash[0x1FC000:0x200000] = b"\xFF" * 0x4000
    omos_settings.place(flash, omos_settings.encode(2, 0, default, 1, {3: "STOCK SERIAL"}), omos_settings.SLOT_A)
    if copy_b:
        omos_settings.place(flash, omos_settings.encode(1, 0, 0, 1, {3: "OLDER COPY"}), omos_settings.SLOT_B)
    return bytes(flash)


def start(made, case, out):
    """The image the case boots and its disk's files."""
    if case == "save_refused":
        flash = image(made, copy_b=True)
    elif case == "foreign":
        flash = bytearray(image(made))
        omos_settings.place(flash, omos_settings.encode(2, 0, 0, 1, {3: "STOCK SERIAL"}), omos_settings.SLOT_A, other_slot_omos=False)
        flash[omos_settings.SLOT_B:omos_settings.SLOT_B + omos_settings.SLOT_SIZE] = flash_test.pattern(omos_settings.SLOT_SIZE, 10)
        flash = bytes(flash)
    elif case.startswith("diag"):
        flash = image(made, default=3)  # the manager auto-boots slot 3, whose stock OXOS starts the diagnostic from the disk
    else:
        flash = image(made)
    path = os.path.join(out, "start.bin")
    open(path, "wb").write(flash)
    files = []
    if case.startswith("diag"):
        ini = os.path.join(out, "oxos_settings.ini")
        open(ini, "wb").write(b"[dashboard]\r\ndashboard_1 = " + DIAG_FOLDER.encode() + b"\\default.xbe\r\n")
        files = [f"{DIAG_XBE}={DIAG_FOLDER}\\default.xbe", f"{ini}=C:\\OXOS\\oxos_settings.ini"]
    return path, files


def steps(case):
    if case == "settings":
        return LIST_START + ["press:X", "wait:0.5", "press:A", "press:RIGHT", "press:A", "wait:0.5", "shot:keyboard", "press:START",
                             "until:settings saved (rename)@30", "press:Y", "until:settings saved (default)@30", "wait:1", "shot:list_after", "reset",
                             "until:auto-boot slot 3@120", "wait:1", "shot:countdown_after_reset", "until:auto-boot: booting@15"]
    if case == "save_refused":
        return LIST_START + ["press:Y", "until:settings saved (default)@60", "wait:1.5", "shot:refused", "press:A", "wait:1", "shot:list_after",
                             "reset", "until:READY@120", "wait:1.5", "shot:list_after_reset"]
    if case == "foreign":
        asked = "until:settings saved (default): ANOTHER FIRMWARE'S DATA IS THERE@60"
        return LIST_START + ["press:Y", asked, "wait:1", "shot:question", "press:B", "wait:1", "shot:refused", "reset", "until:READY@120",
                             "wait:1.5", "press:Y", asked, "wait:1", "press:A", "until:settings saved (replace): OK@60", "wait:1.5", "shot:replaced"]
    if case == "erase_refused":
        return LIST_START + ["press:DOWN", "press:START", "press:DOWN:2", "press:A", "wait:0.5", "shot:confirm", "press:A", "until:OMOS: erase 4@120",
                             "wait:1.5", "shot:failed", "press:A", "wait:1", "shot:list_after"]
    return ["until:OMOS_DIAG: READY@400", "wait:2", "shot:report", "press:A", "until:OMOS_DIAG: leaving for the dashboard@30", "wait:1"]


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


def record_at(flash, at):
    return omos_settings.read(flash, at)


def judge(case, where, before, after, serial, rc):
    if len(after) != len(before):
        return False, "no flash saved by the device"
    cut = serial.find("OMOS: auto-boot: booting")
    checked = serial if cut < 0 or case.startswith("diag") else serial[:cut]
    if flash_test.CRASH.search(checked):
        return False, "a crash on COM1: " + flash_test.CRASH.search(checked).group(0)
    if rc != 0:
        return False, f"the steps stopped (exit {rc}); see serial.log"
    changes = changed_ranges(before, after)
    open(os.path.join(where, "regions.txt"), "w").write("".join(f"changed {a:#08x}-{b:#08x}\n" for a, b in changes) or "nothing changed\n")
    if case == "settings":
        saves = re.findall(r"settings saved \((\w+)\): ([A-Z ]+), sector (0x\w+), sequence (\d+)", serial)
        renamed = re.search(r'OMOS: rename 3: "([^"]*)"', serial)
        newest = max((r for r in (record_at(after, omos_settings.SLOT_A), record_at(after, omos_settings.SLOT_B)) if r),
                     key=lambda r: r["sequence"], default=None)
        loaded = re.search(r"OMOS: settings OK from (\w+) .*default 3", serial[serial.rfind("OMOS manager"):])
        ok = (len(saves) == 2 and all(s[1] == "OK" and s[2] in ("0x1f8000", "0x1fc000") for s in saves) and renamed is not None and newest is not None
              and newest["default"] == 3 and newest["names"][3] == renamed.group(1) and loaded is not None and inside(changes, SETTINGS)
              and serial.count("OMOS manager") == 2)
        return ok, (f"saves {saves}; the newest record names slot 3 \"{newest['names'][3] if newest else None}\", default "
                    f"{newest['default'] if newest else None}; after the reset: {loaded.group(0) if loaded else None}; changed {changes}")
    if case == "save_refused":
        line = re.search(r"OMOS: settings saved \(default\): ([A-Z ]+), sector", serial)
        after_reset = serial[serial.rfind("OMOS manager"):]
        loaded = re.search(r"OMOS: settings OK from A .*default 0", after_reset)
        a_kept = after[SETTINGS[0][0]:SETTINGS[0][1]] == before[SETTINGS[0][0]:SETTINGS[0][1]]
        ok = line is not None and line.group(1) != "OK" and a_kept and inside(changes, [SETTINGS[1]]) and loaded is not None
        return ok, (f"{line.group(0) if line else 'no save line'}; copy A kept: {a_kept}; changed {changes or 'nothing'}; after the reset: "
                    f"{loaded.group(0) if loaded else None}")
    if case == "foreign":
        refused = serial.count("settings saved (default): ANOTHER FIRMWARE'S DATA IS THERE")
        told = serial.count("slot B holds another firmware's data")
        agreed = "the owner agreed to replace another firmware's data" in serial and "settings saved (replace): OK" in serial
        b = record_at(after, omos_settings.SLOT_B)
        a_kept = after[SETTINGS[0][0]:SETTINGS[0][1]] == before[SETTINGS[0][0]:SETTINGS[0][1]]
        ok = (refused == 2 and told == 2 and agreed and b is not None and b["sequence"] == 3 and b["default"] == 3 and a_kept
              and inside(changes, [SETTINGS[1]]))
        return ok, (f"asked {refused} times, told at boot {told} times, agreed and saved {agreed}; slot B now "
                    f"{'generation %d default %d' % (b['sequence'], b['default']) if b else 'no OMOS copy'}; copy A kept {a_kept}; changed {changes}")
    if case == "erase_refused":
        line = re.search(r"OMOS: erase 4: ([^\r\n]+)", serial)
        ok = line is not None and line.group(1) != "OK" and inside(changes, [(0x040000, 0x080000)])
        return ok, f"{line.group(0) if line else 'no erase line'}; changed only in slot 4: {changes}"
    # The diagnostic: read only, so nothing may change.
    report = [line.split("OMOS_DIAG: ", 1)[1] for line in serial.splitlines() if "OMOS_DIAG: " in line]
    open(os.path.join(where, "report.txt"), "w").write("\n".join(report) + "\n")
    protected = [line for line in report if line.startswith("SECTORS ") and line.endswith(": PROTECTED")]
    unknown = [line for line in report if line.startswith("SECTORS ") and "UNKNOWN" in line]
    board = next((line for line in report if line.startswith("BOARD: ")), "")
    banks = [line for line in report if re.match(r"BANK +\d+: ", line.strip())]
    put_back = any(re.match(r"BANK \d+ PUT BACK: OK", line.strip()) for line in report)
    log_file = os.path.join(where, "omos_diag.log")
    has_log = os.path.exists(log_file) and "READ-ONLY REPORT DONE" in open(log_file, errors="replace").read()
    if case == "diag_genuine":
        want = (protected == ["SECTORS 0x1C0000-0x1DFFFF (2): PROTECTED"] and "SECTORS 0x000000-0x1BFFFF (28): NOT PROTECTED" in report
                and "SECTORS 0x1E0000-0x1FFFFF (5): NOT PROTECTED" in report and board.endswith("PROBABLY A GENUINE XENIUM"))
    else:
        want = protected == [] and "SECTORS 0x000000-0x1FFFFF (35): NOT PROTECTED" in report and "OPENXENIUM-STYLE" in board
    banks_ok = len(banks) == 10 and all(": OK," in line for line in banks)
    ok = want and not unknown and banks_ok and put_back and not changes and has_log
    return ok, (f"{board}; protected: {protected or 'none'}; unknown: {unknown or 'none'}; banks selected {len(banks)}, all OK: {banks_ok}; "
                f"put back: {put_back}; flash changed: {changes or 'nothing'}; log file on the disk: {has_log}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "genuine"))
    ap.add_argument("--only", default=",".join(CASES))
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--window", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        print("building the manager and the diagnostic ...", flush=True)
        manager = os.path.join(OMOS, "apps", "manager")
        flash_test.run(["make", "-C", manager, "-j8"], os.path.join(out, "build.log"), 1800)
        flash_test.run(["make", "-C", manager, "iso"], os.path.join(out, "build.log"), 600)
        flash_test.run(["make", "-C", DIAG_DIR, "-j8"], os.path.join(out, "build.log"), 1800)
    images = os.path.join(out, "images")
    os.makedirs(images, exist_ok=True)

    class Made:
        new = flash_test.pack("xenium", os.path.join(images, "omos_xenium_2mb.bin"), flash_test.FLASHBOOT["xenium"], flash_test.MANAGER_ISO,
                              flash_test.NEW_VERSION)

    results = []
    for case in a.only.split(","):
        where = os.path.join(out, case)
        shutil.rmtree(where, ignore_errors=True)
        os.makedirs(where)
        start_path, files = start(Made, case, where)
        saved = os.path.join(where, "flash_after.bin")
        cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), start_path, where, "--serial", "--chip", "xenium", "--steps", ",".join(steps(case)),
               "--chip-prop", f"save-path={saved}"]
        if case in FAIL_SECTOR:
            cmd += ["--chip-prop", f"fail-sector={FAIL_SECTOR[case]}"]
        disk = os.path.join(where, "disk.img")
        if files:
            flash_test.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "disk", disk] + [x for f in files for x in ("--file", f)],
                           os.path.join(where, "media.log"), 300)
            cmd += ["--xemu-arg=-drive", f"--xemu-arg=index=0,media=disk,format=raw,file={disk}"]
        if a.window:
            cmd.append("--window")
        env = dict(os.environ, OMOS_XENIUM_PROFILE=PROFILE.get(case, "genuine-ice"))
        print(f"{case} ({env['OMOS_XENIUM_PROFILE']}) ...", flush=True)
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=1800, env=env)
        open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
        time.sleep(1)
        serial = open(os.path.join(where, "serial.log"), "rb").read().decode("latin-1") if os.path.exists(os.path.join(where, "serial.log")) else ""
        if files:
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "read", disk, DIAG_FOLDER + "\\omos_diag.log", "--to",
                            os.path.join(where, "omos_diag.log")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
            os.remove(disk)
        before = open(start_path, "rb").read()
        after = open(saved, "rb").read() if os.path.exists(saved) else b""
        ok, why = judge(case, where, before, after, serial, r.returncode)
        if os.path.exists(saved):
            os.remove(saved)
        results.append((case, ok, why))
        print(f"  {'PASS' if ok else 'FAIL'} {case}: {why}", flush=True)
    lines = [f"{'PASS' if ok else 'FAIL'} {case}: {why}" for case, ok, why in results]
    passed = sum(1 for r in results if r[1])
    lines.append(f"{passed}/{len(results)} passed")
    open(os.path.join(out, "summary.txt"), "w").write("\n".join(lines) + "\n")
    print(lines[-1])
    return 0 if passed == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
