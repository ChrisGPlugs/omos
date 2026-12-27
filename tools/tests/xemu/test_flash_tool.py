#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The OMOS flash tool (apps/flash_tool/), end to end in xemu-resemu: for each case a flash image is made, the tool is run from the hard disk
(OXOS's dashboard list on C: names it) and driven through the virtual pad, and the case is judged from the tool's lines on COM1
(OMOS_FLASH: ..., the same lines as its log file), its log file read back off the disk, and the whole flash as the device saved it after the
run, region by region against the image before the run. (From omos_flash_test.py, 2026-12-22; docs/testing.md.)

Every image is built from the current code; none is stored. The build under test is stamped NEW_VERSION (0.0.9); the "older OMOS" a case
starts from is the same build stamped OLDER_VERSION (0.0.8) by the packer, and the downgrade offers one stamped DOWNGRADE_VERSION (0.0.6).

usage: test_flash_tool.py [--tier standard|full] [--profiles ...] [--only fresh,update,...] [--out DIR] [--no-build] [--window] [--list]

Cases (each profile; the Xenium-only ones on the three Xenium profiles):
  fresh       the boot bank holds a stock OXOS kernel (no OMOS), the manager's space other bytes: the tool installs OMOS, only OMOS's regions
              change, and a restart boots OMOS's manager
  update      OMOS 0.0.8 with a user bank (a stock serial OXOS, which runs the tool) and settings: the tool updates to 0.0.9; user banks,
              settings and (Xenium) the recovery area keep every byte, and a restart boots the new manager
  same        the new build on the chip already: nothing to write, nothing written
  damaged     an image with one byte changed after its .sha256 was made: refused, nothing written
  wrong_chip  the other chip's image under this chip's name, with its own .sha256 and manifest: refused, nothing written
  no_manifest an image and .sha256 without the manifest: refused, nothing written
  no_sha256   an image and manifest without the .sha256: refused, nothing written
  downgrade   the new build on the chip, 0.0.6 offered: the tool warns, the default answer cancels, nothing written
  settings    OMOS 0.0.8 whose settings say format 2: the tool warns, the default keeps the settings, the update writes and the settings keep
              every byte
  foreign     (Xenium) as fresh, with another firmware's data in both settings slots: the tool says so and asks; yes replaces it: slot A
              gets OMOS's defaults, then slot B is erased; nothing else outside OMOS's regions changes
  foreign_cancel  as foreign, the default answer: cancelled, nothing written
  write_fail  as fresh, with a sector in the manager's space that will not erase (the device's fail-sector): the tool stops, names the
              sector on screen and in its log, and nothing outside OMOS's regions changes
  backup_*    (Xenium) as fresh, with an EEPROM backup in OMOS's settings (synthetic images): keep (the slots keep every byte), remove
              (installed, then the backup removed: its bytes nowhere), cancel (the default: nothing written), unverifiable (a backup whose
              checksums are wrong: erased), conflict (two of the same generation: both removed), residual (the newest copy has none, the
              older one has: the removal finished)
  stick       as fresh, with the image and its files on a PC-formatted exFAT stick (GPT) in \\OMOS and nothing of them on the disk; the stick
              keeps every byte
  under_omos  the tool itself as OMOS's flash title (OMOS's FLASHBOOT kernel runs it, D: is its RAM disc, so the log goes to E:): it
              installs the new build from E:\\OMOS and a restart boots the new manager
