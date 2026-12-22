<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Xenium / OpenXenium implementation specification

> **Status:** specification, with measured results tagged HW (normal mode, read and query only; no flash writes).  
> **Specimens tested:** one genuine Xenium ICE (AMD AM29LV160MT), one Black ICE and one blue OpenXenium (Spansion S29AL016J), all XC9572XL.  
> **Implementation status:** implemented: OMOS's Xenium driver (`src/xenium/`) and the genuine-ice and openxenium-legacy profiles of the xemu fork (github.com/ChrisGPlugs/xemu, branch omos/dev). Later addenda in this folder supersede parts of it (section 2.8, write behaviour).  
> **Edited for publication (2026-12-22):** the opening paragraph no longer calls the document an agent handoff; the driver target names the public repository. Read [FINDINGS.md](FINDINGS.md) first.  
> Writing modchip flash can make a chip unbootable. These documents describe tested specimens, not every board revision.

## Xemu modchip emulation and OMOS common hardware driver

**Version 0.1 — 19 December 2026**  
**Status:** Implementation baseline; independently verified normal-mode behaviour, with explicitly provisional recovery and modifying-operation behaviour.  
**Xemu target:** https://github.com/ChrisGPlugs/xemu  
**Driver target:** OMOS, https://github.com/ChrisGPlugs/omos.

## 1. Purpose and implementation boundaries

This specification was written for the Xemu and OMOS implementation work. The physical hardware investigation was a separate workstream; its later results are in the addenda beside this file and summarised in [FINDINGS.md](FINDINGS.md). Implement the measured behaviours now; do not wait for every remaining hardware function to be characterised.

The two deliverables are:

1. A single configurable Xenium-compatible modchip device in the author's Xemu fork, with genuine ICE and legacy OpenXenium profiles. Its purpose is to exercise the actual guest-visible device interface, including observed faults.
2. A single common Xenium-compatible OMOS driver using a bus abstraction and a verified bank/control-register transaction path. Its purpose is reliable device access on both hardware families and under Xemu.

No original proprietary recovery image, BIOS, settings data or implementation is required or distributed by this specification. Use synthetic flash fixtures, independently authored firmware and the user's own lawfully obtained images for local testing. Do not copy third-party firmware implementations into OMOS; follow the target repositories' licensing and attribution rules. This is an interface and behaviour specification, not a request to reproduce a proprietary UI or firmware.

Requirements use MUST (required), SHOULD (recommended), MAY (optional). Status tags:

- **HW:** physically demonstrated on the tested boards under the stated conditions.
- **SOURCE:** described by public source or flash documentation, or used in an existing source interface; not necessarily established on physical boards.
- **MODEL:** proposed reproducible simulation or driver policy, not a hardware observation.
- **OPEN:** not established; do not represent it as verified hardware behaviour.

Tested hardware comprises one genuine Xenium ICE (AMD AM29LV160MT-100EI), Black ICE and a blue OpenXenium (Spansion S29AL016J70TFI01), XC9572XL-based. All report byte-mode ID 01 C4, 2 MiB top-boot NOR. Neither genuine Xenium Blue nor Gold was independently tested; do not claim their exact behaviour or physical revision compatibility yet. The two OpenXenium-style specimens exhibit the same measured stale-nibble defect; their programmed CPLD revisions are not proven.

## 2. Shared hardware contract

### 2.1 Address spaces and flash layout [HW, SOURCE]

All addresses in this section are hexadecimal **byte offsets**, unless labelled otherwise. Flash capacity is 0x200000 (2 MiB). The normal-mode uncached CPU physical aperture tested by OMOS is 0xFF000000–0xFF0FFFFF; its 1 MiB relative offsets are 0x000000–0x0FFFFF. Each selected bank sets the high bits of the physical flash address. For a valid bank b and an offset u within this aperture:

    physical_flash_offset = bank_base[b] + (u % bank_size[b])

The following bank IDs are distinct logical selections, not independent physical storage allocations:

| Bank ID | Physical base | Size | Usual logical purpose | Quarters Q0 Q1 Q2 Q3 in 1 MiB aperture |
|---:|---:|---:|---|---|
| 1 | 180000 | 040000 (256 KiB) | Boot | P6 P6 P6 P6 |
| 2 | 100000 | 080000 (512 KiB) | Manager | P4 P5 P4 P5 |
| 3 | 000000 | 040000 (256 KiB) | User 1 | P0 P0 P0 P0 |
| 4 | 040000 | 040000 (256 KiB) | User 2 | P1 P1 P1 P1 |
| 5 | 080000 | 040000 (256 KiB) | User 3 | P2 P2 P2 P2 |
| 6 | 0C0000 | 040000 (256 KiB) | User 4 | P3 P3 P3 P3 |
| 7 | 000000 | 080000 (512 KiB) | Lower user half | P0 P1 P0 P1 |
| 8 | 080000 | 080000 (512 KiB) | Upper user half | P2 P3 P2 P3 |
| 9 | 000000 | 100000 (1 MiB) | Entire user area | P0 P1 P2 P3 |
| 10 | 1C0000 | 040000 (256 KiB) | Recovery/tail | P7 P7 P7 P7 |

