<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium / OpenXenium recovery command-access implementation addendum v0.1

> **Status:** measured result (physical recovery mode, query commands only; no program or erase) and the emulator and driver model drawn from it.  
> **Specimens tested:** one genuine Xenium ICE and one Black ICE. The blue OpenXenium was not tested in physical recovery mode.  
> **Implementation status:** not implemented: OMOS does not run flash commands in physical recovery mode, and the xemu fork models the recovery switch (bank 10 at power-on) but not genuine ICE's query gate.  
> **Edited for publication (2026-12-22):** published from the newest copy of v0.1 (the one that records the operator's later confirmation that the chip was unplugged from the LPC header to change the switch); the factory restore regions are marked as coming from analysis of the factory payload's behaviour. Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

19 December 2026 — companion to the v0.1 Xemu / OMOS implementation
specification. Supersedes section 2.8's previous provisional
switch-active command-response model and clarifies recovery gates in
sections 3–5. It does not replace normal-mode mappings, profiles or
other validated contracts. No production code changes are implied.

## 1. Measured behaviour

On genuine Xenium ICE, in the initial physical recovery state (bank 10),
flash mode commands leave ordinary array reads unchanged even though
flash mapping and CPLD bank readback are valid. Explicit same-bank
selection (byte OUT 0A to I/O port EF, after validated LPC priming)
before the first flash mode command enables electronic ID and CFI on
all three tested CPU physical aliases. Black ICE (legacy OpenXenium)
does not require the selection to enter these modes.

| Physical recovery test | Genuine ICE before EF=0A | Genuine ICE after EF=0A | Black ICE before/after EF=0A |
|---|---|---|---|
| ID AA/55/90 at base+AAAA/+5555/+AAAA | unchanged ordinary bytes | 01 C4 | 01 C4 |
| Direct CFI 98 at base+AA | unchanged ordinary bytes | QRY PRI13 | QRY PRI13 |
| Internal protection (valid only after ID) | not available | mask 03 | mask 00 |
| F0/reset and sampled array restoration | verified | verified | verified |

Bases FF000000, FFF00000, FFFC0000. ID read offsets 0,2; CFI QRY
offsets 20,22,24 and PRI13 at 80,82,84,86,88. All byte-addressed.
Repeated queries, including lower-aperture repeats, were tested.
On each device, both A (zero bank-select OUTs) and B (one pre-command
same-bank OUT) completed five stages with independent sampled restoration
checks. Prior normal-mode work establishes ID/reset access without
physical recovery state. The five-stage factory-aperture experiment
also demonstrated selections 10 -> 1 -> 2 -> 10 with recovery active,
after selection 10 already established command access. The operator subsequently confirmed physically removing the modchip from
the LPC header each time to change the recovery switch. This interrupts
the LPC supply path and supports fresh CPLD starts. Full console mains
removal was not a separately controlled step; auxiliary power and
rail decay were not independently measured. Physical mechanism, reset lifetime and
first-write behaviour for bank values other than 0A are not measured.

## 2. Xemu model and regression tests

- Preserve existing default profile behaviour and plain Xbox/no modchip
  regression. Apply new behaviour only to the measured genuine-ICE
  physical-recovery profile; keep normal-mode bank 10 functional.
- Model an independent recovery command-query-enable state (initially
  false under the measured genuine switch-active entry condition).
  While false, tested mode commands do not change array-read response.
  On a valid accepted EF=0A same-bank write while in that state, enable
  the tested autoselect/CFI paths. Do not require a change in bank nibble.
  Legacy OpenXenium permits these mode commands without reselection.
- This is a behavioural state, not a shown hardware flip-flop or proof
  of a universal write-inhibit gate. Separate it from NOR internal
  protection, CPLD effective program/erase access and software policy.
- A first write to other valid bank numbers, warm reset behaviour,
  physical-switch transitions, D0/TSOP handoff and modifying commands
  remain explicitly unmeasured; any policy for them is a documented
  model assumption, configurable if needed. Do not propagate the
  initial query inhibit to normal-mode bank 10.
- Model sampled aperture mapping through tested valid selections and
  normal NOR command-state/reset semantics. Preserve query-enable state
  in snapshots or reject unsupported saves; define cold initialization
  separate from warm reset assumptions.

Acceptance fixtures: synthesize distinct bank contents, no original
firmware data needed. For each hardware profile, compare A and B
from equivalent initialized switch-active state:

1. Both must map bank 10 ordinary data, expected bank register, and
   consistent mirrored samples. Four lower quarters, two high aliases.
2. A must not issue any EF OUT. Five rows (lower twice, upper FFF00000,
   upper FFFC0000, lower final). Genuine A unchanged array response and
   unavailable protection; legacy OX A ID/CFI recognized and protection
   available. No command history alone enables genuine A.
3. B exactly one EF=0A write BEFORE the first flash mode command.
   Genuine B recognizes ID/CFI from first row; legacy OX B unchanged
   relative to A. In recognized mode, correct sector status (below).
4. Both reset after every attempted query and verify original samples,
   command/read offsets and final bank register. Verify no program,
   erase or protection changes and no mapped backing modification in
   these non-programming sequences. A failure must not authorize writes.
5. Normal boot regression for genuine and legacy, new tests opt-in,
   and no-modchip regression. Distinguish model assertions from physical
   observations. Future tests must characterize other entry/reset states.

## 3. OMOS common driver and recovery workflow

Use guarded repeated EE/EF reads (discard the potentially stale first;
check stable signature 55 and repeated expected low bank nibble with
physical recovery bit7 clear). Prime EF with consecutive reads and
immediately issue the valid intended bank select, low nibble only as
tested. Verify selected bank and known independent mapped sample.
**Do not optimize away a same-bank EF=0A write when establishing a
physical-recovery flash command session.** Use verified ID to establish
command access; do not interpret unchanged array header as an ID.
Check CFI/geometry against ID and validated top-boot sector map.
On exit issue the appropriate reset and verify array mapping/state;
serialize and stop on uncertainty. The lower aperture FF000000 and
byte unlock pair AAAA/5555 match the original programming path.
This is an access-establishment precondition, not authorization for
program or erase. Exact behavior with first select to different banks
requires more characterization; always independently verify the intended
bank after selection. The measured factory-aperture sequence after
initial EF=0A permits bank 1/2/10 selections during physical recovery.

Bank 10 physical flash 1C0000–1FFFFF, seven internal sector-status
reads at relative offsets 4,10004,20004,30004,38004,3A004,3C004 in
verified autoselect. On genuine ICE the first two sectors (1C0000 and
1D0000, each 64 KiB) report protected; the remaining five report
unprotected. Black ICE reports all seven unprotected. These agree
with normal-mode queries. Treat unavailable protection as unknown,
not unprotected. Never alter protection as a detection procedure.
The combination is a behavioural fingerprint, not authentication,
CPLD version evidence, or runtime requirement to enter recovery.

Normal factory restore regions (from analysis of the factory recovery payload; which regions it writes, not its code): bank 1
180000–1BFFFF (256 KiB), bank 2 100000–17FFFF (512 KiB), bank 10
1E0000–1FFFFF (128 KiB, skipping the two recovery sectors). Do not
reproduce exceptional destructive fallback paths. The independent
OMOS recovery project must define its own safe restore policy and
protect user data/recovery, with independently validated placement.
Open replacement for supported OpenXenium only after effective write
permissions and safe backup/installation verification. No original
recovery code, firmware data or assets are part of this addendum.

## 4. Remaining qualification

No flash program/erase command issued in these experiments. No full
post-test flash readback received. All four payloads shut down per
operator, settings appeared present; exact BIOS entry retention not
separately confirmed. Physical LPC disconnection to change the switch
was explicitly confirmed; full mains removal not independently
controlled, no supply-rail measurements. Tested
specimens only: genuine ICE and Black ICE; blue OX physical switch
and other variants deferred. Next modifying gate, if authorized:
expendable user-bank sector in normal mode, verified backup and
independent restoration path, exact geometry and target check,
controlled program/erase with bounded polling, neighboring sectors
and complete power-cycle persistence checks. This addendum does not
authorize such a test or installer write.
