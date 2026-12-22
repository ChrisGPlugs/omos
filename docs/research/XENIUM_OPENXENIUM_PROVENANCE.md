<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS — Xenium and OpenXenium research provenance and acknowledgements

**Version:** 0.4 (draft for review)  
**Date:** 22 December 2026 (0.4: section 6 links the published specifications)  
**Scope:** The Xenium and OpenXenium research workstream only: hardware and CPLD behaviour, the Xenium-family OMOS flash driver, corresponding Xemu compatibility models, Xenium-family settings and EEPROM-backup storage, and resident recovery firmware and recovery payloads. This is not a project-wide OMOS research provenance or a complete third-party dependency register.

## 1. Foreword

OMOS builds on a remarkable history of original Xbox development, reverse engineering and preservation. It would not be possible without the people who designed the original hardware, documented its behaviour, created open replacements, and kept the platform accessible to developers long after its commercial life.

We are particularly grateful to **Team Xodus**, the original Xenium hardware and XeniumOS developers; **Ryzee119** and the OpenXenium contributors for making a compatible hardware and CPLD design available for the community to study and build; and the broader Xbox homebrew, modchip and emulator communities.

The objective of this Xenium and OpenXenium research is not to claim the invention of the Xenium architecture or to reproduce somebody else's software wholesale. It is to understand existing hardware and recovery interfaces, establish their behaviour through repeatable experiments, and use that knowledge to build and maintain a replacement modchip operating system and recovery solution.

This document records where the ideas and technical facts specific to this Xenium research workstream came from. It distinguishes public prior work from measurements made during the OMOS investigation and from new engineering decisions. It is not a claim of clean-room development, nor an assertion that no third-party code is present in the eventual implementation.

## 2. People and projects that made this work possible

| Contributor or project | Acknowledgement and relationship to OMOS |
|---|---|
| **Team Xodus and the original Xenium/XeniumOS developers** | Established the original modchip architecture: banked BIOS storage, on-chip modchip OS, user configuration, recovery selection and recovery-file workflow. Their original hardware and firmware were the compatibility targets studied in this investigation. [1, 2] |
| **Ryzee119, OpenXenium and contributors** | Published an open compatible hardware and CPLD implementation, including the LPC decoding, bank selection and register behaviour that were central reference material for our investigation. This is a direct technical acknowledgement, not merely a general community credit. [3, 4] |
| **Ryzee119 and Xenium-Tools contributors** | Made useful open tooling available for the Xenium family. Acknowledge the earlier modchip identification, installation and maintenance ecosystem; no claim is made here that OMOS incorporates any of its implementation. [5] |
| **Team Resurgent and PrometheOS contributors** | Continued the tradition of community-maintained modchip operating systems and demonstrated modern support for multiple Xbox modchips. PrometheOS is a relevant contemporary precedent explicitly named in the implementation specification, not the source of the measured hardware contract or evidence that its firmware code was reused. [6] |
| **Team Resurgent emulator contributors** | Developed the Xenium-capable emulator fork that forms part of the background to the OMOS Xemu work. The fork is now published as ResEmu-X; earlier documentation referred to Team-Resurgent/xemu. Credit their existing emulation work separately from PrometheOS. [7] |
| **Matt Borgerson, espes, Jannik Vogel (JayFoxRox), XQEMU, Xemu and QEMU contributors** | Established and advanced Xbox emulation and its underlying machine-emulation infrastructure. The OMOS emulator specification targets an existing Xemu fork rather than claiming to create Xbox or Xenium emulation from scratch. [8, 9, 10] |
| **Xbox Linux, Cromwell and XboxDev contributors** | Pioneered alternative boot firmware, Xbox hardware documentation and open development. Cromwell is an important historical boot-firmware precedent and is a possible foundation to evaluate for an independent recovery ROM. Actual adoption has not been established by the research specification. [11] |
| **OpenXDK, nxdk and the XboxDev development community** | Made open Xbox development practical. OpenXenium's own acknowledgements recognise nxdk. Their contribution is part of the enabling ecosystem; this document does not infer an OMOS production dependency from that history. [3, 12] |
| **kooscode and the XODK/OXOS contributors** | The OMOS boot bank on these chips runs OMOS’s FLASHBOOT fork of the OXOS kernel (kooscode/oxos, GPL-2.0). On every boot it copies the OMOS manager from chip flash into RAM, checks its SHA-256 and starts it. The OMOS changes are confined to that FLASHBOOT build option. The manager itself is built with XODK (kooscode/xodk, MIT). The Xenium driver and recovery algorithms do not originate in either project. [13, 14] See docs/research/PROVENANCE.md for the kernel fork's details. |
| **AMD, Spansion and Infineon documentation teams** | Published the NOR device specifications used to establish identities, sector geometry, commands, protection queries and completion/error behaviour. The flash protocol is established technology and should not be attributed to OMOS. [15, 16] |
| **Microsoft's original Xbox engineering team; Intel LPC designers; console hardware preservation and documentation communities** | Created the platform, interfaces and storage conventions being studied, and helped preserve knowledge of them. The ConsoleMods Wiki and XboxDev community provide helpful historical context. OpenXenium also acknowledges earlier LPC and Xbox reverse-engineering work. [2, 3, 17] |
| **ChrisGPlugs, OMOS project owner and hardware researcher** | Defined project goals and design priorities, supplied and operated the test hardware, performed programming and cold-power experiments, checked boot and settings retention, and directed the application of the findings to OMOS and Xemu. [18, 19] |

