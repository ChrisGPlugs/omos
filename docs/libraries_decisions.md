<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# EEPROM and hard disk security libraries: decisions

The plan is [libraries_plan.md](libraries_plan.md), from [libraries_brief.md](libraries_brief.md) and the specifications in
`docs/research/OXOS_Technical_Specifications_XODK_0.1.14_Revised/`. The specifications are kept local, so they are not in the
repository. The work lives on `omos/libraries`, branched from `omos/flash-tool` (0.0.9), so it does not carry the Xenium settings work
that `omos/genuine-settings` has on hold. These decisions are numbered L1, L2… so they never clash with `decisions.md` on any branch.

## The maintainer's answers (2026-12-18)

L1. **The OMOS manager uses the libraries first, and the first release only reports:** the EEPROM's sections and settings (factory
    fields read-only, the hard disk key shown only as present or absent), and the drive's model, serial and ATA security flags.
    Backup, editing, restore, unlocking and locking come in later releases.

L2. **Both hard disk operations of spec 03 are in scope:** A (unlock and remove the password) and B (lock a replacement drive with the
    master password `TEAMASSEMBLY` and the Xbox-derived user password, HIGH security). `TEAMASSEMBLY` is a generic master password
    that unlockers commonly set, not a Microsoft key, so OMOS's rules allow it. It is never logged or shown.

L3. **No SECURITY FREEZE LOCK** (it was in the brief, not in the specifications), and no SECURITY ERASE UNIT.

L4. **Editing covers the user section only, including the DVD region,** with its own warning. The DVD region is in the user section
    (0xBC), under that section's checksum. The factory section is read-only. The encrypted section is never decoded or edited. It is
    restored only as opaque bytes from a whole-image backup.

