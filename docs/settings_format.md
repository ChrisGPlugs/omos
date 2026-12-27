<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# OMOS settings in the Xenium's flash

OMOS keeps its settings in the modchip's own flash (Xenium, genuine or OpenXenium, and the 1 MB Aladdin), so they need
no hard disk. This format is OMOS's own: it was designed from the flash chip's sector map and OMOS's own settings
qualification tests. It is not XeniumOS's format and was not modelled on it.

Implementations: `src/settings/settings.cpp` (the manager) and `tools/omos_settings.py` (the packer, the tests).
`tests/host` checks both read the same bytes the same way.

## Where

### Xenium: two 16 KiB slots

The chip reports manufacturer 0x01, device 0xC4: a 29LV160 **top-boot** part. Its CFI table lists four erase regions
bottom-up (one 16 KiB sector, two 8 KiB, one 32 KiB, 31 of 64 KiB), and its primary vendor table's boot flag (offset
0Fh, value 3) says top boot, so the order is reversed: from address 0 up, 31 sectors of 64 KiB, then 32 KiB at
0x1F0000, 8 KiB at 0x1F8000, 8 KiB at 0x1FA000 and 16 KiB at 0x1FC000. `Driver::QueryChip` reads this from the chip;
the host tests check it against a simulated chip.

Placement follows the settings sector qualification addendum v0.2, which tested these sectors on a genuine Xenium ICE
and an OpenXenium (Black ICE): writable, outside the recovery BIOS (0x1C0000-0x1DFFFF), and not read by OMOS's boot.

| Slot | Flash | Erase units | Bank 10 offsets |
|---|---|---|---|
| A | 0x1F8000-0x1FBFFF | 0x1F8000 (8 KiB), then 0x1FA000 (8 KiB): two erases, never one 16 KiB erase | 0x38000-0x3BFFF |
| B | 0x1FC000-0x1FFFFF | 0x1FC000 (16 KiB) | 0x3C000-0x3FFFF |

On other firmware these sectors hold that firmware's settings and an EEPROM backup. OMOS never reads or imports them,
and never overwrites them without the owner's yes (see "Another firmware's data" below).

The driver's guard refuses every erase and program from 0x100000 to 0x1FFFFF except inside one slot at a time, and the
settings slots themselves only in builds with settings writes on. **Every build writes them** (decision 50: OMOS is
not at release stage, so every build is a test build). `OMOS_SETTINGS_WRITES=0` builds a manager and flash tool that
refuse them (`NOT_QUALIFIED`) and offer no EEPROM backup action.

### Aladdin 1 MB: two 4 KiB sectors

0x07E000 (copy A) and 0x07F000 (copy B), the last two sectors of the manager's bank (docs/aladdin.md). Each holds the
bare 512-byte record below at its start, the rest erased; a 16 KiB envelope does not fit. The Aladdin keeps this scheme
for now: an envelope with a smaller payload area is a later step.

## The Xenium's envelope: one 16 KiB slot (little-endian)