P0–P7 are consecutive 256 KiB physical content quarters. A fully populated distinct-content experiment produced exactly one match for every expected quarter, including mirrored reads, on all three boards. This establishes guest-visible normal-mode mapping, not direct probe measurements of individual pins.

Bank 0 is a special onboard-flash/TSOP handoff according to public OpenXenium source; it is NOT a 2 MiB modchip flash window, was not exercised in the controlled hardware tests, and is outside the verified temporary-select/restore contract. IDs 11–15 are unsupported/unknown: reject in driver, trace in emulator, and do not alias them silently. Boot sequencing, reset lifetime and handoff require further verification.

The first 1 MiB may be represented as 4×256 KiB, two 512 KiB halves, one 512 KiB half with two 256 KiB banks in the other, or one 1 MiB bank. Never treat overlapping logical banks as separate capacity.

### 2.2 Control ports [HW, SOURCE]

The relevant port accesses are 8-bit IN and OUT. Do not assume wider I/O, MMIO caching or all timing behaviours have been validated.

| Register | Read | Write |
|---|---|---|
| 00EE | 55 signature in a correctly decoded cycle | LED outputs: bits 0 red, 1 green, 2 blue (public source) |
| 00EF | bits 3:0 bank; bit 7 active-low physical recovery switch; bits 4–6 not a reliable writable-latch readback | bits 3:0 select bank; bits 4–6 associated with SPI/header outputs; bit 7 not a bank-select output |

Normal-mode values observed on all three boards included B1–BA (bank low nibble). Use mask 8F: bank 3 with recovery inactive is 83 under this mask, irrespective of header-input bits. Public OpenXenium VHDL assigns read bits 4/5 from header inputs and bit 6 zero. Write bits 4 MOSI, 5 CS (assignment disabled in the reviewed public implementation), 6 SCK. Logical LED outputs are separate from the signature and board-specific physical colour modifications. Source-derived defaults: RED LED and bank 1 at initialization. Do not imply these are measured reset/power-cycle defaults on every genuine revision.

SPI is out of the verified release scope. The successful bank writes had high nibble zero and no active SPI devices. Do NOT preserve output bits by blindly read-modify-writing EF: read and write meanings differ. Exclusive no-SPI mode is the v0.1 supported contract; a future SPI owner may maintain a validated output shadow under the same transaction lock.

### 2.3 OpenXenium stale-nibble response [HW; source explanation]

Legacy OpenXenium-style hardware can reject the first EE/EF I/O operation following a flash access with low nibble 0–D.

| Prior flash address low nibble | Genuine ICE first EE/EF read | Legacy OpenXenium first | Legacy OpenXenium second, consecutive |
|---|---|---|---|
| 0–D | 55 / current EF | FF / FF | 55 / current EF |
| E–F | 55 / current EF | 55 / current EF | 55 / current EF |

Observed in all three normal-mode specimens across controlled address patterns. EE/EF accesses here were separate trials, each preceded by its prescribed flash read. A single unprimed OUT can also fail to change bank. Consecutive repeated reads recover; the error is address-dependent, not proven to be a wait-time problem. Public OpenXenium VHDL's clocked address-gathering branch uses the old latched bits 3:1 when checking the port, because the new low nibble assignment is not yet visible within the process. Treat the exact installed bitstream as unknown.

Recommended emulator event-level approximation (MODEL consistent with HW for the tested transactions):

    on byte flash memory transaction:
        prior_low_nibble = effective LPC address & 0xF
    on byte port transaction at EE or EF:
        accepted = correct_profile OR (prior_low_nibble & 0xE) == 0xE
        prior_low_nibble = port & 0xF  // also on rejected relevant transaction
        if !accepted: return FF on read, no register update on write
        else: perform the normal register operation

For tested bank maps, mirroring preserves the low nibble. Do not use a one-shot random fault or automatically fix a guest's I/O; consecutive priming is performed by the driver. Generalisation to arbitrary unsupported I/O ports and wide transactions is OPEN; route through normal Xemu I/O dispatch, document chosen model and keep the tested byte operations deterministic.

