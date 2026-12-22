#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The EEPROM backup in the Xenium's settings, end to end in xemu-xenium (OMOS EEPROM backup design v2, sections 3 and 6): the manager's
EEPROM tab stores, restores and removes it, finishes an unfinished removal, ends a conflict, and saves a copy to the hard disk. The manager is
the usual build (one built with OMOS_SETTINGS_WRITES=0 offers none of this). The console's EEPROM is synthetic: patterns with valid
checksums (synthetic_eeprom), never a console's. save-path saves the whole flash after the run; the case checks what changed, and that no run of
the EEPROM's bytes is in the serial log.

usage: omos_eeprom_test.py [--out DIR] [--only store,restore,...] [--no-build] [--window]

Cases (profile genuine-ice, a FATX hard disk attached):
  store        no backup; X, BACK UP: the question's NO leaves the flash as it was; asked again, STORE: the new copy (slot B) holds the console's
               EEPROM byte for byte, copy A keeps every byte; after a reset the tab says STORED, VERIFIED and MATCHES
  restore      a backup of the console's EEPROM with another language (user settings differ): X, RESTORE: the console's EEPROM becomes the
               backup, a copy of it as it was goes to E:\\OMOS\\EEPROM first; the flash keeps every byte
  remove       a backup in both copies: X, REMOVE: a copy without it, the other slot erased, the image's bytes nowhere in the flash
  finish       the newest copy without one, the older with one (a removal cut after its first step): the tab says REMOVAL NOT FINISHED;
               X, FINISH: the older slot erased, the newest kept byte for byte
  conflict     two copies of the same generation with different backups: the settings save (Y) is refused; X, REMOVE BOTH: neither left
  to_disk      X, SAVE A COPY: the file in E:\\OMOS\\EEPROM holds the console's EEPROM; the flash keeps every byte
Output: DIR/<case>/ (serial.log, screenshots) and DIR/summary.txt. Exit status 0 when every case passed.
"""
import argparse, os, re, shutil, struct, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import omos_flash_test as flash_test  # noqa: E402
import omos_genuine_test as genuine  # noqa: E402
import omos_settings  # noqa: E402

OMOS = flash_test.OMOS
CASES = ["store", "restore", "remove", "finish", "conflict", "to_disk"]
A, B, SIZE = omos_settings.SLOT_A, omos_settings.SLOT_B, omos_settings.SLOT_SIZE
AREA = omos_settings.ENVELOPE_EEPROM
LIST_START = genuine.LIST_START
TAB = ["press:RT", "press:RT", "until:OMOS: report:@90", "wait:1.5"]  # BANKS -> SETTINGS -> EEPROM, read


seal, synthetic_eeprom = omos_settings.seal, omos_settings.synthetic_eeprom


def in_text(text, image):
    """True when a run of 8 of image's bytes is in text (raw, or in hex either case): the no-bytes-in-logs check."""
    raw = text.encode("latin-1", "replace")
    low = text.lower()
    for at in range(0, 256 - 8, 8):
        run = image[at:at + 8]
        if len(set(run)) < 3:
            continue  # zeros and padding prove nothing
        if run in raw or run.hex() in low:
            return True
    return False


def in_flash(flash, image):
    """True when a 16-byte run of image is anywhere in the settings slots."""
    slots = flash[A:A + SIZE] + flash[B:B + SIZE]
    return any(image[at:at + 16] in slots for at in range(0, 256, 16) if len(set(image[at:at + 16])) > 2)


def record(name="STOCK SERIAL", sequence=2, default=0):
    return omos_settings.encode(sequence, 0, default, 5, {3: name})


def start_flash(made, case):
    flash = bytearray(genuine.image(made))  # slot A: generation 2, no backup; slot B erased
    console = synthetic_eeprom(1)
    if case == "restore":
        omos_settings.place(flash, record(), A, 2, eeprom=console)
    elif case == "remove":
        omos_settings.place(flash, record(sequence=2), A, 2, eeprom=console)
        omos_settings.place(flash, record(sequence=3), B, 3, eeprom=console)
    elif case == "finish":
        omos_settings.place(flash, record(sequence=4), A, 4, eeprom=console)
        omos_settings.place(flash, record(sequence=5), B, 5)
    elif case == "conflict":
        omos_settings.place(flash, record(sequence=3), A, 3, eeprom=console)
        omos_settings.place(flash, record(sequence=3), B, 3, eeprom=synthetic_eeprom(2))
    return bytes(flash)


def console_eeprom(case):
    """The console's EEPROM before the run: the restore case's has another language than its backup."""
    return synthetic_eeprom(1, language=3 if case == "restore" else 1)