Output: DIR/<profile>/<case>/ (serial.log, screenshots, omos_flash.log, regions.txt) and DIR/summary.txt; exit status 0 when every case passed.
"""
import hashlib, os, re, shutil, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import harness as H  # noqa: E402
import pc_sticks  # noqa: E402
import omos_pack, omos_settings  # noqa: E402

OLDER_VERSION, DOWNGRADE_VERSION = "0.0.8", "0.0.6"
FILE_BASE = {"xenium": "omos_xenium_2mb", "aladdin": "omos_aladdin_1mb"}
USER_SLOT = 3
FAIL_SECTOR = {"xenium": 0x110000, "aladdin": 0x010000}  # in the manager's space, which the install rewrites
BACKUP_ANSWER = {"backup_keep": 1, "backup_remove": 2, "backup_cancel": 0, "backup_unverifiable": 1, "backup_conflict": 1, "backup_residual": 1}
TOOL_FOLDER = "E:\\OMOSFLASH"


class Made:
    """The images every case starts from or offers, for one chip."""

    def __init__(self, out, chip):
        self.dir = os.path.join(out, "images", chip)
        os.makedirs(self.dir, exist_ok=True)
        boot, base = H.FLASHBOOT[chip], FILE_BASE[chip]
        self.new = H.pack_release(chip, os.path.join(self.dir, f"{base}_v{H.NEW_VERSION}.bin"), boot, H.MANAGER_ISO, H.NEW_VERSION)
        self.older = H.pack_release(chip, os.path.join(self.dir, "older", f"{base}_v{OLDER_VERSION}.bin"), boot, H.MANAGER_ISO, OLDER_VERSION)
        self.downgrade = H.pack_release(chip, os.path.join(self.dir, "downgrade", f"{base}_v{DOWNGRADE_VERSION}.bin"), boot, H.MANAGER_ISO,
                                        DOWNGRADE_VERSION)
        self.tool_title = H.pack_release(chip, os.path.join(self.dir, "tool_title.bin"), boot, H.TOOL_ISO, H.NEW_VERSION)
        # The damaged copy: one byte of the manager changed after its .sha256 and manifest were made.
        os.makedirs(os.path.join(self.dir, "damaged"), exist_ok=True)
        self.damaged = os.path.join(self.dir, "damaged", os.path.basename(self.new))
        data = bytearray(open(self.new, "rb").read())
        data[H.owned(chip)[0][0] + 0x1234] ^= 0x01
        open(self.damaged, "wb").write(data)
        shutil.copy(self.new + ".sha256", self.damaged + ".sha256")
        shutil.copy(omos_pack.manifest_path(self.new), omos_pack.manifest_path(self.damaged))


def made(ctx, chip):
    return ctx.once(("flash_tool", chip), lambda: Made(ctx.out, chip))


def with_user_bank(flash, chip, settings_version=1):
    """flash (a whole image) with slot 3 holding the stock serial OXOS, the rest of the user flash a pattern, the Xenium's recovery area a
    pattern, and settings that boot slot 3 after a second."""
    flash = bytearray(flash)
    stock = open(H.STOCK_SERIAL, "rb").read()
    offset, size = omos_pack.CHIPS[H.CHIP_KEY[chip]]["slots"][USER_SLOT]
    flash[offset:offset + size] = stock
    if chip == "xenium":
        flash[0x040000:0x100000] = H.pattern(0xC0000, 4)
        flash[0x1C0000:0x1F8000] = H.pattern(0x38000, 9)
    record = bytearray(omos_settings.encode(1, 0, USER_SLOT, 1, {USER_SLOT: "STOCK SERIAL"}, {USER_SLOT: hashlib.sha256(stock).digest()}))
    record[4:6] = settings_version.to_bytes(2, "little")
    omos_settings.place(flash, bytes(record), omos_settings.sectors(len(flash))[0])
    return bytes(flash)


def set_files(image_path, sha=True, manifest=True, folder=TOOL_FOLDER, name=None):
    """--file arguments putting an image set into folder (as base_vVERSION names)."""
    name = name or os.path.basename(image_path)
    files = [f"{image_path}={folder}\\{name}"]
    if sha:
        files.append(f"{image_path}.sha256={folder}\\{name}.sha256")
    if manifest:
        files.append(f"{omos_pack.manifest_path(image_path)}={folder}\\{omos_pack.manifest_path(name)}")
    return files


def backup_settings(case):
    """[(slot, generation, eeprom or None)] the case's settings slots hold."""
    usable, other = omos_settings.synthetic_eeprom(1), omos_settings.synthetic_eeprom(2)
    broken = bytearray(usable)
    broken[0x40] ^= 0xFF  # the factory section's checksum no longer adds up: CRC right, not a usable EEPROM
    A, B = omos_settings.SLOT_A, omos_settings.SLOT_B
    return {"backup_unverifiable": [(A, 2, bytes(broken))], "backup_conflict": [(A, 3, usable), (B, 3, other)],
            "backup_residual": [(A, 2, usable), (B, 3, None)]}.get(case, [(A, 2, usable)])


