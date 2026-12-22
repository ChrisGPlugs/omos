<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium / OpenXenium — Black ICE flash write qualification addendum v0.1

> **Status:** measured result (one program, erase and restore cycle of one 64 KiB user sector, normal mode) and the driver contract drawn from it.  
> **Specimens tested:** one Black ICE (OpenXenium-compatible, Spansion S29AL016J). Genuine ICE writes are in settings_sector_qualification.md.  
> **Implementation status:** implemented: OMOS's Xenium driver programs and erases with this sequence and these checks.  
> **Edited for publication (2026-12-22):** none to the technical content. Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

19 December 2026. Companion to the v0.1 Xemu / OMOS implementation
specification and recovery command-access addendum. This is a measured
normal-mode qualification, not authorization for additional hardware
writes. It supersedes the blanket “effective program/erase unknown”
statement only for the specific tested case below. No production code
is changed by this research.

## 1. Hardware-qualified scope

- One Black ICE, an OpenXenium-compatible board exhibiting the legacy
  stale first I/O read symptom. Electronic flash ID 01 C4, consistent
  with a 2 MiB top-boot AMD/Spansion-compatible flash.
- Normal operating mode only, physical recovery switch inactive; known
  good 256 KiB BIOS bank 3 active at entry, bank 6 selected for the
  actual modification. Research application was a standalone XBE.
- Physically reserved 64 KiB sector 0F0000–0FFFFF; bank 6 physical
  base 0C0000, bank-relative byte offsets 030000–03FFFF. Only this
  sector was modified. Bank 3 restoration was verified throughout.
- Two full preflight reads, reconstructing user flash via bank 9 and
  independently via individual banks 3–6; internal portions read via
  banks 2, 1 and 10. Mirrors and known anchors passed. Two 2,097,152
  byte backups compared byte for byte and on HDD readback, with equal
  SHA-256 confirmed by the operator's PC verification. Independent
  full-flash restoration capability and expendable target agreed.
- Before writes, enter autoselect and verify ID 01 C4 and target lock
  status 00 at bank-relative 030004, then F0 and verify array contents.
  A lock value alone is not proof of effective CPLD permissions.

## 2. Measured operation sequence and results

All addresses below are byte addresses in the uncached normal-mode
flash aperture, relative to the selected bank. The standard unlock
pair 0AAA / 0555 (previously verified in autoselect) was used for
both modifying operations. The full alternate unlock pair AAAA /
5555 was verified for mode commands in prior work, not for this
modifying sequence.

| Operation | Command cycles (offset:data, hex) |
|---|---|
| Byte program | 0AAA:AA, 0555:55, 0AAA:A0, target:desired byte |
| Single sector erase | 0AAA:AA, 0555:55, 0AAA:80, 0AAA:AA, 0555:55, 030000:30 |
| Autoselect / reset | 0AAA:AA, 0555:55, 0AAA:90; ID at 0/2, sector status at relative sector start+4; F0 at 0 |

These are commands in the selected aperture, not physical absolute
addresses. Guard the data/erase target against the physical policy
and selected bank; unlock cycles are command addresses, not writes
to independent data bytes. No data command to the recovery, settings,
EEPROM, boot/manager region or any other user sector was authorized.

| State | Target CRC32 | Full 2 MiB CRC32 | Physical result |
|---|---|---|---|
| Original | F9CBFBAD | 3117F11F | 64781 non-FF, 755 FF |
| Program | 2DBA1E60 | 07822C97 | one byte at 0F04B8 (relative 0304B8), FF -> 25 |
| Program persistence | 2DBA1E60 | 07822C97 | same single change after confirmed mains removal |
| Sector erase | DEAB7E4E | 69E96C46 | all 65536 bytes FF, 64782 changed vs programmed state |
| Erase persistence | DEAB7E4E | 69E96C46 | erased state persisted after confirmed mains removal |
| Restoration | F9CBFBAD | 3117F11F | 64781 byte programs issued and verified; 755 FF skipped |
| Restoration persistence scan | F9CBFBAD | 3117F11F | full image again equals original byte for byte |

No outside-target changes were reported at any stage; the immediate
and persistence comparisons used independently reconstructed complete
images, not CRCs alone. CRCs are the compact fingerprints above.
Both power-removal cycles after programming and erase were confirmed
by the operator (at least 30 seconds, then bank 3 and retained other
BIOS entries/settings). The restoration repeat-read pass is recorded;
final cold-power/boot confirmation is recorded separately below.

The operator subsequently confirmed mains disconnection before the restoration persistence test and successful boot of the restored fourth BIOS (bank 6). Earlier program and erase cold-power cycles and other BIOS/settings retention were confirmed. No independent rail measurement was performed.

### Timing observations (not datasheet limits)

- The marker program completed with six polling/readback reads,
  reported elapsed 0 ms (timer resolution; not zero physical time).
- The sector erase completed with 208130 polling/readback reads
  and reported 449 ms. DQ7 match and two FF reads were observed.
- The restoration successfully programmed 64781 bytes in nine
  blocks: one initial 256-byte canary, seven 8192-byte blocks, and
  a final 7936-byte block. Total program-loop intervals 2620 ms,
  approximately 24726 successful bytes/s or 40.44 microseconds
  per programmed byte, including per-byte software guards and polling.
  These intervals exclude the independent full scans, per-block
  aperture verification and restoration, setup and other overhead.
  Total 388089 poll/readback reads, largest measured per-byte interval
  1 ms (millisecond clock). No logic analyser or RY/BY# observations.
- Successful program/erase polling used DQ7, with DQ5 failure
  handling, then two exact target reads. A transition alone did not
  count as success. On successful bulk program and successful erase
  it returned to array without a routine F0 between operations. The
  tested time and iteration bounds are policy, not a measured upper
  hardware limit. Timeouts and terminal-error handling were tested
  with synthetic fault injection, not induced on the real device.
