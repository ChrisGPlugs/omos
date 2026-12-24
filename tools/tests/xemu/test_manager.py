#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The manager's banks list and tools, end to end in xemu-resemu: the list and its hashes, copy, verify, erase, the flash guard check and
the chip's refusals. (From omos_m2_test.py, omos_m3_test.py and omos_genuine_test.py, 2026-12-22; docs/testing.md.)

usage: test_manager.py [--tier standard|full] [--profiles ...] [--only list,...] [--out DIR] [--no-build] [--window] [--list]

Cases:
  list           Xenium: slots 3, 4 and 8 listed with their names, used, each bank's SHA-256 as the image file's; Aladdin: the chip found
                 (0xF70F reads 0x11, flash bf/5b, 256 sectors), its one user bank (slot 3) listed, the bank register back on the boot bank
  about          Aladdin: LT from the BANKS tab shows the ABOUT tab, RT goes back
  copy_verify    Xenium: copy slot 3 into slot 4, then verify slot 4: it matches its record and slot 3's hash
  verify         Aladdin: verify slot 3: it matches the hash its settings recorded
  copy_hidden    Aladdin: the tools menu leaves COPY out (one user bank); nothing written
  erase          erase a bank (Xenium slot 4, Aladdin slot 3): it reads as empty, A on it boots nothing; Aladdin: no erase outside the user bank
                 and the settings
  guard          the manager's guard check: every erase and program of protected flash refused (Xenium 8, Aladdin 6), the manager's header
                 intact
  wp_refused     Aladdin: the flash's WP# pin low (wp=off): a write into slot 3 stops at the save before it (decision 62), which the chip
                 refuses: reported, the whole flash unchanged
  erase_refused  genuine-ice: a sector of slot 4 that will not erase (fail-sector 0x050000): the erase fails, only slot 4 and settings
                 slot B changed, and slot B marks slot 4 not finished
