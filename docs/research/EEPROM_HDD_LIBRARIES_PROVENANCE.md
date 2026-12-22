<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS Provenance and Acknowledgements - EEPROM & HDD Libraries

Repository path: docs/research/EEPROM_HDD_LIBRARIES_PROVENANCE.md

Provenance, Technical Influences and Acknowledgements

OMOS (Open Modchip Operating System) is the project name used throughout this document.

For the EEPROM Management, HDD Security and Shared Libraries specifications

Draft 1.4 · 21 December 2026

This document records the technical lineage behind the concepts, workflows and architectural decisions in the OMOS utility specifications. It is intended both as a transparent provenance record and as an acknowledgement of the people and projects whose earlier work made this work possible.

# 1. Purpose and attribution approach

The OMOS specifications describe a new implementation for native utilities running under OMOS on the original Xbox. They draw on established Xbox hardware interfaces, published standards, the documented behaviour of earlier Xbox utilities, and the modern development environment provided by XODK.

The references below are acknowledged as sources of ideas, technical understanding, historical documentation and implementation direction. This is not a claim that the OMOS specifications or any future OMOS implementation contain copied source code. Where source code is actually reused or adapted, its licence and attribution obligations must be handled separately.

# 2. Direct technical influences

## 2.1 Team Assembly and ConfigMagic

ConfigMagic FINAL, originally released by Team Assembly in February 2003, is a major historical reference for the EEPROM-management and HDD-security feature set. Its accompanying documentation describes EEPROM image loading, building from configuration files, editing recognised settings, backup creation, EEPROM restoration, and HDD locking and unlocking using a password derived from the Xbox EEPROM.

The ConfigMagic source includes the XKUtils library, which provides EEPROM parsing and transformation, ATA drive identification and command handling, HDD password generation, SHA-1/HMAC-SHA1 and RC4 helpers. The OMOS specifications retain the useful separation of EEPROM handling, drive identity, password derivation and ATA security operations, while adding stricter validation, explicit error handling, read-back verification and reusable platform-independent interfaces.

Acknowledgement: Team Assembly, and in particular UNDEAD, for ConfigMagic and the original public XKUtils work. The ConfigMagic release notes describe UNDEAD as the author of the main application code and identify the substantial changes made to XKUtils. Team Assembly's ATA master-password convention is also credited to them and to ConfigMagic. For any future L29 recovery workflow, record the individual provenance of each public master password used.

## 2.2 Yoshihiro and the Xbox 1.6 EEPROM work

The supplied ConfigMagic v1.6 archive identifies Yoshihiro as the person who modified the Team Assembly release to add support for Xbox 1.6 and 1.6b EEPROMs. The archive's top-level readme explicitly acknowledges that release as based on Xbox-Linux Team sources.

Acknowledgement: Yoshihiro for the Xbox 1.6/1.6b compatibility work and for releasing the modified source, enabling later developers to study the handling of multiple EEPROM generations.

## 2.3 SpeedBump and HDD password derivation

The ConfigMagic readme specifically thanks SpeedBump for the HDD password-generation code. The XKHDD, XKSHA1 and XKRC4 source headers also credit SpeedBump for foundational work that was subsequently incorporated into the C++ utility classes.

The OMOS HDD specification's password-generation workflow is informed by this lineage: derive a 20-byte HMAC-SHA1 result using the Xbox HDD key and the drive's ATA identity strings. The OMOS specification independently states the input preparation, binary output requirements and validation tests needed by its implementation.

Acknowledgement: SpeedBump for the earlier HDD password-generation work and for helping establish the approach used by later Xbox tools.

## 2.4 MrUel and UnlockX

The XKHDD.cpp source credits MrUel for pointing the ConfigMagic authors to Pascal code used for locking and unlocking disks, and specifically greets the work on UnlockX. This is part of the historical lineage of the ATA security command workflow.

Acknowledgement: MrUel for the reference and UnlockX work that helped inform early Xbox HDD security utilities.

## 2.5 Martin Gerdes and the c't ATA drive-access article

The XKHDD.cpp source cites Martin Gerdes and the article “Platten-Auslese - Konfiguration von AT-Bus-Platten lesen”, published in c't magazine, issue 11/1991. ConfigMagic's source comments state that Pascal and assembly material from that article was ported to C++ to access IDE ports directly.

Acknowledgement: Martin Gerdes for the earlier technical article on reading AT-bus disk configuration, which the ConfigMagic authors identified as an influence on their IDE access work.

## 2.6 Xbox-Linux Team

The supplied ConfigMagic source repeatedly credits the Xbox-Linux Team. XKEEPROM.cpp specifically acknowledges the team's “Friday 13th” middle-message technique as important to the EEPROM work; XKSHA1.cpp names Franz in connection with that work. XKRC4.cpp also acknowledges the Xbox-Linux Team.

