<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Decisions

Decisions taken while working unattended, with the reason for each. Earlier milestones keep their own lists
([m3_decisions.md](m3_decisions.md)); this file continues from the move to OXOS v0.6.10 final and XODK v0.1.14.

## Moving to OXOS v0.6.10 and XODK v0.1.14 (2026-12-13)

1. **OXOS branch `omos/flashboot-0.6.10-final` is v0.6.10 (aac0ba8) with the nine OMOS commits of `omos/m3-aladdin`
   cherry-picked in order** (no `-x` line, so each keeps its one-sentence message). Three conflicts:
   - `kernel/Makefile`, the `.PHONY` line only: upstream's line kept, `flashboot flashboot_serial` added. Every other
     OMOS part of the Makefile (FLASHBOOT, OMOS_CHIP, FLASHBOOT_ALADDIN, the BOOT_ENTRIES and BOOT_FLAGS additions, the
     `flashboot` targets) merged on its own and was checked by reading the diff against v0.6.10.
   - `tests/unit/test_fatal.cpp`: upstream renamed the tests (`GeneralScreen`, `LinesFit`). Upstream's tests kept as they
     are; OMOS's test of codes 80-89 added under `#if XK_FLASHBOOT`; `LinesFit` checks codes up to 99 only when
     `XK_FLASHBOOT` (BETA2's branch had widened it for every build, a change outside FLASHBOOT that is now gone).
   - `kernel/src/hardware/ide/hard_disk.cpp`: upstream moved the disk start-up into its boot-only `.xkb` section and
     moved `SetIdentifyStringLength` above it. Upstream's layout kept; `DiskCommand` takes the FLASHBOOT time limits as
     parameters whose defaults are the stock 1 s and 5 s.
2. **Stock is unchanged.** `make bios bios_256k SELFTEST=0` at v0.6.10 and on the branch give kernels, 2BL, X-codes,
   reset vector and kernel modules that are byte for byte the same once the PE link timestamps (and the PE checksum
   that follows from them) are masked. The flash images differ only through those stamps, which the compressed kernel
   carries.
3. **Boot bank space.** Release boot banks have 0x6ec0 bytes free (28352, Xenium) and 0x6eb4 (28340, Aladdin 1 MB), down from
   38004 and 38010 on BETA2: v0.6.10's kernel grew by about 9.6 KB compressed. The serial banks have 0x45e2 (17890) and 0x45d5
   (17877). All four are above the 16 KB floor; the serial ones have little margin left.
4. **OXOS unit tests:** 469 tests pass with FLASHBOOT off and 470 with it on (the extra one is OMOS's error code test).
5. **XODK branch `feature/memory-units-0.1.14`** is v0.1.14 (eda0ea1) with the seven commits of `feature/memory-units`
   (cefe86e..fc34066) rebased onto it. The only conflict was the system row of `sdk/README.md`'s API table: v0.1.14's
   row kept, with `memory_units` and its description added. `feature/memory-units` itself is left as it was.
6. **The read check and retry stay in XODK's own memory-unit driver** (`src/console/memory_units`), not in libusbohci. The
   libusbohci mass-storage driver (`src_msc`) is the same in v0.1.13 and v0.1.14, is compiled but never registered (nothing
   calls `usbh_umas_init`), and the memory-unit driver does not use it: it sends its own bulk-only commands through
   `usbh_bulk_xfer`. A fix there would change no memory-unit read. libusbohci's `do_scsi_command` does have the same flaw
   (it ignores the data stage's length and the status block's residue), which could be raised upstream separately;
   the copy in XODK is Apache-2.0 and recorded as unchanged in `THIRD_PARTY.md`, so no change was made there.
7. **A layout found by search is read only.** `FATXVolume::Layout` gains `foundBySearch`, kept with the unit's cached
   layout; `memory_units::WriteSectors` returns the new `AccessResult::READ_ONLY` (6) for such a unit, and
   `memory_units::IsReadOnly` (C: `xodk_memory_unit_is_read_only`) says so. The search itself only ever read. The
   note now reads "FATX layout found by search, read only: ...", and the manager already shows that note on the
   browse screen (wrapped, in the note box), so a screen with that text is the sign that the search was used.
   Tests: host tests updated (the flag, kept by a known layout, unset on the console's layout); the xemu test checks
   that a unit in the console's layout is writable (13/13 pass). The OMOS m3 case `mu_other_layout` expects the new text.
   Superseded by XODK `4855750` (in the pinned `845f1ab`, decision 57): raw writes are the caller's responsibility, `IsReadOnly`
   became `IsLayoutFoundBySearch`, and the note reads "FATX layout found by search: ..." (the m3 case expects that text).
8. **SDK snapshot.** `sdk/xodk_memory_units/xodk` is now the v0.1.14 build; the previous one is kept as
   `sdk/xodk_memory_units/xodk.before-0.1.14`.
9. **XODK 0.1.14 moved a title's ISO** from `build/<title>.iso` to `build/<title>/<title>.iso`, beside the isonator
   launcher. The m2 and m3 suites, `omos_boot_time.py`, `omos_handoff.py` and the README now use
   `manager/build/OMOS/OMOS.iso`. The first m3 run on this branch had packed a stale `manager/build/OMOS.iso` left from
   the 0.1.13 build (it logged the old note text), so it and the m2 run that followed were stopped and set aside in
   `out/stale-iso-runs/`. The stale ISOs were deleted. The m1 test title still builds against `sdk/current`, so
   `omos_m1_test.py` takes either layout.
10. **Results on this branch (all against the BETA2 runs in `out/*-0.6.10-BETA2`):**
    m1 17/17 passed with no reruns; m2 23/23 with one rerun (xemu froze in `write_hdd`); m3 23/23 with no reruns. These
    are the same cases as on BETA2, and all passed there too. The manager packs to 0x426f4 bytes for the Aladdin
    (53% of 0x7e000; BETA2 0x424c7) and 0x426f5 for the Xenium (52% of bank 2). Flash build 0.0.7 boots to the
    manager in xemu on both chips; the Xenium's first hand-off boot froze xemu and the second passed.

## The 1 GB stick formatted by the dashboard (2026-12-13, after 0.0.7)

11. **What the stick holds.** It reports 1,006,632,960 bytes, so the console's layout is a 16-bit table with the top
    folder at sector 256, which is right: the files' clusters are where that layout puts them. The top folder's first 33
    slots (0x840 bytes) hold another file system's bytes (a 16-bit table from 0x1F000 running into the cluster), and the
    console put its three entries after them. The reader took any slot that is no FATX entry as a damaged folder (a
    check added when garbled reads showed up, before the transport checked its reads).
12. **Folders skip slots that hold no FATX entry** instead of failing, and the layout check looks for a live entry in the
    top folder's first 16 KiB instead of only its first slot. A live entry: a FATX name, known attributes, a first
    cluster inside the volume, or none for an empty file (empty files were refused before). `LastNote` says how many
    slots were skipped. A folder with no live entry at all still fails as before (the `mu_damaged` case). The search
    keeps the strict check, so it cannot take leftover bytes for a folder.
13. **Tests:** a host test built like the stick (960 MiB, 33 leftover slots, an empty file) and a new m3 case,
    `mu_leftover`, which lists such a unit and writes from it (m3 24/24). The stick's first 8 MiB, read on the PC, open
    with the console's layout and list its three files; that dump stays outside git.

## After the 0.0.8 hardware test (2026-12-13)

14. **0.0.8 passed on hardware:** both chips boot, list and boot banks, power-cycle back to OMOS and write from all four
    memory units (the dashboard-formatted 1 GB stick shows its "33 folder slots" note, the others no note);
    PrometheOS works on the Aladdin after a reflash. The branches were pushed to the ChrisGPlugs forks.
15. **Retired branches:** OXOS `omos/m3-aladdin` (last d53695e) and XODK `feature/memory-units` (last fc34066), deleted
    locally and on the forks; their work lives on in `omos/flashboot-0.6.10-final` and `feature/memory-units-0.1.14`.
    The xemu fork's `omos/m3-aladdin` stays: it is the xemu the test suites run.
16. **Serial boot banks need 8 KiB free, release ones 16 KiB.** Only the test suites use serial boot banks.
    `omos_pack.py` tells them apart by OXOS's version record in the boot bank (offset 0x6020, text ending in `+s`).
17. **The m1 test title builds against the same XODK as the manager** (`OMOS_XODK_SDK`), so every OMOS title uses
    one SDK; its ISO is now `title/build/OMOS_Test/OMOS_Test.iso`.
18. **Upstream:** the memory-unit work is offered to XODK as kooscode/xodk#9 (base `dev-main`, which is v0.1.14). A fix
    for libusbohci's mass-storage driver (short sector transfers and invalid status blocks fail, and a use after free)
    is ready on branch `msc-check-transfers` of a clone of XboxDev/libusbohci (`../libusbohci`, commit f8de459, and
    `../libusbohci-patches/`), offered as XboxDev/libusbohci#4 (base `xbox`).

## The flash tool (branch omos/flash-tool, 2026-12-13)

19. **One shared library, as a make fragment.** `src/omos.mk` lists the chip drivers, guards, detection, settings, the
    console bus (`src/console`, moved from `manager/`) and the file finder (`src/files`, moved from `manager/`), plus
    the install (`src/install`) for the tool and the host tests only. The manager, the flash tool and the host tests
    include it; the manager compiles the same sources as before (its own files unchanged but for include paths). A
    fragment rather than an archive because XODK's build compiles a title's sources with its own flags.
20. **The guard gets scopes instead of a second guard.** `Chip::SetWriteScope`: `BANKS` (the default, the manager's
    old guard unchanged), `INSTALL` (only `Chip::OwnedRegions()`: Xenium manager 0x100000-0x17FFFF and boot bank
    0x180000-0x1BFFFF; Aladdin manager 0x000000-0x07DFFF and boot bank 0x0C0000-0x0FFFFF) and `SETTINGS` (the two
    settings sectors only). The Xenium's recovery area and EEPROM-backup sector are in no scope. The drivers' erase
    and program paths call the scoped guard as before; the install puts the scope back on every path.
21. **The manifest cannot widen what is written.** The tool refuses a manifest whose owned regions are not exactly the
    chip's own regions from the code, or that overlap a region it lists as never written, or that does not list both
    settings sectors as never written. A host test checks the packer's tables against the drivers' regions.
22. **Sector by sector, by comparison only.** The install reads each erase sector of the owned regions, writes only
    the ones whose bytes differ from the image, and verifies each, then reads every owned region back against the
    manifest's SHA-256. The manager region is written first and the boot bank last, so the bank the console powers on
    from stays whole as long as possible. Nothing is decided from "the bytes are 0xFF".
23. **The OMOS version goes in the manager header's 16 reserved bytes** (offset 48). OXOS's 2BL checks only magic,
    version, header size and packed size, so no OXOS change. Images before 0.0.9 have zeros there: the tool shows
    "version not recorded (0.0.8 or older)" and does not warn of a downgrade from an unknown version.
24. **Detection.** The Xenium by 0xEE = 0x55 and a 2 MB CFI flash; OpenXenium and a genuine Xenium answer the ports
    alike, so the tool says "OpenXenium or genuine" and shows the flash's ID (both supported). The Aladdin by
    0xF70F = 0x11 and the flash ID BF 5B (SST49LF080A); a 2 MB Aladdin is refused whether its CPLD says 0x69 or its
    flash says BF 4C (SST49LF160C). Anything else is refused with what 0xEE and 0xF70F read.
25. **Images are named as hand-off names them** (`omos_xenium_2mb_vX.Y.Z.bin`, `omos_aladdin_1mb_vX.Y.Z.bin`), with
    `.bin.sha256` and `.manifest.json` beside them; the manifest's `chip` key is `xenium` or `aladdin1mb`. The tool
    looks in its own folder (D:), E:\, E:\OMOS, then each memory unit's top folder and \OMOS, and lists images missing
    a companion file too, marked, so the refusal says what is missing instead of the image silently not showing.
26. **Questions default to no.** Each confirmation is a menu whose first, selected item is the safe answer (cancel,
    keep the settings); B is the same. A settings reset needs two yeses and happens only when the settings on the chip
    are a different format from the image's.
27. **Finishing: select the boot bank, offer a warm reset first.** Both chips keep a bank written to their register
    over a reset; a power cycle falls back to the chip's power-on choice (the Xenium's recovery switch, the Aladdin's
    pads), so the warm reset is the sure one and comes first. Power cycle and back-to-dashboard are offered too.
28. **The memory-unit "write" quick fix is a test, not a write path.** Neither XODK's memory units (`memory_units.hpp`:
    "this API does not write files") nor OMOS write files to a unit; OMOS only reads images from them. The reader
    already skips leftover slots, skips deleted entries (0xE5) and stops at end-of-folder (0x00, 0xFF); an XODK host
    test (`CheckFolderMarkers`, commit b75e6e4 on `feature/memory-units-0.1.14`) now pins all three. A real write
    path is a question for the user.
29. **xemu hooks for the tests** (xemu fork, `omos/m3-aladdin`): `fail-sector` (an erase there leaves the sector as it
    was) and `save-path` (the whole flash saved after writes), on both devices. `omos_media.py read` reads a file
    back off a test disk, so the tests check the tool's log file itself.
30. **"Under OMOS" is tested with the tool as OMOS's flash title.** OMOS's FLASHBOOT kernel runs only the title in
    flash and reads nothing from C:\OXOS, so no dashboard can start the tool there; packing the tool as the flash title
    runs it on exactly that kernel (its D: is the RAM disc, so its log goes to E:\).
31. **A stale-object trap, fixed in OMOS's Makefiles.** XODK's `xodk.mk` reads `.d` files only under
    `build/bin/objects`, but a source named `../src/x.cpp` builds into `build/bin/src`, so header changes never rebuilt
    the shared library's objects. The first xemu run of the update showed it: the new manager linked drivers compiled
    against the old `Chip` class (another vtable) and crashed after the restart. The manager and tool Makefiles now
    make those objects depend on every OMOS header. The trap only springs when a header changes without its source
    (0.0.8 passed on hardware, so its build was whole); the XODK side is a question for the user (an upstream fix).

## After the flash tool's first hardware run (2026-12-13)

32. **0.0.9 and the flash tool passed on hardware:** an OpenXenium and a 1 MB Aladdin in a 1.6, all good.
33. **The user's answers:** memory-unit writes wait for backup features (useful to the manager too), not needed now.
    Overwriting PrometheOS or XeniumOS anywhere on either chip is fine. Telling a genuine Xenium from an OpenXenium
    needs a diagnostic run on the user's genuine Xenium. The XODK build's missing header dependencies for sources
    outside the title's folder are reported upstream as kooscode/xodk#10. The branches were pushed
    (omos `omos/flash-tool`, XODK `feature/memory-units-0.1.14`, xemu fork `omos/m3-aladdin`).

## The common Xenium driver (OMOS's Xenium spec v0.1, work package 4, 2026-12-19)

34. **Every Xenium port access is a checked transaction.** The OpenXenium-style boards drop the first 0xEE/0xEF access
    after a flash read at an address ending 0-D (spec 2.3). The driver primes with a read at window 0x10002, reads each
    register three times (the second and third must agree), selects a bank only from the one it read, reads the bank
    back, and puts the starting bank back after every operation, checking a 32-byte fingerprint. A failure it cannot
    undo stops the driver (FAULTED): no further flash access, no automatic restart, and never bank 0 as a fallback.
    The OXOS FLASHBOOT 2BL does the same for its two switches (new error screen 87, "Xenium Bank Not Taken"); the
    Aladdin build of that 2BL is unchanged, byte for byte.
35. **The 2 MiB flash's map is fixed, not read.** 01 C4 is the top-boot part: 31 sectors of 64 KiB, then 32, 8, 8 and
    16 KiB. CFI is checked against that map (descriptors in either order, the boot flag 00 or 03 accepted); a
    contradiction refuses every write. 0.0.9 used a bottom-boot map, which put 0x1F8000 in a 64 KiB sector: its
    settings save on the genuine Xenium was refused (PROTECTED), so it changed nothing, and no settings save has
    succeeded on hardware yet.
36. **Writes are gated by policy and by the flash's own protection status.** 0x1C0000-0x1FFFFF is never written but
    for the two settings sectors in test builds (the measured genuine chip protects 0x1C0000 and 0x1D0000; the rest of
    that area holds the recovery BIOS and data the owner may want). The settings sectors 0x1F8000/0x1FA000 are refused
    in release builds (NOT QUALIFIED: the manager keeps changed settings until the next restart) until a hardware
    write test qualifies them; `make OMOS_SETTINGS_WRITES=1` builds the xemu suites' manager and flash tool with them
    enabled, into `build/settings_writes/`. Before any erase or program the sector's protection status is read
    (autoselect, +4); anything but 00 refuses the write.
37. **The diagnostic is read-only.** `apps/diag/` reports the ports, the bank selection of banks 1-10, the ID, the CFI
    table, every sector's protection status and which board OMOS takes the chip for. Its earlier write test (on
    `omos/genuine-settings`) would have written into 0x1C0000-0x1FFFFF and is not carried over; probing writes there
    is a hardware experiment for the owner to agree to, run by run.