Output: DIR/<profile>/<case>/ and DIR/summary.txt (with the manager's size in its bank); exit status 0 when every case passed.
"""
import os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402
from test_boot import image, size_report  # noqa: E402

# The 1 MB Aladdin's tools menu, from its first entry: WRITE, ERASE, VERIFY, GUARD (no COPY: one user bank).
TOOLS = {"write": [], "erase": ["press:DOWN"], "verify": ["press:DOWN:2"], "guard": ["press:UP"]}
LIST = H.LIST_START


def xenium_steps(case):
    if case == "list":
        return LIST
    if case == "copy_verify":
        return LIST + ["press:START", "press:DOWN", "wait:0.5", "shot:tools", "press:A", "wait:0.5", "shot:target", "press:A", "wait:0.5",
                       "shot:confirm", "press:A", "until:copy 3 -> 4@120", "until:settings saved@30", "wait:1", "shot:copied", "press:A",
                       "press:DOWN", "press:START", "press:DOWN:3", "press:A", "press:A", "until:verify 4@120", "wait:1", "shot:verified", "press:A"]
    if case == "erase":
        return LIST + ["press:DOWN", "press:START", "press:DOWN:2", "press:A", "wait:0.5", "shot:confirm", "press:A", "until:erase 4@120",
                       "until:settings saved@30", "wait:1", "shot:erased", "press:A", "until:bank 4: OK empty@60", "wait:1", "shot:list_after",
                       "press:A", "wait:1", "shot:refused"]
    if case == "guard":
        return LIST + ["press:START", "press:UP", "press:A", "press:A", "until:manager header@60", "wait:1", "shot:guard"]
    raise ValueError(case)


def aladdin_steps(case):
    if case == "list":
        return LIST
    if case == "about":
        return LIST + ["press:LT", "until:OMOS: tab about@10", "wait:1", "shot:about", "press:RT", "until:OMOS: tab banks@10", "wait:0.5", "shot:closed"]
    if case == "verify":
        return LIST + ["press:START"] + TOOLS["verify"] + ["press:A", "wait:0.5", "shot:confirm", "press:A", "until:verify 3@120", "wait:1",
                                                           "shot:verified", "press:A"]
    if case == "copy_hidden":
        return LIST + ["press:START", "until:OMOS: tools:@10", "wait:0.5", "shot:tools", "press:B"]
    if case == "erase":
        return LIST + ["press:START"] + TOOLS["erase"] + ["press:A", "wait:0.5", "shot:confirm", "press:A", "until:erase 3@120",
                                                          "until:settings saved@30", "wait:1", "shot:erased", "press:A", "until:bank 3: OK empty@60",
                                                          "wait:1", "shot:list_after", "press:A", "wait:1", "shot:refused"]
    if case == "guard":
        return LIST + ["press:START"] + TOOLS["guard"] + ["press:A", "press:A", "until:manager header@60", "wait:1", "shot:guard"]
    if case == "wp_refused":
        return LIST + ["press:START", "press:A", "until:browse: sources@30", "press:DOWN", "press:A", "press:A", "press:A",
                       "until:browse E:\\OMOS\\BIOS: 2 items@20", "press:DOWN", "press:A", "wait:0.5", "shot:confirm", "press:A",
                       "until:bank 3: before the change: PROTECTED BY THE CHIP@30", "wait:2", "shot:refused", "press:A", "wait:1", "shot:list_after"]
    raise ValueError(case)


def judge_xenium(case, im, run):
    why = H.panic(run)
    if why:
        return False, why
    serial = run.serial
    if case == "list":
        problems = []
        for slot in (3, 4, 8):
            line = H.bank_line(serial, slot)
            if not line or line[0] != "OK" or line[1] != "used" or not im.sha(slot).startswith(line[2]):
                problems.append(f"slot {slot}: {line}")
        shown = sorted(int(s) for s in re.findall(r"OMOS: bank (\d+):", serial))
        ok = not problems and shown == [3, 4, 8] and "settings OK from A" in serial
        return ok, f"banks {shown}, sha-256 as the files: {not problems} {problems or ''}"
    if case == "copy_verify":
        m = re.search(r"OMOS: copy 3 -> 4: (\w+) sha256 ([0-9a-f]+)", serial)
        v = re.search(r"OMOS: verify 4: ([A-Z ]+) \(sha256 ([0-9a-f]+)", serial)
        ok = bool(m and v) and m.group(1) == "OK" and v.group(1) == "MATCHES ITS RECORD" and im.sha(3).startswith(m.group(2)) and m.group(2) == v.group(2)
        return ok, f"copy: {m.groups() if m else None}; verify: {v.groups() if v else None}; slot 3 sha256 {im.sha(3)[:16]}"
    if case == "erase":
        ok = "OMOS: erase 4: OK" in serial and re.search(r"OMOS: bank 4: OK empty sha256", serial) is not None and "OMOS: boot slot" not in serial
        return ok, "erase 4 OK, the rescan reads slot 4 as empty, A on it booted nothing"
    if case == "guard":
        lines = re.findall(r"OMOS: guard: (.+)", serial)
        ok = any("8 of 8 refused, manager header intact" in line for line in lines)
        return ok, "; ".join(lines[-1:]) + f" ({len(lines) - 1} attempts logged)"
    raise ValueError(case)


def judge_aladdin(case, im, run):
    why = H.panic(run)
    if why:
        return False, why
    serial, xemu = run.serial, run.xemu
    controls = H.aladdin_controls(xemu)
    shown = sorted({int(s) for s in re.findall(r"OMOS: bank (\d+):", serial)})
    if case == "list":
        aladdin = re.search(r"OMOS: aladdin 1mb \(0xF70F reads 0x11\); flash bf/5b OK, 256 sectors", serial) is not None
        line = H.bank_line(serial, 3)
        ok = aladdin and shown == [3] and line is not None and line[:2] == ("OK", "used") and im.sha(3).startswith(line[2]) \
            and "settings OK from A" in serial and set(controls) <= {0x04, 0x06, 0x07} and controls[-1:] == [0x07]
        return ok, (f"aladdin found: {aladdin}; banks {shown}; slot 3 {line}, file sha256 {im.sha(3)[:16]}; register values "
                    f"{sorted(hex(v) for v in set(controls))}, the last back on the boot bank: {controls[-1:] == [0x07]}")
    if case == "about":
        ok = "OMOS: tab about" in serial and "OMOS: tab banks" in serial and "OMOS: aladdin 1mb" in serial
        return ok, "the ABOUT tab opened on the ALADDIN 1MB and RT went back to BANKS (screenshot about.png)"
    if case == "verify":
        v = re.search(r"OMOS: verify 3: ([A-Z ]+) \(sha256 ([0-9a-f]+)", serial)
        ok = bool(v) and v.group(1) == "MATCHES ITS RECORD" and im.sha(3).startswith(v.group(2))
        return ok, f"verify: {v.groups() if v else None}"
    if case == "copy_hidden":
        menu = re.search(r"OMOS: tools: (.*)", serial)
        listed = menu.group(1).strip() if menu else None
        ok = listed == "WRITE FROM A FILE, ERASE THIS BANK, VERIFY AGAINST ITS RECORD, CHECK THE FLASH GUARD" and "aladdin_flash" not in xemu
        return ok, f"tools menu: {listed}; nothing erased or programmed"
    if case == "erase":
        ok = "OMOS: erase 3: OK" in serial and re.search(r"OMOS: bank 3: OK empty sha256", serial) is not None and "OMOS: boot slot" not in serial
        erases = re.findall(r"aladdin_flash: (\w+) erase ([0-9a-f]+)", xemu)
        outside = [e for e in erases if not (0x80000 <= int(e[1], 16) < 0xC0000 or 0x7E000 <= int(e[1], 16) < 0x80000)]
        return ok and not outside, f"erase 3 OK, rescan empty, A booted nothing; erases outside the user bank and settings: {outside}"
    if case == "guard":
        lines = re.findall(r"OMOS: guard: (.+)", serial)
        ok = any("6 of 6 refused, manager header intact" in line for line in lines) and "aladdin_flash" not in xemu
        return ok, "; ".join(lines[-1:]) + f" ({len(lines) - 1} attempts logged); flash operations in xemu: {'aladdin_flash' in xemu}"
    if case == "wp_refused":
        stopped = "OMOS: bank 3: before the change: PROTECTED BY THE CHIP, not marked" in serial and "OMOS: write 3 from" not in serial
        refused = "refused (WP# low)" in xemu
        touched = sorted({int(a, 16) for a in re.findall(r"aladdin_flash: (?:\w+ erase|program)(?: at)? ([0-9a-f]{6})", xemu)})
        settings_only = bool(touched) and all(0x07E000 <= a < 0x080000 for a in touched)
        unchanged = run.flash == run.before
        ok = stopped and refused and settings_only and unchanged and "READY" in serial
        return ok, (f"stopped at the first save: {stopped}; the device refused it: {refused}; erases and programs tried only on the settings: "
                    f"{settings_only} {[hex(a) for a in touched]}; the whole flash unchanged: {unchanged}")
    raise ValueError(case)


def manager_case(case):
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        steps = (xenium_steps if chip == "xenium" else aladdin_steps)(case)
        disk, props = None, ()
        if case == "wp_refused":
            disk = H.make_disk(os.path.join(ctx.out, "images", "wp_disk.img"), [f"{ctx.images.file(4)}=E:\\OMOS\\BIOS\\blue.bin",
                                                                              f"{ctx.images.file(8)}=E:\\OMOS\\BIOS\\big 512.bin"])
            props = ("wp=off",)
        start = image(ctx, chip, "a")
        run = H.boot(start, where, steps, profile, props=props, disk=disk, kernel_map=H.FLASHBOOT_DIR[chip], window=ctx.window, timeout=300,
                     save_flash=case == "wp_refused")
        run.before = open(start, "rb").read()
        return (judge_xenium if chip == "xenium" else judge_aladdin)(case, ctx.images, run)
    return fn


def erase_refused(ctx, profile, where):
    """genuine-ice, a sector of slot 4 that will not erase: the manager's erase of slot 4 fails, only slot 4 and settings
    slot B changed, and the newest settings (slot B) mark slot 4 not finished (decision 62)."""
    new = ctx.once("release_xenium", lambda: H.pack_release("xenium", os.path.join(ctx.out, "images", "omos_xenium_2mb.bin"), H.FLASHBOOT["xenium"],
                                                            H.MANAGER_ISO, H.NEW_VERSION))
    start = os.path.join(where + "_start.bin")
    os.makedirs(os.path.dirname(start), exist_ok=True)
    before = H.genuine_image(new)
    open(start, "wb").write(before)
    steps = H.LIST_START + ["press:DOWN", "press:START", "press:DOWN:2", "press:A", "wait:0.5", "shot:confirm", "press:A", "until:OMOS: erase 4@120",
                            "wait:1.5", "shot:failed", "press:A", "wait:1", "shot:list_after"]
    run = H.boot(start, where, steps, profile, props=("fail-sector=0x050000",), save_flash=True, window=ctx.window)
    os.remove(start)
    if len(run.flash) != len(before):
        return False, "no flash saved by the device"
    if H.CRASH.search(run.serial):
        return False, "a crash on COM1: " + H.CRASH.search(run.serial).group(0)
    if run.rc != 0:
        return False, f"the steps stopped (exit {run.rc}); see serial.log"
    changes = H.changed_ranges(before, run.flash)
    line = re.search(r"OMOS: erase 4: ([^\r\n]+)", run.serial)
    only = H.inside(changes, [(0x040000, 0x080000), (omos_settings.SLOT_B, omos_settings.SLOT_B + omos_settings.SLOT_SIZE)])
    a, b = omos_settings.read(before, omos_settings.SLOT_A), omos_settings.read(run.flash, omos_settings.SLOT_B)
    marked = b is not None and b["sequence"] > a["sequence"] and b["hashes"] == {**a["hashes"], 4: omos_settings.UNFINISHED_MARK} \
        and b["names"] == {**a["names"], 4: ""} and (b["layout"], b["default"], b["timeout"]) == (a["layout"], a["default"], a["timeout"])
    ok = line is not None and line.group(1) != "OK" and only and marked
    return ok, (f"{line.group(0) if line else 'no erase line'}; changed only in slot 4 and settings slot B: {only} "
                f"{[(hex(lo), hex(hi)) for lo, hi in changes]}; slot 4 marked not finished, the other settings kept: {marked}")


X, A, XEMU, GENUINE = H.XENIUMS, ("aladdin1mb",), ("xemu",), ("genuine-ice",)
CASES = [
    H.Case("list", manager_case("list"), standard=XEMU + A, full=H.ALL),
    H.Case("about", manager_case("about"), standard=A),
    H.Case("copy_verify", manager_case("copy_verify"), standard=XEMU, full=X),
    H.Case("verify", manager_case("verify"), standard=A),
    H.Case("copy_hidden", manager_case("copy_hidden"), standard=A),
    H.Case("erase", manager_case("erase"), standard=XEMU + A, full=H.ALL),
    H.Case("guard", manager_case("guard"), standard=XEMU + A, full=H.ALL),
    H.Case("wp_refused", manager_case("wp_refused"), standard=A),
    H.Case("erase_refused", erase_refused, standard=GENUINE),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("manager", __doc__, CASES, ["manager", "flashboot", "stock", "images"], extra=size_report))
