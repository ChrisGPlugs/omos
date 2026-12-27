<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS: Open Modchip OS (powered by OXOS)

An open, HDD-less bank manager for original Xbox modchips: the OpenXenium and the 1 MB Aladdin XT on its stock CPLD. Every layer is
open: the OXOS kernel and BIOS (GPL-2.0), XODK (MIT), OpenXenium and the Aladdin-Lattice CPLD (hardware). No Microsoft code, keys or
ROM dumps.

## Screenshots

| | |
|---|---|
| <img src="docs/images/banks.png" alt="The bank list with a 512 KiB BIOS beside two of 256 KiB" width="400"><br>The bank list: a 512 KiB BIOS beside two of 256 KiB, one set to auto-boot | <img src="docs/images/tools.png" alt="The tools menu" width="400"><br>The tools for a bank |
| <img src="docs/images/plan.png" alt="The plan question, with NO selected" width="400"><br>Adding a BIOS: the plan is shown first, with NO selected | <img src="docs/images/pick.png" alt="The list of images to remove" width="400"><br>Not enough room: you choose what to remove |
| <img src="docs/images/web.png" alt="The web page, asking before it replaces a bank" width="400"><br>The same from a browser, when the web server is on: the plan first | |

OMOS 0.2.0 in the xemu emulator, with OXOS test images in the banks.

## About the name

OMOS stands for **Open Modchip OS**, powered by OXOS. *Ómós* is the Irish (Gaeilge) word for homage, tribute or deep respect: OMOS is
built in homage to the people whose open work it stands on (below). The name is spelt OMOS in code, file names and URLs, and *ómós*,
with its fadas, in the logo and in prose.

## Credits