L5. **Everything works on stock OXOS.** No OXOS change, not even behind `FLASHBOOT`. The libraries use only what the kernel already
    exports to titles: `ExQueryNonVolatileSetting`/`ExSaveNonVolatileSetting` (0xFFFF for the whole image, the user indexes for
    fields), `HalReadSMBusValue` (the chip's own read-back), `XboxHDKey`, `XcHMAC`, `IOCTL_IDE_PASS_THROUGH` on `Partition0` and
    `ExReadWriteRefurbInfo`.

L6. **Backups are named `<serial>_<date-time>.bin`** (the serial in the name is accepted), with a `.json` sidecar that holds no
    secrets. The destination is a parameter of the library. The manager asks the user each time, offering the hard disk or a memory
    unit that is present, with the last one used first.

L7. **Operation B's post-reset check uses the power-cycle count.** No title can see the drive locked after a reset: the kernel unlocks
    it at every cold boot, and stops at fatal error 6 if it can't. So OMOS writes a file on that drive recording the drive's model
    and serial and the refurb record's power-cycle count. The user power-cycles. OMOS then checks three things: it is the same
    drive, the count went up (so a cold boot happened), and IDENTIFY shows enabled, not locked, not frozen, HIGH. If the count did
    not go up (no cold boot, or a disk without an exFAT/FATX layout, which the kernel doesn't count on), the operation stays "not
    verified" and is never reported as done. The file goes on the drive, not in the flash, because a genuine Xenium's settings are
    not yet reliable (`omos/genuine-settings`, decision 45).

L8. **`xemu-xenium` gets an ATA security model.** SET PASSWORD, UNLOCK and DISABLE check passwords, the drive is locked after
    power-on when security is enabled, and failed tries are counted. The state is kept beside the disk image across power cycles. This
    lets Operations A and B run end to end in xemu, with the kernel's real boot unlock, before any hardware.

L9. **The hard disk key comes from the kernel (the brief's option 3).** A retail OMOS title sees `XboxEEPROMKey` as zeros, and OMOS
    carries no key, so OMOS cannot decrypt the EEPROM itself as the specifications' reference path does. `XboxHDKey` is accepted when
    it is not all zeros and, on a secured drive, the drive is unlocked (the kernel's boot unlock with that key worked). A restore
    warns when the encrypted section differs from the current one, without decrypting either.

## Made while starting phase 1 (2026-12-18)

L10. **OXOS's source is a place to learn from, never to copy from.** OXOS is GPL-2.0 and OMOS is MIT. Reading OXOS told us which
     services exist and how they behave. The libraries take formats and commands only from public documentation (xboxdevwiki's
     EEPROM pages, the ATA/ATAPI command set) and from OMOS's own probe results, and contain no OXOS code.
     Superseded: OMOS relicensed to GPL-2.0-or-later, see decision 54.

L11. **The probe is `libprobe/` (title ID XO-905), not under `diag/`.** On `omos/genuine-settings`, `diag/` is the Xenium diagnostic
     (XO-904), and a separate folder keeps a later merge clean. The probe is read only. It writes nothing, sends only IDENTIFY DEVICE,
     and prints no EEPROM contents, keys or passwords. It declares the kernel imports itself, as `src/console` does. They resolve by
     name through `libxodk.a` and are all retail ordinals.

L12. **The probe's first xemu run passed (25 checks, 2026-12-18, OXOS serial kernel).** Results:
     - The kernel's 0xFFFF copy equals two SMBus reads of the chip.
     - Both section checksums are valid.
     - 0xFFFE returns bytes 0x00-0x2F.
     - All 23 indexed settings sit at their public offsets, including the DVD region (index 0x12, 0xBC).
     - `XboxHDKey` is set, and `XboxEEPROMKey` is zeros, as expected for a retail title.
     - `XcHMAC` matches RFC 2202 cases 1-3, given as one segment and as two.
     - The refurb record is readable (one power cycle counted).
     - IDENTIFY through the pass-through works, and its model and serial equal `HalDiskModelNumber`/`HalDiskSerialNumber`.
     - xemu's drive reports security supported and enabled, not locked.

     A report-only hardware run comes next, when the maintainer says so.

L13. **The probe passed on hardware (25 checks, 2026-12-18).** It ran on the maintainer's console, under OXOS with `oxos_gdb` and
     launched from XODK Dash 0.1.14 (a debug build sent with `make deploy`, its output read through gdb). Same results as xemu.
     Three things the libraries must follow from it:
     - **The serial keeps its leading spaces.** The drive (ST3500312CS) reports the serial right-aligned, `"            5VVTW2S0"`,
       and the kernel's `HalDiskSerialNumber` keeps those leading spaces. Spec 03 §3.3 removes only trailing spaces, and the kernel
       derives the password from the string with its leading spaces. So the parser removes trailing spaces only, and a host test
       covers a right-aligned serial.
     - **Word 128 has bits beyond the spec's six.** The drive reported 0x0021: supported, not enabled, and bit 5 set (enhanced
       security erase supported, in ACS). The parser decodes only bits 0-4 and 8, and the state model ignores the rest without
       treating them as unexpected.
     - **This console's drive is not secured** (security not enabled). So L9's second check (a secured drive reads unlocked) tells
       nothing here. Only "`XboxHDKey` is set" was confirmed. The drive has no IDENTIFY integrity word (word 255), so that check
       stays informational. The refurb record counts 254 power cycles.

L14. **Confirmed on hardware: the kernel's key unlocks a locked drive (2026-12-18, two runs after the maintainer locked the drive,
     both passed, 25 checks).**
     - After locking, word 128 changed from 0x0021 to 0x0023: security enabled, not locked, not frozen, HIGH.
     - The maintainer then pulled the power. The power-cycle count went from 262 to 263, the console booted to XODK Dash without
       fatal error 6, and the drive read 0x0023 again. So the drive came up locked, and the kernel unlocked it with the password
       derived from `XboxHDKey` and the drive's IDENTIFY strings (with the serial's leading spaces, L13).
     - This confirms L9's second check, and the evidence L7's post-reset check relies on: the count rising while the drive reads
       enabled and unlocked.
     - The power button counts as a power cycle too. The count also rose (254 to 262) across boots through it, as expected: it powers
       the drive off.

## Phase 2: the portable EEPROM library (2026-12-18)

L15. **The allow-list in detail, and the values behind it.** `src/eeprom` lets OMOS edit only these, each range-checked:
     - the time zone: bias -840 to +720 minutes, standard and daylight biases ±180, names of up to 4 printable ASCII characters,
       transitions with month 1-12, week 1-5, weekday 0-6 and hour 0-23, or all zeros for none;
     - the daylight-saving switch: only bit 0x02 of the misc flags, while the other bits of that field stay read-only;
     - the language (1-9);
     - the video settings: only the six known bits, with widescreen and letterbox exclusive;
     - the audio settings: speakers 0-2, Dolby Digital, DTS;
     - the DVD region (0 not set, or 1-6).

     Bits of the video and audio fields that OMOS does not know must keep their values, or the edit is refused. **Parental control
     stays read-only for now:** its rating values are not yet confirmed from public documentation, and its passcode is treated as a
     secret (never shown, like the online key). The network fields are read-only too.

     The language, TV standard, audio and video values match XODK's MIT-licensed `console::settings` and `graphics::video` headers
     (which cite xboxdevwiki). Every edit is made on a working copy, reseals the user checksum, and leaves the image unchanged when
     refused. A backup's metadata takes the SHA-256 from the caller (XODK's on the console), as `src/install` does, so the library
     stays portable.