### 2.4 Robust selection and restoration transaction [HW]

Required common-driver procedure in normal mode, for targets 1–10 only:

    acquire exclusive device transaction ownership
    read EE 3 consecutive times; ignore first, require second == third == 55
    read EF 3 consecutive times; ignore first
    require second & 8F == third & 8F == 80 | current_bank
    require current_bank in 1..10 and recovery switch inactive
    record original bank and a trusted ordinary-array fingerprint
    verify expected starting bank when one is known
    if requested bank differs:
        read a known ordinary flash byte at window offset 10002 (tested)
        read EF 3 consecutive times, with no other deliberate I/O
        require second/third masked value == 80 | current_bank
        immediately OUT EF, target low nibble
        verify stable EE and EF with the same triplet rules
        require masked EF == 80 | target_bank
    verify intended mapped content when a trusted reference is available
    perform the bounded, validated operation
    return flash to confirmed ordinary-array mode if a query changed mode
    restore original bank using the same guarded select procedure
    verify original bank + original ordinary-array fingerprint
    release ownership; return verified result

Triplet reads and OUT must not be separated by logging, unrelated bus accesses or callbacks. Use compiler/CPU/I/O ordering appropriate to the real platform, and serialize competing clients; interruption/concurrent-access robustness is not yet established. The deliberate prior-flash read is part of the hardware-validated sequence, not a magic delay. It MUST NOT be performed while array mode is uncertain. No extra wait was necessary in tested normal-mode transitions and mode commands.

All ordinary operations that change bank use a result-bearing transaction; a destructor may perform only safe bounded cleanup, not an unconditional saved-bank OUT, and MUST NOT hide cleanup failure. Do not silently substitute bank 0 on FF or invalid readback. Avoid blindly retrying an OUT. If a valid current state and array mode are known, at most one bounded emergency restore may be attempted; if still unverified, mark the device faulted and refuse subsequent flash operations or automatic reboot/dashboard return. Flash mode uncertainty forbids further bank selection. The caller must report the failure and provide a safe shutdown/reboot path under operator control.

### 2.5 NOR flash identity, capacity and geometry [HW]

Both tested parts expose manufacturer/device 01 C4 at byte offsets 0, 2 after successful autoselect. This is a known top-boot part identity in this investigation, not a vendor or modchip-family discriminator. A bottom-boot 01 49 variant is documented but has not been qualified here.

| Byte start (inclusive) | End (inclusive) | Erase sector size/count |
|---:|---:|---|
| 000000 | 1EFFFF | 31 × 10000 (64 KiB) |
| 1F0000 | 1F7FFF | 1 × 8000 (32 KiB) |
| 1F8000 | 1F9FFF | 1 × 2000 (8 KiB) |
| 1FA000 | 1FBFFF | 1 × 2000 (8 KiB) |
| 1FC000 | 1FFFFF | 1 × 4000 (16 KiB) |

35 sectors. Sector geometry is a property of the physical flash, not the currently selected bank. For any erase range, calculate the complete physical sector(s) covered, verify boundaries, ensure permitted scope for every sector and reject arithmetic overflow before sending commands.

CFI uses byte offset 2*i for field i in the observed byte-mode driver path. Query entry 98 at window offset AA and exit F0, historically observed in normal-mode CFI queries. Core fields: QRY at 10–12; command set index 13/14 = 0002; primary table pointer 15/16 = 0040; capacity exponent at 27 = 15; erase region count 2C = 04. Observed raw region descriptor sequence at field 2D consists of the following little-endian fields:

| Descriptor index | Blocks-minus-one | Block-size units of 256 bytes | Meaning |
|---|---:|---:|---|
| 0 | 0000 | 0040 | 1 × 16 KiB |
| 1 | 0001 | 0020 | 2 × 8 KiB |
| 2 | 0000 | 0080 | 1 × 32 KiB |
| 3 | 001E | 0100 | 31 × 64 KiB |

This observed descriptor order is small-to-large even for the top-boot part. The physical ascending-address map is the reverse ordering. AMD's observed PRI 1.3 field 4F was 00; Spansion's was 03. AMD AM29LV160M's vendor-specific documented table does not make 4F a dependable universal flag. **Do not default to bottom boot if field 4F is zero.** An earlier incorrectly constructed geometry allowed a purported small sector erase in the first 64 KiB to affect that whole physical 64 KiB sector. This is a critical safety requirement.