OpenXenium itself credits the Intel LPC specification, nxdk, the AladdinLCD CPLD LCD-driver project, the LPC Analyser Plugin and Matt Borgerson’s *Deconstructing the Xbox Boot ROM*. We recognise that earlier chain of research as well, without implying these were all directly consulted or incorporated by OMOS. [3]

The project also owes thanks to everyone who has published schematics, firmware knowledge, toolchains, repair instructions, test results and documentation for the original Xbox, including contributors whose names we have not yet been able to identify individually.

## 3. How to read the technical provenance

- **Prior art / compatibility:** interfaces and conventions inherited from existing hardware or software.
- **Published source / documentation:** a specific public source consulted for technical details.
- **OMOS investigation:** findings from hardware experiments, static analysis of existing firmware, or host-side validation conducted as part of this research. This does not establish historical priority or imply that nobody previously knew the same fact.
- **OMOS design:** a project decision, adaptation or combination of established techniques, rather than a claim to invention. A specification is not proof that production code has been implemented or qualified.
- **Ecosystem acknowledgement:** related historical or contemporary work that deserves credit, without asserting a direct dependency or transfer of code.
- **Implementation dependency (including conditional candidates):** code selected for incorporation, linking or use in the implementation. Once adoption is confirmed, document the pinned revision, actual integration and applicable license notices; do not leave it classified merely as ecosystem inspiration. A candidate is not a confirmed dependency.

These categories can overlap. A hardware feature can originate in Xenium, be described in published OpenXenium source, and be independently measured by OMOS. All three deserve acknowledgement.

## 4. Concept-by-concept provenance

