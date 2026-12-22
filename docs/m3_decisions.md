<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Milestone 3 (1 MB Aladdin): decisions

Made while working unattended, with the reason for each. The chip facts they rest on are in [aladdin.md](aladdin.md).

1. **Main target build: `1MB_LPCmod_OSSupport`.** Which 1 MB build other software's "Aladdin 1 MB" option targets could
   not be found from open sources (PrometheOS's code is off limits, and Aladdin-Lattice's README ties its 1 MB builds to
   XBlast OS). Both 1 MB variants give software the same register, ID, banks and reset behaviour. The only software-visible
   difference is the kill bit, which OMOS sets only for the console-flash boot, where it does no harm on the MOSFET build.
2. **No block-lock handling on the SST49LF080A.** The datasheet lists no block-locking registers for this part, only the
   TBL# and WP# pins. The 1 MB CPLD also forces A22 = 1, so the register space cannot be reached anyway. The driver
   therefore unlocks nothing. Instead it verifies every erase and program, and reports a refused write as
   `PROTECTED BY THE CHIP`. The m3 case "a locked block is unlocked by the driver, and a refused write is reported
   cleanly" becomes: xemu's Aladdin device models WP# and TBL# (properties), and with WP# low the manager reports the
   write as refused, without hanging. Lock registers will matter for the 2 MB build (SST49LF160C), later.
3. **Settings sectors: 0x07E000 and 0x07F000**, the last two 4 KB sectors of the manager's 512 KB bank. 4 KB is the
   flash's smallest erase unit, the record is 512 bytes, and two sectors keep the Xenium's two-copy scheme. The manager
   may then use 504 KB (it packs to about 255 KB).
4. **Slot ids on the Aladdin**, which keep the settings format unchanged (names and hashes are indexed by slot):
   0 the console's flash, 1 the boot bank, 2 the manager, 3 the user bank. The settings' layout field is 0 and unused on
   the Aladdin; a default bank can only be 3.
5. **Register values: 0x04 manager, 0x06 user bank, 0x07 boot bank, 0x20 console flash.** Bit 2 keeps the chip on. 0x20
   clears it, which releases D0, and sets the kill bit, which releases L1 on a 1.6. That matches the Xenium's slot 0.
6. **Detection order: port 0xEE = 0x55 means a Xenium, else port 0xF70F = 0x11 means a 1 MB Aladdin.** 0x69 (a 2 MB
   Aladdin) is reported as not supported yet, not taken as a 1 MB one.
7. **The bank register is write-only**, so the driver keeps the value it last wrote. At the manager's start that value
   is 0x07: the 2BL switched back to the boot bank after copying the manager.
8. **The chip's ID is read with the manager's bank selected**, because the datasheet reads the IDs at A19-A1 = 0, and
   only the 512 KB bank has A19 = 0. The SST49LF080A has no CFI (none of its commands), so the driver takes its
   geometry from the datasheet when the ID is 0xBF/0x5B, and refuses any other ID.
9. **One manager for both chips; one boot kernel per chip** (`OMOS_CHIP=xenium|aladdin1mb` in OXOS). The manager finds
   the chip at start-up. A boot kernel on the wrong chip finds no chip of its kind, and shows its "not found" error
   screen: OMOS code 80 for the Xenium kernel, and a new code 86 for the Aladdin kernel.
10. **"Wrong image" tests:** xemu's Xenium device holds 2 MB and the Aladdin device 1 MB, so a whole image of one does not
    fit the other. The tests put the wrong chip's **boot kernel** where the device boots: the Aladdin kernel in the
    Xenium's boot bank, and the Xenium kernel in the Aladdin's boot bank. Each must stop on its "not found" screen.
11. **The Aladdin always restarts into a bank with the SMC's reset, never its power cycle.** The CPLD's register lives
    until the power goes (docs/aladdin.md), so a power cycle would boot the power-on bank, the boot bank, instead of the
    bank picked. `console::BootSlot` asks the chip (`KeepsBankOverPowerCycle`).
12. **The Aladdin has no LED the CPLD drives**, so `SetLed` does nothing there.
13. **The chip interface** is `src/chip/chip.hpp`: a `Bus` (port I/O on 16-bit ports for 0xF70F, the flash window, a clock), a
    `Chip` base class that each driver implements, and `DetectChip`. The settings take a `Chip`, and the chip checks the
    layout and the default bank, so an Aladdin rejects a Xenium layout (decision 4). Xenium behaviour is unchanged:
    its slot table, guard, CFI and settings sectors are the same code as in m2.