def steps(case):
    if case == "store":
        return LIST_START + TAB + ["shot:tab", "press:X", "wait:0.5", "shot:menu", "press:A", "wait:0.5", "shot:question", "press:B", "wait:1",
                                   "press:X", "wait:0.5", "press:A", "wait:0.5", "press:A", "until:eeprom backup: store OK@60", "wait:1.5", "shot:stored",
                                   "press:A", "reset", "until:READY@120", "wait:1.5"] + TAB + ["shot:after_reset"]
    if case == "restore":
        return LIST_START + TAB + ["shot:tab", "press:X", "wait:0.5", "shot:menu", "press:DOWN", "press:A", "until:eeprom backup: compare@30",
                                   "wait:0.5", "shot:question", "press:A", "until:eeprom backup: restore@120", "wait:1.5", "shot:restored", "press:A",
                                   "wait:1"]
    if case == "remove":
        return LIST_START + TAB + ["shot:tab", "press:X", "wait:0.5", "shot:menu", "press:DOWN:2", "press:A", "wait:0.5", "shot:question", "press:A",
                                   "until:eeprom backup: remove@120", "wait:1.5", "shot:removed", "press:A", "wait:1", "shot:tab_after"]
    if case == "finish":
        return LIST_START + TAB + ["shot:tab", "press:X", "wait:0.5", "shot:menu", "press:DOWN", "press:A", "wait:0.5", "shot:question", "press:A",
                                   "until:eeprom backup: remove@120", "wait:1.5", "shot:finished", "press:A", "wait:1", "shot:tab_after"]
    if case == "conflict":
        return LIST_START + ["press:Y", "until:settings saved (default)@60", "wait:1", "shot:refused", "press:A", "wait:0.5"] + TAB + [
            "shot:tab", "press:X", "wait:0.5", "shot:menu", "press:A", "wait:0.5", "shot:question", "press:A", "until:eeprom backup: remove@120",
            "wait:1.5", "shot:removed", "press:A", "wait:1"]
    if case == "to_disk":
        return LIST_START + TAB + ["press:X", "wait:0.5", "shot:menu", "press:DOWN", "press:A", "wait:0.5", "shot:question", "press:A",
                                   "until:eeprom backup: to disk@60", "wait:1.5", "shot:saved", "press:A", "wait:1"]
    raise ValueError(case)


def envelope(flash, at):
    return omos_settings.decode_envelope(flash[at:at + SIZE])


def backup_of(flash, at):
    """The slot's backup bytes when it is a good envelope holding one, else None."""
    fields = envelope(flash, at)
    if not fields or not fields["flags"] & omos_settings.FLAG_EEPROM:
        return None
    return bytes(flash[at + AREA:at + AREA + 256])