| Concept in the OMOS specifications | Source or inspiration | What the OMOS investigation or design adds |
|---|---|---|
| Banked BIOS storage, modchip OS and physical recovery selection | Original Xenium/XeniumOS [1, 2]; OpenXenium architecture [3, 4] | A shared compatibility contract with explicit physical regions and operations for supported boards. |
| LPC register and bank selection, EE/EF ports, LED control and address aliases | OpenXenium's published VHDL [4]; original Xenium hardware behaviour | Tested bank reads and mapping on three research boards; recorded hardware-specific differences. |
| Address-dependent stale-nibble behaviour on legacy OpenXenium | Public OpenXenium VHDL is the source of the proposed explanation for stale address bits [4] | Controlled tests reproduced rejected first I/O operations and failed unprimed selections. The guarded selection procedure (consecutive verified register reads, priming, immediate bank write and verified restoration) is the OMOS research response. Exact installed CPLD revisions and electrical timing were not established. |
| 2 MiB NOR, byte-mode commands, ID, CFI, protection and erase boundaries | AMD Am29LV160M and Spansion S29AL016J documentation [15, 16] | Observed both flash families report 01 C4. Diagnosed why relying on CFI offset 0x4F alone incorrectly maps the genuine ICE top-boot part; verified a device-aware geometry interpretation. |
| Protected genuine recovery and writable OpenXenium recovery | Original hardware and NOR internal protection mechanism [15, 16] | Repeated protection queries distinguish the tested ICE from tested OpenXenium boards. Normal-mode program/erase/restoration experiments on Black ICE qualify both recovery sectors there. This is a specimen-specific distinction, not a guaranteed universal product identifier. |
| Physical-recovery flash access | Factory recovery behaviour, analysed firmware and inherited bank interface | Comparative experiments established an explicit same-bank selection requirement on the tested genuine ICE before flash query commands succeeded. This is separate from internal protection: no protected-sector bypass is claimed. |
| Reliable flash programming and erasure | Vendor command/status definitions, NOR programming constraints, established write/verify practice [15, 16] | Driver requirements for guarded physical addressing, exact target readback, bounded operations and fault handling. Confirmed terminal DQ5 and indeterminate completion are treated differently; the recovery policy and emulator fault cases are OMOS design choices. Actual induced electrical failure behaviour remains unqualified. |
| Hardware identification | Existing chip/register/protection mechanisms | Combine verified evidence into conservative device classifications rather than treating ID 01 C4 as sufficient to identify genuine hardware. No universal clone detector is claimed. |
| Xemu device profiles | Existing Xemu and Team Resurgent emulation work [7–10, 18] | Specification for measured genuine-ICE and legacy-OpenXenium profiles, deliberate reproduction of legacy selection failure, compatibility with existing emulator settings and plain Xbox behaviour, persistent flash and deterministic fault scenarios. Backwards compatibility choices are OMOS integration decisions, not additional measured hardware facts. |
| Shared OMOS driver and regression suite | Existing interfaces, emulator infrastructure and vendor flash algorithms | One physical-address driver contract across manager, installer and recovery, with profile-specific mapping and protection; hardware-backed regression expectations and explicit boundaries on destructive operations. |
| Existing settings area | Original XeniumOS use of the top of flash, observed from legacy contents and physical research | Program/erase/restore qualification of all three physical settings sectors on genuine ICE and Black ICE in normal mode. No claim to have decoded the complete XeniumOS settings format. |
| Redundant A/B settings records | Established redundant-record and transactional storage patterns (generic engineering prior art) | Fit two logical 16 KiB slots into the measured allocation: A spans two 8 KiB sectors; B occupies one 16 KiB sector. Proposed generation/validation and commit-last protocol is an OMOS adaptation. Transactional resilience is an implementation and acceptance-test requirement, not yet a demonstrated power-failure guarantee. |
| Optional motherboard EEPROM backup | Existing modchip backup conventions, including XeniumOS's backup functionality [2] | User-directed backup capture, explicit Keep/Remove/Cancel on upgrade, verified removal of stale backups from **both** settings slots, and no automatic copying of a reseller's console EEPROM. No requirement to migrate or reverse engineer legacy settings. These consent and privacy decisions came from OMOS project requirements. |
| Legacy recovery-file loading | Xenium factory recovery switch and its RECOVERY.BIN convention [1, 2]; behaviour of original loader examined directly | Hardware diagnostics verified E: loading and raw x86 execution at 0x00100000 on genuine ICE and Black ICE, including a complete 2 MiB payload. The 2 MiB supported ceiling is an OMOS policy informed by that test, not a discovery of the original loader's absolute maximum. Optical loading is not hardware-qualified. |
| Independent resident recovery loader | Original Xenium's 128 KiB recovery allocation; historical open boot firmware such as Cromwell [11] | Proposed original or appropriately licensed, independently bootable OMOS replacement ROM for supported OpenXenium. At this stage the allocation and existing loader behaviour are understood, but the new ROM bootstrap and independent cold boot are not yet qualified. |
| Universal OMOS recovery package | Compatibility with the historical recovery.bin execution interface | OMOSRCV1 package structure with build-matched manager and boot data, bounds and integrity checks, exact comparison before writes, manager-first restore, and a single package intended for both supported hardware families. Hashes provide integrity checking, not authentication. |
| Recovery installation and scope | Original factory recovery concept and measured flash permissions | Deliberately **do not** replace resident recovery while in physical recovery mode. On qualified writable OpenXenium, OMOSflash may install bundled OMOS recovery only when verified absent, or separately restore just the 128 KiB recovery region from the user’s personal 2 MiB backup with explicit replacement consent, a working modchip OS and required validation. Keep genuine factory recovery and protected sectors unchanged. The personal-backup action is a proposed OMOS feature, not a completed hardware-qualified workflow. OMOS never ships, downloads or bundles the original recovery image; this action only reads a backup file the user supplies. |
| Recovery operation selection and settings reset | Legacy headless recovery and factory settings-reset behaviour; generic text configuration practice | User-proposed `recovery.cfg` alongside `recovery.bin`: firmware-only default, explicit settings reset, or full recovery. Exact filename matching in the new loader addresses the observed legacy filename-collision concern. Explicit reset erases both slots and stored EEPROM backups, preserves user BIOS bytes and does not touch the motherboard EEPROM. Menu entries may be lost. This is distinct from the original payload's settings template. |
| Release packaging | Established reproducible-build, manifest and release-integrity practices | An OMOS-specific release contract to build matching firmware, installer/tools, independent recovery ROM, universal payload, configuration, manifest, checksums and documentation as one package. The intent is distributable recovery without bundling the proprietary Xenium firmware. |

