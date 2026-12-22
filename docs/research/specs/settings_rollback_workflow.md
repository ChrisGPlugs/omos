<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS settings: rollback note (draft v2, 2026-12-20)

> **Status:** design note for the owner (decision 50: not a release gate), dated 2026-12-20, before OMOS's first release.  
> **Specimens tested:** none: a workflow note, not a measurement.  
> **Implementation status:** describes the manager's behaviour of 2026-12-20; the messages and the EEPROM tab are implemented ([docs/settings_format.md](../../settings_format.md), README).  
> **Edited for publication (2026-12-22):** none to the content. Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

A short note for the owner, not a release gate (decision 50). Baseline: nothing has been released, so this note starts
from today's builds. Losing settings when going back to an earlier build is accepted.

## What a settings save can break

- **Can change:** only the target slot, A (0x1F8000) or B (0x1FC000). In 0x1C0000-0x1FFFFF the guard allows nothing
  else.
- **Never changed:** the boot bank, the manager, the user banks, the recovery area 0x1C0000-0x1F7FFF, or the copy in use.
- **Worst cases:** the manager starts on defaults (the banks are untouched), the driver stops until power-off, or the
  in-chip EEPROM backup is lost or left unfinished.
- **The one exception:** restore writes the console's own EEPROM.

## If something goes wrong

| Shown | Do this |
|---|---|
| Settings not saved: FAILED WRITE / MISMATCH | Nothing is lost (the old copy wins). Restart and try again; send the log if it repeats. |
| TIMEOUT / DRIVER STOPPED / FLASH MODE UNCERTAIN / BANK NOT TAKEN | Turn the console off and on. The old copy or the new one wins, never a mix. Send the log. |
| BACKUPS CONFLICT | EEPROM tab, X, REMOVE BOTH; store again if wanted. |
| BACKUP UNFINISHED | EEPROM tab, X, FINISH THE REMOVAL. |
| BACKUP NOT USABLE | Remove it and store again. |
| Defaults after a restart | Set them and save. Send the log if a failure came first. |

OMOS never retries, restarts or repairs anything on its own.

## Going back

- **To an earlier OMOS build:** install it with the flash tool, which never writes the settings slots. If the older
  build can't read the slots, it starts on defaults, and its first save may overwrite the newer settings and their
  backup. **Copy the backup to the hard disk first.**
- **A bad restore:** every restore first saves the console's EEPROM to `E:\OMOS\EEPROM\`. Keep that file on a PC.
  Writing it back from OMOS is not offered yet. If a console won't start after a cut restore, an external EEPROM
  programmer is the last resort. Starting OMOS with a damaged EEPROM is untested.
- **Stuck chip:** use the recovery switch (OMOS never writes the recovery bank), then the owner's other tools, TSOP
  boot or a programmer. Keep a full chip image, read with your own tool, before trying new builds.
- **Passing a chip on:** REMOVE the EEPROM backup first, so the console's keys don't travel with the chip.

## Open points (later, not blockers)

- Restoring from a hard disk file inside the manager, which would make a restore undoable from OMOS.
- A hardware check that a cut restore leaves a console that still starts the manager.
- The remaining hardware checks (cancel, a long run of saves, a power cut during a save, the guard check, the backup
  runs), now confirmations rather than gates.
