<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS flash tool

`omos_flash_vX.Y.Z.xbe` (its version is OMOS's) installs or updates OMOS on the chip from the console itself, without PrometheOS Tools. Start it from
any dashboard or file manager (OMOS's own banks, a stock OXOS, PrometheOS, XeniumOS). It runs from the hard disk.

## What to copy

Put the tool and the image set for your chip in one folder, for example `E:\Apps\OMOS Flash\`:

| File | What |
|---|---|
| `default.xbe` | the tool (`omos_flash_vX.Y.Z.xbe` renamed, or keep its name if your dashboard starts any XBE); check it against its `.sha256` on the PC |
| `omos_xenium_2mb_vX.Y.Z.bin` or `omos_aladdin_1mb_vX.Y.Z.bin` | the image |
| `...bin.sha256` | its SHA-256 |
| `...manifest.json` | what the image holds and which parts of the chip OMOS owns |

All three files of a set are needed. The tool also looks in `E:\`, `E:\OMOS`, and on memory units (their top folder and
`\OMOS`).

## What it does

1. **Identifies the chip** and shows it with its flash, and the OMOS version already on it ("NONE" when there is no
   OMOS, "VERSION NOT RECORDED" for 0.0.8 and older).
2. **Lists the images for that chip**, newest first and marked. Images for another chip are not listed.
3. **Checks the chosen image before anything is written:** the whole image against its `.sha256`, the manifest against
   the image, each region against the manifest, and the chip and size against the chip fitted.
4. **Shows what will change:** the chip, the versions, each region with its size and how much of it differs. It warns
   on a downgrade, and when the image reads a different settings format from the one on the chip.
5. **Writes only OMOS's own regions:** the manager and the boot bank. Sectors that already match are skipped; each
   written sector is checked, and each region is read back against the manifest. User banks, the settings and the
   Xenium's recovery area are never written.
6. **Selects OMOS's boot bank** and offers a restart.

Every step goes into `omos_flash.log` beside the tool, or `E:\omos_flash.log` when that folder cannot be written.

Every question starts on its safe answer (NO, CANCEL, KEEP THE SETTINGS); B is the same as no.

## Messages

| Message | Meaning | What to do |
|---|---|---|
| NO CHIP OMOS INSTALLS ON: NO XENIUM OR ALADDIN FOUND: 0xEE READS .., 0xF70F READS .. | neither chip answered | check the chip is fitted and on; note the two values for a bug report |
| A 2 MB ALADDIN ...: NOT SUPPORTED YET | the 2 MB Aladdin (SST49LF160C, or its CPLD's ID 0x69) | not supported yet; nothing is written |
| AN ALADDIN, BUT ITS FLASH IS NOT THE 1 MB SST49LF080A | an Aladdin with another flash chip | not supported; note the ID shown |
| A XENIUM, BUT ITS FLASH DID NOT ANSWER AS A 2 MB CFI FLASH | the Xenium's flash did not identify itself | power-cycle and try again; nothing is written |
| NO OMOS IMAGES FOR THIS CHIP | no `omos_<chip>_v*.bin` in the places listed | copy an image set beside the tool |
| ... NO MANIFEST / NO .SHA256 (in the list) | a companion file is missing | copy all three files of the set |
| NO ....SHA256 BESIDE THE IMAGE: IT CANNOT BE CHECKED | the `.sha256` is missing | copy it; nothing was written |
| NO ....MANIFEST.JSON BESIDE THE IMAGE | the manifest is missing | copy it; nothing was written |
| THE IMAGE'S SHA-256 DOES NOT MATCH ITS .SHA256 FILE: THE IMAGE IS DAMAGED | the image changed since it was built (a bad copy) | copy it again; nothing was written |
| THE MANIFEST BELONGS TO ANOTHER IMAGE | the manifest and image are from different builds | copy the set again |
| THE IMAGE IS FOR A ... CHIP, BUT THIS CHIP IS A ... | the other chip's image (renamed?) | use the image made for this chip |
| THE MANIFEST'S REGION ... IS NOT ONE OF OMOS'S OWN / OVERLAPS ... | a manifest that would write somewhere OMOS does not own | refused for safety; use an image from an OMOS release |
| NOTHING TO WRITE | that version is already on the chip, byte for byte | nothing to do; restart if you like |
| WARNING: X IS OLDER THAN THE OMOS ON THE CHIP | a downgrade | answer YES only if you mean it |
| WARNING: THIS OMOS READS SETTINGS FORMAT N | the settings on the chip are another format | keep them (the default). If a newer OMOS wrote them, this one boots banks but changes nothing; a reset loses the bank names, auto-boot, and the other settings, and every bank except TSOP leaves the list; its space is reused for new images, and nothing is erased until then. A stored EEPROM backup is kept when this OMOS can read it; the tool says when it cannot |
| WRITING OMOS: DO NOT POWER OFF | the write is running: the phase, the region and the sector are shown | wait for the bar to finish, twice: the write, then the reading back |
| WRITING FAILED: ... FAILED AT SECTOR 0x...... | a sector would not erase or program | do not restart; try again, or write the image another way (PrometheOS Tools, a programmer); send `omos_flash.log` |
| OMOS X IS ON THE CHIP | written and read back | restart |
| RESTART NOW | a warm reset: both chips keep the bank just selected, so OMOS starts | the usual choice |
| POWER OFF AND ON | a power cycle: the chip starts its power-on bank | OMOS's boot bank, unless the Xenium's recovery switch is on or the Aladdin's pads choose another bank |

## When something goes wrong

A failed write leaves user banks and settings untouched: the guard refuses every write outside OMOS's regions. The
tool writes the manager before the boot bank, and the console keeps running the tool from memory, so the usual cure
is to choose the image again (TRY ANOTHER IMAGE? YES) before restarting. A console restarted after a failed write may
show OMOS's damaged-title error; start a dashboard another way (the Xenium's recovery switch boots its recovery bank,
which the tool never writes) and run the tool again.
