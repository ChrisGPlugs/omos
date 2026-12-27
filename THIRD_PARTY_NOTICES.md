<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Third-party notices

OMOS is licensed under GPL-2.0-or-later ([`LICENSE`](LICENSE)). Code from other projects keeps its own licence and
notices, listed here. The file-by-file record is [`docs/licensing/inventory.md`](docs/licensing/inventory.md).
The code is GPL-2.0-or-later; the research specifications in [`docs/research/specs/`](docs/research/specs/) are CC BY 4.0 ([their licence](docs/research/specs/LICENSE)).

## 1. Code included

| Project | Authors | Licence | Files | Upstream revision |
|---|---|---|---|---|
| XODK, the open SDK for Xbox titles ([github.com/kooscode/xodk](https://github.com/kooscode/xodk)) | XODK contributors | MIT | `src/install/install.cpp`: the 8-line `Format()` helper, the same as the one in XODK's `tests/title_helpers/main.cpp` (credited where it stands) | XODK 56399f3 (unchanged in v0.1.15) |

No other project's code is in this repository's source. Built OMOS images also contain, outside this repository:

| Project | Licence | Where | Source |
|---|---|---|---|
| OXOS, the open Xbox BIOS and kernel, with OMOS's `FLASHBOOT=1` fork | GPL-2.0 | the boot bank in every OMOS flash image | [github.com/ChrisGPlugs/oxos](https://github.com/ChrisGPlugs/oxos), branches `omos/flashboot*` and `omos/xenium-2bl-priming`; the commit used by each image is in [`docs/flash_builds.md`](docs/flash_builds.md) |
| XODK and the libraries it ships (SDL3, picolibc, libc++ and others) | MIT, and each library's own (see XODK's `THIRD_PARTY.md` and `LICENSES/`) | every OMOS title (manager, flash tool, diagnostic) | [github.com/kooscode/xodk](https://github.com/kooscode/xodk); the titles are built with its v0.1.15 release (0.1.0 to 0.1.2 with ChrisGPlugs/xodk, branch `reproducible-builds`) |

A released flash image carries a GPL-2.0 notice and a pointer to OXOS's source at the commit it was built from.

## 2. Methods and research (no code copied)

Sources of ideas and technical facts; no code from them is in OMOS. The [provenance index](docs/research/PROVENANCE.md)
links the documents.

- Team Xodus, the original Xenium and XeniumOS: compatibility target (banks, recovery, settings area): [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 2 and 4.
- OpenXenium (Ryzee119 and contributors), its published CPLD VHDL: registers, bank selection, LED: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 2 and 4.
- AMD Am29LV160M and Spansion/Infineon S29AL016J datasheets: flash commands, geometry, protection: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 4 and 8.
- xemu, XQEMU, QEMU and Team Resurgent's ResEmu-X: background to OMOS's xemu profiles: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 2 and 4.
- Cromwell (Xbox Linux, XboxDev): candidate recovery-ROM foundation, not adopted: [provenance index](docs/research/PROVENANCE.md); [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), section 4.
- Team Assembly's ConfigMagic and XKUtils (UNDEAD, Yoshihiro, SpeedBump, MrUel, Martin Gerdes, the Xbox-Linux Team): EEPROM and hard disk security lineage: [libraries provenance](docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md), section 2.
- The ATA command-set standards and FIPS PUB 180-1 (SHA-1): [libraries provenance](docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md), section 3.
- XODK and its nxdk lineage: the title environment: [libraries provenance](docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md), section 4.
- OXOS (kooscode): the FLASHBOOT kernel fork, built into images (section 1): [provenance index](docs/research/PROVENANCE.md). Its upload server
  (its specification 31) is the model for the manager's web page and requests, and its exFAT notes for reading exFAT sticks: designs followed, no code taken.
- The protocols' and formats' published specifications: HTTP/1.1 (RFC 9112), SNTP (RFC 4330), Microsoft's FAT and exFAT specifications, UEFI (GPT).
- The Aladdin-Lattice CPLD (bennydiamond, Team Resurgent): its registers, CPLD unmodified: [provenance index](docs/research/PROVENANCE.md).
- PrometheOS Tools (Team Resurgent): the keep-user-data update behaviour of the flash tool: [provenance index](docs/research/PROVENANCE.md).
- Modxo (Team Resurgent), planned, under its branding rules: [provenance index](docs/research/PROVENANCE.md).
- libfatx (Matt Borgerson), candidate FATX formatter, not integrated: [provenance index](docs/research/PROVENANCE.md).
- XBlast OS (bennydiamond), planned RAM tests: [provenance index](docs/research/PROVENANCE.md).

Tools the tests run, not part of OMOS: `mtools` (GPL-3.0-or-later) makes and checks the FAT test sticks.

## 3. Interfaces determined by observation

Behaviour measured on hardware or in OMOS's own tests, not taken from any code:

- Xenium bank selection, including the legacy OpenXenium stale-read failure and its guarded selection: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 4 and 5.
- The flash chips' sector maps and protection on genuine and OpenXenium boards: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 4 and 5.
- Recovery-mode flash command access and the legacy recovery loader (E: load, entry address, 2 MiB tested): [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 4 and 5.
- The three settings sectors' program, erase and restore qualification: [Xenium provenance](docs/research/XENIUM_OPENXENIUM_PROVENANCE.md), sections 4 and 5.
- What OMOS's EEPROM and hard disk security libraries add to the earlier tools (validation, read-back, checked ATA states): [libraries provenance](docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md), section 5.