L16. **The host tests' framework moved to `tests/host/test.hpp`,** so each library gets its own test file (`test_eeprom.cpp`).
     Every EEPROM image in the tests is synthetic. The library also builds with XODK's toolchain (checked by linking it into the
     probe once, then putting the probe back as it was).

## Phase 3: the EEPROM operations and their console side (2026-12-18)

L17. **The operations sit in `src/eeprom/service`, portable, over two interfaces.** The chip is behind `ITransport` (the
     kernel's copy, the chip over the SMBus, an indexed save, a whole-image save), and the backup folder is behind `IStorage`.
     `src/eeprom/console/adapter` implements both on the console, and the host tests use fakes that can fail. The rules they
     keep:
     - **Reading:** the kernel's copy and two reads of the chip must agree, and the image must be usable.
     - **Edits:** only allow-listed fields, and of the misc flags only the daylight-saving bit. Before writing, the chip must
       still hold the image the user edited. Each changed field then goes through its own setting index, so the kernel's
       copy stays right. Afterwards, the chip and the kernel's copy must both equal the edited image. That holds because
       the kernel reseals the user section the same way the library does (the checksum is the complement of the other words'
       sum). The fake transport in the host tests reseals it with its own code, and the xemu run checked it on the real
       kernel.
     - **Restore:** first a backup of the chip as it is, saved and read back. No backup, no restore. Then a whole-image
       write and the same double check. For now, a chip that cannot be read, or reads as unusable, is not restored over.
       Repairing a blank or damaged chip is left for later.
     - **Results:** a write's report says whether anything reached the chip, so the screen can say "EEPROM may be partially
       written". Writes are never retried.

     **The kernel's clock gives backup names in UTC,** because a title has no reliable local time. **Backups go to the hard
     disk only for now.** XODK reads files on memory units but writes none yet, so the adapter refuses a memory unit path.
     Files are written whole with XODK's `safe_save`, and never over an existing file.

L18. **The EEPROM test title (`eepromtest/`, XO-906) passed in xemu (26 checks, 2026-12-18, OXOS serial kernel).** In order,
     it:
     - read the EEPROM;
     - saved a backup to `E:\OMOSTEST\EEPROM` and read it back. A second backup got its own name, and an existing one was
       not overwritten.
     - wrote an edit of the language, the DVD region and the daylight-saving switch through indexed saves. The chip, the
       kernel's copy and the kernel's own setting reads all showed it, and an edit made against the old image was then
       refused.
     - restored an edited image with a whole-image write, after the automatic backup;
     - restored the first backup, which left the chip exactly as at the start.

     The title writes the EEPROM, so it refuses to run on any drive but xemu's ("QEMU HARDDISK"). Each run of
     `tools/xodk-run.sh` gets a new `eeprom.bin`. It prints setting names and results only, plus the backup's file name,
     which carries xemu's serial (L6). A hardware run of the backup alone comes when the maintainer says so (phase 7).

## Phase 4: the portable hard disk security library (2026-12-18)

L19. **Operation A tries UNLOCK once on a locked drive.** This settles a conflict between L9 and spec 03 §5.2 step 13.
     - L9 accepts the kernel's key on a secured drive only when the drive reads unlocked (the kernel's boot unlock worked).
     - On stock OXOS, a title should never see a locked drive. The console stops at fatal error 6 first. A drive that does
       read locked was not unlocked at boot (a manufacturing unit, or a drive put in after boot).
     - Spec 03 §5.2 and §10 still want Operation A to unlock it, and test the "incorrect key" case.
     - So Operation A sends one UNLOCK with the derived password. The drive's answer is the test of the key. A rejected
       UNLOCK stops the operation with `COMMAND_REJECTED`, and DISABLE is never sent. The drive counts the wrong try, and it
       is never repeated.

     Operation B keeps L9 as written: its drive is not secured yet, so "the key is set" is the only check before locking, and
     L7's post-power-cycle check proves the rest.