def judge(case, where, before, after, serial, eeprom_before, eeprom_after, disk_file):
    if len(after) != len(before):
        return False, "no flash saved by the device"
    if flash_test.CRASH.search(serial):
        return False, "a crash on COM1: " + flash_test.CRASH.search(serial).group(0)
    console = synthetic_eeprom(1)
    for image in (console, console_eeprom(case), synthetic_eeprom(2)):
        if in_text(serial, image):
            return False, "a run of the EEPROM's bytes is in the serial log"
    changed = genuine.changed_ranges(before, after)
    in_slots = genuine.inside(changed, [(A, B + SIZE)])  # the two slots are neighbours: a change to both is one range
    a_same = after[A:A + SIZE] == before[A:A + SIZE]
    b_same = after[B:B + SIZE] == before[B:B + SIZE]
    if case == "store":
        stored = "eeprom backup: store OK," in serial
        b = backup_of(after, B)
        ok = stored and b == console and a_same and in_slots and envelope(after, B)["sequence"] == 3 and eeprom_after == eeprom_before
        return ok, (f"stored: {stored}; slot B holds the console's EEPROM: {b == console}; copy A kept: {a_same}; only the settings slots changed: "
                    f"{in_slots}; console EEPROM unchanged: {eeprom_after == eeprom_before}")
    if case == "restore":
        restored = re.search(r"eeprom backup: restore ok, chip written yes, copy (E:\\OMOS\\EEPROM\\<serial>_\S+\.bin)", serial)
        ok = bool(restored) and eeprom_after == console and after == before and disk_file == eeprom_before
        return ok, (f"restored: {bool(restored)}; console EEPROM now the backup: {eeprom_after == console}; flash unchanged: {after == before}; "
                    f"the copy on E: is the EEPROM as it was: {disk_file == eeprom_before}")
    if case in ("remove", "finish", "conflict"):
        removed = re.search(r"eeprom backup: remove OK \(saved (yes|no), slots erased (\d)\)", serial)
        gone = not in_flash(after, console) and not in_flash(after, synthetic_eeprom(2))
        erased = [at for at in (A, B) if after[at:at + SIZE] == b"\xFF" * SIZE]
        kept = [at for at in (A, B) if envelope(after, at)]
        names = all(envelope(after, at)["names"].get(3) == "STOCK SERIAL" for at in kept) if kept else False
        want_saved = "no" if case == "finish" else "yes"
        ok = bool(removed) and removed.group(1) == want_saved and gone and len(erased) == 1 and len(kept) == 1 and names and in_slots
        if case == "finish":
            ok = ok and b_same and erased == [A]
        if case == "conflict":
            ok = ok and "settings saved (default): TWO CONFLICTING EEPROM BACKUPS" in serial
        return ok, (f"removed: {removed.group(0) if removed else None}; the image's bytes in the flash: {not gone}; erased slots "
                    f"{[hex(x) for x in erased]}; good copies {[hex(x) for x in kept]}, names kept: {names}; only the settings slots changed: {in_slots}")
    if case == "to_disk":
        saved = re.search(r"eeprom backup: to disk ok, (E:\\OMOS\\EEPROM\\<serial>_\S+\.bin)", serial)
        ok = bool(saved) and disk_file == console and after == before
        return ok, f"saved: {saved.group(1) if saved else None}; the file is the console's EEPROM: {disk_file == console}; flash unchanged: {after == before}"
    return False, "unknown case"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(OMOS, "out", "eeprom"))
    ap.add_argument("--only", default=",".join(CASES))
    ap.add_argument("--no-build", action="store_true")
    ap.add_argument("--window", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        print("building the manager ...", flush=True)
        manager = os.path.join(OMOS, "apps", "manager")
        flash_test.run(["make", "-C", manager, "-j8"], os.path.join(out, "build.log"), 1800)
        flash_test.run(["make", "-C", manager, "iso"], os.path.join(out, "build.log"), 600)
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
        start_path = os.path.join(where, "start.bin")
        open(start_path, "wb").write(start_flash(Made, case))
        eeprom_path = os.path.join(where, "eeprom.bin")
        open(eeprom_path, "wb").write(console_eeprom(case))
        eeprom_before = console_eeprom(case)
        readme = os.path.join(where, "readme.txt")
        open(readme, "w").write("the OMOS folder for the EEPROM backup tests\n")
        disk = os.path.join(where, "disk.img")
        flash_test.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "disk", disk, "--file", f"{readme}=E:\\OMOS\\readme.txt"],
                       os.path.join(where, "media.log"), 300)
        saved = os.path.join(where, "flash_after.bin")
        cmd = ["python3", "-I", os.path.join(HERE, "omos_xemu.py"), start_path, where, "--serial", "--chip", "xenium", "--steps", ",".join(steps(case)),
               "--chip-prop", f"save-path={saved}", "--xemu-arg=-drive", f"--xemu-arg=index=0,media=disk,format=raw,file={disk}"]
        if a.window:
            cmd.append("--window")
        env = dict(os.environ, OMOS_XENIUM_PROFILE="genuine-ice")
        print(f"{case} ...", flush=True)
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=1800, env=env)
        open(os.path.join(where, "runner.log"), "wb").write(r.stdout)
        time.sleep(1)
        serial = open(os.path.join(where, "serial.log"), "rb").read().decode("latin-1") if os.path.exists(os.path.join(where, "serial.log")) else ""
        disk_file = None
        m = re.search(r"eeprom backup: (?:restore ok, chip written yes, copy|to disk ok,) (E:\\OMOS\\EEPROM\\<serial>_\S+\.bin)", serial)
        if m:
            # The log leaves the console's serial out of the file's name (design 3.4): the test knows the synthetic one.
            serial_number = omos_settings.synthetic_eeprom(1)[0x34:0x40].decode("ascii")
            got = os.path.join(where, "copy_from_disk.bin")
            subprocess.run(["python3", "-I", os.path.join(HERE, "omos_media.py"), "read", disk, m.group(1).replace("<serial>", serial_number), "--to", got],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=120)
            disk_file = open(got, "rb").read() if os.path.exists(got) else None
            if os.path.exists(got):
                os.remove(got)  # a synthetic image, but no copies are kept
        os.remove(disk)
        before = open(start_path, "rb").read()
        after = open(saved, "rb").read() if os.path.exists(saved) else b""
        eeprom_after = open(eeprom_path, "rb").read()
        if r.returncode:
            ok, why = False, f"xemu runner exit {r.returncode} (see runner.log)"
        else:
            ok, why = judge(case, where, before, after, serial, eeprom_before, eeprom_after, disk_file)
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