def place_backups(flash, case):
    stock = open(H.STOCK_SERIAL, "rb").read()
    for slot, generation, eeprom in backup_settings(case):
        record = omos_settings.encode(generation, 0, USER_SLOT, 1, {USER_SLOT: "STOCK SERIAL"}, {USER_SLOT: hashlib.sha256(stock).digest()})
        omos_settings.place(flash, record, slot, generation, eeprom=eeprom)


def stock_boot_bank(flash, chip):
    boot = omos_pack.CHIPS[H.CHIP_KEY[chip]]["boot"]
    flash[boot:boot + 0x40000] = open(H.STOCK_SERIAL, "rb").read()  # a stock OXOS boots straight from the chip and runs the tool


def start_image(m, other, chip, case):
    """The image the case boots (bytes), and the --file arguments for its disk."""
    new = open(m.new, "rb").read()
    older = open(m.older, "rb").read()
    files = [f"{H.TOOL_XBE}={TOOL_FOLDER}\\default.xbe"]
    if case in ("fresh", "stick", "foreign", "foreign_cancel", "write_fail") or case.startswith("backup_"):
        flash = bytearray(with_user_bank(b"\xFF" * len(new), chip))
        stock_boot_bank(flash, chip)
        manager = H.owned(chip)[0]
        flash[manager[0]:manager[0] + manager[1]] = H.pattern(manager[1], 77)  # another tool's bytes where OMOS's manager goes
        if case in ("foreign", "foreign_cancel"):
            flash[omos_settings.SLOT_A:omos_settings.SLOT_B + omos_settings.SLOT_SIZE] = H.pattern(2 * omos_settings.SLOT_SIZE, 11)
        if case.startswith("backup_"):
            place_backups(flash, case)
        start = bytes(flash)
    elif case == "update":
        start = with_user_bank(older, chip)  # 0.0.8's manager auto-boots slot 3, whose stock OXOS runs the tool
    elif case == "settings":
        # Settings of another format stop the manager auto-booting the bank that runs the tool, so a stock OXOS in the boot bank runs it;
        # 0.0.8's manager stays in its space (the version on the chip) and the format 2 record in the settings.
        flash = bytearray(with_user_bank(older, chip, settings_version=2))
        stock_boot_bank(flash, chip)
        start = bytes(flash)
    elif case == "under_omos":
        start = with_user_bank(open(m.tool_title, "rb").read(), chip)
    else:  # same, damaged, wrong_chip, no_manifest, no_sha256, downgrade
        start = with_user_bank(new, chip)
    if case == "damaged":
        files += set_files(m.damaged)
    elif case == "wrong_chip":
        files += set_files(other.new, name=os.path.basename(m.new))
    elif case == "no_manifest":
        files += set_files(m.new, manifest=False)
    elif case == "no_sha256":
        files += set_files(m.new, sha=False)
    elif case == "downgrade":
        files += set_files(m.downgrade)
    elif case == "under_omos":
        files = set_files(m.new, folder="E:\\OMOS")
    elif case == "stick":
        pass  # tool_case puts them on the stick
    else:
        files += set_files(m.new)
    if case != "under_omos":
        ini = os.path.join(m.dir, "oxos_settings.ini")
        open(ini, "wb").write(b"[dashboard]\r\ndashboard_1 = " + TOOL_FOLDER.encode() + b"\\default.xbe\r\n")
        files.append(f"{ini}=C:\\OXOS\\oxos_settings.ini")
    return start, files


