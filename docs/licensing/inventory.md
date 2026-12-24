<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Licence inventory

Every file tracked on `omos/licensing` (based on dev e87bdd8), as of 2026-12-21: where it came from, its licence and
header now, and what it can become when OMOS is relicensed.

**Updated 2026-12-22 for the test layout (decision 59):** the file table and `inventory.csv` drop the removed test scripts
(`tools/omos_*_test.py`, the xemu helpers, `tests/titles/m1_test`), add the new test files, and follow `eepromhw` and `hddhw` to
`tests/hardware/`. Every new file is written for OMOS under GPL-2.0-or-later; the summary below still counts the files of 2026-12-21.

**Updated 2026-12-22 for the published research specifications (decision 60):** the twelve files in
`docs/research/specs/` are CC BY 4.0 (eleven written for OMOS's research, and the Creative Commons legal code).

**Since decision 54 (2026-12-21) OMOS is GPL-2.0-or-later.** The sections below record the state the relicence
started from (all MIT); the file table and `inventory.csv` show each file's licence after it. The same rows, with first and last commit, commit count
and authors, are in [`inventory.csv`](inventory.csv). Decision 53 in [`../decisions.md`](../decisions.md) records this
inventory and what it leaves to the owner.

## Summary

- **122 tracked files**, all written for OMOS, all MIT, `SPDX-FileCopyrightText: 2026 OMOS contributors` or the
  repository's MIT `LICENSE`. The files without an SPDX header are data or config: `.gitignore`, `VERSION`,
  `LICENSE`, `tools/hooks/allowlist`, the two logo PNGs and `inventory.csv`.
- **One author.** Every commit in every branch and tag (124, this one included) is by the owner's account (DudeyDaddy,
  `159440387+ChrisGPlugs@users.noreply.github.com`), with `Co-Authored-By: Claude` trailers (Claude Code run under
  the owner's account). No pull request from anyone else was merged; no `Signed-off-by` from anyone else. **No
  outside contribution needs an author's agreement.**
- **Nothing blocks a relicence of the tracked files.** The owner holds the copyright of all of them. What needs a
  decision is listed at the end.
- **Target licence: not chosen yet.** The `proposed` column says what each file may become; the choice is the owner's.

## Groups

| Group | Files | Licence now | After the relicence |
|---|---|---|---|
| OMOS original code, tests, tools and documents | 122 (all) | MIT, OMOS contributors | the owner's chosen licence |
| OXOS FLASHBOOT fork files | **none in this repository** | — | — |
| XODK-derived files | **none whole**; one 8-line helper in `src/install/install.cpp` matches XODK (below) | MIT | keep MIT for that helper, or rewrite it |
| Other third party | **none**: only facts and published test vectors (below) | — | — |
| Build outputs that should not be tracked | **none tracked** (`build/`, `out/`, ISOs, images are ignored: [`../repo_hygiene.md`](../repo_hygiene.md)) | — | — |

**OXOS's FLASHBOOT work** lives in the owner's public OXOS fork (github.com/ChrisGPlugs/oxos, branches
`omos/flashboot`, `omos/flashboot-0.6.10`, `omos/flashboot-0.6.10-final`, `omos/xenium-2bl-priming`), under OXOS's
GPL-2.0 and headers; OMOS only builds it (`src/omos.mk`, `tools/tests/xemu/harness.py`, `tools/omos_handoff.py`) and
records which OXOS commit each flash image used ([`../flash_builds.md`](../flash_builds.md)). It stays under OXOS's
licence. **The flash images** (to be committed under `releases/`, decision 52) contain that GPL-2.0 boot bank, so
each released image needs OXOS's source at the recorded commit to stay available (the fork is public) and a GPL-2.0
notice beside the image.

**XODK** (MIT) is linked, not copied: the apps are XODK titles and use `xodk::ui`; the manager needs the owner's XODK
fork branch with `console::memory_units` (public, github.com/ChrisGPlugs/xodk).

**The xemu device models** (`modchip-xenium`, `modchip-aladdin`) are in Team Resurgent's xemu fork (LGPL-2.1+), not
here.

## Code-copy check

OMOS's 100 tracked source files (C, C++, Python, assembler, linker scripts, Makefiles) were compared with OXOS (all
branches as checked out), XODK (source and SDK 0.1.14), Aladdin-Lattice (VHDL) and the xemu fork's `hw/xbox`: runs of
6 or more consecutive normalised non-trivial lines shared with an upstream file. Also searched: copyright notices,
URLs, "copied/adapted/based on" notes.