## 5. What has actually been established

The following are contributions of the OMOS investigation, with the distinction between observed behaviour and proposed implementation retained.

### Hardware and driver investigation

- Normal-mode comparisons included one genuine Xenium ICE and two OpenXenium-compatible boards. The shared starting firmware reduced firmware-content differences as a confounding factor; it did not establish identical electrical behaviour or CPLD code.
- The top-boot sector ordering problem, legacy OpenXenium selection failure and guarded bank-selection workaround were investigated and recorded with repeatable tests.
- Both measured board families share the relevant geometry: 31 × 64 KiB sectors followed by 32 KiB, 8 KiB, 8 KiB and 16 KiB sectors. The genuine specimen reported internal protection for 0x1C0000–0x1DFFFF; the tested OpenXenium boards did not.
- Black ICE completed controlled normal-mode user and recovery sector programming, erasure and restoration. Genuine ICE and Black ICE completed normal-mode qualification of all three small settings sectors with verified final restoration and cold-power checks.
- These results support the driver design; they do not automatically qualify a different board revision, every possible flash part, the production driver, or arbitrary writes from an active bank.

### Recovery investigation

- Static analysis of the original recovery image established compatibility details and guided experiments. Capstone and Unicorn are credited as research tools in section 7. Public specifications record only interface facts derived from this analysis (for example, entry address, load path and tested size limit), clearly distinguishing observed limits from policy limits. No disassembly listings, decompiled code, raw proprietary bytes or internal analysis files are published in specs. The original recovery image and its analysis files must remain outside Git, including private repositories, and outside release packages. No proprietary recovery image is included here or required for public builds.
- The historical E: loader executed harmless full-size 2 MiB recovery diagnostics on both tested boards. An independent HDD logger made repeatable reporting possible.
- Subsequent Black ICE physical-recovery experiments qualified selected user, manager, boot and other sector operations. The recovery PoC v0.12 (research diagnostic version, not OMOS release 0.0.12) restored the full OMOS manager/boot regions on Black ICE (12 sectors), with exact target verification, stable outside-sector CRC fingerprints and operator-confirmed normal OMOS boot after shutdown.
- The corresponding genuine ICE run verified the already identical OMOS target and skipped all 12 sectors without erasing or programming. It confirms the idempotent path, not actual modifying manager/boot recovery on genuine ICE.
- Independent open recovery ROM boot, production configuration parsing and physical-recovery settings erasure still require implementation and validation. They are not represented as completed deliverables.