The ConfigMagic v1.6 release notes state that Yoshihiro's update was based on Xbox-Linux Team sources. This makes the Xbox-Linux work a foundational reference for understanding the Xbox EEPROM format and related cryptographic handling.

Acknowledgement: the Xbox-Linux Team, including Franz as named in the source credits, and the wider contributors to the project's reverse-engineering and documentation efforts.

# 3. Standards and platform foundations

## 3.1 ATA specifications

The HDD utility's IDENTIFY DEVICE parsing and ATA SECURITY command model are based on the ATA command-set standards, rather than being an OMOS-specific invention. The ConfigMagic XKHDD source explicitly cites the ATA-3 specification as a reference for its IDE command work.

The OMOS specification uses the established ATA SECURITY command concepts and command identifiers for setting, unlocking and disabling drive passwords. Its additional safeguards—checking every command result, checking status transitions, refusing frozen or unexpected states, and verifying the final state—are OMOS project requirements.

Reference recorded by ConfigMagic: ATA-3, revision 6, historically linked at ftp://fission.dt.wdc.com/pub/standards/ata/ata-3/ata3-r6.doc. This is a historical source citation; implementers should consult an authoritative, accessible ATA specification applicable to the target hardware.

## 3.2 SHA-1 and HMAC-SHA1

The XKUtils XKSHA1 source describes SHA-1 as defined in FIPS PUB 180-1 (17 April 1995) and implements SHA-1 and HMAC-SHA1 functionality. The OMOS HDD password design uses HMAC-SHA1 because that is the established Xbox HDD password derivation method identified in the earlier Xbox tooling.

The OMOS hard disk security library uses XboxHDKey and XcHMAC on the console. They are OXOS kernel exports (OXOS, maintained by kooscode), resolved through XODK's library; OMOS declares them itself in src/hdd_security/console/adapter.cpp. Thanks to OXOS and kooscode for providing them. This is an implementation finding, not a claim that either project originated SHA-1 or HMAC-SHA1.

# 4. XODK and the modern OMOS development environment

The revised specifications target XODK 0.1.14 as the application SDK. XODK provides the modern title-development environment and public facilities used by the planned utilities, including application lifecycle, UI, input, file and storage services, console information, front-panel control and safe-save support.

The XODK repository explicitly describes its lineage as standing on the shoulders of nxdk. It identifies its origins as a fork of nxdk, combined with Ryzee119's nxdk-sdl3, nxdk-gles11 and nxdk-audio work, and dracc's xgu. The repository also credits the authors and contributors to those projects. The OMOS utilities benefit from that accumulated toolchain and platform work.

Acknowledgement: the XODK maintainers and contributors; the nxdk project and its contributors; Ryzee119 and the nxdk-sdl3, nxdk-gles11 and nxdk-audio contributors; dracc and the xgu contributors; and the wider contributors named in XODK's licence and third-party notices.

XODK's source distribution is licensed under the MIT License, while bundled third-party components retain their own licences. Any reuse of XODK code or bundled components must follow the relevant licence and notice files.

# 5. How the OMOS specifications build on this work

| **OMOS concept**          | **Earlier influence**                                                                                                  | **OMOS-specific contribution**                                                                                                                         |
|---------------------------|------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------|
| EEPROM backup and restore | Earlier ConfigMagic/XKUtils EEPROM image handling and Xbox-Linux Team EEPROM research.                                 | OMOS specifies exact raw-image preservation, safe file persistence, explicit validation, read-back comparison and careful treatment of sensitive data. |
| Structured EEPROM editing | ConfigMagic's recognised-field editing and configuration-file workflows.                                               | OMOS requires an explicit supported-field allow-list, preservation of unknown bytes and validation of field-specific constraints.                      |
| HDD password derivation   | SpeedBump's password-generation work as acknowledged by ConfigMagic; XKUtils HMAC-SHA1 implementation.                 | OMOS specifies exact input preparation, a 20-byte binary result, known-answer testing and secret-handling requirements.                                |
| ATA security operations   | ATA command standards and the historical work acknowledged in XKHDD.cpp, including MrUel, Martin Gerdes and SpeedBump. | OMOS requires checked command completion, explicit state-machine transitions, abort conditions and post-operation verification.                        |
| EEPROM cryptography       | Xbox-Linux Team work and the cryptographic helpers in XKUtils.                                                         | OMOS separates the EEPROM codec from the hardware transport and requires validation against known data before writes are enabled.                      |
| Application architecture  | XODK public SDK and its documented facilities.                                                                         | OMOS separates UI, operation services, domain logic and platform adapters to allow standalone titles and future multipurpose integration.              |