38. **The TSOP boot stays, as an explicit handoff.** `HandoffToTsop()` writes bank 0 once and accepts a stable readback
    of 0x80 or 0xFF (the board may stop answering once the console's flash is live). It is flagged unqualified on
    hardware.

## The Xenium's settings envelope (settings addendum v0.2, format accepted 2026-12-19)

39. **Two 16 KiB slots, one envelope each.** The addendum qualified 0x1F8000-0x1FFFFF on a genuine Xenium ICE and an
    OpenXenium: slot A is the two 8 KiB sectors 0x1F8000 and 0x1FA000 (always erased one at a time), slot B the 16 KiB
    sector 0x1FC000. Each holds a 16 KiB envelope around the unchanged 512-byte `OMST` record: header with magic `OMSE`,
    generation, payload and EEPROM CRCs, a header CRC, FF padding, and a commit byte at the slot's last byte, programmed
    last. Format: `docs/settings_format.md`. Release builds still refuse settings writes (addendum section 7).
40. **Loads never write; ties go to A; no migration.** The newer generation wins, compared modulo 2^32; equal
    generations take A and the next save goes to B. Records in OMOS's earlier test-only format (a bare `OMST` at
    0x1F8000 or 0x1FA000) are not migrated: no settings save had succeeded on hardware.
