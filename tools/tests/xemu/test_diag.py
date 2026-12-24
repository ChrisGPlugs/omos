#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The read-only Xenium diagnostic (apps/diag), end to end in xemu-resemu: started from the hard disk as a dashboard starts it, it reports
which sectors the board protects, what board it takes it for, selects every bank and puts the bank back; the flash keeps every byte (the
device saves the whole flash after the run). (From omos_genuine_test.py, 2026-12-22; docs/testing.md.)

usage: test_diag.py [--tier standard|full] [--profiles ...] [--out DIR] [--no-build] [--window] [--list]

Cases:
  report  genuine-ice: 0x1C0000-0x1DFFFF reported protected and the rest not, the board taken for a genuine Xenium;
          openxenium-legacy: nothing protected, the board taken for an OpenXenium-style one.
          Both: no sector UNKNOWN, 10 banks selected, the bank put back, omos_diag.log written to the disk, nothing in the flash changed
Output: DIR/<profile>/report/ (serial.log, screenshots, report.txt, omos_diag.log read off the disk) and DIR/summary.txt; exit status 0 when
every case passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402

DIAG_FOLDER = "E:\\OMOSDIAG"
STEPS = ["until:OMOS_DIAG: READY@400", "wait:2", "shot:report", "press:A", "until:OMOS_DIAG: leaving for the dashboard@30", "wait:1"]


def expected(profile, report, protected, board):
    if profile == "genuine-ice":
        return (protected == ["SECTORS 0x1C0000-0x1DFFFF (2): PROTECTED"] and "SECTORS 0x000000-0x1BFFFF (28): NOT PROTECTED" in report
                and "SECTORS 0x1E0000-0x1FFFFF (5): NOT PROTECTED" in report and board.endswith("PROBABLY A GENUINE XENIUM"))
    return protected == [] and "SECTORS 0x000000-0x1FFFFF (35): NOT PROTECTED" in report and "OPENXENIUM-STYLE" in board


def report(ctx, profile, where):
    new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"), H.FLASHBOOT["xenium"],
                                                            H.MANAGER_ISO, H.NEW_VERSION))
    before = H.genuine_image(new, default=3)  # the manager auto-boots slot 3, whose stock OXOS starts the diagnostic from the disk
    start, disk = where + "_start.bin", where + "_disk.img"
    os.makedirs(os.path.dirname(start), exist_ok=True)
    open(start, "wb").write(before)
    ini = where + "_oxos_settings.ini"
    open(ini, "wb").write(b"[dashboard]\r\ndashboard_1 = " + DIAG_FOLDER.encode() + b"\\default.xbe\r\n")
    H.make_disk(disk, [f"{H.DIAG_XBE}={DIAG_FOLDER}\\default.xbe", f"{ini}=C:\\OXOS\\oxos_settings.ini"], log=os.path.join(ctx.out, "media.log"))
    run = H.boot(start, where, STEPS, profile, disk=disk, save_flash=True, window=ctx.window, timeout=1800)
    log_file = os.path.join(where, "omos_diag.log")
    H.read_off_disk(disk, DIAG_FOLDER + "\\omos_diag.log", log_file)
    for path in (start, disk, ini):
        os.remove(path)
    if len(run.flash) != len(before):
        return False, "no flash saved by the device"
    if H.CRASH.search(run.serial):
        return False, "a crash on COM1: " + H.CRASH.search(run.serial).group(0)
    if run.rc != 0:
        return False, f"the steps stopped (exit {run.rc}); see serial.log"
    changes = H.changed_ranges(before, run.flash)
    lines = [line.split("OMOS_DIAG: ", 1)[1] for line in run.serial.splitlines() if "OMOS_DIAG: " in line]
    open(os.path.join(where, "report.txt"), "w").write("\n".join(lines) + "\n")
    protected = [line for line in lines if line.startswith("SECTORS ") and line.endswith(": PROTECTED")]
    unknown = [line for line in lines if line.startswith("SECTORS ") and "UNKNOWN" in line]
    board = next((line for line in lines if line.startswith("BOARD: ")), "")
    banks = [line for line in lines if re.match(r"BANK +\d+: ", line.strip())]
    put_back = any(re.match(r"BANK \d+ PUT BACK: OK", line.strip()) for line in lines)
    has_log = os.path.exists(log_file) and "READ-ONLY REPORT DONE" in open(log_file, errors="replace").read()
    banks_ok = len(banks) == 10 and all(": OK," in line for line in banks)
    ok = expected(profile, lines, protected, board) and not unknown and banks_ok and put_back and not changes and has_log
    return ok, (f"{board}; protected: {protected or 'none'}; unknown: {unknown or 'none'}; banks selected {len(banks)}, all OK: {banks_ok}; "
                f"put back: {put_back}; flash changed: {changes or 'nothing'}; log file on the disk: {has_log}")


CASES = [H.Case("report", report, standard=("genuine-ice", "openxenium-legacy"))]

if __name__ == "__main__":
    sys.exit(H.suite_main("diag", __doc__, CASES, ["manager", "flashboot", "stock", "diag"]))