- No extra fixed wait was inserted after the verified primed bank
  selection. No experiment characterized writes from a flash-resident
  executing image, other CPLD states, or interrupt/power-loss recovery.

## 3. Common OMOS driver guidance

Implement the independently measured primed selection consistently
before and after accessing a target. Do not optimize away required
physical-recovery same-bank selection (separate addendum). Keep
electronic flash identity/geometry, internal protection, effective
access capability, execution safety and software scope distinct.

For a candidate write, establish valid chip identity, correct top-boot
geometry from device ID and reconciled CFI (never rely on PRI 4F alone),
selected target bank and actual mapped contents. Check the entire
physical destination against a narrowly allowed range, and require a
full-sector boundary for erase. Explicitly forbid chip erase. Verify
internal lock and reset to verified array before modification.

The measured per-byte safe path:
1. Verified intended bank and translated byte; two matching old
   bytes, with programming allowed only when (old & desired)==desired.
   In the qualified restoration, each old byte was required to be FF;
   arbitrary additional bit clearing on previously programmed bytes
   is a normal NOR model behavior, not separately hardware qualified.
2. Issue the four adjacent program cycles using translated offsets;
   no unnecessary bus access between the command cycles.
3. Use bounded DQ7/DQ5 polling; require repeated exact array readback.
   In particular DQ7 may already equal the desired bit before
   programming; an unchanged FF read must not count as success.
4. Skip equal data (including FF on a freshly erased destination).
   Never turn a 0 back into 1 by program; only an independently
   authorized complete-sector erase and rewrite can do so.
5. No blind retry on ignored command, unexpected state, timeout or
   readback mismatch. Return error with address, expected/observed
   data and operation. Only a known terminal error and valid bank
   may justify the documented F0 reset. Do not switch banks,
   reboot or send reset when an operation may still be busy.
6. Verify affected sector and neighboring bytes and the original
   bank; check full-chip isolation in hardware qualification. A
   verified RAM-executing writer and recovery strategy are prerequisites
   for any additional scope. Preserve backups and diagnostic attempt
   evidence. No automatic activation of previously unqualified writers.

Diagnostic geometry and scope must remain per sector, never inferred
from the fact that a bank is 256 KiB or larger. The research workflow
included a 256-byte canary, full-chip audit and bounded block checks;
these are qualification safeguards, not a production throughput
requirement.

## 4. Xemu emulation and regression acceptance

Keep default Xemu and no-modchip compatibility unchanged. Apply the
measured normal-mode Black ICE case within the opt-in legacy profile;
do not change genuine recovery write protection or imply all OX CPLD
revisions were tested. Preserve the independent recovery query-enable
state model from the recovery addendum.

Use a backing 2 MiB NOR state and the verified bank-address translation,
not separate writable memory copies per bank. In byte program,
change only the physical byte; in sector erase change all and only
the specified physical erase sector to FF. Reject prohibited 0->1
programming and keep locked/unknown effective access distinct from
internal protection reporting. Implement mode/command state,
documented status transitions and bounded completion; expose
configurable timing/error/partial-operation modes for testing.
Measurements are representative, not cycle-accurate busy durations.
Persistence: after successful operation save/flush appropriate
backing or overlay; cold reset/reopen preserves flash data and resets
volatile guest/device state according to the relevant measured or
explicitly assumed profile. Never overwrite a user's only backup.

Synthetic test image (no proprietary firmware required): unique
contents in each physical region and FF at 0F04B8. With ordinary
bank 3 and primed select bank 6, verify:
1. Read preflight through both mappings and confirm mirrors.
2. Program FF->25 at 0304B8; assert one physical-byte difference.
3. Cold restart/reopen and assert marker plus unchanged remainder.
4. Single standard sector erase at 030000, assert exactly the 64 KiB
   sector erased and 31 remaining 64 KiB fingerprint ranges unchanged.
5. Cold restart/reopen and assert erased state.
6. Restore original non-FF bytes using individual programming and
   verify complete original image after restart. Check every mapped
   mirror and bank restoration. Derive fingerprints from the synthetic
   fixture, not the historical measured CRCs.
7. Negative tests: stale/invalid bank, wrong geometry or ID,
   lock/refused write, ignored program with DQ7 already correct,
   stuck busy, DQ5 terminal failure, partial erase/program, extra
   neighbor/other-bank corruption, non-erased old byte/0->1 request,
   invalid scope, attempted chip erase, and failed restoration.
   Require no new modifying commands on guard failure and no
   automatic retry on ambiguous state. These are model/host fault tests,
   not affirmative evidence of those physical failure responses.

## 5. Outstanding hardware questions

This completes the first normal-mode user-sector modification cycle
on Black ICE, not a release qualification for all flash. Genuine ICE
and other OpenXenium revision write behavior, recovery-area effective
writes in normal and physical recovery modes, settings/EEPROM top-boot
small-sector erase/persistence, active-bank execution hazards, reset/
interrupted-operation behavior and electrical timing remain separate
gates. There is no permission to test those regions simply because
Black ICE bank 6 worked. Preserve genuine recovery and unknown
recovery by default. An open OMOS recovery installation experiment
requires its own reviewed recovery-specific safe target/backup plan.

Reference: S29AL016J datasheet, document 002-00777 Rev. Q, geometry,
command definitions, write operation status and erase/program timing:
https://www.infineon.com/assets/row/public/documents/10/49/infineon-s29al016j-16-mbit-2m-x-8-bit-1m-x-16-bit-3-v-boot-sector-flash-datasheet-en.pdf
