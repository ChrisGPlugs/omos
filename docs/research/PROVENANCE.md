<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS provenance: index

Where OMOS's ideas, technical facts and outside code came from. Two documents cover the research workstreams in
detail; this index adds short entries for the parts they don't cover. Code that is actually included, with its
licence and revision, is listed in [`THIRD_PARTY_NOTICES.md`](../../THIRD_PARTY_NOTICES.md); OMOS itself is
GPL-2.0-or-later (decision 54 in [`docs/decisions.md`](../decisions.md)).

## The provenance documents

- [Xenium and OpenXenium research provenance and acknowledgements](XENIUM_OPENXENIUM_PROVENANCE.md): the Xenium-family
  hardware and CPLD behaviour, the Xenium flash driver, the xemu profiles, the settings and EEPROM-backup storage,
  and the recovery firmware and payloads.
- [EEPROM and HDD libraries provenance and acknowledgements](EEPROM_HDD_LIBRARIES_PROVENANCE.md): the EEPROM and hard
  disk security libraries and their lineage (ConfigMagic and XKUtils, the ATA standards, XODK).

## Other areas

**The OXOS FLASHBOOT kernel fork.** OMOS's boot bank runs OXOS ([kooscode/oxos](https://github.com/kooscode/oxos),
by kooscode and the OXOS contributors, GPL-2.0) built with `FLASHBOOT=1`. The fork is
[ChrisGPlugs/oxos](https://github.com/ChrisGPlugs/oxos); the images 0.0.12 to 0.0.14 are built from branch
`omos/xenium-2bl-priming` at `b27a198`, which is upstream `v0.6.10` (`aac0ba8`) plus ten commits, and each image's
commit is in [`docs/flash_builds.md`](../flash_builds.md). What the fork changes, all behind `FLASHBOOT=1` apart from
a fix to the unit-test script's toolchain probe: the 2BL copies the packed OMOS title from the chip's flash into RAM,
checks its SHA-256 and unpacks it (`OMOS_CHIP` picks the Xenium or the 1 MB Aladdin, with the Xenium's verified
bank selection); the kernel boots that title as an in-RAM disc with no hard disk, keeps the DVD drive usable, limits
the cold boot's disk detection to 5 s, drops the splash's button hints and shows OMOS's error screens (80-89). The
fork's new files carry `SPDX-License-Identifier: GPL-2.0-only`; a stock build is unchanged.

**Aladdin 1 MB support.** OMOS supports the 1 MB Aladdin XT on its stock CPLD,
[Team-Resurgent/Aladdin-Lattice](https://github.com/Team-Resurgent/Aladdin-Lattice) (by bennydiamond, hosted by Team
Resurgent, LGPL-3.0; build `1MB_LPCmod_OSSupport`). OMOS only talks to the CPLD's registers, as its published VHDL
describes them; the CPLD is not modified and none of its code is in OMOS. Details: [`docs/aladdin.md`](../aladdin.md).

**Modxo (planned).** Support for [Modxo](https://github.com/Team-Resurgent/Modxo) (Team Resurgent; originally by Shalx,
[shalxmva/modxo](https://github.com/shalxmva/modxo), now archived, BSD-2-Clause) is planned, not built. OMOS will follow Modxo's [`BRANDING.md`](https://github.com/Team-Resurgent/Modxo/blob/main/BRANDING.md) when it
names or shows Modxo.

**The flash tool (method credit).** `omos_flash` keeps the user's banks and settings when it updates OMOS:
behaviour of PrometheOS Tools (part of PrometheOS, Team Resurgent;
[PrometheOS-Firmware](https://github.com/Team-Resurgent/PrometheOS-Firmware)); no code used. Details: [`docs/flash_tool.md`](../flash_tool.md).

**libfatx (candidate).** [libfatx](https://github.com/XboxDev/fatx) (Matt Borgerson, now hosted by XboxDev; GPL-2.0-or-later) is the
candidate for formatting FATX partitions. It is not integrated: no file, path or submodule of it is in the
repository. If it is adopted, the revision is pinned and recorded in `THIRD_PARTY_NOTICES.md`.

**XBlast RAM tests (planned).** A memory test following XBlast OS's
([bennydiamond/lpcmod_os](https://github.com/bennydiamond/lpcmod_os), GPL-2.0) is planned, not built.

**Cromwell (candidate).** [Cromwell](https://github.com/XboxDev/cromwell) (Xbox Linux and XboxDev contributors,
GPL-2.0) is a candidate foundation for an independent recovery ROM; nothing is adopted. See section 4 of the Xenium
document.