L20. **The library's shape and its tests.** `src/hdd_security` has two parts.

     **`hdd_security`** covers:
     - the IDENTIFY parser: model and serial byte order put right, trailing spaces only trimmed (L13), and word 128's six
       bits;
     - refusals: an ATAPI device (the DVD drive), a wrong integrity sum, and non-printable characters;
     - the password: HMAC-SHA1(key, model, serial) through `ICrypto`;
     - the 512-byte blocks: HIGH security only, so MAXIMUM cannot be asked for;
     - the master password;
     - Operation B's pending-check record (a text file with model, serial and power-cycle count, never a password) and its
       check after the power cycle.

     **`operations`** covers Operations A and B, in two calls:
     - **`Prepare`** reads the key and the drive, and says whether the operation can start. It sends only IDENTIFY.
     - **`Execute`**, after the user confirms, reads both again. It refuses if the drive or its security word changed, then
       sends each command and checks the drive's state after it.
     - Operation B ends at `AWAITING_POWER_CYCLE`, never at `DONE`.

     `secure::Result` gained `NOT_SUPPORTED`, `FROZEN`, `UNEXPECTED_STATE` and `NOT_VERIFIED`, so the errors spec 03 §8 lists
     stay distinct.

     **Host tests:** 9 tests in `tests/host/test_hdd.cpp`. They cover:
     - a reference SHA-1/HMAC-SHA1 (`tests/host/sha1.hpp`), checked against FIPS 180 and RFC 2202 with the message split at
       every point;
     - the parser, the password and the blocks;
     - both operations in every state spec 03 §10 names;
     - a timeout, a transport failure and a rejection at every command;
     - a failed IDENTIFY at every check;
     - a drive that accepts commands and does nothing;
     - a drive swapped between steps;
     - the kernel's boot unlock after a power cycle, then the pending check.

     The fake drive follows the ATA security rules from public documentation. It also serves as the specification for
     xemu's model in phase 5 (L8). Two deliberate bugs were planted in the library (DISABLE sent after a failed UNLOCK, and
     the serial's leading spaces trimmed), and the tests caught both. The library also compiles with XODK.

## Phase 5: the hard disk adapter and xemu's ATA security model (2026-12-18)

L21. **xemu-xenium's drive models ATA security** (branch `omos/ata-security` of `xemu-xenium`, from `omos/m3-aladdin` at
     `020736a191`, local only). The model is in `hw/ide/ata-security.c`, written from the ATA command set's description of the
     security feature set:
     - **SET PASSWORD:** the user password enables security at the level asked; the master password changes nothing else.
     - **UNLOCK and DISABLE PASSWORD:** they take the user password, or the master password at HIGH. A wrong password is
       refused with ABRT and counted. After 5, the count expires until the next power-on.
     - **Locked drive:** SET PASSWORD and DISABLE are refused, and so are reads and writes of the disk.

     **The state file:** the model is on only when the drive has the `ide-hd` property `security-state` (a small text file
     holding enabled, level and passwords). That file outlives the emulator, as a drive keeps its passwords. Each start of
     xemu is a power-on, and a drive with security enabled comes up locked. A system reset does not lock it, because a
     console's quick reboot leaves the drive powered and the kernel sends no unlock then. Each command's outcome goes to
     xemu's log, without passwords. Without the property, the fork behaves exactly as before: the probe's run on the fork
     still sees 0x0007 before the kernel's unlock and 0x0003 after it.

     **The Xenium device gains a `boot-bank` property, and the runner needs `flashrom_path`.** xemu-xenium compiles out
     xemu's own BIOS loader, so without a modchip device it boots nothing. `boot-bank=0` starts the Xenium on the console's
     own flash (`tsop-path`), so a plain OXOS BIOS boots from it. xemu.toml must still name a `flashrom_path`, or xemu's front
     end never starts the machine. `tools/xodk-run.sh` uses the system xemu, which needs neither.

