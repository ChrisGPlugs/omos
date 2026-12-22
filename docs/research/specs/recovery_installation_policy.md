<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium / Xemu / OMOS recovery installation policy — v0.2

> **Status:** specification (deployment policy) with a summary of measured Black ICE results (section 6).  
> **Specimens tested:** one Black ICE (recovery-sector writes, normal and physical recovery mode); genuine Xenium ICE (protection reads only).  
> **Implementation status:** **specification only: no OMOS recovery installation or Recovery Flash tab is implemented or qualified.** OMOS's flash tool never writes the recovery sectors.  
> **Edited for publication (2026-12-22):** none to the technical content. Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

20 December 2026 | Supersedes v0.1 in full; implementation pending.

**v0.2:** adds an explicit normal-mode personal-backup recovery restore service in OMOSflash. Recovery Firmware and Payload Specification v0.4 §A3–A4 defines the detailed UI, exact source format, extraction and tests. Bundled OMOS recovery installation remains absent-only. Never permit physical-recovery self-replacement.

This addendum takes precedence over earlier provisional proposals to
install/upgrade recovery from within recovery mode, or automatically
offer replacement of existing or unidentified recovery images.
It supplements the existing flash driver, emulator and settings
qualification documents; no production source changes are implied.

## 1. Non-negotiable deployment boundary

**Recovery operations must never program or erase the recovery firmware
itself.** A recovery payload may restore authorized and separately
qualified OS/data regions outside the two recovery sectors, but must
preserve both sectors 0x1C0000–0x1DFFFF. Do not expose a recovery-mode
menu or option to replace them, including when an installation image
was included with the distribution. Reject encompassing erase ranges,
chip erase, bulk writes crossing the boundary, and any equivalent
indirect write to these sectors. Flash policy must apply to erase as
well as program, and to physical addresses after bank translation,
not merely to a software bank label.

There is one 128 KiB allocated recovery region, composed of two
independently erasable 64 KiB sectors in hardware bank 10. They are
not separate bootable recovery banks. No redundant recovery image or
atomic two-sector replacement is asserted.

The research-only diagnostics that demonstrated physical modifying
capability are not production recovery behavior. Do not ship their
destructive test commands in OMOS recovery or allow a production
recovery operation to self-replace via them. The unrun or unconfirmed
first-sector physical recovery-mode diagnostic v0.9 is not an
installation release gate; it can be deferred. Normal-mode Black ICE
qualification of both sectors already supplies the relevant capability
evidence. A separate research experiment is not a production permission.

## 2. OMOSflash: normal-mode bundled installation only

Only OMOSflash, while running in a verified normal boot environment
with the physical recovery switch inactive, may offer to install a
released, validated, independently developed OMOS recovery image on
a supported OpenXenium-compatible board when recovery is absent.

The following are all required before any modifying flash command:

1. Verify normal execution (not recovery operation), supported
   board/profile, flash ID, geometry, bank selection, mapping,
   physical sector boundaries and both sectors' effective authorization.
   Do not identify an OpenXenium solely from flash manufacturer/device
   ID or one protection bit. A reasonable detection heuristic is not
   automatically a supported write configuration.
2. Read both complete physical recovery sectors reliably, with repeated
   reads, independently verified mapping and valid ordinary array
   state. Determine presence without changing flash. A truly erased
   128 KiB region (all FF on repeated reliable reads) is one measurable
   absence condition. Any other supported absence signature would
   require separate evidence and qualification. A failed signature
   check, unknown content, readable nonblank but invalid image, timeout,
   ambiguous mapping or unverified all-FF response is **not** authority
   to treat recovery as absent.
3. Confirm the installer has a qualified OMOS recovery image for this
   board and layout, with expected exact length/format/integrity and
   maximum allocation 0x20000 bytes, including bootstrap/compression
   data and padding. Validate it before enabling erase/program. A
   distribution must not contain proprietary original recovery firmware.
4. Present the install option only for the supported, verified-empty
   case. Explain that the user needs a functioning modchip OS and an
   independent normal boot route, and that a failed/power-interrupted
   installation can leave recovery unavailable. Require an affirmative
   user confirmation: **"I have a working modchip OS."** A bootable
   BIOS alone is not equivalent to this confirmation. No preselected
   yes, automatic install, silent fallback, or install merely because
   the tool is running. Allow cancel with no modification.
