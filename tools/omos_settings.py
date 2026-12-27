#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""OMOS's settings record and the Xenium's settings envelope (docs/settings_format.md; the manager's src/settings/settings.cpp),
for the packer and the tests.

usage: omos_settings.py IMAGE        print the settings an OMOS flash image holds (both copies)
"""
import struct
import sys
import zlib

MAGIC, VERSION, RECORD_SIZE = 0x54534D4F, 2, 512  # VERSION: the newest record OMOS reads; 1 is written while the network's settings are the defaults
OFFSET_WRITER, OFFSET_NETWORK, OFFSET_ADDRESSES, OFFSET_TIME_SERVER, HOST_LENGTH, RESERVED_FROM_2 = 20, 368, 372, 392, 63, 456
FLAG_WEB_SERVER, FLAG_FIXED_ADDRESS = 0x01, 0x02
# The Xenium's settings slots (settings addendum v0.2): A the 8 KiB sectors 0x1F8000 and 0x1FA000, B the 16 KiB sector
# 0x1FC000; each holds a 16 KiB envelope around the record.
SLOT_A, SLOT_B, SLOT_SIZE = 0x1F8000, 0x1FC000, 0x4000
# The 1 MB Aladdin's settings sectors: the last two 4 KiB sectors of its 512 KiB manager bank (docs/aladdin.md); a bare
# record at the start of each.
ALADDIN_SECTOR_A, ALADDIN_SECTOR_B, ALADDIN_SECTOR_SIZE = 0x07E000, 0x07F000, 0x1000
# The envelope (offsets in a slot).
ENVELOPE_MAGIC, ENVELOPE_VERSION, ENVELOPE_HEADER = 0x45534D4F, 1, 64
ENVELOPE_SIZE, ENVELOPE_PAYLOAD, ENVELOPE_PAYLOAD_MAX = 0x4000, 0x40, 0x3DC0
ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE, ENVELOPE_COMMIT, COMMITTED = 0x3E00, 256, 0x3FFF, 0x00
FLAG_EEPROM, FLAG_OTHER_SLOT_OMOS = 0x0001, 0x0002


def sectors(flash_size):
    """(slot A, slot B, slot size, envelope) for an image of flash_size bytes: 2 MiB the Xenium, 1 MiB the Aladdin."""
    if flash_size == 0x100000:
        return ALADDIN_SECTOR_A, ALADDIN_SECTOR_B, ALADDIN_SECTOR_SIZE, False
    return SLOT_A, SLOT_B, SLOT_SIZE, True
NAME_FIELD, OFFSET_NAMES, OFFSET_HASHES, HASH_BYTES = 32, 32, 256, 16
UNFINISHED_MARK = b"OMOS-UNFINISHED!"  # in a slot's hash field: the bank's last change did not finish (decode gives it in "hashes")
NO_RECORD_MARK = b"OMOS-NO-RECORD!!"   # a settings reset left the slot out of the list; its space is free
FOUND_MARK = b"OMOS-FOUND-BANK!"       # the settings were missing: listed as found, no record
LAYOUT_LOWER_512, LAYOUT_UPPER_512, LAYOUT_ONE_MB = 0x01, 0x02, 0x04
USER_SLOTS = range(3, 10)


def banks(layout):
    """The user slots the layout shows, in flash order."""
    if layout == LAYOUT_ONE_MB:
        return [9]
    out = [7] if layout & LAYOUT_LOWER_512 else [3, 4]
    out += [8] if layout & LAYOUT_UPPER_512 else [5, 6]
    return out


def layout_valid(layout):
    return layout == LAYOUT_ONE_MB or (layout & ~(LAYOUT_LOWER_512 | LAYOUT_UPPER_512)) == 0


def encode(sequence=1, layout=0, default_slot=0, timeout=5, names=None, hashes=None, network=None, writer=""):
    """The 512-byte record. names / hashes: {slot: str} / {slot: 32-byte SHA-256 (its first 16 bytes are kept)}. network makes it a version 2
    record: {"web": bool, "addresses": [address, mask, gateway, DNS 1, DNS 2] as text or None, "time_server": str}, writer its OMOS."""
    if not layout_valid(layout):
        raise ValueError(f"layout {layout:#x} not valid")
    if default_slot and default_slot not in banks(layout):
        raise ValueError(f"default slot {default_slot} is not a bank of layout {layout:#x}")
    if not 0 <= timeout <= 60:
        raise ValueError("timeout 0-60 s")
    r = bytearray(RECORD_SIZE)
    struct.pack_into("<IHHI", r, 0, MAGIC, 2 if network else 1, RECORD_SIZE, sequence & 0xFFFFFFFF)
    struct.pack_into("<BBH", r, 16, layout, default_slot, timeout)
    for slot, name in (names or {}).items():
        raw = "".join(c if 0x20 <= ord(c) <= 0x7E else "?" for c in name)[:31].encode("ascii")
        at = OFFSET_NAMES + (slot - 3) * NAME_FIELD
        r[at:at + len(raw)] = raw
    for slot, digest in (hashes or {}).items():
        at = OFFSET_HASHES + (slot - 3) * HASH_BYTES
        r[at:at + HASH_BYTES] = digest[:HASH_BYTES]
    if network:
        addresses = network.get("addresses")
        r[OFFSET_WRITER:OFFSET_WRITER + len(writer)] = writer.encode("ascii")
        r[OFFSET_NETWORK] = (FLAG_WEB_SERVER if network.get("web") else 0) | (FLAG_FIXED_ADDRESS if addresses else 0)
        for i, text in enumerate(addresses or []):
            r[OFFSET_ADDRESSES + 4 * i:OFFSET_ADDRESSES + 4 * i + 4] = bytes(int(part) for part in text.split("."))
        name = network.get("time_server", "").encode("ascii")
        r[OFFSET_TIME_SERVER:OFFSET_TIME_SERVER + len(name)] = name
    struct.pack_into("<I", r, 12, zlib.crc32(bytes(r[16:])))
    return bytes(r)


def decode(record):
    """A dict of the fields, or None when the record is not good (as the manager's Decode)."""
    magic, version, size, sequence, crc = struct.unpack_from("<IHHII", record, 0)
    if magic != MAGIC or not 1 <= version <= VERSION or size != RECORD_SIZE or crc != zlib.crc32(bytes(record[16:RECORD_SIZE])):
        return None
    layout, default_slot, timeout = struct.unpack_from("<BBH", record, 16)
    if not layout_valid(layout) or timeout > 60 or (default_slot and default_slot not in banks(layout)):
        return None
    names, hashes = {}, {}
    for slot in USER_SLOTS:
        field = record[OFFSET_NAMES + (slot - 3) * NAME_FIELD:][:NAME_FIELD]
        if field[-1] != 0:
            return None
        names[slot] = field.split(b"\0", 1)[0].decode("ascii", "replace")
        h = record[OFFSET_HASHES + (slot - 3) * HASH_BYTES:][:HASH_BYTES]
        if any(h):
            hashes[slot] = bytes(h)
    if any(record[RESERVED_FROM_2 if version == 2 else OFFSET_NETWORK:RECORD_SIZE]):
        return None
    network = None
    if version == 2:
        flags, name = record[OFFSET_NETWORK], bytes(record[OFFSET_TIME_SERVER:RESERVED_FROM_2])
        if flags & ~(FLAG_WEB_SERVER | FLAG_FIXED_ADDRESS) or any(record[OFFSET_NETWORK + 1:OFFSET_ADDRESSES]) or name[-1]:
            return None
        addresses = [".".join(map(str, record[at:at + 4])) for at in range(OFFSET_ADDRESSES, OFFSET_TIME_SERVER, 4)]
        network = {"web": bool(flags & FLAG_WEB_SERVER), "addresses": addresses if flags & FLAG_FIXED_ADDRESS else None,
                   "time_server": name.split(b"\0", 1)[0].decode("ascii", "replace")}
    return {"network": network, "sequence": sequence, "layout": layout, "default": default_slot, "timeout": timeout, "names": names, "hashes": hashes}


def encode_envelope(record, generation, other_slot_omos=True, commit=True, eeprom=None):
    """A 16 KiB envelope around record, with eeprom (256 bytes) as its EEPROM backup or none; commit=False leaves the commit byte erased (a
    torn save). The packer never stores a backup: eeprom is for the tests, with synthetic images only."""
    slot = bytearray(b"\xFF" * ENVELOPE_SIZE)
    slot[ENVELOPE_PAYLOAD:ENVELOPE_PAYLOAD + len(record)] = record
    flags = (FLAG_OTHER_SLOT_OMOS if other_slot_omos else 0) | (FLAG_EEPROM if eeprom is not None else 0)
    eeprom_crc = 0xFFFFFFFF
    if eeprom is not None:
        assert len(eeprom) == ENVELOPE_EEPROM_SIZE
        slot[ENVELOPE_EEPROM:ENVELOPE_EEPROM + ENVELOPE_EEPROM_SIZE] = eeprom
        eeprom_crc = zlib.crc32(bytes(eeprom))
    struct.pack_into("<IHHIHHII", slot, 0, ENVELOPE_MAGIC, ENVELOPE_VERSION, ENVELOPE_HEADER, generation & 0xFFFFFFFF, len(record), flags,
                     zlib.crc32(bytes(record)), eeprom_crc)
    struct.pack_into("<I", slot, 0x3C, zlib.crc32(bytes(slot[:0x3C])))
    if commit:
        slot[ENVELOPE_COMMIT] = COMMITTED
    return bytes(slot)


def decode_envelope(slot):
    """The record's fields with "sequence" the envelope's generation and "flags", or None (as the manager's DecodeEnvelope)."""
    if len(slot) < ENVELOPE_SIZE or slot[ENVELOPE_COMMIT] != COMMITTED:
        return None
    magic, version, header, generation, length, flags, payload_crc, eeprom_crc = struct.unpack_from("<IHHIHHII", slot, 0)
    if magic != ENVELOPE_MAGIC or version != ENVELOPE_VERSION or header != ENVELOPE_HEADER:
        return None
    if struct.unpack_from("<I", slot, 0x3C)[0] != zlib.crc32(bytes(slot[:0x3C])) or any(b != 0xFF for b in slot[0x18:0x3C]):
        return None
    if length != RECORD_SIZE or flags & ~(FLAG_EEPROM | FLAG_OTHER_SLOT_OMOS):
        return None
    payload = slot[ENVELOPE_PAYLOAD:ENVELOPE_PAYLOAD + length]
    if payload_crc != zlib.crc32(bytes(payload)) or any(b != 0xFF for b in slot[ENVELOPE_PAYLOAD + length:ENVELOPE_PAYLOAD + ENVELOPE_PAYLOAD_MAX]):
        return None
    eeprom = slot[ENVELOPE_EEPROM:ENVELOPE_EEPROM + ENVELOPE_EEPROM_SIZE]
    if flags & FLAG_EEPROM:
        if eeprom_crc != zlib.crc32(bytes(eeprom)):
            return None
    elif eeprom_crc != 0xFFFFFFFF or any(b != 0xFF for b in eeprom):
        return None
    if any(b != 0xFF for b in slot[ENVELOPE_EEPROM + ENVELOPE_EEPROM_SIZE:ENVELOPE_COMMIT]):
        return None
    fields = decode(payload)
    if fields is None:
        return None
    fields["sequence"], fields["flags"] = generation, flags
    return fields


def seal(image, start, end):
    """The section's checksum word (its first) made so the words sum, carries added back, to 0xFFFFFFFF."""
    struct.pack_into("<I", image, start, 0)
    total = 0
    for i in range(start, end, 4):
        total += struct.unpack_from("<I", image, i)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", image, start, ~total & 0xFFFFFFFF)


def synthetic_eeprom(seed, language=1):
    """A usable EEPROM image made of patterns, never any console's, for the tests' backups: its factory and user sections sealed."""
    image = bytearray(256)
    for i in range(0x30):
        image[i] = (i * 29 + seed * 71 + 5) & 0xFF
    image[0x34:0x40] = b"SYN%09d" % (seed * 1000 + 7)
    image[0x40:0x46] = bytes([0x00, 0x50, 0xF2, seed & 0xFF, 0x5A, 0xA5])
    for i in range(16):
        image[0x48 + i] = (i * 53 + seed * 13 + 1) & 0xFF
    struct.pack_into("<I", image, 0x58, 0x00400100)  # NTSC-M
    seal(image, 0x30, 0x60)
    struct.pack_into("<I", image, 0x90, language)
    struct.pack_into("<I", image, 0xBC, 1)  # DVD region 1
    seal(image, 0x60, 0xC0)
    return bytes(image)


def place(flash, record, slot=None, generation=None, other_slot_omos=True, legacy=False, eeprom=None, commit=True):
    """Writes the settings into a settings slot of an image (slot A by default): on the Xenium an envelope around record
    (generation: the record's own sequence unless given), on the Aladdin the bare record; the rest of the slot erased.
    legacy: the bare record at the start of the 8 KiB sector at slot, as OMOS 0.0.11 and older read it (tests of old builds)."""
    a, _, size, envelope = sectors(len(flash))
    slot = a if slot is None else slot
    if legacy:
        size, envelope = 0x2000, False
    flash[slot:slot + size] = b"\xFF" * size
    if envelope:
        if generation is None:
            generation = struct.unpack_from("<I", record, 8)[0]
        flash[slot:slot + size] = encode_envelope(record, generation, other_slot_omos, commit, eeprom)
    else:
        flash[slot:slot + len(record)] = record


def read(flash, slot):
    """The settings a slot of an image holds (decode / decode_envelope), or None."""
    _, _, size, envelope = sectors(len(flash))
    return decode_envelope(flash[slot:slot + size]) if envelope else decode(flash[slot:slot + RECORD_SIZE])


def main():
    flash = open(sys.argv[1], "rb").read()
    a, b, _, _ = sectors(len(flash))
    for name, slot in (("A", a), ("B", b)):
        print(f"copy {name} ({slot:#x}): {read(flash, slot)}")


if __name__ == "__main__":
    main()