| Project | Link | In | What OMOS changed |
|---|---|---|---|
| OXOS, the open Xbox BIOS and kernel | [github.com/kooscode/oxos](https://github.com/kooscode/oxos) | every build | a fork ([ChrisGPlugs/oxos](https://github.com/ChrisGPlugs/oxos), branch `omos/flashboot-0.6.11` at `5f29fed`, based on v0.6.11; the images are built from it) adds `FLASHBOOT=1`: the 2BL copies the manager from the chip's flash into RAM and the kernel boots it with no hard disk (`OMOS_CHIP` picks the chip); nothing changes in a stock build |
| XODK, the open SDK for Xbox titles | [github.com/kooscode/xodk](https://github.com/kooscode/xodk) | every build | nothing: OMOS's titles are built with the v0.1.15 release. ChrisGPlugs contributed reading memory units (`console::memory_units`) and `SOURCE_DATE_EPOCH` builds to it |
| OpenXenium, by Ryzee119 | [github.com/Ryzee119/OpenXenium](https://github.com/Ryzee119/OpenXenium) | Xenium builds | nothing: OMOS drives its registers and banks as the CPLD defines them |
| Aladdin-Lattice CPLD, by bennydiamond, hosted by Team Resurgent | [github.com/Team-Resurgent/Aladdin-Lattice](https://github.com/Team-Resurgent/Aladdin-Lattice) | Aladdin builds | nothing: OMOS runs on the stock 1 MB CPLD (`1MB_LPCmod_OSSupport`), so other software keeps working on the same chip |

The manager's About screen (START on the bank list) shows the same credits for the chip it runs on. The xemu device models are
in OMOS's port to Team Resurgent's ResEmu-X (LGPL-2.1+): their `modchip-xenium`, extended, and `modchip-aladdin`, which OMOS
added, written from the CPLD's VHDL and the SST49LF080A datasheet. The chip facts behind the Aladdin support, with their
sources, are in [`docs/aladdin.md`](docs/aladdin.md).

## Acknowledgements

OMOS stands on the shoulders of the original Xbox modding, homebrew and development community. Special thanks to Team
Xodus and the Xenium developers for creating the original platform, Ryzee119 and the OpenXenium contributors for
publishing an open compatible design, Team Resurgent for their continuing modchip and emulator work, and the XboxDev,
xemu, XQEMU, QEMU and open Xbox development communities for keeping the platform accessible. The EEPROM and hard disk
utilities build on Team Assembly's ConfigMagic and XKUtils (UNDEAD) and their master-password convention, Yoshihiro's
Xbox 1.6 EEPROM support, SpeedBump's hard disk password work, MrUel and UnlockX, Martin Gerdes's earlier IDE drive
research, and the Xbox-Linux Team's EEPROM and cryptographic work. The application environment is XODK, whose lineage
includes nxdk and the work of Ryzee119, dracc and the wider nxdk and XODK communities, and the boot kernel and its
exports are kooscode's OXOS. OMOS's Xenium research combines published technical references, analysis of existing
hardware and recovery behaviour, and extensive tests on real modchips; our own driver, settings, recovery and library
specifications build on that knowledge. For details, evidence boundaries and upstream credits, see
[`docs/research/PROVENANCE.md`](docs/research/PROVENANCE.md).

## Licence

OMOS is licensed under GPL-2.0-or-later. Third-party code keeps its own licence; see
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
The code is GPL-2.0-or-later; the research specifications in [`docs/research/specs/`](docs/research/specs/) are CC BY 4.0.

## Layout

| Folder | What |
|---|---|
| `apps/` | what ships: `manager/` (the bank manager), `flash_tool/` (installs and updates OMOS), `splash/` (the boot splash) |
| `src/` | the shared library every title includes (`src/omos.mk`): chip drivers, settings, install, EEPROM and hard disk security |
| `tests/host/` | host tests, `make -C tests/host` |
| `tests/titles/` | titles the xemu suites run: `xenium_driver_test`, `libprobe`, `eepromtest`, `hddtest` |
| `tests/hardware/` | titles for a real console, run by hand: `eepromhw`, `hddhw` |
| `tools/` | packing and the hand-off; `tools/tests/`: the xemu test suites and the tier runner |
| `docs/` | decisions, plans and chip notes; how to test: [`docs/testing.md`](docs/testing.md) |

## Testing

```sh
make test-fast        # every commit: host tests, power cuts sampled, under a minute
make test-standard    # every merge to dev: every power cut, then each xemu suite on its standard profiles, about an hour
make test-full        # before each release: every case on every profile, boot time, two builds compared, about 3 h 30 min
make test-hardware    # prints the hardware checklist, run by hand on each chip
```
What each tier runs, the board profiles, the PROTECTED tests and the hardware checklist: [`docs/testing.md`](docs/testing.md).

## Branches and releases

- `main` holds releases only: a flash build that passed on hardware is merged from `dev` and tagged `vX.Y.Z` (`v0.0.9` is the first).
- `dev` is the working branch. Work goes on a feature branch (`omos/<topic>`) and merges into `dev`.
- The milestone branches were retired into tags: `milestone/m1`, `milestone/m2`, `milestone/m2-0.6.10`, `milestone/m3`,
  `milestone/m3-0.6.10-final`, `milestone/flash-tool` and `milestone/libraries`. Decision logs written before then name the old
  branches and folders.

## Milestone 1: boot an XODK title from Xenium flash, no hard disk (xemu only)

At power-on the Xenium starts on its boot bank (flash 0x180000), which holds an OXOS image built with `FLASHBOOT=1`. Its 2BL switches
register 0xEF to bank 2 (flash 0x100000), copies the OMOS title into RAM, switches back to bank 1, checks the title's SHA-256 and
unpacks its disc image. The kernel then mounts that image from RAM as the console's disc and starts it, with no hard disk. A missing
or damaged title shows an error screen (OMOS codes 80-85; 80-89 is OMOS's range, see OXOS spec/oxos_internal/29 §2.1).

| Piece | Where | Licence |
|---|---|---|
| Boot splash, "ómós" (OXOS's style; generated) | `apps/splash/make_omos_splash.py` → `apps/splash/omos_splash.svg` | GPL-2.0-or-later |
| Image packer | `tools/omos_pack.py` | GPL-2.0-or-later |
| xemu test harness and the boot suite | `tools/tests/xemu/harness.py`, `tools/tests/xemu/test_boot.py` | GPL-2.0-or-later |
| OXOS `FLASHBOOT=1` | OXOS fork, branch `omos/flashboot-0.6.11` (`5f29fed`, based on v0.6.11) | GPL-2.0 |
| Xenium emulation fixes | port to Team Resurgent's ResEmu-X (ChrisGPlugs/xemu), branch `omos/resemu` | LGPL-2.1+ / GPL-2.0 |

### Run it
The tools expect the XODK workspace layout: `omos/`, `OXOS/`, `xemu-resemu/` (ChrisGPlugs/xemu, branch `omos/resemu`, 518cc2dbe7 or later, built
with its `./build.sh`) and `sdk/current/xodk/` side by side. `OMOS_XEMU=<path to qemu-system-i386>` runs the tests on another
build, such as the old setup's (branch `omos/dev`). OMOS's titles are
built with XODK v0.1.15 (decision 69): unpack the release's `xodk_v0.1.15_linux_x86_64.zip` into `sdk/`, and for the host tests put a checkout of
[kooscode/xodk](https://github.com/kooscode/xodk) at the tag `v0.1.15` in `xodk/`, beside `omos/`.

```sh
python3 -I tools/tests/xemu/test_boot.py --tier standard   # build everything, then boot each case in xemu-resemu; RESULT: PASSED / FAILED
python3 -I tools/tests/xemu/test_boot.py --no-build --only no_manager,bad_header --profiles xemu
```
Evidence goes to `out/tests/boot_<time>/`: per profile and case its screenshots, serial log, xemu's chip log and `state.json`, and
`summary.txt`.

By hand:
```sh
python3 -I apps/splash/make_omos_splash.py             # apps/splash/omos_splash.svg: the "ómós" boot splash
make -C ../OXOS/kernel flashboot_serial SPLASH=$PWD/apps/splash/omos_splash.svg   # ../OXOS/build/kernel/flashboot_serial/bios_256k.bin
make -C apps/manager && make -C apps/manager iso      # apps/manager/build/OMOS/OMOS.iso
python3 -I tools/omos_pack.py --boot ../OXOS/build/kernel/flashboot_serial/bios_256k.bin --title apps/manager/build/OMOS/OMOS.iso --out omos.bin
python3 -I tools/omos_pack.py --info omos.bin
python3 -I tools/tests/xemu/harness.py xemu omos.bin out/try --serial --window
```

### The image (OpenXenium, 2 MiB)
| Flash | Bank (0xEF) | Contents |
|---|---|---|
| 0x000000-0x0FFFFF | 3-9 (user) | erased (0xFF) |
| 0x100000-0x17FFFF | 2 (512 KiB) | OMOS header (64 bytes) + the title's disc image, raw deflate |
| 0x180000-0x1BFFFF | 1 (boot, power-on) | OXOS `FLASHBOOT=1` 256 KiB image |
| 0x1C0000-0x1FFFFF | 10 (recovery) | erased |

The header is described in `tools/omos_pack.py`.

Real hardware is not part of this milestone: nothing here has been flashed to a chip.

## Milestone 2: the bank manager (xemu only)

The title in bank 2 is now the **OMOS bank manager** (`apps/manager/`, built with XODK's widgets). Its layout follows OXOS's Boot Manager: an
information panel on the left (the chip, the settings, the console), tabs on the right (LT and RT move between them), and the buttons' hints at the
bottom. The **BANKS** tab lists the user banks the settings' layout shows (slot, size, name, empty or used, the first bytes of its SHA-256) and the
console's own flash (TSOP), and:

| Button | Does |
|---|---|
| A | boots the bank: its slot into 0xEF, then a restart (an empty or not finished bank is refused) |
| X | renames the bank on an on-screen keyboard (START saves, BACK cancels) |
| Y | makes it the default bank (Y again: no default) |
| START | the tools: ADD A BIOS (from any row, the TSOP's too), REPLACE THIS BIOS, COPY THIS BIOS (not on the 1 MB Aladdin, which has one user bank), erase, verify against the hash recorded when it was written, check the flash guard; each asks first, and where something is written or erased, NO is selected first |

The other tabs: **SETTINGS** (the copy in use, auto-boot, what each settings slot holds), **EEPROM** and **HARD DISK** (the console report),
**NETWORK** (below), **ABOUT** (the name and the credits). **BACK** on the tabs opens RESTART OMOS, POWER OFF and POWER OFF AND ON, with CANCEL first. On a Xenium the EEPROM tab also shows the **EEPROM backup in the modchip** (none, stored and verified,
whether it matches this console, an unfinished removal, a conflict; never its bytes), and in builds with settings saving on, X offers what
applies: back it up into the modchip, restore it to this console (a copy of the console's EEPROM goes to `E:\OMOS\EEPROM` first), remove it,
finish a removal, and save a copy to the hard disk. Each asks first; B answers no. The 1 MB Aladdin keeps no backup in its settings
([`docs/decisions.md`](docs/decisions.md) 48-49).

**Bank sizes** (since 0.1.2; 0.1.0 and 0.1.1 take 256 KiB only). A Xenium's user megabyte holds BIOS images of
256 KiB, 512 KiB and 1 MiB, and the file's size decides the bank: pick the file, and OMOS finds the place. When there is room, but not in
one piece, it moves one 256 KiB image, with its name, hash and auto-boot. When there is not enough room, it lists the images and you tick
what to remove. Then one question shows the whole plan, naming every image that is lost, with NO selected first. The 1 MB Aladdin has one
256 KiB bank and refuses other sizes. The rules are in [`docs/bank_sizes.md`](docs/bank_sizes.md), the decision is 68. Tested in xemu
and on an OpenXenium and a genuine Xenium-ICE.

**The network** (since 0.2). OMOS starts the network in the background each time it starts, gets an address (a fixed one from its own settings,
else the hard disk's network settings, else DHCP) and sets the console's clock from `time.cloudflare.com`, or from the time server you name. It never
waits for the network, and works as before without a cable. X on the SETTINGS or NETWORK tab changes these.

The **web server** is off until you turn it on there; from then on it starts with OMOS. Open the address on the NETWORK tab in a browser on the
same network to see the banks, send a BIOS image, replace, erase and rename banks and set auto-boot. The page shows the same plan as the console,
with NO selected first, and nothing is written before you say yes.

- **There is no password.** While the web server is on, anyone on your network can change or erase the banks. Turn it off when you do not need it,
  and never forward its port to the internet.
- The boot bank, the manager and the EEPROM cannot be reached from a browser, so OMOS still starts whatever is sent.
- Other web sites cannot send requests to it through your browser.
- It runs only while OMOS is on the screen. With an auto-boot bank set, "Stay in OMOS" in the page stops the countdown.

Design and limits: [`docs/network.md`](docs/network.md).

**PC-formatted USB sticks** (since 0.2). ADD A BIOS and the flash tool read FAT16, FAT32 and exFAT sticks as well as Xbox-formatted units, so a file can
be copied on a PC. Sticks are only read, never written or formatted; NTFS is not read. See [`docs/usb_sticks.md`](docs/usb_sticks.md).

How long it takes (OpenXenium, 0.1.2): moving a 256 KiB image about 9 s, writing 512 KiB about 18 s, writing 1 MiB 28 to 36 s. Empty space
(0xFF) is not programmed, so the time follows the data in the file; a completely full 1 MiB image is estimated at 45 s. Leave the console on
until the screen says WRITTEN AND CHECKED.

A settings reset lists only TSOP afterwards: no bank is erased, and its space is used for new images when you say yes to a plan that names
it. When the settings are missing or damaged, the banks are listed as FOUND, NO RECORD and still boot (decision 65).

**If the power goes while a bank is written or erased**, the bank shows NOT FINISHED: WRITE IT AGAIN OR ERASE IT. OMOS does
not boot it, by itself or with A, until that is done; auto-boot is off if it pointed there, and Y sets it again (decision 62). An image being moved is there, whole, whenever
the power goes: in its old place or in the new one.

With a default bank set, the manager first counts down (the settings' timeout) and boots it, unless a button is pressed or held.

| Piece | Where | Licence |
|---|---|---|
| Xenium driver: detection, status, LED, banks, read, CFI, erase, program, verify, the flash guard | `src/xenium/` | GPL-2.0-or-later |
| Settings in the Xenium's flash (two copies, newest good one wins) | `src/settings/`, `tools/omos_settings.py`, [`docs/settings_format.md`](docs/settings_format.md) | GPL-2.0-or-later |
| Bank manager | `apps/manager/` (built on XODK's `xodk::ui` widgets) | GPL-2.0-or-later |
| Host tests (simulated chip from the datasheet: the guard, the settings copies, power cuts) | `tests/host/` | GPL-2.0-or-later |
| Test images (OXOS with a splash colour per slot), virtual pad, the manager and settings suites | `tools/tests/xemu/harness.py`, `tools/tests/xemu/test_manager.py`, `test_settings.py` | GPL-2.0-or-later |
| Xenium emulation: sector and chip erase, programming, bank kept across resets, recovery switch | xemu fork, branch `omos/resemu` | LGPL-2.1+ |

**The flash guard:** the driver refuses every erase and program from 0x100000 to 0x1FFFFF (the manager, the boot bank, the recovery
BIOS and the top sectors) except OMOS's two 16 KiB settings slots, A at 0x1F8000 (two 8 KiB sectors) and B at 0x1FC000. The host
tests try every protected sector; the manager's guard check tries again on the chip.
Since the common Xenium driver ([`docs/decisions.md`](docs/decisions.md) 34-43): 0x1C0000-0x1FFFFF is never written but for the two
settings slots, which every build writes (decision 50; `OMOS_SETTINGS_WRITES=0` builds one that refuses them). Each
slot holds a settings envelope ([`docs/settings_format.md`](docs/settings_format.md)); another firmware's data there is replaced only
with the owner's yes, and `tools/tests/xemu/test_power_cut.py` cuts the power during a save
(`test_bank_power_cut.py`: while a bank is written, and in each step of a move and of a change of bank sizes). Every bank switch is
primed, read back and undone after. Each xemu suite runs its cases on the board profiles
they apply to (`xemu`, `genuine-ice`, `openxenium-legacy`, `aladdin1mb`; `--profiles` picks some): `test_xenium_driver.py` runs the
driver's guest test on the three Xenium profiles, `test_diag.py` the read-only diagnostic (`apps/diag/`).

### Run it
```sh
python3 -I tools/tests/xemu/test_manager.py --tier standard     # build everything, then the manager's cases; RESULT: PASSED / FAILED
python3 -I tools/tests/xemu/test_manager.py --no-build --only list,copy_verify --profiles xemu --window   # some cases, xemu visible
make -C tests/host                            # the host tests alone
python3 -I tools/omos_pack.py --boot BOOT.bin --title apps/manager/build/OMOS/OMOS.iso --out omos.bin \
    --bank 3=a_256k.bin --bank 8=b_512k.bin --settings --layout 2 --default 3 --name "3=My BIOS"
```
The host tests need `mtools`, which makes the FAT test sticks; the exFAT hard disk cases need `exfatprogs` and `qemu-utils` (`sudo apt install mtools exfatprogs qemu-utils`).
Each suite lists its cases at the top (`test_boot.py`, `test_manager.py`, `test_settings.py`, `test_media.py`). Each case is judged from the
manager's COM1 log (a serial kernel), xemu's chip log, the kernel's fatal error code and, for a bank boot, the splash the booted bank's 2BL
copied into RAM (each test image has its own colour, so it names the bank). Evidence: `out/tests/<suite>_<time>/`.

### Banks and restarts
The bank register is not reset by a reset (OpenXenium's VHDL does not clear it on LPC reset), so after A boots a bank, a reset boots that
bank again; xemu does the same, and its power cycle, like a reset from its own menu, starts the manager again. Getting back to the manager takes
a power-off (on hardware, if it de-powers the Xenium's CPLD: to be checked) or the recovery switch.

## Milestone 3: the 1 MB Aladdin (xemu only)

OMOS also runs on an **Aladdin XT with 1 MB of flash on its stock CPLD** (Team Resurgent's Aladdin-Lattice, build
`1MB_LPCmod_OSSupport`). The CPLD is never changed, so PrometheOS and XBlast keep working on the same chip. Install with any tool
that writes a raw full-chip image (PrometheOS/Xenium Tools): that writes the user bank and the settings too.

| Flash | Register 0xF70F | Contents |
|---|---|---|
| 0x000000-0x07DFFF | 0x04 (512 KiB bank) | the manager, read by the 2BL only |
| 0x07E000, 0x07F000 | (same bank) | OMOS's settings, copies A and B (4 KiB sectors) |
| 0x080000-0x0BFFFF | 0x06 | the user bank, slot 3 |
| 0x0C0000-0x0FFFFF | 0x07, the power-on bank | the OXOS boot bank (`FLASHBOOT=1 OMOS_CHIP=aladdin1mb`) |

- **One manager for both chips.** It finds the chip at start-up (0xEE reads 0x55 on a Xenium; 0xF70F reads 0x11 on a 1 MB Aladdin) and
  shows that chip's banks. The drivers share one interface, `src/chip/chip.hpp`.
- **One boot kernel per chip.** OXOS's `make flashboot OMOS_CHIP=aladdin1mb`. A boot kernel on the wrong chip stops on its error screen:
  80 "No Xenium Found", or 86 "No Aladdin Found".
- **Booting the user bank** writes 0x06 to the register and restarts with the SMC's reset. The CPLD keeps the register until the power
  goes, so resets stay in the user bank, and a power-off returns to OMOS.
- **The guard** allows erase and program only in the user bank and the two settings sectors. The SST49LF080A has no software block locks;
  a write its WP#/TBL# pins refuse is reported as `PROTECTED BY THE CHIP`.
- Every chip fact, with the VHDL line or datasheet page it comes from: [`docs/aladdin.md`](docs/aladdin.md). What was decided where the
  brief left a choice: [`docs/m3_decisions.md`](docs/m3_decisions.md).

```sh
python3 -I tools/tests/run_tier.py standard --only boot,manager,settings,media   # the Aladdin cases run on the aladdin1mb profile
python3 -I tools/omos_pack.py --chip aladdin1mb --boot BOOT.bin --title apps/manager/build/OMOS/OMOS.iso --out omos_aladdin_1mb.bin
python3 -I tools/tests/xemu/harness.py xemu omos_aladdin_1mb.bin out/run --chip aladdin --serial --window   # boot it by hand
```
The packer writes `OUT.sha256` next to each image, and fails when the boot bank has less than 16 KiB free (both chips).

## Flash build numbers

Every image meant for flashing has a number, in its file name (`omos_xenium_2mb_v0.0.4.bin`, `omos_aladdin_1mb_v0.0.4.bin`)
and at the manager's top right, above the tabs (`OMOS 0.0.4`). The number lives in `VERSION`. `python3 -I tools/omos_handoff.py --bump`
moves it on, builds both chips' images into `out/flash/` and logs them in [docs/flash_builds.md](docs/flash_builds.md) with
their SHA-256s and commits. A number is never built twice. Development builds count up from 0.0.1; the first beta is 0.1.0
(`--set 0.1.0`).

## The flash tool: installing and updating OMOS from the console

`apps/flash_tool/` builds `omos_flash_vX.Y.Z.xbe` (XODK UI), which installs or updates OMOS on the chip from any dashboard: it identifies the chip, checks an image against its `.sha256` and manifest, writes only the sectors of
OMOS's own regions that differ, reads them back and restarts into OMOS. Its screen is laid out as the manager's, in the tool's own
colours: the chip and the console on the left, and INSTALL (its steps and the image list), CHIP and ABOUT tabs (LT and RT). When OMOS's
settings hold an EEPROM backup it asks, CANCEL first: keep it (writing OMOS never touches the settings), or remove it after the write; a
backup that is not a usable EEPROM, two conflicting ones, or the leftovers of an unfinished removal are named and can be erased. The
diagnostic (`apps/diag/`) has the same layout, with its report in BOARD, BANKS, FLASH and OMOS tabs. How to use it and what each message means:
[`docs/flash_tool.md`](docs/flash_tool.md). Choices made building it: [`docs/decisions.md`](docs/decisions.md) from 19.

| Part | Where | Licence |
|---|---|---|
| The shared library (drivers and guards, detection, settings, install, console bus, files) | `src/`, listed in `src/omos.mk` | GPL-2.0-or-later |
| The tool | `apps/flash_tool/` | GPL-2.0-or-later |
| Its xemu suite (every profile, thirteen cases each; the Xenium profiles also the six EEPROM backup questions) | `tools/tests/xemu/test_flash_tool.py` | GPL-2.0-or-later |

### The manifest

`omos_pack.py` writes `<image without .bin>.manifest.json` beside each image and its `.bin.sha256`:

```json
{
 "format": "omos-flash-manifest", "format_version": 1,
 "chip": "xenium",                 // or "aladdin1mb"
 "image_size": 2097152,
 "image_sha256": "...",            // as in the .sha256 file
 "omos_version": "0.0.9",          // also in the manager header's reserved bytes (offset 48)
 "settings_format": 1,             // the settings record's format version
 "owned": [                        // the only regions the tool writes
  {"name": "manager", "offset": 1048576, "size": 524288, "sha256": "..."},
  {"name": "boot bank", "offset": 1572864, "size": 262144, "sha256": "..."}
 ],
 "never_write": [                  // user banks, the recovery area, the settings sectors
  {"name": "user banks", "offset": 0, "size": 1048576}, ...
 ]
}
```

The tool refuses a manifest whose owned regions are not exactly the chip's own (`Chip::OwnedRegions`), and the hard guard's
install scope refuses any other write anyway. The host tests check the packer's region tables against the drivers'.