For an emulator fixture, the observed CFI values (field offsets, not host byte addresses) are:

    offset    genuine AMD                      Spansion
    10        51525902004000000000002736000007  51525902004000000000002736000003
    20        000a0001000400150200000004000040  00090005000400150200000004000040
    30        0001002000000080001e000001000000  0001002000000080001e000001000000
    40        50524931330802010104000000000000  50524931330c02010104000000000003

These are observed identification/geometry fields, not firmware. Do not invent undocumented vendor bytes outside the observed range. Additional fields MAY use documented defaults, clearly marked SOURCE/MODEL.

Driver must read/validate ID independently of CFI, check QRY, command set compatibility, capacity, descriptor count, checked multiplication/sum and geometry against the known ID-specific table. For known 01 C4, select the correct ascending 31×64K then 32K/8K/8K/16K map, reconcile CFI of either ordering with it, and reject contradictory size/descriptor/explicit orientation information. Missing/undefined boot flag is permitted for the known AMD profile; unknown or contradictory part/geometry never enables modification. A documented ID-only fallback MAY allow reporting geometry/read operations but does not establish write authorization. Cache only for a known unchanged device/session; invalidate on reset or identity failure. The flash ID itself cannot identify genuine vs OpenXenium.

### 2.6 Normal-mode mode commands [HW]

Use the canonical driver pair AAAA/5555 within the selected bank's host aperture:

    write AA @ AAAA
    write 55 @ 5555
    write 90 @ AAAA
    read manufacturer @ 0, device @ 2
    write F0 @ 0  // return to ordinary array

Both short and long pairs worked on every selected bank on every board, including the last host-aperture quarter.

| First/third host offset | Second host offset |
|---:|---:|
| 00AAAA | 005555 |
| 000AAA | 000555 |
| 0CAAAA | 0C5555 |
| 0C0AAA | 0C0555 |

All 120 sessions (4 pairs × 10 banks × 3 boards) returned 01 C4 twice at each of Q0–Q3 starts (960 verified ID pairs); 150 initial/query F0 resets were verified, all 162 bank-register OUTs succeeded, and 249 complete-window fingerprint records agreed. All per-board fingerprints matched the preceding passive experiment. No arbitrary extra delay was introduced. These observations cover the tested complete mode-command sequences, not mixed unlock cycles, every possible write address, actual program/erase, concurrent access or exact electrical timing.

The emulator MUST represent command mode as physical NOR state shared across aliases and logical banks, not a mode attached to an individual bank-local copy. In normal mode, ID visibility in all four quarters and F0 return-to-array at offset zero MUST match the tests. Decode the x8 unlock addresses by the documented relevant low address bits (the observed byte pairs are equivalent under the low-11-bit mask); the upper bank/alias bits must not prevent these four sequences. Never require the bank-specific physical flash base to be written into the host address. Mode commands must leave array bytes unchanged.

Driver must check stable selected bank before command sequences, read ID twice and verify that the ordinary-array baseline cannot itself be mistaken for the expected ID pair where that reference is available; verify bank and array fingerprints after F0 before restoring. Report query failure/unknown state rather than interpreting ordinary array data as an ID or as unprotected.

### 2.7 Internal sector protection [HW]

In normal mode, autoselect protection verify byte is at the selected sector's relative physical start + 4, with proper bank translation. 00 = flash reports unprotected; 01 = reports protected. Other values or unstable ID/state are unknown/errors, NOT permission to modify.

| Physical sector start | Genuine ICE | Black ICE / OpenXenium |
|---:|---:|---:|
| 180000, 190000, 1A0000, 1B0000 | 00 each | 00 each |
| 1C0000, 1D0000 | 01 each | 00 each |
| 1E0000, 1F0000, 1F8000, 1FA000, 1FC000 | 00 each | 00 each |

Two independent queries per bank (1 and 10), across three boards, with 66 raw status reads, all agreed and returned to verified array state. Protection of sectors outside these measured ranges is OPEN. Configure unknown sector status explicitly in emulator; for a lab simulation MAY choose a documented default and expose it separately from measured profile values. Do not use 00 as proof that a CPLD allows programming, that software policy permits writes, or that the region is expendable.

Maintain three distinct concepts: (a) flash-internal protection, (b) CPLD/board effective access or gating, and (c) OMOS policy authorization. Uncertainty in any relevant layer denies a physical modifying operation.

### 2.8 Physical hardware recovery [HW partial, SOURCE, OPEN]

