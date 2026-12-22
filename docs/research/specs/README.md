<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium and OpenXenium research specifications

This folder holds the published results of OMOS's hardware research on Xenium-compatible modchips: what was measured on a genuine
Xenium ICE, a Black ICE and a blue OpenXenium, and the specifications OMOS's driver, its settings and the xemu fork's Xenium profiles
were built from. It holds final conclusions and specifications only. The research checkpoints, logs, diagnostics and working notes stay
private.

Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

## Reading order

1. [FINDINGS.md](FINDINGS.md): the conclusions, with what was measured on which board and what is only proposed.
2. [implementation_specification.md](implementation_specification.md): the base specification (flash, banks, registers, the
   stale-nibble fault and the guarded bank selection, protection, the emulator and driver requirements).
3. [recovery_command_access.md](recovery_command_access.md): flash queries in physical recovery mode.
4. [blackice_flash_write_qualification.md](blackice_flash_write_qualification.md) and
   [blackice_recovery_sector_write_qualification.md](blackice_recovery_sector_write_qualification.md): program and erase on Black ICE.
5. [settings_sector_qualification.md](settings_sector_qualification.md): the settings sectors on both boards, the completion and error
   contract, and the EEPROM backup consent rules.
6. [settings_rollback_workflow.md](settings_rollback_workflow.md): going back to an earlier build, and what to do after a failed save.
7. [recovery_firmware_and_payload.md](recovery_firmware_and_payload.md) and [recovery_installation_policy.md](recovery_installation_policy.md):
   the recovery firmware, payload and installation policy. **Specification only: not yet implemented or qualified.**
8. [xemu_xenium_profiles_report.md](xemu_xenium_profiles_report.md): how the xemu fork's genuine-ice and openxenium-legacy profiles
   model the specimens, measured versus model, and their tests.

Each document starts with a status block: what it is, the specimens tested, and how far it is implemented. The documents keep their own
version numbers inside; their published file names have none. Where they cite each other by title and version, the titles map to these
files:

| Title in the documents | File |
|---|---|
| Xenium / OpenXenium implementation specification v0.1 | implementation_specification.md |
| Recovery command-access (implementation) addendum v0.1 | recovery_command_access.md |
| Black ICE flash write qualification addendum v0.1 | blackice_flash_write_qualification.md |
| Black ICE recovery-sector write qualification, addendum v0.1 | blackice_recovery_sector_write_qualification.md |
| Settings-sector (write) qualification addendum v0.3 | settings_sector_qualification.md |
| OMOS settings: rollback note (draft v2) | settings_rollback_workflow.md |
| Recovery firmware and payload specification v0.4 | recovery_firmware_and_payload.md |
| Recovery installation policy addendum v0.2 | recovery_installation_policy.md |
| Xemu Xenium profiles: session report | xemu_xenium_profiles_report.md |

Two working drafts are not published because OMOS now documents what they proposed: the settings envelope format (see
[docs/settings_format.md](../../settings_format.md)) and the EEPROM backup design (see docs/settings_format.md, the README's manager and
flash tool sections, and decisions 48-50 in [docs/decisions.md](../../decisions.md)).

## Licence

The documents in this folder are licensed under the **Creative Commons Attribution 4.0 International licence (CC BY 4.0)**: the legal
code is in [LICENSE](LICENSE), and a summary is at https://creativecommons.org/licenses/by/4.0/. The rest of the OMOS repository, its
code included, is GPL-2.0-or-later.

## How to credit

Credit the research as:

> Xenium and OpenXenium research by ChrisGPlugs, OMOS project, CC BY 4.0

with a link to the repository, https://github.com/ChrisGPlugs/omos.

If you change a document, say so. Public sources the research relied on (the OpenXenium VHDL, the flash data sheets) are cited in the
documents; their own licences and terms apply to them.