# 6. Independence, implementation and licensing notes

The OMOS specifications are requirements and architecture documents. They describe behaviour, interfaces and safety properties; they are not a declaration that legacy source files have been copied into OMOS.

OMOS is licensed under GPL-2.0-or-later, keeping its licensing compatible with XKUtils, whose source contains explicit GPL version 2-or-later notices. Any copied, translated or adapted source must still comply with its applicable licence and copyright obligations. Acknowledging inspiration does not replace licence compliance. Independent implementation of documented behaviour does not by itself establish source reuse; obtain appropriate licensing advice where the boundary is uncertain.

The ConfigMagic archive itself also contains historical contributions from several people and projects. This document names only contributors whose roles are explicitly described in the supplied readmes or source comments. It does not attempt to infer authorship for every routine. The development process separates specification and implementation: the ConfigMagic archive was available during specification sessions; implementation sessions worked from the OMOS specifications without XKUtils source. This separation is recorded in docs/libraries_decisions.md as decision L30. Retain the private archive outside the OMOS Git repository.

The XODK source archive and SDK package have separate licensing information. The XODK top-level licence is MIT, but its third-party components have individual licence terms. Preserve required notices for any reused component. Perform a routine source provenance and licence review before release, including third-party components and any reused code.

# Acknowledgement of research assistance

The specifications and this document were prepared by ChrisGPlugs with AI-assisted analysis and drafting using Claude (Anthropic) and ChatGPT (OpenAI). Hardware tests and confirmations on the console were performed by the project owner. AI assistance is noted for transparency and does not displace the credit due to the original authors named here.

# 7. Acknowledgements

OMOS stands on decades of work by people who explored, documented, reverse-engineered, programmed and shared knowledge about the original Xbox. The EEPROM and HDD capabilities described here would be much harder to approach without that accumulated effort.

Our thanks go to Team Assembly and UNDEAD; Yoshihiro; SpeedBump; MrUel and the UnlockX work; Martin Gerdes; the Xbox-Linux Team and Franz; the ATA standards community; and the developers and contributors behind nxdk, its related projects, and XODK. We also thank kooscode for OXOS and its kernel facilities.

This acknowledgement is offered in the spirit in which much of the original Xbox development community shared its work: preserving technical knowledge, making tools possible for the next generation, and recognising the people whose efforts came first.

# 8. Source references

1.  **Team Assembly, ConfigMagic FINAL** — public release record: https://xbins.org/nfo.php?file=xboxnfo758.nfo. The private source archive consulted was ConfigMagic-Xbox_v1 (1).zip (SHA-256: 47b34c70af76990c859e1fa6806bdcaaff9671090a3c524cfcd414abe2523e0f). The public record is a release reference, not verification of identical archive contents. Do not commit the private archive to Git.

2.  **XODK repository** — SDK lineage, feature overview and project acknowledgements. https://github.com/kooscode/xodk

3.  **XODK 0.1.14 SDK README** — SDK structure, API areas and licence overview. Public repository: https://github.com/kooscode/xodk (sdk/README.md). The exact audited revision should be pinned before release.

4.  **XODK 0.1.14 source README and LICENSE** — nxdk lineage, named integrations and MIT licence notice. Public repository: https://github.com/kooscode/xodk (README.md and LICENSE). Exact audited tag or commit remains to be verified.

5.  **ATA-3 revision 6** — ATA command-set reference cited by the ConfigMagic XKHDD source. Historical URL recorded in XKHDD.cpp: ftp://fission.dt.wdc.com/pub/standards/ata/ata-3/ata3-r6.doc.

6.  **FIPS PUB 180-1** — SHA-1 specification referenced by the XKUtils XKSHA1 source. Federal Information Processing Standards Publication 180-1, 17 April 1995.

7.  **Xbox-Linux project** — EEPROM and cryptographic research acknowledged by the ConfigMagic source. Historical reference recorded in XKEEPROM.cpp and XKSHA1.cpp: http://xbox-linux.sourceforge.net.

# 9. Suggested short attribution for the OMOS repository

The OMOS EEPROM and HDD utilities build on the accumulated work of the original Xbox development community. Their technical lineage includes Team Assembly's ConfigMagic and XKUtils, Yoshihiro's Xbox 1.6 EEPROM support, SpeedBump's HDD password-generation work, MrUel and UnlockX, Martin Gerdes's earlier IDE-drive research, and the Xbox-Linux Team's EEPROM and cryptographic work. The modern application environment is provided by XODK, whose lineage includes nxdk and the contributions of Ryzee119, dracc and the wider nxdk/XODK communities. We are grateful to all those who documented, developed and shared the work that came before. We also acknowledge kooscode for the OXOS kernel exports and Team Assembly for their ATA master-password convention.