A physical recovery switch is distinct from software-selecting bank 10. Normal mode: both tested families permit bank-10 ID/reset. With hardware recovery active, earlier standalone payload observations saw matching recovery samples at CPU physical FFF00000, FFF40000, FFF80000, FFFC0000 on genuine ICE and Black ICE. A guarded autoselect attempt at FFFC0000 plus AAA/555 returned ordinary 09 00 on genuine ICE, while Black ICE returned 01 C4. This is a specific observed difference, not yet proof of universal write inhibit. The blue OpenXenium has not been independently tested in that particular switch-active ID experiment.

Public OpenXenium source forces recovery bank 10 during boot when the active-low switch is asserted under its D0/TSOPBOOT conditions. Recovery boot bank select, D0 gating and reset transitions are SOURCE until separately validated. The genuine failure might arise from switch-dependent gating or another difference in execution environment. Emulator should keep software bank 10 fully functional in normal mode and implement a separately configurable switch-active model. Offer a clearly labelled experimental model matching the specific earlier observation (genuine: autoselect not observed; legacy OX: observed). Do not silently apply a global write block or permit all recovery writes based on these observations.

The independent open OMOS recovery firmware is a future work package: package from independently authored code, optionally install on supported OpenXenium hardware after effective permissions and boundaries are verified; preserve genuine/unknown recovery and the settings and EEPROM regions. The current work does not include a proprietary recovery payload or a validated open replacement.

## 3. Xemu implementation work package

### 3.1 Repository and architecture

Target the user's fork https://github.com/ChrisGPlugs/xemu (public repository, forked from Team-Resurgent/xemu; public landing page showed master). The development agent MUST identify the actual working branch and commit, inspect existing modchip implementation/device registration and confirm integration points before editing. The target branch's code was not available for direct inspection during this specification work. Do not assume a source-file path, that master is the intended development branch, or that the existing model is correct. Existing fork implementations are a precedent, not proof of the hardware. Reuse appropriate local infrastructure while following licence terms; implement from the contract above.

Requirements:
- One modchip device model, selectable profiles NONE (preserve existing Xbox behavior), genuine ICE reference, legacy OpenXenium reference; optional configurable/corrected OpenXenium profile separate from tested legacy. Never label exact CPLD release numbers unless established.
- Decouple CPLD bank/address/port state and NOR array/command state. A single 2 MiB backing buffer per chip; translate every route to the same storage. No private per-bank backing buffers.
- Install correct guest physical flash windows and boot aliases through the existing Xbox memory-map mechanism, without shadowing the MCPX ROM or breaking normal no-modchip boot. Verify CPU reset-vector/ROM overlay behavior on the working checkout. Normal 1 MiB aperture is HW; high boot/recovery aliases and wider aperture need source review and qualification.
- Use device MemoryRegion/I/O callbacks or existing equivalent so both guest machine execution and byte writes reach the command decoder (do not map raw writable RAM for commands). For accelerated execution and wider reads, ensure correct little-endian byte ordering, alias mapping, cache/TB invalidation on bank changes, and side effects; document untested wide-transaction decomposition. Validate that instruction fetches use correct currently mapped bank. Do not claim cycle-accurate LPC timing.
- Implement deterministic EE/EF behavior including address-dependent rejected first access on legacy profile; preserve state across actual transactions, not host UI reads or debug inspection. A debug/monitor peek should be explicitly non-mutating if it bypasses guest events.
- Guest flash modes: ReadArray, unlock step 1/2, Autoselect, CFI, optional Program/Erase/Busy/Error; a chip-global command state. Invalid sequences are rejected/reset according to the selected documented model, with trace reasons. Autoselect and CFI must be non-modifying. The F0 reset handling must return to ordinary data; do not turn this into a destructive array reset.
- Machine config: flash file path / read-only vs isolated mutable backing, modchip profile, physical recovery switch, experimental recovery gate, optional initial bank for test harness, and explicit lab fault injection. No shipped proprietary flash contents. Reject malformed image lengths; synthetic fixtures may be generated deterministically.
- Model protection reporting independent of command gating. Expose configurable unmeasured protection states and gates, with a clearly documented default lab policy. Reads/reports must not imply write success. Keep genuine recovery protected in genuine measured profile; any experimental changes must be separately selected.
- Implement power-off, warm/hard reset and TSOP handoff using existing Xemu machine conventions. Source-derived defaults (power-on bank 1, switch forces recovery subject to D0 conditions, bank 0 handoff) are provisional; allow explicit test configurations. Do not force bank 1 on every VM reset if the source model/boot flow requires retained bank; test and document the chosen lifetime. Saving/restoring a VM state should preserve bank, latch, previous nibble, recovery flag, flash state/mode, pending busy state and backing identity, or reject unsupported snapshots. On cold startup, separate persistent array bytes from volatile protocol state.
- In a writable experimental model, NOR programming must only clear bits (1→0), erase only complete physical sectors to FF, and respect internal protection plus configurable gates. Model standard documented command sequences and status polling (DQ7/DQ6/DQ5, bounded busy completion/error) using virtual time or deterministic steps; exact timing and interrupted operations are MODEL, not hardware-verified. Do not activate physical write tests based on model success. Simulator may provide intentional timeout, refused program, refused erase, partial-operation and corrupted-state faults. Preserve logs and backing files; use a disposable copy or overlay, not the user's only dump.
- Provide host tests for register decoder, address translation, CFI/ID/status state machine, nonmodification, and persistence. Then run representative guest OMOS diagnostic/XBE tests through Xemu's actual port/memory path; avoid validating the same algorithm only against itself.