5. Require explicit confirmation to write the recovery image. This
   may be one unambiguous confirmation combining step 4 and installation
   consent, for example: "I confirm my modchip OS works, and I want to
   install OMOS Recovery." Revalidate all preconditions immediately
   before the first modifying command. If anything changed, cancel
   the write. Preserve settings and any EEPROM elsewhere in flash.
6. Run the validated normal-mode driver from verified RAM/non-target
   execution, with exclusive bank ownership, complete pre-write backup
   and validated restoration route, guarded bank selection, sector
   bounds, bounded poll and exact readback. The complete image must
   verify including padding and outside-target unchanged checks.
   Normal-mode v0.3 DQ5/unknown-state HOLD contract remains normative.
   Do not auto-retry after failure. A partial installation is not a
   valid recovery image; report failure and keep normal boot available
   if possible. Do not claim atomicity across two sectors or power-loss
   safety until independently tested.

A user confirmation is an explicit prerequisite, not proof supplied by
software that all boot recovery options will work. Before release
qualify detection, image/board validation, normal-mode installation,
cold recovery boot and fault/interruption handling.

## 3. Recovery Flash tab: separate user-owned backup restoration

Only the dedicated normal-mode OMOSflash **Recovery Flash** tab may
offer a separately initiated `Restore recovery from personal backup`
action. This is a narrow explicit service exception to the earlier
blank-target-only policy, not an extension of ordinary flashing or a
new physical recovery payload option. Bundled OMOS Recovery install
continues to require reliably verified absent recovery.

- Source MUST be a user-selected local raw linear 2 MiB (0x200000)
  full-flash backup, not a recovery.bin payload, standalone arbitrary
  ROM, bank dump or update container. Derive exactly
  `backup[0x1C0000:0x1E0000]` (128 KiB, 0x20000 bytes). Immutable
  staged candidate, exact length, reject known incompatible layout or
  invalid/fully FF/fully zero recovery; validate available metadata and
  hashes. A user without metadata must confirm they own the backup and
  it is a complete compatible dump containing working recovery. The
  software cannot prove arbitrary backup bootability. Do not execute
  it for identification.
- Authorize only physical 0x1C0000–0x1CFFFF and 0x1D0000–0x1DFFFF.
  Use exactly the corresponding source bytes. Ignore every other
  source region. Never import its OS, user BIOS, settings, EEPROM or
  other flash contents. Preserve all other current flash contents.
- Require all applicable Section 2 preconditions, except the target
  need not be blank or a recognized image, and the input is the staged
  personal recovery slice rather than the bundled OMOS ROM. Reliable
  nonblank/unknown/damaged or valid existing recovery may be replaced
  only by this deliberately selected action. Ambiguous mapping/read,
  unsupported or uncertain hardware, protection or active recovery
  always prohibit writes. Genuine Xenium recovery remains read-only;
  status 00 alone is not enough to authorize a write.
- Show verified source/layout or user-attested provenance, extracted
  hash/length, target and scope. Require explicit consent to replace
  only recovery, confirmation of working modchip OS and known-good
  compatible personal backup and independent restoration route;
  preserve a separately verified current full backup. No default
  consent, automatic replacement, automatic fallback or auto-retry.
  Do not overwrite source backup. Revalidate before mutation.
- Use the common normal-mode driver from verified non-target execution;
  exact per-sector comparison/skip, verified erase/program and complete
  target readback including padding, outside-data audit, safe bank
  restoration and established DQ5/unknown-completion policy. Identical
  candidate requires zero modification. Partial replacement is failure;
  successful readback does not prove a bootable image. Provide manual
  cold recovery test instructions, with normal boot/settings check.
- Do not distribute any proprietary source backup or its recovered
  bytes. No auto import, upload, telemetry of private contents or
  production build dependency; keep testing fixtures synthetic in CI.
- The whole action requires dedicated host/Xemu and real Black ICE
  normal-mode acceptance, including explicit replacement of different
  recovery, exact restore, outside preservation and cold functional
  recovery. Genuine ICE refusal and ordinary installer/recovery
  preservation are negative gates. See full specification v0.4 A4.3.