L22. **The console side is `src/hdd_security/console/adapter`.** It provides:
     - the drive through `IOCTL_IDE_PASS_THROUGH` on `Partition0`, the 512-byte block sent as PIO data;
     - a refusal of any security command but SET PASSWORD, UNLOCK and DISABLE PASSWORD (no ERASE, no FREEZE, L3);
     - the kernel's timeouts and a still-busy drive mapped to `TIMEOUT`, and ERR to `COMMAND_REJECTED` with the error
       register;
     - `XboxHDKey` (`KEY_UNAVAILABLE` when it is zeros) and `XcHMAC`;
     - the refurb record's power-cycle count;
     - Operation B's pending-check file at `E:\OMOS\HDDLOCK.TXT`.

L23. **Operations A and B ran end to end in xemu (`tools/omos_hdd_test.py`, 12 checks, 2026-12-18).** The test title
     `hddtest/` (XO-907) runs one step per power-on. The driver keeps the disk, the EEPROM (so the hard disk key) and the
     security state from one boot to the next.
     1. **Lock:** Operation A had nothing to do. Operation B set the master password, then the user password, and stopped
        at "awaiting power cycle". B again was refused. The pending check was saved, and did not verify yet.
     2. **Unlock:** the drive came up locked, and the kernel unlocked it with one UNLOCK before the title started. The
        power-cycle count had gone from 1 to 2, so the pending check verified. Operation A then sent DISABLE alone, and the
        drive was left not secured.
     3. **Final:** the drive came up not secured.
     4. **Foreign lock:** a fresh disk locked with a password this console does not derive. The kernel tried once, was
        refused, and stopped at fatal error 6.

     This is the evidence L7 relies on, now on the kernel's real boot path: a title that runs means the kernel unlocked the
     drive. The title locks and unlocks the drive, so it refuses to run on any drive but xemu's.

## Phase 6: the report in the OMOS manager (2026-12-18)

L24. **The report lives in `src/report` (portable) and is drawn by the manager.** `report::EepromReport` and
     `report::DiskReport` turn what the libraries read into labelled lines, each with a tone. Host tests (`test_report.cpp`)
     check every state the pages can show.
     - **What they check is never shown:** no 3-byte run of the online key, the parental passcode or the encrypted section
       appears, in either hex case or byte order, or as raw characters. A self-check confirms the detector catches a key
       written out in hex.
     - **The hard disk key** is reported only as "set by the kernel" or "not set".
     - **Factory fields** come under "Factory (read-only)".
     - **A wrong checksum** is reported together with what the kernel does about it (default settings).
     - **The drive's serial** is shown without its leading pad spaces (only for display; the password uses them, L13).
     - **Other fixes:** plain numbers now print as `0x00000000`, where `%#010x` had printed zero as `0000000000`, and empty
       names show as "(none)".

L25. **The manager reaches the report from the About box (START, then X)** (since decision 46 of `docs/decisions.md`: the EEPROM and HARD DISK tabs), because the list's button legend is full at
     640 pixels wide. The report has two pages, EEPROM and HARD DISK: LEFT/RIGHT changes page, UP/DOWN scrolls, B closes it.
     The EEPROM and the drive are read when it opens (`eeprom::ReadCurrent`, IDENTIFY, the power-cycle count). Nothing is
     written, and the log line names results only, never a value.

     **With no chip found,** START now opens the About box, and the report opens from it. The list's other buttons still do
     nothing then. Before, every button was ignored without a chip, although the legend offered START.

     **Seen in xemu** (`logs/omos_report_screens-full-20261218-213325`): the stock serial kernel booted from the Xenium device's
     bank 0 (`boot-bank=0`), with the manager on the DVD. That needed new `--hdd` and `--dvd` options in `tools/omos_xemu.py`. The
     run passed through About, both pages, scrolling to the end of the EEPROM page, and closing. Two earlier runs of the same steps
     stopped when xemu itself froze (its QMP socket went silent, one of them before the report was opened). The run before those
     and the one after them passed. The manager grew by 12 KB, to about 281 KB packed, with about 235 KB free in the Aladdin's
     title bank.

     **Seen on the console** (2026-12-18, `logs/omos_report_hw-20261218-214731`, 4 screenshots taken with `xodk screenshot`
     through the debugger): the debug manager ran from the hard disk on stock OXOS 0.6.10, with no modchip fitted (0xEE reads
     0x55), at 1280x720 widescreen. START, then X, opened the report.
     - **EEPROM page:** both checksums valid, and the hard disk key set by the kernel. Values checked against the console's
       own settings:
       - the time zone bias is +720 min for IDLW (UTC-12), so the sign is right;
       - the video flags (widescreen, 480p, 720p) match the frame the console was putting out;
       - zero network settings show as 0x00000000, empty names as "(none)", and the DVD region as not set;
       - the secrets show as "(hidden)".
     - **Hard disk page:** a 500 GB Seagate, power cycles 263, the serial without its pad spaces.
       - State "secured, unlocked" at level HIGH (security word 0x0023), from the lock made in phase 1 and the kernel's
         boot unlock.
       - Scrolling stopped at the last line, and the log named results only.

     **Not yet seen:** the report under OMOS's FLASHBOOT kernel. There the manager runs from flash, and the drive may be
     absent; the report then says the disk was not read. A run of the milestone suites, which rebuild OXOS's boot banks,
     comes next, when the maintainer says so.