## 6. Relationship to the OMOS specifications

This provenance accompanies the following specification lineage. Version numbers refer to the research documents, not to a certification or production implementation version. Since 22 December 2026 the final specifications are published in [`specs/`](specs/) under CC BY 4.0 (decision 60); start with [FINDINGS.md](specs/FINDINGS.md).

| Document family | Published as | Main provenance carried forward |
|---|---|---|
| Xenium / OpenXenium implementation specification v0.1 | [implementation_specification.md](specs/implementation_specification.md) | OpenXenium VHDL, NOR documentation, existing Xemu fork context; measured bank/register/protection behaviour and shared driver/model contracts. |
| Recovery Command Access Addendum v0.1 | [recovery_command_access.md](specs/recovery_command_access.md) | Factory recovery analysis and physical comparisons; separate selection and protection behaviour. |
| Black ICE Flash Write Qualification Addendum v0.1 | [blackice_flash_write_qualification.md](specs/blackice_flash_write_qualification.md) | Normal-mode user flash programming, erase, restoration and persistence measurements. |
| Black ICE Recovery Sector Write Qualification Addendum v0.1 | [blackice_recovery_sector_write_qualification.md](specs/blackice_recovery_sector_write_qualification.md) | Normal-mode recovery-sector write qualification and policy boundaries. |
| Settings Sector Qualification Addendum v0.3 (superseding earlier revisions) | [settings_sector_qualification.md](specs/settings_sector_qualification.md) | Three-sector hardware qualification on both specimens, proposed A/B records, privacy and consent policy, and normative terminal-error versus unknown-completion handling. |
| OMOS settings rollback note (draft v2) | [settings_rollback_workflow.md](specs/settings_rollback_workflow.md) | The owner's workflow for going back to an earlier build and for failed saves. |
| Recovery Installation Policy Addendum v0.2 | [recovery_installation_policy.md](specs/recovery_installation_policy.md) | Project owner’s deployment policy separating normal-mode bundled installation and explicit personal-backup recovery restoration from physical recovery operations. |
| OMOS Recovery Firmware and Payload Specification v0.4 | [recovery_firmware_and_payload.md](specs/recovery_firmware_and_payload.md) | Two recovery artifacts, legacy compatibility, later recovery installation results, `recovery.cfg`, explicit reset behaviour, integrated release package, and user-owned backup recovery-only restoration in OMOSflash. |
| Xemu Xenium profiles report (2026-12-19) | [xemu_xenium_profiles_report.md](specs/xemu_xenium_profiles_report.md) | The xemu fork's genuine-ice and openxenium-legacy profiles: measured behaviour versus model, divergences from the specification, test results. |
| OMOS Xenium driver report (draft, 2026-12-19) | not published (decision 60): its results are OMOS's driver and settings code and decisions 45-50 | The common Xenium driver and the settings envelope's first implementation. |
| OMOS settings envelope format and EEPROM backup design (drafts) | not published: OMOS implements and documents them in [docs/settings_format.md](../settings_format.md) and decisions 48-50 | The settings envelope and the EEPROM backup's consent, carry-forward and removal rules. |
| Xenium OMOS Research Checkpoint v0.17 and earlier checkpoints | not published: private research record, summarised in [FINDINGS.md](specs/FINDINGS.md) | Consolidated experimental record through the 2 MiB loader tests, with open questions identified. |

The research checkpoints, test logs, diagnostics and their sources, session briefs and working notes remain private research records. Earlier drafts are part of the research history, but newer requirements supersede incompatible decisions. The implementation work should preserve the provenance of individual concepts when specifications are updated.

## 7. Attribution in source and releases