### 3.2 Profile configuration contract

| Property | Genuine ICE reference | Legacy OpenXenium reference | Evidence |
|---|---|---|---|
| Device ID | 01 C4 | 01 C4 | HW |
| Bank map | shared | shared | HW |
| Stale-nibble defect | no | yes | HW |
| PRI 4F | 00 | 03 | historical HW observation |
| 1C/1D protection | protected | unprotected status | HW |
| Other measured upper sectors | unprotected status | unprotected status | HW |
| Hardware recovery switch | separate experimental behaviour | separate experimental behaviour | HW partial / SOURCE |
| Program/erase timing and gate | configurable, conservative | configurable, conservative | OPEN |
| SPI/LED electrical behavior | LED/source subset; SPI deferred | LED/source subset; SPI deferred | SOURCE / OPEN |

The profiles model the measured specimens rather than claim all revisions. The corrected OpenXenium profile may set valid first reads and a future explicit version/capability field only after a new interface assignment has been designed and validated. Do not invent a guest-visible ID register for the tested hardware.

### 3.3 Xemu completion gates

1. Unit-test synthetic 2 MiB flash with eight distinct quarters; read each of banks 1–10, all four quarters. Verify exact bytes (not only CRC), no bank 0 accidental selection, and shared alias identity.
2. Reproduce the stale-nibble matrix for 0–F, including deliberately rejected OUT without priming, successful 3-read priming and verified restore.
3. Exercise all 40 autoselect address/selected-bank cases, four ID quarter positions twice, then F0 and byte-compare baseline; independent full audit. Check CFI fixture and 11 protection statuses.
4. Boot a representative guest from the user-selected bank with unchanged existing MCPX behavior; run OMOS read-only diagnostics for both profiles; demonstrate bank 3 restoration and safe error handling. Test normal NONE mode regression and bank 1/10 boot hypotheses separately.
5. Test file persistence, snapshot lifecycle and simulated modifying operations in isolated test backings. List which results are model-only and which match HW. No requirement to claim unmeasured program/erase timing or physical recovery behavior in the initial release.

## 4. OMOS common driver implementation work package

### 4.1 Architecture and interface

Keep one Xenium-compatible driver built on OMOS's existing portable chip/bus abstraction (byte In/Out/Read/Write, block reads, clock), with the console adapter unchanged where appropriate. Inspect current working source before editing; names and locations may have changed. Example existing interfaces include Detect, ReadStatus, SelectBank, Read, QueryChip, EraseSector/EraseRange/Program, SetLed, and chip policy/geometry types. Preserve compatibility with other chips such as Aladdin and existing application expectations.

Implement a small verified transaction layer below all Xenium operations:
- Stable register read, stable bank/current-mode validation, guarded select, checked restoration and transaction fault state.
- Use stable reads in detection and status as well as reads, CFI, ID, protection and any mutating path. Audit direct port accesses everywhere, including startup/boot selection, LED writes and legacy helpers.
- Explicit return results for invalid signature/state, invalid bank, recovery active, bank mismatch, unknown/contradictory geometry, unknown protection, array-mode uncertainty, out-of-range, policy refusal, unsupported capability, timeout, verify mismatch and restore failure. Propagate cleanup errors to caller, not only log them.
- Keep current helpers for bus abstraction and mapping, but replace unconditional unprimed select/restore. A plain RAII destructor cannot report restore failure; use explicit finish/close with a fault outcome and bounded fallback only when safe.
- For LED OUT, qualify with repeated signature reads immediately beforehand in no-SPI configuration (SOURCE/MODEL extrapolation of address defect; validate separately). EE is constant signature on read, not LED output echo. Do not let cosmetic operations occur during critical priming or a flash query.
- Bank 0 separate terminal handoff API with explicit intended reboot/handoff, not generic data-access selection or restore. Leave unqualified for initial hardware release; do not silently fallback. Reject IDs 11–15 and recovery-active normal transaction.
- Do not use user-specific CRCs or BIOS names as an identity or permission requirement. Diagnostics may use known experimental fingerprints; general driver captures independent per-operation baseline and verifies intended read mapping using known references where available. If operation would modify data without an independently established physical target, refuse. Never substitute a guessed bank/geometry.