L26. **The hard disk's password is shown to the owner (maintainer's decision, 2026-12-18; not built yet).** It lets the
     owner keep the password and unlock the drive if it is orphaned from its motherboard, for the same reason Operation B
     sets the master password to TEAMASSEMBLY. This replaces, for this one value, the spec's "never display keys or
     passwords". Not built yet: a later refinement of the report. The proposed shape, to settle then:
     - **What:** the drive's own 20-byte user password (derived from the kernel's key and the drive's model and serial), as
       40 hex digits, in the form PC unlock tools take. Not the console's hard disk key itself.
     - **Hidden until asked:** "(hidden)" until a button reveals it, so it does not show on a screen someone else sees or in
       a casual photo.
     - **Never written anywhere:** never logged (serial, gdb), never saved to a file, and wiped from memory when the report
       closes.
     - **Shown only when it means something:** for a drive whose security is enabled with this console's key, so a foreign
       or unsecured drive gets no password that would not open it.

## Phase 7: hardware (2026-12-18)

L27. **The EEPROM's backup, edit and restore ran on the maintainer's console**, each run agreed beforehand. The title was
     `eepromhw/` (XO-908): one step per build (`make STEP=backup|edit|restore`), so a run can do only the step agreed for
     it, and it prints setting names and results only.
     - **The steps share two things:** the backup, and a record of its path in `E:\OMOS\EEPROMHW.TXT`. A second backup run
       refuses while the record is there.
     - **Edit:** it edits only when the chip still equals the backup.
     - **Restore:** it restores only a backup that differs from the chip in editable user fields alone (this console's own),
       and the library takes a backup of the chip first.
     - **Rehearsed first in xemu** on one disk and EEPROM (`logs/omos_eepromhw_xemu-20261218-220237`). The EEPROM file
       came back byte for byte, and a second backup run refused.

     On the console (stock OXOS 0.6.10, `logs/omos_eepromhw_hw-20261218-220446`: gdb logs and screenshots of each step):
     1. **Backup:** the kernel's copy and two chip reads agreed, and the backup was saved, read back and equal to the chip.
        It was copied to the PC over the dash's FTP (`backup/`, read-only); its SHA-256 equals the metadata's.
     2. **Edit:** the language went from English to French through the kernel's indexed save. The chip and the kernel's copy
        equalled the edited image, the kernel's setting read said French, and both checksums were valid.
     3. **A cold boot** (the maintainer's power cycle): the manager's report read French with both checksums valid. The
        write was in the chip, not just in the kernel's copy.
     4. **Restore:** only the language differed. The library backed up the chip first, wrote the whole image, and the chip
        and the kernel's copy then equalled the backup (English), with both checksums valid.

     **Left on the console:** two backups and their metadata in `E:\OMOS\EEPROM` (the original, and the French one taken
     before the restore), and the record `E:\OMOS\EEPROMHW.TXT`. Delete the record before running the steps again.

L28. **Operations A and B ran on the maintainer's console**, on its drive, which the maintainer called expendable. A
     Seagate ST3500312CS that started secured with the console's key. Each run was agreed beforehand. The title was
     `hddhw/` (XO-909), one step per build (`make STEP=a|b|verify`), with a power cycle between steps; no key or password
     is printed.
     - **Rehearsed first in xemu** on the ATA model, with the real kernel's boot unlock: b, verify, a, b, verify all passed
       (`logs/omos_hddhw_xemu-20261218-222637`).
     - **On the console** (stock OXOS 0.6.10, `logs/omos_hddhw_hw-20261218-223345`: gdb logs and screenshots):
       1. **a:** the drive was secured and unlocked by the kernel (0x0023). One DISABLE PASSWORD with OMOS's derived
          password was accepted, leaving 0x0021, not secured, and a fresh IDENTIFY agreed. This proves on hardware that
          OMOS derives the kernel's password.
       2. **Power cycle:** the console booted from the unsecured drive.
       3. **b:** the drive was still not secured, so A held across the power-on. SET PASSWORD for the master
          (TEAMASSEMBLY), then for the user password at HIGH, were both accepted, leaving 0x0023 for the session. The
          post-power-cycle check was saved at power-cycle count 265.
       4. **Power pull:** the drive came up locked, and the kernel unlocked it and booted the dash from it. No fatal error 6.
       5. **verify:** count 266 against 265, the same drive, enabled and unlocked: Operation B verified, and the check was
          removed.
     - **The drive ends as it started** (secured with this console's key, the kernel unlocking it at each boot), except its
       master password is now TEAMASSEMBLY. No wrong password was sent at any step.

L29. **A drive-recovery feature using the scene's known master passwords (maintainer's note, 2026-12-18; not built yet).**
     To unlock a drive whose derived password is unknown (orphaned from a dead board, or set up elsewhere), OMOS tries a
     short list of public, generic master passwords. The kernel never uses the master level, so none of this is how the
     console boots; it is for working on a drive, in OMOS or in a PC. Pairs with L26 (showing the drive's own password).
     - **The list (all 32 bytes, space-padded), confirmed against consolemods.org/wiki/Xbox:Drive_Locking**
       (oldid 98099, last modified 2026-10-31, CC-BY; the maintainer saved the page as a PDF, as the site blocks automated
       fetches):
       - `Seagate` then 25 spaces = 32 bytes (some stock Seagate drives);
       - `WDCWDCWDCWDCWDCWDCWDCWDCWDCWDCWD`, "32 characters of WDC" (some stock Western Digital drives);
       - `XBOXSCENE` and `TEAMASSEMBLY`, space-padded to 32 (drives set up with XboxHDM, CHIMP, Config Magic, PrometheOS).
     - **HIGH-locked drives only.** The page says the master password unlocks a drive that scene tools locked, which they
       do at HIGH, and that this helps "orphaned drives which were never set to HIGH security mode". At MAXIMUM security
       (where the original Xbox OEM drives ship from the factory), ATA lets the master password run only SECURITY ERASE
       UNIT, which OMOS never sends (L3). So this feature unlocks HIGH drives; a MAXIMUM-locked drive it cannot, and must
       say so rather than appear to try. OMOS's own Operation B sets HIGH (L21), so OMOS-locked drives are covered.
     - **TEAMASSEMBLY is already OMOS's master (L2),** so a drive OMOS locked is already on the list.
     - **Rules kept:** each password is tried at most once (the drive counts wrong tries; the count resets at power-on, so
       the whole list is well under the 5 before the count expires), in the order above, and only UNLOCK and DISABLE are
       sent (no ERASE, no FREEZE, L3). HIGH only. Nothing is logged.
     - **Shown as which one worked, not the bytes,** e.g. "unlocked with the Western Digital master password".

L30. **The libraries were implemented without XKUtils or Config Magic source (recorded 2026-12-21).** The sessions that
     wrote the specifications had the Config Magic archive available (SHA-256
     `47b34c70af76990c859e1fa6806bdcaaff9671090a3c524cfcd414abe2523e0f`, kept outside git, never committed). The
     sessions that implemented the EEPROM and hard disk security libraries worked only from the OMOS specifications
     (OXOS's specifications 02 and 03, [`libraries_plan.md`](libraries_plan.md)), without XKUtils source. No XKUtils or
     Config Magic code is in any branch or tag ([`decisions.md`](decisions.md) 53). The owner's GPL-2.0-or-later
     relicence (decision 54) keeps XKUtils, GPL-2.0-or-later, open as a later source if wanted.