## 4. Presence and action states

| Observed state | Bundled OMOS Recovery install | Explicit restore from personal backup |
|---|---|---|
| Supported writable OpenXenium, verified erased recovery, normal mode | Offer after gates and consent | Available after separate backup validation and consent |
| Valid existing factory recovery | Preserve; no install/default replacement | Deliberate user-owned backup restore only, including no-write identical case |
| Valid existing OMOS recovery | Preserve; no automatic update | Deliberate user-owned backup restore only |
| Reliably read nonblank unknown/partial/damaged recovery | Preserve; not absence | Explicit restore only; unknown target bytes do not waive validation |
| Unreliable reads/ambiguous mapping, genuine, protected, unsupported, or uncertain hardware | Unavailable | Unavailable |
| Physical recovery active or recovery operation | Prohibited | Prohibited |

No automatic repair, upgrade or downgrade is authorized. The ordinary
OMOSflash firmware installer never writes recovery; the two dedicated
actions above have their own hard-coded physical allowlist and are
never exposed in recovery.bin or recovery.cfg. No production installer
is yet validated against this revised policy.

## 5. Xemu versus OMOS responsibilities

The recovery-sector write prohibition is a **software operation
policy**, not a claimed universal hardware lock. Xemu should model
measured hardware capability, including Black ICE's demonstrated
ability to write recovery 1D0000 while physical recovery is asserted,
subject to the flash command/bank state machine. Preserve previously
agreed compatibility/default profiles. Do not make emulator artificially
deny low-level commands that the hardware accepted, just to force OMOS
to comply with the deployment policy. For unmeasured physical-recovery
permissions (including first sector, other hardware, interrupted
writes), label any model default as assumption/configurable behavior,
not hardware evidence.

Regression tests for production OMOS/OMOSflash should instrument
physical NOR program/erase operations and ensure zero recovery-sector
modifications on all disallowed cases, including image classification
failure, user decline, failed preflight, active recovery mode,
unsupported board, existing valid or unknown image in the bundled install action, range overlap,
and chip erase. Test the authorized erased OpenXenium normal-mode
case separately with synthetic image, guard/count traces, exact
target verification, unchanged surroundings, interruption/failure
handling, cold boot and confirmation integration. Test the explicit personal-backup
action independently with synthetic distinct whole-flash sources, invalid file/
source checks, exact slice extraction and attempted-command bounds, user
consent, restoration over a different reliably readable target, unchanged
outside bytes, idempotence, interrupted operations, and genuine refusal.
Emulation cannot
substitute for a physical release gate.

## 6. Current investigation evidence and boundary

- Black ICE normal mode (physical switch inactive): independently
  qualified successful program, erase, restore and cold persistence
  on both recovery sectors. Genuine ICE's recovery protection
  reads 01; do not extrapolate modifying permission to genuine ICE.
- Black ICE physical recovery mode: successful primed bank 10/6
  selections and user-sector cycle (0F0000), XeniumOS-sector cycle
  (1E0000), second recovery-sector cycle (1D0000). All returned
  original target data and matching outside-region CRCs.
- After restoring 1D0000, the subsequent passive recovery run
  (requested as a cold boot; mains removal not separately reconfirmed)
  executed the diagnostic and passed all six stages, verifying
  sample reads of the restored recovery bank and full target
  sector in bank 6. This is evidence of recovery execution, not
  full 128 KiB recovery byte-for-byte cold verification.
- Physical recovery first-sector v0.9 was prepared and native/static
  tested, but no hardware result has been received. It is deferred
  as unnecessary for the approved installation policy, not marked
  pass or fail. Future recovery research should focus on independent
  recovery image format/bootstrap, read-only detection, recovery
  payload handling, and normal-mode OMOSflash installation on a
  deliberately prepared supported test chip.

The original recovery area remains preserved during recovery,
regardless of demonstrated NOR write capability. This deployment
policy retains the project owner's decision on 19 December 2026,
with the 20 December 2026 normal-mode personal-backup restore addition.
The latter is a new implementation requirement, not a new hardware result.