This document is an acknowledgement and provenance record, not a substitute for copyright notices or license compliance.

**OMOS license decision:** OMOS is licensed under **GPL-2.0-or-later** (GNU General Public License version 2 or, at the recipient’s option, any later version). Use the SPDX identifier `GPL-2.0-or-later` for original OMOS code, and ensure the repository license, source headers and release notices consistently reflect this decision. Preserve the distinct applicable licenses and notices of any third-party material; the OMOS license decision does not relicense upstream code.

The licence change is recorded in docs/decisions.md as decision 54.

- Retain existing upstream author names, copyright statements, license notices and third-party acknowledgements wherever actual code or assets are reused. Do not replace an upstream copyright header with an OMOS-only header.
- For adopted or modified components, record the upstream repository, exact revision, affected files or component, license applicable to that revision, and nature of changes in a third-party notices/dependency record. Review the actual source, not just a project description.
- The OpenXenium repository distinguishes hardware and firmware licensing. Its CPLD VHDL includes a GPL notice; the hardware design and associated tools may have different terms. Verify the particular material used. Similarly, preserve the applicable Xemu/QEMU and other upstream requirements in the fork and distribution.
- Cite technical documentation in relevant driver comments where it explains an otherwise surprising rule (for example, AM29LV160M CFI interpretation), and link the OMOS hardware research for the measured bank-selection sequence.
- Label original-Xenium-derived compatibility facts as such. For static analysis of proprietary recovery, public specifications carry interface facts only (such as load path, entry address and tested size limit), never disassembly listings or decompiled implementation. Keep all original proprietary recovery images and associated analysis files out of Git (public and private), and out of production dependencies, release packages and public documentation. Use an explicit repository exclusion policy and review staged files and release contents. Do not distribute original Xenium firmware, proprietary artwork, user BIOS images or private motherboard EEPROM data as part of OMOS.
- Do not describe OMOS as a fork of PrometheOS or XeniumOS simply because its purpose overlaps. Do not claim an implementation is wholly independent, clean-room, or free of third-party code unless an implementation-level audit supports that statement.
- Include this record under `docs/research/XENIUM_OPENXENIUM_PROVENANCE.md` (suggested), a short thank-you in the main README, and the relevant notices with the release package. Make a separate release-time source-and-license audit a gate for newly incorporated code, including any boot foundation chosen for the open recovery firmware.

### Suggested README acknowledgement

> OMOS stands on the shoulders of the original Xbox modding and homebrew community. Special thanks to Team Xodus and the Xenium developers for creating the original platform, Ryzee119 and the OpenXenium contributors for publishing an open compatible design, Team Resurgent for their continuing modchip and emulator work, and the XboxDev, Xemu, XQEMU, QEMU and open Xbox development communities for keeping the platform accessible.
>
> OMOS's Xenium compatibility research combines published technical references, analysis of existing hardware and recovery behaviour, and extensive tests on real modchips. Our own driver, settings and recovery specifications build on that knowledge. See the Xenium and OpenXenium research provenance and acknowledgements document for details, evidence boundaries and upstream credits.

### Acknowledgement of research assistance

The investigation and specification drafting were conducted by ChrisGPlugs with AI-assisted analysis, diagnostic development, test interpretation and documentation using **Claude (Anthropic)** and **ChatGPT (OpenAI)**. The research workflow also benefited from Python, GNU development tools, Capstone disassembly and Unicorn CPU emulation; these are research-tool acknowledgements, not claims about shipped dependencies. The physical hardware operations and confirmations were performed by the project owner. AI assistance is noted for transparency; it does not displace or diminish the credit due to original human authors, contributors and maintainers.

## 8. Public references

The following links identify the relevant public work. They are not all direct technical dependencies. Repository links may evolve; pin the specific revision when material is actually reused. The original proprietary firmware is not redistributed or linked for download.