| OMOS file | Lines | Matches | Assessment |
|---|---|---|---|
| `src/bank_change/bank_change.cpp` | GPL-2.0-or-later | written for OMOS | decision 62 |
| `src/bank_change/bank_change.hpp` | GPL-2.0-or-later | written for OMOS | decision 62 |
| `src/install/install.cpp` | 43-50 | XODK `tests/title_helpers/main.cpp` (MIT) | an 8-line `Format()` (vsnprintf into a `std::string`), the same in both; MIT, so compatible with any licence that keeps MIT's notice for it |
| `tests/host/run_shares.py` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/sha1.hpp` | 31-41 | OXOS `kernel/src/crypto/crypto.cpp` (GPL-2.0), OXOS `tests/conformance_title/title_helpers.cpp` | the FIPS 180-4 round loop (the standard's `f`/`k` table and update order); names and the rest differ, and the file cites FIPS 180-4 and RFC 2104. Host-test code only, never shipped |

- No copyright notice but OMOS contributors' in any tracked file. URLs: the credited projects (OXOS, XODK,
  OpenXenium, Aladdin-Lattice), xboxdevwiki.net's FATX and hard drive pages (facts), the SVG namespace.
- **Facts and published vectors, not code:** RFC 2202 HMAC-SHA1 vectors (`tests/host/test_hdd.cpp`,
  `tests/titles/libprobe/main.cpp`), the chips' CFI tables from their datasheets (`tests/host/sim_xenium.hpp`),
  FATX and partition layout from xboxdevwiki.net (`tools/omos_media.py`, since 2026-12-22 part of `tools/tests/xemu/harness.py`).
- **Not compared, not available locally:** OpenXenium (VHDL; OMOS drives its registers, credited), fatx, Modxo. The
  only Modxo copy on this machine is inside a PrometheOS download, which OMOS's rules keep out of reach; it was not
  opened.
- **History only:** before decision 46's relayout (3037d5e), the manager held `canvas.cpp/.hpp` and `pad.cpp/.hpp`
  copied from XODK Dash (MIT; 2025 Ryan Wendland, 2026 XODK contributors) and `debug_font.inc` (Zlib, SDL; glyphs
  public domain), each with its own header. They are not in the tree; publishing this repository's history publishes
  them under those (compatible) licences. `README.md` line 122 still credits them: stale.
- **libfatx is not vendored** (no file, path or submodule in any ref; no `.gitmodules`): it stays a candidate. **No
  XKUtils or Config Magic code** in any ref: the only mentions are the hygiene policy's list of private archives and
  libraries decision L29's list of tools that set the generic master password. The EEPROM and hard disk libraries were
  written from OXOS's specifications 02 and 03 ([`../libraries_plan.md`](../libraries_plan.md)).

## Ignored folders (stay untracked for this release)

| Folder | Holds |
|---|---|
| `xenium_tests/` (28 folders) | the hardware diagnostics (bank control, command access, flash erase/program/restore, LPC address, sector protection, recovery sectors, settings sectors on each board) as XODK titles with sources, builds, ISOs, reports and logs; and, moved here from the top on 2026-12-21, the four recovery proofs of concept below |
| `xenium_tests/xenium_omos_full_recovery_install/` | the recovery install proof of concept: payload sources (`probe.S`, `restore.c`, `ata.c`, `logger.c`, `sha256.c`, `constants.h`, `manifest.h`, `payload.ld`), `pack.py`, `build.sh`, host tests, two packed `RECOVERY.BIN` payloads, their disassembly and symbol listings, test reports and hardware logs |
| `xenium_tests/xenium_recovery_2mib_loader_diag/` | the 2 MiB recovery loader diagnostic: payload and emulation sources, a packed and a verified 2 MiB `recovery.bin`, a native test build, disassembly, verification reports, logs |
| `xenium_tests/xenium_recovery_boot_cycle_diag/` | the recovery boot-cycle probe: sources, host tests, reference and verified probe images, disassembly, reports, a log |
| `xenium_tests/xenium_recovery_manager_cycle_diag/` | the same probe for the manager cycle |
| `diag/` | build output only (an old diagnostic build: XBE, EXE, ISO, objects); `apps/diag/` is the tracked source |
| `docs/research/` | OXOS technical specifications 01-03 for XODK 0.1.14 (three .docx and a README); the three provenance documents are the only tracked files here (decision 55) |
| `xenium research/` | specifications, addenda, plans, reports and briefs; 17 research checkpoints with verification reports, logs, packaged diagnostics (zip) and payload images; draft provenance documents; superseded versions |

xenium research/ (ignored) holds private research material, including recovery analysis files and archives; never tracked, never published.
Confirmed by the owner (2026-12-21): `pc-assembly-disassembly.txt` and `verified-diagnostic.bin` in its checkpoints' `recovery_validation/` are from OMOS's own diagnostic build, disassembled to check it before deploying; no proprietary material.

- **A future recovery release would need** the payload sources of `xenium_tests/xenium_omos_full_recovery_install/` (and the
  loader and cycle probes it builds on), their host tests and `pack.py`/`build.sh`, the recovery firmware and payload
  specification (`xenium research/Recovery scope doc/`, v0.4) and the recovery provenance. Those sources have **no
  SPDX or licence header yet** (none of the four recovery folders' 56 sources has one; of the other 306 sources in
  `xenium_tests/`, 130 carry MIT, OMOS contributors and 176 have none), and `sha256.c` in two of them has no stated
  origin: check both before they come in. Packed images,
  disassembly listings, verification reports and logs stay out.
- **Disassembly listings** (reported by path, not opened): every one sits beside the sources, linker script and
  symbol listing it was built from, which points to OMOS's own payloads, not a proprietary image:
  `xenium_tests/xenium_omos_full_recovery_install/install-disassembly.txt`, `.../preflight-disassembly.txt`,
  `xenium_tests/xenium_recovery_2mib_loader_diag/build/static-disassembly.txt`, `xenium_tests/xenium_recovery_boot_cycle_diag/static-disassembly.txt`
  and `verified/disassembly.txt`, the same two in `xenium_tests/xenium_recovery_manager_cycle_diag/`, and the same pair in
  `xenium_tests/xenium_recovery_bank6_diag/`, `..._bank6_cycle_diag/`, `..._os_cycle_diag/` and
  `..._second_sector_mode_cycle_diag/`. **Confirmed by the owner (2026-12-21):** `xenium research/Research checkpoints/*/recovery_validation/pc-assembly-disassembly.txt`
  (one file, SHA-256 `97dacb79245f67960213323496b0a150ec212ebf7dbf57903af1b18bd6406ac2`, 19835 bytes, in eleven
  checkpoints) sits beside `verified-diagnostic.bin` and the diagnostics' zips, with no sources: it is the
  diagnostic payload's, as the owner confirmed (above).

## Needs the owner's decision

1. The target licence.
2. `src/install/install.cpp`'s `Format()`: keep it under MIT with XODK's notice, or rewrite it.
3. `tests/host/sha1.hpp`: the round loop's likeness to OXOS's GPL-2.0 SHA-1 is the standard's structure; keep, or
   rewrite it in another form to remove any doubt.
4. Released flash images: a GPL-2.0 notice and a pointer to OXOS's source at the recorded commit beside each.
5. `README.md` line 122: drop the stale XODK Dash credit.
6. Confirm `pc-assembly-disassembly.txt` in the research checkpoints is of OMOS's own diagnostic. (Done: the owner confirmed it, 2026-12-21.)

## Files

| Path | Licence | Origin | Notes |
|---|---|---|---|
| `.gitignore` | GPL-2.0-or-later | written for OMOS |  |
| `LICENSE` | GPL-2.0 (licence text) | written for OMOS | the verbatim GPL-2.0 text from gnu.org (decision 54) |
| `Makefile` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `README.md` | GPL-2.0-or-later | written for OMOS | written for OMOS; line 122 still credits canvas/pad/font copied from XODK Dash, files removed in 3037d5e |
| `THIRD_PARTY_NOTICES.md` | GPL-2.0-or-later | written for OMOS |  |
| `VERSION` | none (data/config file); GPL-2.0-or-later (repository licence) | written for OMOS |  |
| `apps/diag/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `apps/diag/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/flash_tool/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `apps/flash_tool/images.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/flash_tool/images.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/flash_tool/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/banks.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/banks.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/omos_logo.svg` | GPL-2.0-or-later | generated | generated by apps/splash/make_omos_splash.py |
| `apps/manager/omos_logo_480.png` | none (data/config file); GPL-2.0-or-later (repository licence) | generated | generated: rendered from omos_logo.svg (how is not recorded) |
| `apps/manager/omos_logo_720.png` | none (data/config file); GPL-2.0-or-later (repository licence) | generated | generated: rendered from omos_logo.svg (how is not recorded) |
| `apps/manager/screen.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/screen.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/manager/version.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `apps/splash/make_omos_splash.py` | GPL-2.0-or-later | written for OMOS |  |
| `apps/splash/omos_splash.svg` | GPL-2.0-or-later | generated | generated by apps/splash/make_omos_splash.py |
| `docs/aladdin.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/decisions.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/flash_builds.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/flash_tool.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/libraries_brief.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/libraries_decisions.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/libraries_plan.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/licensing/inventory.csv` | none (data/config file); GPL-2.0-or-later (repository licence) | written for OMOS |  |
| `docs/licensing/inventory.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/licensing/public_release_checklist.md` | GPL-2.0-or-later | written for OMOS | step 6 gate |
| `docs/licensing/publish_plan.md` | GPL-2.0-or-later | written for OMOS | step 6 gate |
| `docs/m3_decisions.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/repo_hygiene.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md` | GPL-2.0-or-later | written for OMOS (the owner, AI-assisted) | provenance; Draft 1.4 of 2026-12-21 |
| `docs/research/PROVENANCE.md` | GPL-2.0-or-later | written for OMOS | provenance index (decision 55) |
| `docs/research/XENIUM_OPENXENIUM_PROVENANCE.md` | GPL-2.0-or-later | written for OMOS (the owner, AI-assisted) | provenance; version 0.3 of 2026-12-21; 0.4 of 2026-12-22 links the published specifications (decision 60) |
| `docs/research/specs/FINDINGS.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/LICENSE` | CC BY 4.0 legal code | Creative Commons, verbatim | the licence of docs/research/specs/ (decision 60) |
| `docs/research/specs/README.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/blackice_flash_write_qualification.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/blackice_recovery_sector_write_qualification.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/implementation_specification.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/recovery_command_access.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/recovery_firmware_and_payload.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/recovery_installation_policy.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/settings_rollback_workflow.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/settings_sector_qualification.md` | CC-BY-4.0 | written for OMOS research | published research specification (decision 60) |
| `docs/research/specs/xemu_xenium_profiles_report.md` | CC-BY-4.0 | written for OMOS research | published research report (decision 60) |
| `docs/settings_format.md` | GPL-2.0-or-later | written for OMOS |  |
| `docs/testing.md` | GPL-2.0-or-later | written for OMOS | testing notes (decision 57) |
| `docs/testing_audit.md` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `src/aladdin/aladdin.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/aladdin/aladdin.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/chip/chip.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/chip/chip.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/chip/detect.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/console/console.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/console/console.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/console/adapter.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/console/adapter.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/eeprom.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/eeprom.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/service.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/eeprom/service.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/facts/facts.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/facts/facts.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/files/files.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/files/files.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/console/adapter.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/console/adapter.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/hdd_security.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/hdd_security.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/operations.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/hdd_security/operations.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/install/install.cpp` | GPL-2.0-or-later | written for OMOS (one small helper matches XODK) | OMOS original; credited in a comment and THIRD_PARTY_NOTICES.md; its 8-line Format() helper (vsnprintf into a string) is the same as the one in XODK's tests/title_helpers/main.cpp (MIT) |
| `src/install/install.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/layout/layout.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/layout/layout.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/omos.mk` | GPL-2.0-or-later | written for OMOS |  |
| `src/report/report.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/report/report.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/secure/secure.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/secure/secure.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/settings/settings.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/settings/settings.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/tool/tool.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/tool/tool.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/xenium/xenium.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `src/xenium/xenium.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/hardware/eepromhw/Makefile` | GPL-2.0-or-later | written for OMOS | moved from `tests/titles/eepromhw/Makefile` (decision 59) |
| `tests/hardware/eepromhw/main.cpp` | GPL-2.0-or-later | written for OMOS | moved from `tests/titles/eepromhw/main.cpp` (decision 59) |
| `tests/hardware/hddhw/Makefile` | GPL-2.0-or-later | written for OMOS | moved from `tests/titles/hddhw/Makefile` (decision 59) |
| `tests/hardware/hddhw/main.cpp` | GPL-2.0-or-later | written for OMOS | moved from `tests/titles/hddhw/main.cpp` (decision 59) |
| `tests/host/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/check_fatx_names.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/check_manifest_regions.py` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/check_settings_format.py` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/fake_xodk/input/usb/front_port.h` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/fake_xodk/input/usb/usb_host.h` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/fake_xodk/runtime/kernel/kernel.h` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/fake_xodk/windows.h` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/helpers.hpp` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/sha1.hpp` | GPL-2.0-or-later | written for OMOS | written for OMOS from FIPS 180-4 / RFC 2104; its 80-round loop shares 11 normalised lines with OXOS's kernel/src/crypto/crypto.cpp (GPL-2.0): the standard's own round structure, different names |
| `tests/host/sha256.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/sim_aladdin.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/sim_xenium.hpp` | GPL-2.0-or-later | written for OMOS | written for OMOS; the AMD and Spansion CFI tables are the chips' datasheet values |
| `tests/host/test.hpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_aladdin.cpp` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/test_bank_change.cpp` | GPL-2.0-or-later | written for OMOS | decision 62 |
| `tests/host/test_eeprom.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_eeprom_service.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_hdd.cpp` | GPL-2.0-or-later | written for OMOS | written for OMOS; RFC 2202 HMAC-SHA1 test vectors; a synthetic 16-byte key (decision 52) |
| `tests/host/test_install.cpp` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/test_main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_memory_units.cpp` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tests/host/test_report.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_settings.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_settings_backup.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/host/test_xenium.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/eepromtest/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/eepromtest/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/hddtest/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/hddtest/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/libprobe/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/libprobe/main.cpp` | GPL-2.0-or-later | written for OMOS | written for OMOS; RFC 2202 HMAC-SHA1 test vectors |
| `tests/titles/xenium_driver_test/Makefile` | GPL-2.0-or-later | written for OMOS |  |
| `tests/titles/xenium_driver_test/main.cpp` | GPL-2.0-or-later | written for OMOS |  |
| `tools/hooks/allowlist` | GPL-2.0-or-later | written for OMOS |  |
| `tools/hooks/pre-commit` | GPL-2.0-or-later | written for OMOS |  |
| `tools/omos_handoff.py` | GPL-2.0-or-later | written for OMOS |  |
| `tools/omos_pack.py` | GPL-2.0-or-later | written for OMOS |  |
| `tools/omos_settings.py` | GPL-2.0-or-later | written for OMOS |  |
| `tools/tests/run_tier.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/harness.py` | GPL-2.0-or-later | written for OMOS | decision 59; holds what `omos_xemu.py`, `omos_pad.py`, `omos_media.py` and `omos_test_images.py` were: FATX and retail partition layout from xboxdevwiki.net (facts, linked) |
| `tools/tests/xemu/test_bank_power_cut.py` | GPL-2.0-or-later | written for OMOS | decision 62 |
| `tools/tests/xemu/test_boot.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_boot_time.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_diag.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_eeprom_backup.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_flash_tool.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_harness.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_hdd_security.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_kernel_contract.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_manager.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_media.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_power_cut.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_reproducible.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_settings.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
| `tools/tests/xemu/test_xenium_driver.py` | GPL-2.0-or-later | written for OMOS | decision 59 |