INSTALL_TAIL = ["until:OMOS_FLASH: install: done@400", "wait:2", "shot:written", "press:A", "until:OMOS_FLASH: bank register set@60", "wait:2",
                "shot:finish", "press:A", "until:OMOS_FLASH: restart: reset@30", "until:OMOS: settings@240", "wait:3", "shot:omos"]


def steps(case):
    head = ["until:OMOS_FLASH: READY@300", "until:OMOS_FLASH:   offered@120", "wait:3", "shot:list", "press:A"]
    confirm = ["until:OMOS_FLASH: plan:@180", "wait:3", "shot:confirm", "press:DOWN", "wait:1", "press:A"]
    if case in ("fresh", "stick", "update", "under_omos"):
        return head + confirm + INSTALL_TAIL
    if case in ("foreign", "foreign_cancel"):
        asked = head + ["until:OMOS_FLASH: settings slots: another firmware's data@180", "wait:3", "shot:foreign"]
        if case == "foreign_cancel":
            return asked + ["press:A", "until:OMOS_FLASH: cancelled@30", "wait:2"]
        return asked + ["press:DOWN", "wait:1", "press:A", "until:OMOS_FLASH: settings slots: the owner agreed@30", "wait:2", "shot:confirm",
                        "press:DOWN", "wait:1", "press:A"] + INSTALL_TAIL
    if case.startswith("backup_"):
        asked = head + ["until:OMOS_FLASH: eeprom backup in the settings:@180", "wait:3", "shot:backup"]
        answer = BACKUP_ANSWER[case]
        if answer == 0:
            return asked + ["press:A", "until:OMOS_FLASH: cancelled@30", "wait:2"]
        return asked + [f"press:DOWN:{answer}", "wait:1", "shot:backup_answer", "press:A", "until:OMOS_FLASH: eeprom backup: @30", "wait:2",
                        "shot:confirm", "press:DOWN", "wait:1", "press:A"] + INSTALL_TAIL
    if case == "settings":
        return head + ["until:OMOS_FLASH: warning: the settings@180", "wait:3", "shot:settings", "press:A", "until:OMOS_FLASH: settings: kept@30",
                       "wait:2", "shot:confirm", "press:DOWN", "wait:1", "press:A"] + INSTALL_TAIL
    if case == "same":
        return head + ["until:OMOS_FLASH: nothing to write@180", "wait:2", "shot:nothing", "press:A", "until:OMOS_FLASH: bank register set@60",
                       "wait:2", "press:DOWN", "wait:1", "press:DOWN", "wait:1", "shot:finish", "press:A",
                       "until:OMOS_FLASH: leaving for the dashboard@30", "wait:2"]
    if case in ("damaged", "wrong_chip", "no_manifest", "no_sha256"):
        return head + ["until:OMOS_FLASH: refused:@180", "wait:2", "shot:refused", "press:A", "until:OMOS_FLASH:   offered@60", "wait:2",
                       "shot:list_again"]
    if case == "downgrade":
        return head + ["until:OMOS_FLASH: warning: downgrade@180", "wait:3", "shot:confirm", "press:A", "until:OMOS_FLASH: cancelled@30", "wait:2"]
    if case == "write_fail":
        return head + confirm + ["until:OMOS_FLASH: FAILED:@600", "wait:3", "shot:failed", "press:A", "wait:3", "shot:try_again"]
    raise ValueError(case)