| Slot offset | Size | Field | Erased / absent |
|---|---|---|---|
| 0x0000 | 4 | magic `OMSE` (0x45534D4F) | FF |
| 0x0004 | 2 | envelope format version: 1 | FF |
| 0x0006 | 2 | header length: 64 | FF |
| 0x0008 | 4 | generation (see "Reading") | FF |
| 0x000C | 2 | payload length: 512 in format 1 (1..0x3DC0 allowed by the layout) | FF |
| 0x000E | 2 | flags: bit 0 EEPROM backup present; bit 1 the other slot is OMOS's; other bits 0 | FF |
| 0x0010 | 4 | payload CRC-32 (IEEE 802.3, as zlib's `crc32`) over the payload | FF |
| 0x0014 | 4 | EEPROM CRC-32 over 0x3E00-0x3EFF when present; FFFFFFFF when absent | FF |
| 0x0018 | 36 | reserved: FF | FF |
| 0x003C | 4 | header CRC-32 over 0x0000-0x003B | FF |
| 0x0040 | 0x3DC0 | payload (the record below), then FF | FF |
| 0x3E00 | 256 | EEPROM backup when bit 0 is set; FF when absent | FF |
| 0x3F00 | 255 | reserved: FF | FF |
| 0x3FFF | 1 | **commit**: 0x00 committed; FF not committed; anything else torn (not committed) | FF |

The commit byte is the slot's last byte (0x1FBFFF in A, in its second sector; 0x1FFFFF in B). It is programmed last,
after everything before it has been verified.

**A good copy** (`DecodeEnvelope`): commit 0x00; magic, version 1, header length 64 and header CRC; payload length 512
and payload CRC; the record decodes (its own checks below); no unknown flag; the EEPROM CRC matching when bit 0 is set,
and FFFFFFFF with the area all FF when it is not; the payload area past the payload, the header's reserved bytes and
0x3F00-0x3FFE all FF. A load reads all 16 KiB of each slot (both sectors of A). Another envelope version is not a good
copy for this build, and a newer one is kept (see "A newer version" below).

**Flag bit 1** (an OMOS addition to the accepted draft): set when the slot not being written was erased, held OMOS
data, or held another firmware's data the owner agreed to replace. A power cut while that slot is later rewritten can
leave half-erased or half-programmed bytes there. With bit 1 set in the good copy, those bytes are OMOS's own leftovers
and not another firmware's data, so the next save does not ask again.

**Payload, format 1:** the 512-byte `OMST` record below, unchanged. Inside an envelope its sequence field is not used;
the envelope's generation counts. Later settings fields change the record's version, not the envelope's.

**EEPROM backup** (decision 48): stored only by an explicit store (`settings::StoreBackup`, with the owner's yes), then
copied forward byte for byte by every later save and by a settings reset. Removed only by `settings::RemoveBackup`: a copy
without it, then the other slot erased, then both checked. Two copies with the same generation and different backups are a
conflict: nothing is saved until a removal. A copy without a backup next to a slot of OMOS's that still has bytes in its
backup area is a leftover (an interrupted removal or store): reported, never taken back. A backup whose CRC matches but
which is not a usable EEPROM still lets the settings load. No EEPROM bytes or keys in logs. The 1 MB Aladdin has no
envelope and no backup.

## The record: 512 bytes (little-endian)

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | magic `OMST` (0x54534D4F) |
| 4 | 2 | format version: 1, or 2 when a network setting is not its default (below) |
| 6 | 2 | record size: 512 |
| 8 | 4 | sequence number: each write is the newest good copy's + 1 (compared modulo 2^32) |
| 12 | 4 | CRC-32 (IEEE 802.3, as zlib's `crc32`) of bytes 16-511 |
| 16 | 1 | bank layout: 0 four 256 KiB banks (slots 3-6); bit 0 slot 7 replaces 3 and 4; bit 1 slot 8 replaces 5 and 6; 4 slot 9 (1 MiB) alone |
| 17 | 1 | default bank: a slot (3-9) the layout shows, booted automatically; 0 none |
| 18 | 2 | auto-boot timeout, seconds (0-60): how long a button press can stop it |
| 20 | 12 | version 1: reserved, 0. Version 2: the OMOS that wrote it, as text ("0.2.0"), zero-filled |
| 32 | 7 x 32 | the names of slots 3-9: printable ASCII, zero-terminated (31 characters at most) |
| 256 | 7 x 16 | slots 3-9: the first 16 bytes of the bank's SHA-256 when OMOS or the packer last wrote it; all zero means none; the texts `OMOS-UNFINISHED!`, `OMOS-NO-RECORD!!` and `OMOS-FOUND-BANK!` are marks (below) |
| 368 | 144 | version 1: reserved, 0. Version 2: the network's settings, below |

A copy is **good** when its magic, version, size and CRC match, every field is in range (a valid layout, a default
bank the layout shows or 0, a timeout of at most 60, names terminated and printable), and the reserved bytes are 0. A
record with reserved bytes set belongs to a later version and is not read as this one.

On the Aladdin the rest of each sector stays erased (0xFF); on the Xenium the record is the envelope's payload.

**Version 2: the network's settings** (decision 75, since 0.2). OMOS writes it only when one of these is not its default, so that a console
whose owner changed none of them can go back to 0.1.x. 0.1.1 and 0.1.2 take a version 2 record for a newer OMOS's (below).

| Offset | Size | Field |
|---|---|---|
| 368 | 1 | bit 0: the web server is on; bit 1: the fixed address below is used; other bits 0 |
| 369 | 3 | reserved, 0 |
| 372 | 5 x 4 | the console's address, mask, gateway and two DNS servers, in the order they are written (192.168.1.50 is C0 A8 01 32); 0.0.0.0: none |
| 392 | 64 | the time server's name, zero-terminated; empty: `time.cloudflare.com` |
| 456 | 56 | reserved, 0 |

**The unfinished mark** (decision 62, since 0.1.1): the 16 ASCII bytes `OMOS-UNFINISHED!` in a slot's hash field say that the bank was
being written or erased and that this did not finish. OMOS saves it, with the bank's name cleared and auto-boot off when it
pointed there, before it touches the bank, and clears it only when the bank was written and compared, or erased. A marked bank is not
booted, not auto-booted, not made the default and not copied. The format's version stays 1: OMOS 0.1.0 reads such a record as an ordinary
hash that does not match the bank.

**The no-record mark** (decision 65, since the bank sizes): `OMOS-NO-RECORD!!` says that a settings reset left the slot out of the list. The bank
is not shown, not booted and counts as free space; a plan that uses it while it still holds data says so. A reset writes it for every bank of
the default layout. An older OMOS lists such a bank, without a name.

**The found mark** (decision 65): `OMOS-FOUND-BANK!` says that the settings were missing or damaged when OMOS first listed the bank. It is
listed as FOUND, NO RECORD and boots; a plan may use its space, but names it. Naming the bank clears the mark. Neither mark changes the
format's version. An empty name with an all-zero hash stays what it was in 0.1.0: a bank with a record, which is never taken for free.

**A newer version** (decision 63, since 0.1.1): so that an older OMOS can recognise settings it does not understand, every later format
keeps, for a record, the magic, version, size and the CRC-32 of bytes 16 to size - 1; for an envelope, the magic, version, the header
CRC at 0x3C over 0x0000-0x003B, and the commit byte. A whole copy (its CRC right) with a higher version is never overwritten: every save
stops with `NEWER_SETTINGS`, no bank is changed and nothing auto-boots, as the older copy OMOS can read may be out of date. Only a
settings reset, which the manager and the flash tool ask about twice, replaces it. A torn or damaged one is an ordinary bad copy. OMOS
0.1.0 does not know this rule and overwrites it.

Every later format also keeps these places in the record, which stays at 0x40 of an envelope:

| Record offset | Field | What an older OMOS does with it |
|---|---|---|
| 16 | the bank layout | lists the banks by it when it knows the number |
| 20-31 | the version of the OMOS that wrote the record, as text ("0.3.0"), zero-filled; all zero in format 1 | names it in its message |
| 256-367 | the slots' hash fields, with the unfinished mark | does not boot a marked bank |

Names, hashes and the auto-boot bank of an older copy beside a newer one are not used.

**The reset of a newer OMOS's settings** writes the defaults to the slot without the newest of them and erases the other slot last; the same on both chips. The defaults carry the no-record mark for every bank. So a power cut leaves the newer settings or the defaults, never an older copy.
Its EEPROM backup is carried over when OMOS can read it: the envelope is version 1, only the record in it is newer, and the backup's CRC
matches. With a newer envelope it cannot be read and is lost, which the warning says. A backup in an older copy is not taken: it may be one the
newer OMOS removed. So a later format should change the record's version and leave the envelope's alone, as long as it can.

## Reading and writing

- **Reading** never writes and never repairs. Both copies are read; the good one with the newer number wins (the
  Xenium: the envelope's generation; the Aladdin: the record's sequence), compared modulo 2^32: a is newer than b when
  `(int32_t)(a - b) > 0`. Two good Xenium copies with the same generation (OMOS never writes that): A wins, the manager
  logs it, and the next save writes generation + 1 to B. With neither good, the defaults apply in memory: four
  256 KiB banks (the Aladdin: one), each with the found mark, no default bank, 5 s, no names. Nothing is stored until the user saves.
- **Writing** goes to the slot that does **not** hold the winner (with none: A), with number = the winner's + 1, or 1.
  The winner is never touched, so a power cut at any moment leaves the old settings or the new, never a mix.
  - Xenium: erase the target's sectors one by one, each read back FF; program the whole slot except the commit byte
    (FF bytes skipped); verify it; check the commit byte still reads FF; program it to 0x00; read the slot back and
    decode it as a good copy. Any failure leaves the old copy the winner; a write that does not finish stops the
    driver (HOLD) until the console is turned off.
  - Aladdin: erase the target sector, program the record, verify it.
- **Damaged copies:** a damaged or uncommitted newer copy loses to the good older one, and the next save rewrites its
  slot.

## Another firmware's data (Xenium)

A slot that is neither erased nor OMOS's (no `OMSE` envelope, no `OMST` record), and that no good copy declares OMOS's
(flag bit 1), holds another firmware's data. A save or reset that would write there stops with `FOREIGN_DATA` unless
the owner agreed. The flash tool asks before installing (cancel is the default), says that OMOS replaces this data and
does not import it, then writes slot A first and erases B only after A verifies. With the image's packed settings or
the defaults written, B stays erased until the first save. OMOS's earlier test-only format (a bare `OMST` record at
0x1F8000 or 0x1FA000) is not migrated: settings saves never ran on hardware before this format.

## Tests

- `tests/host/test_settings.cpp`: every envelope rule; which copy wins (blank, A only, B only, two generations, the
  wrap, ties, another firmware's data), with no write during a load; the foreign-data refusal and consent; the reset's
  order; a power cut at every flash write cycle of a save, the cut write lost or torn (half an erase, half a byte's
  bits), in both directions: after power-on the old copy or the new one wins, the other slot keeps every byte, and the
  next save works.
- `tests/host/test_bank_change.cpp`: the unfinished mark, a power cut at every flash write cycle of a bank's write and erase on both
  chips, what stops a change before it starts, and settings from a newer OMOS.
- `tests/host/check_settings_format.py`: the Python and C++ decoders agree on records and envelopes, and refuse the
  same damaged ones.
