<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# The 1 MB Aladdin: chip facts for OMOS

OMOS's second target is the Aladdin XT with **1 MB of flash on its stock CPLD**: the `1MB_LPCmod_OSSupport` builds of
[Aladdin-Lattice](https://github.com/Team-Resurgent/Aladdin-Lattice) (LGPL-3.0, by Benjamin Fiset-Deschênes,
"bennydiamond", the author of XBlast OS; hosted by Team Resurgent). OMOS uses the CPLD as it is: nothing here needs a
changed CPLD, so other software that manages the chip keeps working on it.

Sources, and how they are cited below:
- **VHDL**: `1MB_LPCmod_OSSupport/1mb_lpcmod.vhd`, Aladdin-Lattice commit 9f6308a, `VHDL:<line>`. The other 1 MB
  variant (`1MB_LPCmod_OSSupport_MosfetD0`) is `VHDL-M:<line>`, the 2 MB build `VHDL-2MB:<line>`.
- **DS**: Microchip/SST, *SST49LF080A 8 Mbit LPC Flash*, DS20005086B (11/14), cited by page and table.

Only these open sources were used. No PrometheOS or XeniumOS material was read.

## The builds

| Build | Flash | Banks | D0 / LFRAME wiring | ID |
|---|---|---|---|---|
| `1MB_LPCmod_OSSupport` | SST49LF080A | 512 KB + 256 KB user, 256 KB OS | L1 pad for LFRAME, D0 pad (with X) for D0 | 0x11 |
| `1MB_LPCmod_OSSupport_MosfetD0` | SST49LF080A | the same | one D0 pad, through a MOSFET, for either | 0x11 |
| `2MB_LPCmod_OSSupport` (and `_MosfetD0`) | SST49LF160C | 4 x 256 KB, 2 x 512 KB or 1 MB user; 1 MB OS | as the 1 MB pair | 0x69 |

The repository's README says the 1 MB builds serve XBlast OS and the 2 MB builds PrometheOS. Which 1 MB build a
"Aladdin 1 MB" option in other software targets could not be told from open sources. **OMOS treats
`1MB_LPCmod_OSSupport` as the main target.** The two 1 MB variants show software the same register, ID, banks and
reset behaviour; they differ only in:
- the pins that hold the console on the LPC flash: L1 drives LFRAME on a 1.6 and D0 plus X sink D0 (VHDL:141-147),
  against one MOSFET-switched D0 pad (VHDL-M:134);
- the **kill bit** (bit 5 of the control byte, VHDL:285): it floats L1 on the main build; the MOSFET build has no such
  signal (no `s_os_kill` in VHDL-M) and ignores the bit.

## The control register: I/O port 0xF70F (write only)