def judge_backup(case, before, after, serial):
    """The settings slots after a backup case's install: (ok, note)."""
    A, B, SIZE = omos_settings.SLOT_A, omos_settings.SLOT_B, omos_settings.SLOT_SIZE
    slots_before, slots_after = before[A:B + SIZE], after[A:B + SIZE]
    images = [e for _, _, e in backup_settings(case) if e]
    for image in images:
        for at in range(0, 256 - 8, 8):
            piece = image[at:at + 8]
            if len(set(piece)) > 2 and (piece in serial.encode("latin-1", "replace") or piece.hex() in serial.lower()):
                return False, "a run of the EEPROM backup's bytes is in the serial log"
    if case == "backup_keep":
        return slots_after == slots_before, f"; the settings slots kept every byte: {slots_after == slots_before}"
    left = [image for image in images  # runs of zeros or padding are in every record: only runs with some variety count
            if any(len(set(image[at:at + 16])) > 2 and image[at:at + 16] in slots_after for at in range(0, 256, 16))]
    erased = [at for at in (A, B) if after[at:at + SIZE] == b"\xFF" * SIZE]
    good = [at for at in (A, B) if omos_settings.decode_envelope(after[at:at + SIZE])]
    no_backup = all(not omos_settings.decode_envelope(after[at:at + SIZE])["flags"] & omos_settings.FLAG_EEPROM for at in good)
    names = all(omos_settings.decode_envelope(after[at:at + SIZE])["names"].get(USER_SLOT) == "STOCK SERIAL" for at in good)
    ok = not left and len(erased) == 1 and len(good) == 1 and no_backup and names
    return ok, (f"; backup removed: its bytes in the slots {bool(left)}, erased {[hex(x) for x in erased]}, good copies {[hex(x) for x in good]}, "
                f"names kept {names}")


def regions_report(chip, before, after, expected_owned):
    """(unchanged outside OMOS's regions, owned regions as expected, text): expected_owned None means the owned regions must not change either."""
    owned = H.owned(chip)
    lines, outside_same = [], True
    marks = sorted({0, len(before)} | {o for o, _ in owned} | {o + z for o, z in owned})
    if chip == "xenium":
        marks = sorted(set(marks) | {0x40000, 0x1C0000, 0x1F8000, 0x1FA000, 0x1FC000})
    else:
        marks = sorted(set(marks) | {0x7E000, 0x7F000, 0x80000})
    for a, b in zip(marks, marks[1:]):
        is_owned = any(o <= a and b <= o + z for o, z in owned)
        same = before[a:b] == after[a:b]
        want = expected_owned[a:b] if (is_owned and expected_owned is not None) else before[a:b]
        ok = after[a:b] == want
        lines.append(f"{a:#08x}-{b:#08x} {'owned  ' if is_owned else 'kept   '} {'unchanged' if same else 'changed  '} "
                     f"sha256 {hashlib.sha256(after[a:b]).hexdigest()[:16]} {'ok' if ok else 'WRONG'}")
        if not is_owned and not same:
            outside_same = False
    return outside_same, all(line.endswith("ok") for line in lines), "\n".join(lines)


DONE = {"foreign_cancel": "asked, cancelled by default, nothing written",
        "fresh": "installed over a foreign boot bank; only OMOS's regions changed; OMOS booted",
        "update": f"{OLDER_VERSION} -> {H.NEW_VERSION}; user banks, settings and recovery kept every byte; the new manager booted",
        "settings": "warned of format 2, kept the settings by default, updated; settings kept every byte",
        "same": "nothing written", "damaged": "refused, nothing written", "wrong_chip": "refused, nothing written",
        "no_manifest": "refused, nothing written", "no_sha256": "refused, nothing written", "downgrade": "warned, cancelled by default",
        "stick": "installed from a PC-formatted exFAT stick, which keeps every byte; OMOS booted",
        "under_omos": "ran as OMOS's flash title (log on E:), installed, the new manager booted"}
EXPECT = {"backup_keep": "eeprom backup: KEEP", "backup_remove": "eeprom backup: remove OK", "backup_cancel": "cancelled: nothing written",
          "backup_unverifiable": "eeprom backup: remove OK", "backup_conflict": "eeprom backup: remove OK",
          "backup_residual": "eeprom backup: remove OK (saved no", "foreign": "the owner agreed to replace",
          "foreign_cancel": "the other firmware's data kept", "fresh": "OMOS on the chip: none", "stick": "usb stick", "update": f"OMOS on the chip: {OLDER_VERSION}",
          "settings": "settings: kept", "same": "nothing to write", "damaged": "the image is damaged", "wrong_chip": "chip, but this chip is",
          "no_manifest": "manifest.json beside", "no_sha256": ".sha256 beside", "downgrade": "warning: downgrade", "under_omos": "install: done"}