### 4.2 Physical-address read and query

Read API takes physical flash byte address and length. Bounds check with checked arithmetic or subtraction. For the whole-flash traversal choose bank 9 for physical addresses below 100000, 2 for 100000–17FFFF, 1 for 180000–1BFFFF and 10 for 1C0000–1FFFFF; split at physical window boundaries. Convert to relative host offset by subtracting chosen bank base, and never exceed nominal bank size. Large logical user boot selection retains the bank map in §2.1. Public API operation must restore original bank even if several windows read, or report failure if restoration cannot be established.

For identity/CFI/protection query, prefer the established bank 1 context and existing unlock pair; for protection of recovery sectors select bank 10 with guarded procedure. Use correct translated sector status addresses, repeated verified IDs, reset and compare baseline before restoring. Query operations must never call arbitrary program/erase commands. Verify import of CFI geometry as in §2.5; do not trust PRI 4F alone. Keep separate live status (current bank/switch/fault), hardware identity/geometry, and capabilities. Confirm the driver can operate when first I/O reads FF; the legacy defect must not make Detect incorrectly report no chip.

Suggested device report:
- correct stable signature + LPC stale-nibble profile + raw 01 C4 ID + geometry + explicit protection bitmap/status + recovery mode condition.
- Stale pattern → Legacy OpenXenium-like; show internal recovery protection separately. Correct first-read pattern plus observed genuine protection pattern → Probably genuine Xenium. Otherwise unknown compatible. Never infer exact firmware version or authenticity from flash ID or any single observation. No fabricated OpenXenium 1.4 revision cutoff.
- Hardware and software capabilities separate: can read normal mapped flash, query ID, query CFI, report internal lock; effective program/erase support and recovery install support remain unvalidated. Expose Unknown rather than a false positive.

### 4.3 Mutating operations and boundaries

Design and host-test modifying code against the emulator, but gate physical activation of new/changed paths pending hardware evidence. Do not alter release behavior or automatically enable previously unverified writes merely because emulator tests pass. If the current production code already provides modifying functions, review them in a separate branch/feature gate and agree upgrade policy with the project owner; no experimental destructive tests on hardware without independent authorization and backups.

Candidate policy boundaries (not storage/persistence approval):

| Physical range | Intended use | Initial policy |
|---|---|---|
| 000000–0FFFFF | User BIOS allocation | Read verified; modifying operation qualification required |
| 100000–17FFFF | Manager | No ordinary manager writes; separate installer scope |
| 180000–1BFFFF | Boot | No ordinary manager writes; separate installer scope |
| 1C0000–1DFFFF | Recovery image region | Preserve; future separately authorized supported recovery installer only |
| 1E0000–1F7FFF | Other recovery-bank data | Preserve; ownership not established |
| 1F8000–1F9FFF | Proposed settings A | Preserve until safe erase/program/persistence qualification |
| 1FA000–1FBFFF | Proposed settings B | Preserve until safe erase/program/persistence qualification |
| 1FC000–1FFFFF | Proposed EEPROM backup area | Preserve until content/ownership/persistence qualification |

The candidate settings/EEPROM layout is not yet a verified storage contract. Do not infer safe replacement from an internal status 00 or allocate small sectors using bottom-boot CFI ordering. On physical equipment the protected recovery/metadata regions are not test scratch areas. A future writer requires exact physical mapping; independently verified device and whole-sector geometry; permitted scope; known internal and effective protection; explicit user authorization where appropriate; trusted backup; safe execution from RAM; bounded polling and full verify; reset and restoration; power-cycle retention evidence. Never erase a whole bank merely because a requested logical write affects one sector. Never silently perform a 0→1 programming transition; reject unless the caller has separately authorized a safe full-sector erase/rewrite. Uncertain write state must prevent further commands or automatic reboot; do not blindly issue F0 or bank select if flash mode/safety cannot be verified.

### 4.4 Driver acceptance tests