The CPLD watches LPC I/O cycles itself (VHDL:176-213). An I/O cycle's 16-bit address is four nibbles, and the CPLD
matches:
- A15-A12 = 0xF (VHDL:194), A11-A8 = 0x7 (VHDL:198), A7-A5 = 000 with A4 free (VHDL:202-203, "0001 ... 0000 is also
  fine"): ports 0xF700-0xF71F are the CPLD's;
- A3-A0 = 0xF for the control register (VHDL:208-212).

So the register answers at **0xF70F**, and at its alias 0xF71F.

**Writes** (VHDL:277-289), the data byte's low nibble first, as LPC sends it:

| Bit | Field | Effect |
|---|---|---|
| 1-0 | bank select | `s_os_bnksw` (VHDL:282), see the bank table |
| 2 | enable | `s_os_disable = NOT bit 2` (VHDL:283): **1 keeps the chip on**; 0 releases D0 (and X), so the console boots its own flash (VHDL:144-147), and the CPLD ignores every later LPC cycle (VHDL:168) |
| 3 | - | ignored |
| 5 | kill | `s_os_kill` (VHDL:285): floats L1 and stops LFRAME to the flash (VHDL:141, 150); main build only |
| 4, 6, 7 | - | ignored |

Any write also sets `s_os_bnkctrl` (VHDL:286): from then on the register, not the pads, picks the bank.

**Reads**: any I/O read of 0xF700-0xF71F returns the build's ID, `c_DEV_ID_HIGH_NIBBLE & c_DEV_ID_LOW_NIBBLE`
(VHDL:77-78, 238-241): **0x11** on the 1 MB builds ("Matches SmartXX V1/Aladdin XBlast", "XBlast gen1"), **0x69** on
the 2 MB builds (VHDL-2MB:94-95). The register itself cannot be read back: a driver keeps the value it wrote.

## Banks

The CPLD rewrites the flash address's A19 and A18 (the fourth address nibble, VHDL:262) from two signals, `s_bank1`
(A19) and `s_bank2` (A18) (VHDL:134-136). The console's A17-A16 pass through, so a 256 KB bank shows in the whole
window, repeated; a 512 KB bank passes A18 too.

| Selected by | A19 | A18 | Flash | Size | Name here |
|---|---|---|---|---|---|
| power-on, pads H0 and BT open (pulled up) | 1 | 1 | 0x0C0000-0x0FFFFF | 256 KB | OS bank (**power-on default**) |
| power-on, BT grounded, H0 open | 1 | 0 | 0x080000-0x0BFFFF | 256 KB | user bank |
| power-on, H0 grounded | 0 | A18 | 0x000000-0x07FFFF | 512 KB | user bank |
| register, bits 1-0 = 00 or 01 (0x04, 0x05) | 0 | A18 | 0x000000-0x07FFFF | 512 KB | |
| register, bits 1-0 = 10 (0x06) | 1 | 0 | 0x080000-0x0BFFFF | 256 KB | |
| register, bits 1-0 = 11 (0x07) | 1 | 1 | 0x0C0000-0x0FFFFF | 256 KB | |

(The values in brackets include bit 2, which keeps the chip on.) Reading VHDL:134-136: with bit 1 = 0 the CPLD passes
the console's A18 (`s_bank2_interm` is `pinout4_xbox_lad(2)` once `s_os_bnkctrl` is set), so bit 0 does not matter.

**The pads (no protected recovery bank on 1 MB):** the comment at VHDL:262-265 says the pads, pulled up inside the
CPLD (VHDL:20-21), select the top 256 KB, and grounding one selects the lower 768 KB. Grounding **BT** boots the 256 KB
bank at 0x080000; grounding **H0** boots the 512 KB bank at 0x000000. Nothing in the 1 MB build protects a bank from
writes. (On the 2 MB build either pad boots user bank 1 at 0x000000, VHDL-2MB:152-153, as the brief expected.)

For OMOS (layout below): **BT grounded boots the user bank**, a way round a damaged boot bank. H0 grounded boots the
manager's bank, which is not a BIOS image: the console would not start.

## Resets and power

`s_os_bnksw`, `s_os_bnkctrl`, `s_os_disable` and `s_os_kill` are set only by I/O writes and are **not cleared by the
LPC reset** (`pin_xbox_n_lrst` only restarts the cycle decoder, VHDL:157-159). Their power-up values are their
declarations' (VHDL:123-126): register control off, chip on, not killed. So:
- a **reset** (the SMC's reset, a title's restart) keeps the bank last written: the console boots that bank again;
- only **losing power** (the CPLD's 3.3 V) brings back the pads' choice: the OS bank.

A restart that cycles the console's power through the SMC is a power loss here, as on the Xenium (seen on hardware
with OMOS on a Xenium: one dashboard's restart returns to OMOS where others stay in the bank).

## Detection

| Read | Xenium | 1 MB Aladdin | 2 MB Aladdin |
|---|---|---|---|
| port 0xEE | 0x55 | not decoded by the CPLD as its own: see below | the same |
| port 0xF70F | no device | **0x11** | **0x69** |

The CPLD answers every LPC I/O read it sees with a SYNC, whatever the address: `s_lpc_fsm_state` reaches
`LPC_FSM_DATA` for any I/O cycle (VHDL:176-179, 213) and the read path drives SYNC there (VHDL:233-236), with the data
from the flash's LAD lines, which the flash does not drive for I/O cycles, so they read 0xF (pull-ups). So on an
Aladdin **port 0xEE reads 0xFF**, never 0x55: a Xenium check fails cleanly. OMOS detects an Aladdin by 0xF70F reading
0x11 (and refuses 0x69, the 2 MB build, for now).

Hardware note: because the CPLD answers every I/O read, another LPC device that answers reads (a SuperIO serial port
for a debug kernel) on the same bus as an Aladdin would see a bus conflict. OMOS's release images use no such device.

## The flash: SST49LF080A

| Fact | Value | Source |
|---|---|---|
| Size | 1 MB, 16 blocks of 64 KB, each 16 sectors of 4 KB | DS p.6 fig. 4 |
| IDs (software ID mode) | manufacturer 0xBF at offset 0, device 0x5B at offset 1, read with A19-A1 = 0 | DS p.7 table 2; p.20 table 11 note 7 |
| Commands (LPC mode) | AA at 5555, 55 at 2AAA, then: A0 + address/data (byte program); 80, AA at 5555, 55 at 2AAA, 30 at the sector (4 KB sector erase) or 50 at the block (64 KB block erase); 90 (ID entry); F0 (ID exit). A[31:16] must be in the device's range | DS p.20 table 11 |
| Chip erase | parallel programming mode only, not over LPC | DS p.20 table 11 note 6 |
| Busy status | while programming D7 reads inverted; while erasing D7 reads 0; D6 toggles; no DQ5 limit bit | DS p.13 |
| Limits | byte 20 us, sector 25 ms, block 25 ms (maximums) | DS p.26 table 20 |
| Write protection | **pins only**: TBL# low protects the top 64 KB block (0x0F0000-0x0FFFFF); WP# low protects every other block. A refused program or erase does nothing | DS p.9 "TBL#, WP#" |
| Registers | GPI_REG and the JEDEC ID registers only, in the register space (A22 = 0) | DS p.15-16 "Registers", table 9 |

**No block-locking registers.** The brief expected software block locks that must be cleared before writing. The
SST49LF080A has none: its register space holds only the GPI register and the JEDEC IDs (DS p.15, "There are two
registers available"). The software-lockable blocks belong to the "C" parts (SST49LF016C, SST49LF160C), which the 2 MB
build uses. On top of that, **the 1 MB CPLD cannot reach the register space at all**: it rewrites the second address
nibble to 0100, A23-A20, which sets A22 = 1, memory access, on every cycle (VHDL:65-66, 260; DS p.8 table 3). The 2 MB
CPLD instead passes the console's address through for its "register bank" value 0xF (VHDL-2MB:276), which is how
software reaches the 160C's lock registers there.

So on the 1 MB Aladdin the only write protection is the TBL# and WP# pins, wired on the board, and a write they refuse
shows as data that does not verify. The OMOS driver reports that as `PROTECTED BY THE CHIP` (a verify after the
operation), not as a hang. How the Aladdin board wires TBL# and WP# is not in the VHDL: **to check on hardware** (since
other software writes every bank of the chip, both are presumably high).

Address check (DS p.8 table 3, p.14 table 7): the CPLD sends A27-A24 = 1110 and A23-A20 = 0100 (VHDL:65-66), so the ID
bits A24, A23, A21, A20 are 0, 0, 0, 0: device 15's strapping. The board must strap the flash's ID pins to 1111.
(The datasheet's boot device is ID 0000; the CPLD's fixed nibbles make the strapping irrelevant to software.)

## OMOS's layout on a 1 MB Aladdin

| Flash | Register value | Size | OMOS |
|---|---|---|---|
| 0x000000-0x07DFFF | 0x04 (512 KB) | 504 KB | the manager (OMOS header + raw deflate, as on the Xenium) |
| 0x07E000-0x07EFFF | 0x04 | 4 KB | settings copy A |
| 0x07F000-0x07FFFF | 0x04 | 4 KB | settings copy B |
| 0x080000-0x0BFFFF | 0x06 | 256 KB | the user bank (slot 3) |
| 0x0C0000-0x0FFFFF | 0x07 (power-on) | 256 KB | the boot bank: OXOS `FLASHBOOT` |

The settings record is the Xenium's (docs/settings_format.md), in two 4 KB sectors, the flash's smallest erase unit.
The driver's guard allows erase and program only in the user bank and those two sectors.