def judge(chip, case, new, before, after, serial, rc, where):
    if len(after) != len(before):
        return False, "no flash saved by the device"
    # After the restart the new manager auto-boots slot 3 (the test settings); what that stock OXOS does next (no dashboard on under_omos's
    # disk: error 13) is not the tool's, so the crash check ends there.
    restart = serial.find("OMOS_FLASH: restart: reset")
    autoboot = serial.find("OMOS: auto-boot: booting", restart) if restart >= 0 else -1
    if autoboot >= 0:
        serial = serial[:autoboot]
    if H.CRASH.search(serial):
        return False, "a crash on COM1: " + H.CRASH.search(serial).group(0)
    installs = case in ("fresh", "stick", "update", "settings", "under_omos", "foreign") or (case.startswith("backup_") and case != "backup_cancel")
    note = ""
    if case.startswith("backup_") and installs:
        ok, note = judge_backup(case, before, after, serial)
        if not ok:
            return False, note
        after = after[:omos_settings.SLOT_A] + before[omos_settings.SLOT_A:]  # then judged as fresh
    if case == "foreign":
        # The settings slots: OMOS's defaults in A (generation 1), B erased, A written before B was erased; then judged as fresh.
        a_copy = omos_settings.read(after, omos_settings.SLOT_A)
        b_erased = after[omos_settings.SLOT_B:omos_settings.SLOT_B + omos_settings.SLOT_SIZE] == b"\xFF" * omos_settings.SLOT_SIZE
        wrote_a, erased_b = serial.find("defaults written to slot 0x1f8000: OK"), serial.find("settings slot 0x1fc000: erase OK")
        if not (a_copy and a_copy["sequence"] == 1 and a_copy["default"] == 0 and b_erased and 0 <= wrote_a < erased_b):
            return False, f"settings slots: A {a_copy}, B erased {b_erased}, A written at {wrote_a}, B erased at {erased_b}"
        note = "; A got OMOS's defaults, then B was erased"
        after = after[:omos_settings.SLOT_A] + before[omos_settings.SLOT_A:]
    outside_same, owned_ok, text = regions_report(chip, before, after, new if installs else None)
    open(os.path.join(where, "regions.txt"), "w").write(text + "\n")
    log_path = os.path.join(where, "omos_flash.log")
    tool_log = open(log_path, errors="replace").read() if os.path.exists(log_path) else ""
    if case == "write_fail":
        sector = f"{FAIL_SECTOR[chip]:#08x}"
        if rc != 0:
            return False, f"the steps stopped (exit {rc})"
        if not outside_same:
            return False, "bytes outside OMOS's regions changed:\n" + text
        if sector not in serial.split("OMOS_FLASH: FAILED:")[-1].splitlines()[0]:
            return False, f"the failure line does not name sector {sector}"
        if f"failed at sector {sector}" not in tool_log:
            return False, f"the log file does not name sector {sector}"
        return True, f"stopped at sector {sector}, named on screen and in the log; nothing outside OMOS's regions changed"
    if rc != 0:
        return False, f"the steps stopped (exit {rc}); see serial.log"
    if not outside_same:
        return False, "bytes outside OMOS's regions changed:\n" + text
    if not owned_ok:
        return False, "OMOS's regions are not as expected:\n" + text
    if not tool_log:
        return False, "no omos_flash.log on the disk"
    if installs:
        why = H.progress_stalls(serial, ["COMPARING", "ERASING", "WRITING", "READING BACK"], step=None)
        counted = re.findall(r"progress: ERASING [A-Z ]+: SECTOR (\d+) OF (\d+) ", serial)
        written = re.search(r"written: (\d+) sectors", serial)
        if why or not written or [int(n) for n, _ in counted] != list(range(1, int(written.group(1)) + 1)) or {t for _, t in counted} != {written.group(1)}:
            return False, f"the progress shown: {why or counted}; written: {written and written.group(0)}"
    expect = EXPECT[case]
    if case in ("damaged", "wrong_chip", "no_manifest", "no_sha256"):
        refused = [line for line in serial.splitlines() if "OMOS_FLASH: refused:" in line]
        if not refused or expect.lower() not in refused[0].lower():
            return False, f"no refusal naming '{expect}'"
        if "refused:" not in tool_log:
            return False, "the log file has no refusal"
    elif expect.lower() not in serial.lower():
        return False, f"COM1 never said '{expect}'"
    if installs and after == before:
        return False, "nothing was written"
    if installs:
        after_restart = serial.split("OMOS_FLASH: restart: reset")[-1] if "OMOS_FLASH: restart: reset" in serial else ""
        if not re.search(r"OMOS: (xenium bank \d+ recovery|aladdin 1mb).*OK", after_restart):
            return False, "the manager did not start after the restart"
    if case == "foreign":
        return True, "asked, replaced another firmware's settings data, installed; OMOS booted" + note
    if case.startswith("backup_"):
        return True, ("asked, cancelled by default, nothing written" if case == "backup_cancel" else "asked, installed; OMOS booted" + note)
    return True, DONE[case]