14. **The Xenium's guard probes moved from the manager into the driver** (`GuardProbes`), next to the guard they test.
    The Aladdin's probes: erase and program the manager's bank below the settings and the boot bank, a settings write
    running into the next sector, and a user bank write running into the boot bank (6 probes; the Xenium keeps its 8).
15. **Free space in the boot bank** is read from the image itself: the open payload header at 0x6000 (OXOS mkbios.py)
    gives the packed kernel's start and size, and the free space is the erased run after it, which is how mkbios
    counts it (checked: both give 0x6eb5 for the serial Xenium build). The packer fails under 16 KiB for either chip;
    `--allow-small-free` exists for tests only.
16. **The About screen** opens with START on the bank list. The manager's font is SDL's 8x8 debug font, ASCII only, so
    the About box writes OMOS without fadas; the logo above it carries *ómós* with its fadas, as the brief asks.
17. **The kernel's error text** for the Aladdin build says "the Aladdin's 512 KB bank" where the Xenium build says "flash
    bank 2". Code 86 ("No Aladdin Found") is shown by both builds' tables, but only the Aladdin build returns it.
18. **Answered after the run: the test board runs `1MB_LPCmod_OSSupport_MosfetD0`** (the owner also has boards with
    `1MB_LPCmod_OSSupport`). No code change: both builds show the same register, ID 0x11, banks and reset behaviour
    (decision 1). On the MOSFET build the console-flash value 0x20 works through bit 2 alone (clearing it switches the
    D0 MOSFET off, VHDL-M:134); the kill bit it also sets is ignored there. Both builds stay supported. Whether the board
    holds WP# or TBL# low is still unknown; step 6 of the hardware checklist shows it.
19. **Answered after the run: COPY is hidden on the 1 MB Aladdin.** It has one user bank, so the tools menu leaves
    COPY out there instead of offering it and saying "Nowhere to copy to". A 2 MB Aladdin, with more banks, would keep
    it; the Xenium keeps it. The manager logs the menu it shows (`OMOS: tools: ...`), and the m3 case `copy_hidden`
    replaces `copy_none`.
20. **Garbled memory-unit listings on hardware (seen after the run, on both chips).** The memory-unit driver (XODK fork,
    `feature/memory-units`) treated a failed USB data stage as success when the unit's status said OK. It also kept a
    short read. Either way the caller parsed a buffer the unit never filled. xemu never fails a data stage, so tests
    could not see it. The driver now fails such a read and sends it again (three tries). A folder entry whose name is
    not FATX text fails the listing. `memory_units::LastFailure()` says why, and the manager shows it under the browser
    and logs it. The real cause on the console is still to be confirmed: the next photo of that screen shows the
    unit's answer or the volume's layout. The m3 case `mu_damaged` checks the message with a damaged unit image.
21. **Memory units formatted by other tools (seen on a self-built 1 GB unit).** The unit reported about 4 GB and its
    superblock 4 sectors a cluster. The layout the console's formatter would write for that size puts the top folder at
    sector 15344, where there is none. The tool that formatted it evidently sized the volume differently, and public
    FATX notes disagree on memory-unit cluster sizes (4 or 16 sectors), so the reader no longer trusts one formula.
    When the top folder is not where that layout puts it, the reader looks for it at each 4 KiB boundary of the
    cluster table's area. From where it is found, it derives the table's size and width (a 16-bit table holds at most
    128 KiB). It then checks the cluster size against the first subfolder: the superblock's count of 512-byte sectors,
    else of 4 KiB sectors. The browser shows "FATX LAYOUT FOUND BY SEARCH: ..." under the list, and the layout is kept
    per unit until it is unplugged. The m3 case `mu_other_layout` (an 8 MB volume on a unit reporting 64 MB) checks it.
22. **Memory units count clusters in 4 KiB sectors (confirmed on hardware with 0.0.5).** On the self-built unit, which
    reports about 4 GB, the search found the top folder at sector 1928, with 32-bit table entries and 16 KiB clusters. The
    superblock says 4. That is exactly the console formatter's layout with the superblock's count taken in 4 KiB
    sectors, which also explains the "4 on XMUs" on [xboxdevwiki's FATX page](https://xboxdevwiki.net/FATX). The reader now tries that layout first,
    then the same count in 512-byte sectors, and only then searches. The test unit images (omos_media.py, XODK's
    make_unit_image.py) write 4 as the console does; `mu_other_layout` still covers the search. manager/Makefile now
    always links the memory-unit SDK (OMOS_XODK_SDK); the XODK_SDK set in ~/.bashrc made a test run use a stale manager.