41. **Another firmware's data is replaced only with the owner's yes.** A slot that is neither erased nor OMOS's holds
    another firmware's data (perhaps its settings and an EEPROM backup): OMOS never reads it out or imports it. A save
    stops with `FOREIGN_DATA`; the manager asks before replacing it, and the flash tool asks before installing (cancel
    is the default) and then writes A first, erasing B only after A verifies. A copy's flag bit 1 (an addition to the
    accepted draft) records that the other slot is OMOS's, so that half-erased leftovers of OMOS's own interrupted
    write are not mistaken for another firmware's data.
42. **Power cuts are tested at every write cycle on the host and at chosen cycles in xemu.** The host tests cut the
    power at every flash write cycle of a save, in both directions, with the cut write lost or torn (half an erase, half
    a byte's bits). xemu's modchip-xenium gained `cut-after-writes`, `cut-tear` and `report-writes`;
    `tools/omos_cut_test.py` cuts a manager's save at its first cycles, through its programs and at its commit byte,
    then cold-starts the flash as it was left.
43. **The Aladdin keeps its record format.** Its 4 KiB settings sectors cannot hold a 16 KiB envelope; a smaller
    envelope is a later step. EEPROM backup flows wait for the libraries branch.

## The xemu fork's branches (2026-12-19)

44. **One xemu branch: `omos/dev`.** The fork's OMOS branches were one straight line (each contained the one before), so
    they became `omos/dev` at 8eaaf0b7a0, the xemu every suite above ran on. The old tips are tagged
    `omos-milestone/no-bootrom-overlay` (9a697a0995), `omos-milestone/m3-aladdin` (020736a191) and
    `omos-milestone/xenium-profiles` (8eaaf0b7a0), and those branches are deleted; the entries above that name them are
    history. `omos/ata-security` (ca0bc22812, the ATA security model the libraries' tests use) stayed until `omos/libraries`
    was merged (`milestone/eeprom-hdd`) with its hard disk suite passing on `omos/dev`'s build; it is now tagged
    `omos-milestone/ata-security` and deleted too. New xemu work goes on a feature branch from `omos/dev`, merged back
    with `--no-ff`; upstream's `xenium` branch is merged in, not rebased onto, since tags point into `omos/dev`.

## Settings on hardware (0.0.14 settings-writes test, 2026-12-20)

45. **The envelope works on both Xenium kinds.** The owner flashed `omos_xenium_2mb_v0.0.14_st.bin` (the settings-writes
    test build) on a genuine Xenium and an OpenXenium. On both, saves switched between slots A and B, and the settings
    survived a cold boot. Installing over XeniumOS, the flash tool asked before replacing the other firmware's settings
    data. Not yet reported from hardware: the cancel answer to that question, a long run of saves, a power cut during a
    save, and the guard check. Release builds keep settings writes off until
    the rest of addendum section 7 is met: the EEPROM backup and removal flows with their fault tests (the libraries
    are now in dev), and an approved rollback workflow.

## The manager's layout (2026-12-20)

46. **The manager is built with XODK's widgets, laid out after OXOS's Boot Manager** (owner's answer to the EEPROM backup
    design's first question). An information panel on the left shows the chip (kind, flash, bank register, recovery
    switch), the settings (the copy in use, saving on or off, auto-boot) and the console (memory, temperatures, AV pack,
    video, region, the hard disk's free space; no serial, no key). Tabs on the right: BANKS, SETTINGS, EEPROM, HARD DISK,
    ABOUT, with LT and RT. The copy of XODK Dash's canvas and pad code is gone: the screen is `xodk::ui` and the buttons
    are `xodk::input::gamepad`. OXOS is GPL-2.0, so OMOS takes its look, never its code (libraries decision L10).
    - **The tools moved from LT/RT to START,** which the tabs freed (the About box is now a tab).
    - **The console report is two tabs** (it was the About box's X). It is read when one of them is first shown, and
      dropped when BANKS is shown again; Y reads it again.
    - Nothing the manager writes changed. The flash tool and `omos_diag` take the same layout once the owner has
      approved the manager's.
47. **The flash tool and the diagnostic take the manager's layout, in their own colours** (owner, 2026-12-20: XODK's
    plain theme, not the manager's green). `src/layout`'s `ToolScreen` gives them the tool's name at the top, the
    information panel (their own blocks, then the console's facts from `src/facts`, shared with the manager), tabs and
    hints, with the methods of XODK's `ui::Screen` they used, so their flow and their questions are unchanged.
    - **Flash tool:** INSTALL (its steps; the image list and every question as before), CHIP (the chip, OMOS on it, what
      each settings slot holds) and ABOUT (what it writes and never writes). Its lists stand at the foot of INSTALL, and
      LT and RT look at the other tabs while one is up.
    - **Diagnostic:** its report goes to BOARD, BANKS, FLASH and OMOS tabs (the log is unchanged). It ends on its tabs,
      A returning to the dashboard, instead of a REPORT DONE box.
    - **Fix (found by m2's disk_hung, 2026-12-20):** the manager read C: and E:'s free space before READY, so a hung hard
      disk stopped it at start-up. It now reads them when the EEPROM or HDD tab is first shown (the report reads the disk
      there too); until then the panel shows no drive bars. The flash tool and the diagnostic start from a dashboard that
      read the disk already, and still read them at once.

## The EEPROM backup in the settings envelope (2026-12-20)

48. **The envelope stores, carries and removes the EEPROM backup** (OMOS EEPROM backup design v2, section 10 step 2;
    owner's answers of 2026-12-20). `src/settings` only; no title offers it yet (step 3: the manager's EEPROM tab and the
    flash tool's questions). No format change: flag bit 0, the CRC at 0x14 and the 256 bytes at 0x3E00, as reserved.
    - **Every save carries the newest copy's backup forward byte for byte**; before this, a save after a backup would have
      dropped it. A settings reset keeps it (answer 5).
    - **`StoreBackup`** is one ordinary save of the current settings with the image; the same image again writes nothing;
      a different one needs the owner's second yes (`BACKUP_DIFFERS` otherwise).
    - **`RemoveBackup`** is the design's three steps (a copy without it, the other slot erased, both checked) and, run
      again, finishes an interrupted removal. The old slot stays erased (answer 3).
    - **`Load` reports a conflict** (same generation, different backups) and **a leftover** (the copy taken has none, but
      a slot of OMOS's still has bytes in its backup area: a removal or a store cut short). A leftover is never taken back.
      With a conflict every save and store refuses (`BACKUP_CONFLICT`) until a removal: none is picked silently. So a
      flash tool settings reset also refuses on such a chip until section 4's questions come with step 3.
    - **Divergence from the design, flagged:** the settings layer treats the image as opaque bytes and refuses only a
      blank or all-zero one. The design's "two agreeing reads and `Validate().Usable()`" is the caller's check
      (`src/eeprom`), so `src/settings` stays free of the libraries and the flash tool needs them only for step 3.
    - **Host tests** (synthetic images only): the rules above, and a power cut at every flash write cycle, lost and torn,
      of a store, a whole removal and a save carrying a backup, from either slot active. After power-on: the old state or
      the new, never a partial or different backup; a leftover reported or the image's bytes nowhere in the slots; a
      removal run again always clears the chip; nothing outside the slots written; no bytes in the reset's log lines.
    - **Needs hardware later** (each run agreed): store, cold boot, remove, and a cut removal finished, on the research
      chips; nothing here was run on a console.
49. **The manager's EEPROM tab and the flash tool's questions use the backup** (design v2, section 10 step 3).
    - **Manager:** the EEPROM tab's page starts with the backup's state (none; stored, verified or not usable; matches this
      console, user settings differ, or another console or the key differs; removal not finished; two conflicting). X opens
      the actions that apply: back up into the modchip (the library's two agreeing reads and `Validate().Usable()`, then
      `StoreBackup`; a different stored backup asks a second time), restore to this console (only a usable backup over a
      usable EEPROM; the library's `Restore`, which first saves the console's EEPROM to `E:\OMOS\EEPROM`; the factory or
      encrypted section differing is asked in the red warning dialog), remove, finish a removal, remove both (a conflict),
      and save a copy to the hard disk (the library's `SaveBackup`, new; owner's 3.5 and section 7: the hard disk backups).
      The panel's SETTINGS block names the state. Log lines give states and results, never bytes.
    - **Flash tool:** before its final question, a backup in OMOS's settings is asked about, CANCEL first: KEEP (the
      install leaves the slots alone), REMOVE (after the write, `RemoveBackup`); not usable: ERASE; a conflict: REMOVE BOTH;
      leftovers: FINISH THE REMOVAL or LEAVE IT. The CHIP tab names the state. It now links `src/eeprom`'s checks.
    - **Interpretation, flagged:** the design's "default answer NO" is kept as XODK's dialogs give it: nothing is done
      without A on a button named for the action (STORE, RESTORE, REMOVE...); B, BACK and the flash tool's first list item
      are no. The manager's dialogs have no preselected answer to default to.
    - **Release builds (settings saving off) offer no EEPROM action at all,** the copy to the hard disk included: the
      manager's EEPROM report stays read only there (libraries decision L1) until the addendum's release gate passes.
    - **Not in this step:** an xemu power cut during a removal (the host tests cut every write cycle; `omos_cut_test.py`
      could take a removal later), restoring over a blank or damaged EEPROM (L17), and anything on hardware.

## Settings saving in every build (2026-12-20)

50. **Every build saves the Xenium's settings and offers the EEPROM backup actions** (owner, 2026-12-20: "we are not at
    release stage at all so every build is technically a test build"). This sets aside, for now, the settings addendum's
    section 7 gate that kept release builds from settings writes until the EEPROM flows, fault tests and an approved
    rollback workflow were done (decisions 36, 39, 45 and 49 describe the old state).
    - `OMOS_SETTINGS_WRITES` defaults to 1 (`src/omos.mk`, `OMOS_XENIUM_SETTINGS_WRITES` in `xenium.hpp`);
      `OMOS_SETTINGS_WRITES=0` still builds a manager and flash tool that refuse the slots (`NOT_QUALIFIED`) and offer no
      EEPROM action, into `build/settings_writes_off/`. The suites now run the usual build from `build/`;
      `omos_handoff.py` lost `--settings-writes` and the `_st` names (a number used by an `_st` build stays taken).
    - The guard is unchanged: in 0x1C0000-0x1FFFFF only the two settings slots, one at a time; 0x1C0000-0x1F7FFF never
      written. The driver test title switches settings writes off for its policy check, so it never erases the slots.
    - **Rollback (owner):** losing settings when going back to an earlier build is accepted, so no build has to protect a
      later build's settings. The rollback workflow is a short note for the owner, not a gate.
    - **Still to be confirmed on hardware**, now as checks, not gates: the cancel answer, a long run of saves, a power
      cut during a save and the guard check (decision 45), and the backup runs (decision 48). The restore over a damaged
      EEPROM is not tested in xemu or on a console.
    - Divergence from the addendum, flagged: section 7 asked for these gates before production settings writes; the
      owner set them aside because nothing is released.

## The base for relicensing (2026-12-21)

51. **dev (e87bdd8) is the single base for relicensing;** `omos/licensing` starts there. On 2026-12-21 dev equalled
    origin/dev, built, and passed the host tests and every xemu suite on the three Xenium models and the Aladdin (the
    openxenium-legacy flash tool's update and write_fail fail as before: they start from the unprimed 0.0.7 image).
    Every branch was merged into dev. **Owner's cleanup, 2026-12-21:**
    - `omos/libraries` deleted, locally and on origin (merged through PR #1 as a029e85).
    - Tags deleted, locally and on origin where pushed: `milestone/libraries` and `backup/libraries-2026-12-19` (the
      libraries before their rebase, superseded by `milestone/eeprom-hdd`), `backup/dev-2026-12-19` (dev before its
      rebuild), `backup/dev-pre-merge`, `backup/libraries-pre-rebase` and `backup/libraries-pre-rebase2`. None but
      `backup/dev-pre-merge` was in dev's history.
    - `archive/genuine-settings` (the abandoned line that moved the settings to 0x160000) is kept on the owner's
      machine only and deleted from origin.
    - Kept on origin: `v0.0.9` and every other `milestone/*` tag; all are in dev's history.
    - Still open: whether to publish by pushing main, dev and the kept tags into a new repository (GitHub keeps
      commits no ref names reachable by hash, PR #1's included) or by making this one public.

## Repository hygiene before going public (2026-12-21)

52. **What may never enter the repository, and how that is enforced** ([`docs/repo_hygiene.md`](repo_hygiene.md)):
    dumps, images, private archives, recovery work, local research and run evidence are ignored by `.gitignore` and
    refused by `tools/hooks/pre-commit` (installed with `git config core.hooksPath tools/hooks`), which also refuses
    files over 1 MiB and files whose SHA-256 is on a private deny-list kept outside the repository
    (`OMOS_HYGIENE_DENYLIST`). `docs/research/` stays private except three provenance documents (`PROVENANCE.md`,
    `XENIUM_OPENXENIUM_PROVENANCE.md`, `EEPROM_HDD_LIBRARIES_PROVENANCE.md`). The allow-list holds only OMOS's own
    flash images under `releases/`. Widened by decision 60: the published specifications in `docs/research/specs/`.
    - **History scan, 2026-12-21** (every branch and tag, 122 commits, 537 blobs; no deny-list was given): no binary
      but the manager's two logo PNGs, no blob over 512 KiB, no 256-byte or EEPROM-sized blob, no log or text file
      with a serial-like number, and nothing ever committed under `docs/research/`, `xenium research/` or `xenium_*/`.
      `HDKey` is only the kernel's `XboxHDKey`, read at run time, never written out. The long byte arrays are the
      RFC 2202 vectors, the simulated chips' CFI tables and the debug font, and one 16-byte `KEY` in
      `tests/host/test_hdd.cpp`, synthetic (owner, 2026-12-21).
    - **The generic hard disk master password stays** (owner, 2026-12-21: it is public knowledge). It is written out
      in `docs/libraries_decisions.md`, `docs/libraries_plan.md`, `tests/host/test_hdd.cpp`, `tests/titles/hddhw/`
      and `tools/omos_hdd_test.py` (23 blobs across the history), and the library holds it as a character array
      (`MasterPassword()` in `src/hdd_security/hdd_security.cpp`) for Operation B. No history rewrite is needed for
      it. OMOS still never logs or shows it at run time (decision L2).
      Narrowed by decision 57: the tests no longer spell it out; it stays in the two libraries documents and the library.
    - **OMOS flash images will be committed under `releases/`** (owner, 2026-12-21): the allow-list keeps
      `releases/omos_xenium_2mb_v*.bin` and `releases/omos_aladdin_1mb_v*.bin`.

## The licence inventory (2026-12-21)

53. **Every tracked file's origin and licence is recorded** in [`docs/licensing/inventory.md`](licensing/inventory.md)
    and `inventory.csv`, the base for the relicence. All 122 files were written for OMOS under MIT, and every commit
    is the owner's (Claude Code under the owner's account), so no outside author's agreement is needed and nothing
    blocks a relicence. No OXOS FLASHBOOT file, XODK copy, libfatx, XKUtils or Config Magic code is in the
    repository. Left to the owner: the target licence; `src/install/install.cpp`'s 8-line `Format()`, the same as
    XODK's (MIT); `tests/host/sha1.hpp`'s FIPS 180-4 round loop, which shares the standard's structure with OXOS's
    GPL-2.0 SHA-1; a GPL-2.0 notice and source pointer beside released flash images (they hold OXOS's boot bank);
    `README.md`'s stale XODK Dash credit; and whether the research checkpoints' `pc-assembly-disassembly.txt` is of
    OMOS's own diagnostic. The recovery proofs of concept (now in `xenium_tests/`) stay untracked; their sources
    need licence headers, and `sha256.c` an origin, before a recovery release.

## The licence: GPL-2.0-or-later (2026-12-21)

54. **OMOS is relicensed from MIT to GPL-2.0-or-later before its first public release** (owner, 2026-12-21).
    - **Why:** OMOS builds on and ships with GPL code: OXOS, whose `FLASHBOOT=1` boot bank is in every flash image, is
      GPL-2.0; the candidates for the hard disk and FATX work, libfatx and XKUtils, are GPL-2.0-or-later; and
      "or later" leaves room for GPLv3 code such as R3DUX.
    - **No earlier MIT release to honour:** nothing has been distributed beyond the owner's own PC and Xbox, and every
      commit is the owner's (decision 53), so the owner can relicense alone.
    - **What changed** (comments and documents only): `LICENSE` is the verbatim GPL-2.0 text from gnu.org; every OMOS
      file's `SPDX-License-Identifier` is `GPL-2.0-or-later`, with its `SPDX-FileCopyrightText: 2026 OMOS contributors`
      kept, and files that lacked the lines got them; the README's licence tables and a new licence section say so;
      [`THIRD_PARTY_NOTICES.md`](../THIRD_PARTY_NOTICES.md) lists third-party code (XODK's 8-line `Format()` in
      `src/install/install.cpp`, MIT, credited where it stands) and what built images contain (OXOS, GPL-2.0; XODK and
      its libraries); the pre-commit hook warns when a new source file has no SPDX line.
    - **Left as they are:** the generated `omos_splash.svg` and `omos_logo.svg`, and the SPDX text that
      `make_omos_splash.py` and `omos_handoff.py` write into their output, still say MIT, and the manager's and flash
      tool's About screens still say "OMOS IS MIT LICENSED.": changing any of them changes code or generated output,
      not comments, so it waits for the owner. Earlier decisions and briefs that say "OMOS is MIT" (libraries
      decision L10, `docs/libraries_brief.md`) are left as the record of that time.
    - The OXOS fork (`omos/flashboot`) is a separate repository under GPL-2.0 and does not change.
    - **Follow-up, same day (the owner's answers):** the About screens now say "OMOS IS LICENSED GPL-2.0-OR-LATER."
      (6e3fbc6); `make_omos_splash.py` and `omos_handoff.py` write GPL-2.0-or-later, and the regenerated SVGs differ only
      in their licence comments (0cd7b03); L10 and `docs/libraries_brief.md` keep their text with a "Superseded" line
      under each; the owner confirmed that `pc-assembly-disassembly.txt` and `verified-diagnostic.bin` in the ignored
      research checkpoints are from OMOS's own diagnostic build (inventory); OMOS will be published as a new repository.

## The provenance documents (2026-12-21)

55. **The research provenance is public in `docs/research/`, the only tracked files there.** (Widened by decision 60:
    the specifications in `docs/research/specs/` are public too.)
    - **Why:** OMOS should say where its ideas and facts came from and thank the people behind them before it is
      published; the relicence (decision 54) and the libraries' specification/implementation separation (L30)
      are what the documents point to.
    - **What:** the owner's finished documents are copied in under final names, their content unchanged apart from
      the two SPDX comment lines at the top and the two filled placeholders (decision 54, L30):
      [`XENIUM_OPENXENIUM_PROVENANCE.md`](research/XENIUM_OPENXENIUM_PROVENANCE.md) (version 0.2) and
      [`EEPROM_HDD_LIBRARIES_PROVENANCE.md`](research/EEPROM_HDD_LIBRARIES_PROVENANCE.md) (Draft 1.2).
      Follow-up, same day: the repository copies are now the masters (the local drafts are history); the libraries
      document (1.3) credits OXOS for `XboxHDKey` and `XcHMAC`, which OMOS declares itself, and the Xenium document
      (0.3) drops the "confirm accessibility" note for the public XODK repository. The drafts
      and every other research file stay in the ignored `xenium research/`. A short index,
      [`PROVENANCE.md`](research/PROVENANCE.md), covers what they don't: the OXOS FLASHBOOT fork (upstream v0.6.10,
      `b27a198`), the Aladdin-Lattice CPLD, Modxo (planned), the flash tool's keep-user-data method (PrometheOS
      Tools), libfatx (candidate), XBlast's RAM tests (planned) and Cromwell (candidate).
      `THIRD_PARTY_NOTICES.md` sections 2 and 3 point into them line by line, and the README gains an
      Acknowledgements section combining both documents' suggested paragraphs.
    - **Choices made here:** the README names Team Assembly's master-password convention without the password
      itself; libfatx is linked at its current home, `XboxDev/fatx` (the old `mborgerson/fatx` redirects there);
      PrometheOS Tools has no repository of its own, so the index links PrometheOS-Firmware; the Xenium document's
      section 6 still lists the private research specifications, which a later step publishes.

## Going public: a clean start (2026-12-21)

56. **The public repository starts with one commit; the full history stays private** (owner's choice).
    - **What:** the public `ChrisGPlugs/omos` is a new repository whose only commit holds the relicensed tree (`dev`
      after `omos/licensing` is merged), with `main` and `dev` both on it and no tags. This repository, with every
      branch, tag and commit, is renamed `omos-archive` and stays private. Steps:
      [`docs/licensing/publish_plan.md`](licensing/publish_plan.md); gate:
      [`docs/licensing/public_release_checklist.md`](licensing/public_release_checklist.md).
    - **Why:** the history holds the MIT-licensed snapshots before decision 54 and working material that never needs
      to be public; one commit makes what is published exactly the tree that was checked.
    - **The MIT snapshots:** OMOS was never distributed under MIT (decision 54): nothing went beyond the owner's own
      PC and Xbox, and no repository was public. Those snapshots stay in the private archive and are
      not published.
    - **The scan:** the full-history scan of old refs (decision 52) is not repeated; the single published tree was
      scanned instead (the checklist, item 4).

57. **Pre-public gate answers** (owner, 2026-12-21).
    - **The master password stays out of the tests (decision 52 is not widened):** the host test compares against
      the library's `MasterPassword()`; `tools/omos_hdd_test.py` reads it from `src/hdd_security/hdd_security.cpp` at
      run time, keeps the emulated drive's state outside `out/`, and writes `<master>` for it in everything it puts in
      `out/`. `tests/titles/hddhw/` names it "Team Assembly master password (see src/hdd_security/...)", and the
      libraries provenance (1.4) "Team Assembly's ATA master-password convention". It is written out only in
      `docs/libraries_decisions.md` and `docs/libraries_plan.md`, and held as a character array in the library.
    - **The memory-units XODK is pinned:** ChrisGPlugs/xodk `845f1ab` (branch `feature/memory-units-0.1.14`, public),
      built clean into `sdk/xodk_memory_units/xodk`; named in the README's build section and `THIRD_PARTY_NOTICES.md`.
    - **Test start images are not published:** the flash suites need 0.0.7 images that are not in the repository, and
      flash_legacy `update`/`write_fail` fail because that image predates the 0.0.12 bank-selection fix. Known issue,
      fixed in the test audit by building start images from the current tree; the three one-off freezes of the gate
      run are investigated there too ([`docs/testing.md`](testing.md)).
    - **The first public version is 0.1.0** (tag `v0.1.0`): the source goes public first; binaries are released only
      after the owner flash-tests the 0.1.0 image on a Xenium and the Aladdin. The release notes name OXOS `b27a198`
      on the public fork as the kernel's corresponding source ([`publish_plan.md`](licensing/publish_plan.md)).

58. **0.1.0 offers 256 KiB banks only; 512 KiB and 1 MiB banks come in a future milestone** (owner, 2026-12-22). *Superseded by decision 68.*
    - **What:** from the console, every user bank is 256 KiB (the default layout) and BIOS images must be 256 KiB. The
      manager reads the settings' layout but never changes it, the browser refuses other sizes, and the flash tool
      writes only the manager and the boot bank. The Xenium's 512 KiB and 1 MiB layouts work in the driver and the
      manager, but only an image packed on the PC (`omos_pack.py --layout`) has one, and they are tested in xemu only.
    - **Why:** the m2 suite boots 512 KiB and 1 MiB banks from layouts the test writes, which made the sizes look
      available; on real hardware they are not. Choosing a layout on the console is planned for a future milestone.
    - **Where it is said:** the README (Milestone 2, "Bank sizes in 0.1.0"), [`docs/testing.md`](testing.md), and the
      release notes' limitations ([`publish_plan.md`](licensing/publish_plan.md), section 6).

59. **The tests are laid out by feature, in four tiers; nothing is lost, and the untested hardware bugs got tests** (owner, 2026-12-22;
    the audit: [`testing_audit.md`](testing_audit.md); how to run them: [`testing.md`](testing.md)).
    - **What:** the xemu suites moved from `tools/omos_*_test.py` (one per milestone) to `tools/tests/xemu/test_<feature>.py`, sharing
      `tools/tests/xemu/harness.py`; each case runs on the board profiles it applies to (`xemu`, `genuine-ice`, `openxenium-legacy`,
      `aladdin1mb`). The tiers are `make test-fast` (every commit, under a minute), `make test-standard` (every merge to `dev`, about
      46 minutes), `make test-full` (each release, about 1 h 50 min) and the hardware checklist (`make test-hardware` prints it). The
      host tests split `test_main.cpp` by feature, and `make -C tests/host fast` samples the power cuts (first and last 32 writes,
      every 17th between).
    - **Why:** the milestone suites repeated each other (m2 reran the host tests and the m1 suite, m3 the host tests: about 26 minutes
      of repeats in the standard set), ran some profiles on one feature and not another, and two cases failed on the legacy profile
      because they started from a stored 0.0.7 image a fresh clone did not have.
    - **Owner's answers (audit section 9):** boot time is a full-tier check with a generous limit (median cold boot 5 s, READY 25 s),
      still runnable as a benchmark (`--bench`); every start image is built from the current code, the packer stamping a lower version
      (0.0.8, 0.0.6) for the update and downgrade cases, and no binary is stored, which also clears flash_legacy's `update` and
      `write_fail`; the 512 KiB and 1 MiB layout cases stay on the xemu profile until the bank-size milestone; about 46 minutes a
      merge is fine; builds are reproducible (below).
    - **The two untested hardware bugs got tests, both PROTECTED, both fast tier:** FATX names over 42 characters (0.0.13):
      `tests/host/check_fatx_names.py`; memory-unit short reads (0.0.4): `tests/host/test_memory_units.cpp`, XODK's memory-unit reader on
      a fake unit that returns fewer bytes than asked (honestly, silently, with only the residue, or always from one sector).
    - **Reproducible builds:** XODK stamps `SOURCE_DATE_EPOCH` instead of the clock (lld-link `-timestamp:`, cxbe, isonator, and
      `make iso` over extract-xiso's volume time) on ChrisGPlugs/xodk `reproducible-builds` (`12a1266` and `fab2b67`, on `845f1ab`),
      proposed upstream; OMOS pins `fab2b67` until an XODK release has it, then the release.
      `src/omos.mk` sets `SOURCE_DATE_EPOCH` to the last commit's time; `test_reproducible.py` (full tier) builds twice and compares.
    - **Where every test went** (no case was dropped; the PROTECTED list in [`testing.md`](testing.md) names the new places):
      - `tests/host/test_main.cpp`: the Xenium cases to `test_xenium.cpp`, the settings cases to `test_settings.cpp`, the Aladdin cases
        to the new `test_aladdin.cpp`, the install cases to the new `test_install.cpp`; `--decode` and `--regions` stay in `test_main.cpp`.
      - `omos_m1_test.py` (removed, with `tests/titles/m1_test`): `good` and `cold_boots` to `test_boot` cold_boots (the manager instead
        of the LED test title: the same 2BL bank writes 2 then 1, N cold boots); `corrupt`, `bad_header`, `empty` to `test_boot`
        bad_manager, bad_header, no_manager (now on both chips); `baseline` to `test_harness` baseline.
      - `omos_m2_test.py` (removed): `host` and `m1` (reruns) dropped as repeats; `list`, `copy_verify`, `erase`, `guard`, `size` to
        `test_manager` (size is its summary line); `boot_256`, `boot_512`, `boot_1m`, `boot_tsop`, `restart`, `autoboot`,
        `autoboot_held`, `disk_blank`, `disk_slow`, `disk_hung`, `disk_control` to `test_boot`; `bad_settings`, `newer_damaged`,
        `rename_default` to `test_settings`; `write_hdd`, `write_mu` to `test_media`.
      - `omos_m3_test.py` (removed): `host` dropped as a repeat; `boot_user`, `restart`, `boot_tsop`, `autoboot`, `no_manager`,
        `bad_manager` to `test_boot` (the same names but `boot_user`); `xenium_on_aladdin`, `aladdin_on_xenium` to `test_boot`
        wrong_kernel; `list`, `about`, `verify`, `copy_hidden`, `erase`, `guard`, `wp_refused` to `test_manager`; `settings_reset`,
        `bad_settings` to `test_settings`; `write_hdd`, `write_mu`, `mu_other_layout`, `mu_leftover`, `mu_damaged` to `test_media`.
      - `omos_genuine_test.py` (removed): `settings`, `save_refused`, `foreign` to `test_settings`; `erase_refused` to `test_manager`;
        `diag_genuine`, `diag_open` to `test_diag` report (genuine-ice, openxenium-legacy).
      - Renamed, cases unchanged: `omos_flash_test.py` → `test_flash_tool.py` (and `OMOS_XENIUM_PROFILE=genuine-ice` /
        `openxenium-legacy` runs → its profiles); `omos_cut_test.py` → `test_power_cut.py`; `omos_eeprom_test.py` →
        `test_eeprom_backup.py`; `omos_hdd_test.py` → `test_hdd_security.py`; `omos_driver_test.py` → `test_xenium_driver.py`;
        `omos_freeze_test.py` → `test_harness.py` (guest_hang, xemu_freeze); `omos_boot_time.py` → `test_boot_time.py`.
      - Run by hand until now, now in the standard tier: `tests/titles/libprobe` (`test_kernel_contract.py`) and
        `tests/titles/eepromtest` (`test_eeprom_backup.py` library).
      - The helpers `omos_xemu.py`, `omos_pad.py`, `omos_media.py` and `omos_test_images.py` became sections of `harness.py`
        (`harness.py xemu|media|images`).
      - `tests/titles/eepromhw` and `hddhw` moved to `tests/hardware/` (run by hand only, hardware checklist items 7 and 8).

## Publishing the research specifications (2026-12-22)

60. **The final Xenium research specifications are public in `docs/research/specs/` under CC BY 4.0; the research
    record stays private** (owner, 2026-12-22: final conclusions and implementation specifications only; no
    checkpoints, logs, session briefs or agent handoffs).
    - **Published, renamed without version numbers (each keeps its version inside):** the implementation
      specification v0.1 (`implementation_specification.md`), the recovery command-access addendum v0.1
      (`recovery_command_access.md`; from the newest copy of v0.1, the one in checkpoint v0.17, which adds the operator's
      confirmation that the chip was unplugged to change the switch), the Black ICE flash write and recovery-sector
      write addenda v0.1, the settings-sector addendum v0.3, the settings rollback note (draft v2), the recovery
      firmware and payload specification v0.4, the recovery installation policy v0.2 (the newest versions; none
      newer than the brief listed) and the xemu Xenium profiles report (`xemu_xenium_profiles_report.md`, owner's yes,
      2026-12-22). New: `FINDINGS.md` (the conclusions, measured versus proposed), `README.md`
      (reading order, licence, how to credit) and `LICENSE` (the CC BY 4.0 legal code).
    - **Review edits** (each file's status block lists its own): a status block on every file (what it is, the
      specimens, the implementation status, the flash warning); the factory recovery loader described by its interface
      only (code addresses, allocator internals and its fill byte removed); the original firmware's configuration key
      names and the specimens' fill byte removed; references to checkpoints and the prototype marked "private research
      record"; the implementation specification no longer called an agent handoff. No EEPROM contents, keys, serials,
      dump contents, home paths or the master password were found; image hashes (CRC32, SHA-256) stay. The profiles
      report: its repository line names the public fork, and its references to the session brief point to the private
      research record.
    - **Not published, covered by the repository:** the settings envelope format draft (`docs/settings_format.md`) and
      the EEPROM backup design draft (`docs/settings_format.md`, the README, decisions 48-50).
    - **Not published, private research record:** the research checkpoints (v0.1-v0.17) and everything in them, test
      logs, diagnostics and their sources, session briefs, handoffs, the Xenium driver plan, superseded versions, and
      the preview provenance drafts, and the OMOS Xenium driver report (owner, 2026-12-22): a draft session report on
      OMOS's own development, built on the unpublished driver plan and envelope draft; its results are the code in
      `src/xenium/` and `src/settings/`, `docs/settings_format.md` and decisions 45-50, and its status line (writes off
      in release builds) was superseded by decision 50.
    - **Names:** the live tree names the researcher by the handle ChrisGPlugs only (owner, 2026-12-22); the credit line
      is "Xenium and OpenXenium research by ChrisGPlugs, OMOS project, CC BY 4.0". Past history is not rewritten.
    - **Repository rules follow** (decisions 52 and 55 widened): `.gitignore` tracks `docs/research/specs/`;
      `tools/hooks/pre-commit` accepts only Markdown files and `LICENSE` directly in it, and applies every other check
      to them; `docs/repo_hygiene.md`, the README and `THIRD_PARTY_NOTICES.md` say the code is GPL-2.0-or-later and
      the specifications CC BY 4.0. `XENIUM_OPENXENIUM_PROVENANCE.md` (0.4) links each published document in section 6.

## The emulator: ResEmu-X (2026-12-24)

61. **The xemu suites run on OMOS's port to Team Resurgent's ResEmu-X by default: ChrisGPlugs/xemu, branch `omos/resemu`** (owner,
    2026-12-24; replaces decision 44's `omos/dev` as the default).
    - **What:** `omos/dev`'s work ported onto ResEmu-X's `teamresurgent` (9e4575f38b), tip acffadaf0a: the board profiles, the Aladdin,
      the ATA security model, the fault injection and the qtests, with two ResEmu-X bugs fixed (a modchip given with `-device` did not
      replace the normal flash; the boot ROM's page kept bank 1's bytes after a warm reset into another bank). It is looked for in
      `xemu-resemu/` beside `omos/`; `OMOS_XEMU` names another build.
    - **The old setup is kept:** `omos/dev` (8eaaf0b7a0, tagged `omos-milestone/pre-resemu` in the owner's checkout) in `xemu-xenium/`.
      New xemu work goes on a feature branch from `omos/resemu`.
    - **What differs there:** a reset from the host (QMP `system_reset`) is a power cycle, so it clears the bank and the TSOP latch, and a
      changed flash is written back to the image file. The harness therefore resets through the SMC and runs on a copy of each image.
      A hand-started xemu has no such copy: never point it at a release image.
    - **Tested on both builds (2026-12-23/24):** the full tier's suites pass on both, with one open point. In that run `power_cut` failed
      three times at cut 1626 (twice on `omos/dev`, once on `omos/resemu`): two button presses never reached the manager and one xemu
      froze. The same cut then passed 40 of 40, ten times with the old and the new harness on each build. The cause is not known; a new
      failure of this kind should be looked into, not only run again. `hdd_security` and the EEPROM `library` case were run again after
      mistakes in how the run was set up, and passed.

## Changing a bank safely (2026-12-24, 0.1.1)

62. **A settings save comes before every write, copy and erase of a user bank, and marks the bank not finished** (owner, 2026-12-24: the
    approach of the bank-size design, brought forward as its own release).
    - **The bug:** 0.1.0 changed the bank first and saved the settings after, and auto-boot only checked that the bank was not empty. A
      power cut while the auto-boot bank was being written left a half-written bank that booted by itself at the next start.
    - **The order now** (`src/bank_change/`): read the file; save the settings with the bank's name cleared, the unfinished mark in its hash
      field and auto-boot off when it pointed there; erase, program and compare the bank; save again without the mark, with the new name
      and hash, and auto-boot back on a rewritten or copied bank (an erased one stays off). If the first save fails, the bank is not touched.
    - **No format change:** the mark is a reserved value of the existing hash field (`docs/settings_format.md`). A marked bank shows NOT
      FINISHED: WRITE IT AGAIN OR ERASE IT; A, Y, auto-boot and COPY refuse it.
    - **When the settings cannot be saved:** another firmware's data there is asked about before the bank is touched. When the owner keeps it,
      with two conflicting EEPROM backups, or in a build with settings saving off, a change goes on without the mark, as in 0.1.0, unless
      the bank is the auto-boot bank: then it is refused, as auto-boot cannot be turned off first.
    - **Cost:** one more settings save a change. A power cut between that save and the erase leaves a whole bank marked not finished and
      without its name; writing it again is always safe.
    - **Tests:** a power cut at every flash write cycle on the simulated chips; `test_bank_power_cut.py` on the four boards. The Aladdin's
      power cuts need xemu's modchip-aladdin with `cut-after-writes` (decision 64).

63. **OMOS does not save over settings a newer OMOS wrote, and says so** (owner, 2026-12-24; the message and the choice were added the same
    day). A whole copy with a higher format version stops every settings save (`NEWER_SETTINGS`), every bank change and auto-boot.
    - **The message, at every start:** the settings were saved by a newer OMOS, with its version when the record says it, else the format
      number. KEEP THEM is selected first. RESET THE SETTINGS asks again, with NO first, and lists what is lost.
    - **A stored EEPROM backup is kept through the reset whenever OMOS can read it** (owner, 2026-12-25; decision 48 stands). Only a newer
      envelope, which this OMOS cannot parse, or a damaged backup is lost, and only then the warning says so.
    - **Keep** writes nothing. Banks still boot; rename, auto-boot, write, copy and erase each say that nothing was changed, and the EEPROM tab
      offers only the copy to the hard disk.
    - **Reset** gives the defaults and erases no bank. It is safe against a power cut
      (`docs/settings_format.md`). The flash tool's reset does the same.
    - **0.1.0's settings are not newer:** the format has not changed, so an upgrade keeps every bank, name and auto-boot without a question.
    - `docs/settings_format.md` says what every later format must keep for this to work. 0.1.0 does not have this rule.
    - **Not yet:** the warning suggests saving the EEPROM to the hard disk only (decision 66).

64. **OMOS's xemu suites require ChrisGPlugs/xemu, branch `omos/resemu`, at 518cc2dbe7 or later** (owner, 2026-12-24; moves decision 61's
    tip on from acffadaf0a).
    - **Why:** that commit gives modchip-aladdin the Xenium device's power-cut injection (`cut-after-writes`, `cut-tear`, `report-writes`).
      `test_bank_power_cut` needs it on the Aladdin; an older build refuses the options.
    - **Checked on that build:** xemu's `xenium-test` (38 of 38) and `aladdin-test` (6 of 6).
    - **OMOS only:** this injection is not proposed to ResEmu-X or xemu.

65. **With the larger banks, the settings records say which banks exist; a reset leaves only TSOP** (owner, 2026-12-24; built with the bank
    sizes, not in 0.1.1, whose reset keeps listing the banks without their names).
    - **A reset erases no bank.** Space without a record counts as free. A plan that uses such space while it still holds data says so in its one
      confirmation: "this space holds data OMOS has no record of; it will be erased".
    - **Unrecorded data is never moved, but may be erased as part of a confirmed plan.** This narrows the earlier rule on unknown images.
    - **The reset warning lists** the names, auto-boot and other settings, and the banks that leave the list. A stored EEPROM backup is kept, and
      is listed as lost only when it cannot be read (decisions 48 and 63).
    - **Settings missing or damaged are not a reset** (owner, 2026-12-25): the banks are listed as "found, no record". They boot, and their space is
      used only by a plan whose confirmation names them.
    - **0.1.0's and 0.1.1's settings are records:** every bank their layout shows stays, named or not. An upgrade never looks like a reset.

66. **Backlog: save the EEPROM backup to a memory unit** (owner, 2026-12-25). Today the EEPROM tab saves it to the hard disk only
    (`E:\OMOS\EEPROM`). A small task of its own, not part of the bank-size milestone. The reset warnings then name the memory unit too.

67. **Which tests run when** (owner, 2026-12-25): the fast tier on every commit, the standard tier before a merge, the full tier alone before a
    release. The full tier runs every standard case, so the two are not run one after the other for the same candidate (`docs/testing.md`).

## Larger banks from the console (2026-12-25)

68. **512 KiB and 1 MiB banks from the console; OMOS picks the place** (owner, 2026-12-24 and 2026-12-25; the design:
    [`bank_sizes.md`](bank_sizes.md)). Supersedes decision 58.
    - **What:** ADD A BIOS takes 256 KiB, 512 KiB and 1 MiB files on a Xenium, and the size decides the bank. With room in the wrong place OMOS moves
      one 256 KiB image; with too little room the owner ticks what to remove. REPLACE THIS BIOS and COPY use the same rules; COPY never
      removes an image. The 1 MB Aladdin keeps its one 256 KiB bank.
    - **One question for the whole plan, NO first.** It names every image that is lost and says what happens to auto-boot.
    - **The order that is safe against a power cut:** a first save marks what is about to change; the image to move is copied, compared and only
      then takes its new place in one save; then the erase, the write, and a last save (`src/bankplan/`). An image without a recorded hash is
      never moved: it may be half of a larger one.
    - **The settings format stays version 1.** Two more marks (decision 65) are reserved values of the hash field, like decision 62's.
    - **Tests:** every arrangement of the banks and a power cut at every write cycle of a move on the simulated chip; `test_bank_sizes.py` and
      `test_bank_power_cut.py` (move, layout_join, layout_split) in xemu. **COPY no longer writes over a bank**, so `test_bank_power_cut`'s
      PROTECTED copy_auto case (decision 62) has nothing left to test: `write_auto`, now through REPLACE THIS BIOS, keeps the auto-boot
      bank's cut, and `move` cuts a copy.
    - **Still to come:** the hardware test on the OpenXenium and the genuine Xenium-ICE ([`testing.md`](testing.md), checklist 9).

## 0.2: the platform update (2026-12-26)

69. **OMOS builds with XODK's v0.1.15 release, not the fork** (owner, 2026-12-26). Supersedes the pins of decisions 57 and 59.
    - **Nothing is missing.** `console::memory_units` went in as 88dba12d (kooscode/xodk#9) and `SOURCE_DATE_EPOCH` as b5f7cc47 (#14). The
      memory-unit sources are byte for byte those of the fork's `fab2b67`.
    - **The official Linux package is used as it is** (`sdk/xodk_v0.1.15_linux_x86_64`, zip SHA-256 `4185eae4...fa51a9`), so anyone can build
      OMOS without building an SDK first. The fork's branches stay as history.
    - **Size:** the packed manager goes from 403,316 to 415,755 bytes (+12,439); 108,533 bytes of the Xenium's 512 KiB manager bank stay free,
      and 100,341 of the Aladdin's. The screens look the same.
70. **The boot kernel moves to OXOS v0.6.11** (owner, 2026-12-26): branch `omos/flashboot-0.6.11` (`5f29fed`), the ten OMOS commits on
    v0.6.11 (`d4aecd2`) and one new. It becomes OMOS's kernel only after the hardware tests on every board model.
    - **The disc never starts in place of OMOS.** v0.6.11 turned `launch_dvd_at_boot` on by default. FLASHBOOT returns before that setting is
      read, and the new commit also fixes it off in FLASHBOOT builds. `test_boot` disc_in_tray (PROTECTED) starts the console, and resets it, with
      a disc in the drive; disc_control shows the same disc does start under the stock kernel.
    - **Kept from upstream:** the request use-after-free fix (`88ae212`) and the display-mode fix (`572bc7d`).
    - **Stock is unchanged.** With FLASHBOOT off the kernel is v0.6.11's byte for byte, but for the linker's 4-byte content stamp (three
      copies), which covers the debug names and so follows one changed function signature.
    - **Boot bank space:** 27,759 bytes free on the Xenium and 27,819 on the Aladdin (28,213 and 28,258 with v0.6.10); the floor is 16 KiB.

71. **The titles say which presses they took, and the harness holds a button until it hears so** (2026-12-26). Three kinds of run had lost a
    press in xemu (`docs/testing.md`, "Known failures").
    - **Cause, by the code:** xemu works through all waiting input events and then reads the pad once a turn of its window loop, and XODK
      keeps only the pad's newest report. A press and release within one slow turn, or while the title is busy, therefore leave no trace. The
      harness's presses lasted 0.15 s.
    - **What:** `src/pad_log/` prints `PAD: A` on the debug output; it takes no event and changes nothing the title does. The harness holds
      the button until then, and fails the run as `LOST PRESS` after 10 s. A press is never sent twice. Titles without the report (a stock
      OXOS) get the 0.15 s press as before.
    - **Tests:** `test_harness` presses and lost_press.

72. **The progress bar moves through every step** (2026-12-26). The flash tool's bar changed only between sectors, and named neither the region
    nor the sector; now it shows the phase, the region and the sector ("BOOT BANK: SECTOR 3 OF 12") and moves every 16 KiB, through the
    reading back too. The manager's bar stood still through a whole bank's erase; it now moves every 64 KiB. Tests: the host tests
    (InstallWritesOnlyWhatDiffersInOmosRegions, ABankWriteKeepsItsProgressMoving), `test_flash_tool` (every installing case) and
    `test_manager` copy_verify.

73. **The harness resets xemu only while the 3D engine has no interrupt pending** (2026-12-26). xemu's reset leaves such an interrupt pending,
    and the manager then sometimes hangs as its graphics start ([`testing.md`](testing.md), "Known one-off failures"). The cause is in xemu's
    reset together with the order of XODK's start, not in OMOS or its boot kernel: the old and the new kernel hang alike. Neither xemu nor XODK is
    changed here; fixes for both could be offered upstream later.

74. **The GPU draws the manager's logo** (owner, 2026-12-26: tried first, with one 720p picture as the fallback). It replaces the two PNG
    pictures, 640 x 104 and 960 x 156, of which each console showed the one for its screen.
    - **How:** `make_omos_splash.py --shapes` writes the splash's own outlines as `apps/manager/logo_shapes.hpp`; `logo.cpp` fills them and
      draws their edges with sides that fade out over a pixel, as XODK's shapes have no anti-aliasing. A host check keeps the two in step.
    - **Movement:** the letters fade in and the fadas light up, 0.8 s in all, while the manager is already usable. Then only the glow
      behind the fadas pulses, slowly; it keeps still while an operation runs, when frames come late.
    - **Size:** the packed manager goes from 416,550 to 352,209 bytes (-64,341), as XODK's picture loader, which nothing else used, goes
      too. 172,079 bytes of the Xenium's manager bank are free, and 163,887 of the Aladdin's.
    - **Checked in xemu** at 640 x 480 and 1280 x 720 beside the old logo. Still to come: a look on a console.

## 0.2, phase C: what the owner approved (2026-12-26)

75. **Networking and PC-formatted sticks as designed in [`network.md`](network.md) and [`usb_sticks.md`](usb_sticks.md), with the owner's changes.**
    - The network starts with OMOS every time and sets the clock. Only the web server can be turned on and off; it is off by default.
    - A browser writes, replaces, erases and renames banks and sets auto-boot without a press on the console and without an access code. This
      replaces the brief's rule that the console confirms. The boot bank, the manager, the EEPROM and a settings reset stay out of its reach.
    - No booting, restarting or bank download from the browser.
    - FAT16, FAT32 and exFAT, read only, in the manager and the flash tool.
    - OMOS's own code is built with `-Oz`. The build stops when less than 32 KiB of a manager bank is free.

76. **What the network became in code, where it differs from the design** (2026-12-27; [`network.md`](network.md)).
    - **Requests:** two more than designed: `/api/pick`, the images to remove when there is not enough room, and `/api/cancel`, NO. Both change
      nothing in the flash.
    - **Another firmware's settings:** a name or auto-boot change that would replace them is refused unless the request says so
      (`foreign=replace`), which the page sends only after its question. A bank plan names them among what is lost.
    - **Settings of a newer OMOS:** every change from a browser is refused; they are kept or reset on the console.
    - **The clock** is asked for again each minute after a failure, and on a thread of its own, so a name looked up in vain holds nothing up.
    - **A result of a browser's change** is told in the page and in the BANKS tab's status line; the console gets no box to close.
    - **The settings menu** is on X, on the SETTINGS and NETWORK tabs: web server, fixed or automatic address, time server, SET THE CLOCK NOW.
    - **With the driver stopped**, BACK offers only POWER OFF.
    - **Tests:** the emulated chips save their flash file half a second after the last write, so every `test_network` case waits longer than
      that before it ends; a comparison made sooner could miss a write.

77. **A button is pressed again only once the title saw it up** (2026-12-27; adds to decision 71). The 0.2.0 standard tier lost two presses in
    `test_media`: the second of two A presses 0.3 s apart, while the manager was reading a folder. The titles read the pad between jobs, so both
    looked like one long press. `src/pad_log/` now prints `PAD: A up` too, and the harness waits for that line before it presses the same button
    again. On a console the same quick second tap while a folder is read does nothing; pressing again works.

78. **LZMA packing of the manager waits for a later milestone** (ChrisGPlugs, 2026-12-27). It would free about 58 KB, but the boot kernel would have to unpack
    it, which needs hardware tests on every board. 0.2.0 fits without it.

79. **exFAT hard disks are tested** (2026-12-27). The OXOS kernel shows the folders of an exFAT hard disk as the usual drives and both reads and
    writes them, so OMOS has no code for it. Tests: `test_media` write_exfat_hdd and `test_eeprom_backup` to_exfat, on a disk built for each run by
    OXOS's own tools, checked afterwards by its checker and by `fsck.exfat`.

80. **The build number is at the top right, above the tabs** (2026-12-27). BACK POWER made the hints on the BANKS tab reach the corner where the number
    was, and it could not be read. No suite reads the screen's text; it was seen in a screenshot of the finished 0.2.0 files. Those files had
    not been handed over or committed, so they were withdrawn and 0.2.0 is built again from the fixed code. `test_network` send_1m was added
    at the same time: until then only 256 KiB images had been sent from a browser.