def tool_case(case):
    def fn(ctx, profile, where):
        chip = H.chip_of(profile)
        other = "aladdin" if chip == "xenium" else "xenium"
        m, o = made(ctx, chip), made(ctx, other)
        before, files = start_image(m, o, chip, case)
        start, disk = where + "_start.bin", where + "_disk.img"
        os.makedirs(os.path.dirname(start), exist_ok=True)
        open(start, "wb").write(before)
        H.make_disk(disk, files, log=os.path.join(ctx.out, "media.log"))
        props = (f"fail-sector={FAIL_SECTOR[chip]:#x}",) if case == "write_fail" else ()
        stick = digest = None
        if case == "stick":
            stick = where + "_stick.img"
            sources = [f.partition("=") for f in set_files(m.new, folder="OMOS")]
            pc_sticks.make_stick(stick, "exfat", {to.replace("\\", "/"): open(source, "rb").read() for source, _, to in sources}, "gpt")
            digest = H.sha256_of(stick)
        run = H.boot(start, where, steps(case), profile, props=props, disk=disk, usb_storage=stick, save_flash=True, window=ctx.window, timeout=1800)
        # Beside the tool (D:), or E:\ when that folder cannot be written (OMOS's RAM disc): under_omos must use E:.
        for log_on_disk in (["E:\\omos_flash.log"] if case == "under_omos" else [TOOL_FOLDER + "\\omos_flash.log", "E:\\omos_flash.log"]):
            if H.read_off_disk(disk, log_on_disk, os.path.join(where, "omos_flash.log")):
                open(os.path.join(where, "log_place.txt"), "w").write(log_on_disk + "\n")
                break
        os.remove(disk)
        os.remove(start)
        if stick:
            same = H.sha256_of(stick) == digest
            os.remove(stick)
            if not same:
                return False, "the stick was written to"
        return judge(chip, case, open(m.new, "rb").read(), before, run.flash, run.serial, run.rc, where)
    return fn


CORE = ["fresh", "update", "same", "wrong_chip", "settings", "write_fail", "backup_keep", "stick"]
ALL_CASES = ["fresh", "update", "same", "damaged", "wrong_chip", "no_manifest", "no_sha256", "downgrade", "settings", "foreign", "foreign_cancel",
             "write_fail", "under_omos", "stick", "backup_keep", "backup_remove", "backup_cancel", "backup_unverifiable", "backup_conflict",
             "backup_residual"]
XENIUM_ONLY = ("foreign", "foreign_cancel", "backup_keep", "backup_remove", "backup_cancel", "backup_unverifiable", "backup_conflict",
               "backup_residual")
CASES = [H.Case(case, tool_case(case), standard=(H.XENIUMS if case in XENIUM_ONLY else H.ALL) if case in CORE else (),
                full=H.XENIUMS if case in XENIUM_ONLY else H.ALL) for case in ALL_CASES]

if __name__ == "__main__":
    sys.exit(H.suite_main("flash_tool", __doc__, CASES, ["manager", "flashboot", "stock", "flash_tool"]))