1. **Team Xodus / Xenium:** historical origin acknowledged by the OpenXenium project itself; see [OpenXenium README](https://github.com/Ryzee119/OpenXenium).
2. **XeniumOS:** [ConsoleMods Wiki — XeniumOS](https://consolemods.org/wiki/Xbox:XeniumOS). Historical community reference, including original workflow; not proof of internal flash behaviour.
3. **Ryzee119:** [OpenXenium project](https://github.com/Ryzee119/OpenXenium). Hardware, history, acknowledgements, documentation and licensing.
4. **OpenXenium CPLD:** [openxenium.vhd](https://github.com/Ryzee119/OpenXenium/blob/master/Firmware/openxenium.vhd). Direct reference in the implementation specification for register, address-decoder and bank behaviour.
5. **Xenium-Tools:** [Ryzee119/Xenium-Tools](https://github.com/Ryzee119/Xenium-Tools). Related open tools and historical implementation ecosystem.
6. **Team Resurgent:** [PrometheOS-Firmware](https://github.com/Team-Resurgent/PrometheOS-Firmware). Contemporary modchip OS precedent; not cited as a source of the OMOS driver implementation.
7. **Team Resurgent:** [ResEmu-X](https://github.com/Team-Resurgent/ResEmu-X). Xenium-capable emulator lineage; earlier fork naming appears in the research specification.
8. **Xemu:** [project history and contributors](https://xemu.app/docs/about/), [source](https://github.com/xemu-project/xemu), and [required external files documentation](https://github.com/xemu-project/xemu-website/blob/master/docs/docs/required-files.md).
9. **XQEMU:** [XQEMU project](https://github.com/xqemu/xqemu).
10. **QEMU:** [QEMU project](https://www.qemu.org/).
11. **Xbox Linux / Cromwell:** [XboxDev/cromwell](https://github.com/XboxDev/cromwell). Historical alternative BIOS and potential boot-foundation reference; not a selected OMOS component.
12. **XboxDev / OpenXDK / nxdk:** [nxdk project](https://github.com/XboxDev/nxdk).
13. **kooscode:** [XODK](https://github.com/kooscode/xodk). Development toolchain acknowledgement; confirm the version and applicable notices before release.
14. **kooscode:** [OXOS](https://github.com/kooscode/oxos). Related open Xbox development project.
15. **AMD:** [Am29LV160M NOR flash datasheet](https://datasheet.octopart.com/AM29LV160MT100EI-AMD-datasheet-182222863.pdf). Vendor document mirrored by Octopart; direct technical reference for identification, geometry and command definitions.
16. **Spansion / Infineon:** [S29AL016J NOR flash datasheet](https://www.infineon.com/assets/row/public/documents/10/49/infineon-s29al016j-16-mbit-2m-x-8-bit-1m-x-16-bit-3-v-boot-sector-flash-datasheet-en.pdf). Direct technical reference for byte-mode commands, boot-sector geometry, protection and status.
17. **XboxDev:** [community organisation and public projects](https://github.com/XboxDev).
18. **ChrisGPlugs:** [Xemu fork](https://github.com/ChrisGPlugs/xemu). Target of the OMOS emulator implementation specification. Exact working-branch ancestry and revisions must be checked by the implementation agent.
19. **OMOS research record:** document families listed in section 6. Project-specific experimental evidence and design decisions, distinct from external references.

## 9. Maintenance and limits

This provenance is confined to the Xenium and OpenXenium research handoffs. It is not a global OMOS provenance document, a full history of other OMOS subsystems, or a source-code audit. The relative influence of other projects on OMOS outside this investigation is not established here. Direct code reuse, upstream revisions, applicable license texts, and individual contributors involved in subsequent implementation must be added from the actual development repositories. If a historical attribution is incomplete, new evidence or corrections are welcome.

Dependencies outside this research workstream, including the candidate libfatx FATX-formatting library, are recorded in docs/research/PROVENANCE.md and THIRD_PARTY_NOTICES.md.

The guiding principle is simple: **give credit to the people who built the foundations, credit the published work that informed the implementation, and describe OMOS's own measured findings and design decisions accurately without claiming more than the evidence supports.**