- Detect + status matrix: correct response, first FF followed by stable values, all FF, unstable second/third, active recovery bit, invalid bank.
- Selection: all ten targets, no-op same bank, priming needed on legacy profile, failed readback prevents further writes, one guarded emergency restore, faulted state when restore/data unknown.
- Reads: all logical banks, aliased data, full physical traversal across bank boundaries, invalid address/length/overflow, overlap user-layout checks, independent expected fixture bytes, failed restore propagation.
- ID/CFI: repeated ID, ordinary-data false positive, query/reset and return-to-array proof, both raw CFI fixtures including genuine 4F=00, Spansion 4F=03, invalid signatures/size/count/descriptors/unknown ID, top-boot sector boundaries (0x004000 within physical sector 0; three small final sectors correctly placed).
- Protection: test all 11 measured starts, two verified status reads, nonbinary response, ID lost or status disagreement, unknown unmeasured sector handling. Keep internal protection and effective access separate.
- Guard tests: assert no flash-mode writes on invalid preflight; no program/erase writes in read-only hardware mode; no erase at a nonsector boundary; no writes outside authorized range; prevent accidental recovery/EEPROM damage; no automatic reboot or bank 0 on failed cleanup.
- Emulator integration: run the same driver tests where possible with both real byte I/O paths in guest and host simulated bus; inject failed selection, bad ID, data mismatch, and return-to-array failure. Do not equate simulator success with hardware modifying-operation approval.
- Report actual checkout/commit, changed code, automated test results and unresolved assumptions. Keep research diagnostic titles independent and gitignored at OMOS root; production source changes are the OMOS agent's responsibility, not this research task.

## 5. Shared test evidence and release milestones

The following counts are disjoint controlled experiments unless stated. They constrain expected behaviour without requiring any supplied BIOS data.

| Experiment | Observed result across three devices |
|---|---|
| Passive LPC fingerprint | Correct first read on genuine; legacy first FF after 0–D, good after E–F; consecutive second read good |
| Initial guarded selector | 48/48 bank transitions |
| Protection/autoselect | 12 sessions, 66 binary and consistent protection reads |
| Full-aperture mapping, original and populated repeat | 216/216 OUTs; last experiment 120/120 unique expected quarter matches, zero ambiguity |
| All-bank command access | 120/120 full ID sessions; 960 ID pairs; 150 resets; 162/162 OUTs; 249 full-window fingerprints matched |

No flash program, erase or protection-changing commands were issued in these controlled experiments. Earlier experiments with an incorrect sector map must not be treated as validated write access. The operator intentionally populated distinct BIOS slots via a known working normal Xenium OS, not an experimental driver. That is evidence of real normal operation, not a validation of the OMOS modifying sequences or arbitrary CPLD/flash revisions.

Release gate A (start now): emulator verified normal mode + fault profiles; common driver stable detection, selection, read, identity/CFI/protection and reporting; host unit tests and Xemu guest integration.  
Release gate B (separate investigation): switch-active recovery route, command acceptance and reset behavior on all specimens; demonstrate verified array return and shutdown.  
Release gate C (requires separate explicit hardware authorization): characterize program/erase on confirmed expendable sectors, exact target/neighbor verification, timeout polling, effective gates and restoration; validate safe RAM execution and power-cycle retention.  
Release gate D: qualify actual settings and EEPROM storage/persistence and independent recovery installation policy. Only then consider enabling installer/recovery firmware modifications on known supported physical configurations.  
Release gate E: other genuine revisions (Blue/Gold), additional OpenXenium revisions, SPI, D0/TSOP and warm/cold reset details; verify rather than assuming identity.

Keep this spec versioned. Implementation agents MUST flag any divergence or assumptions requiring new experiments. The separate physical investigation will produce the next revision; no hardware modification is authorized by this document.

## 6. Public technical references

- Author's Xemu fork: https://github.com/ChrisGPlugs/xemu (target; verify active branch in development checkout).
- Public OpenXenium VHDL: https://github.com/Ryzee119/OpenXenium/blob/master/Firmware/openxenium.vhd (bank register, LED, recovery/TSOP/D0, address decoder; source-derived details are not equivalent to hardware measurement).
- AMD Am29LV160M data sheet: https://datasheet.octopart.com/AM29LV160MT100EI-AMD-datasheet-182222863.pdf (identity, geometry, commands, vendor table).
- Spansion S29AL016J data sheet: https://community.infineon.com/gfawx74859/attachments/gfawx74859/nor-flash/5448/1/S29AL016J_Rev06.pdf (byte-mode command definitions, protection, timing).
- Xemu project documentation: https://github.com/xemu-project/xemu-website/blob/master/docs/docs/required-files.md (external ROM/BIOS inputs).
- Existing fork precedent: https://github.com/Team-Resurgent/PrometheOS-Firmware (project documentation describes a Xenium-capable fork). This is not a request to use its firmware/interface implementation or a hardware evidence source.
