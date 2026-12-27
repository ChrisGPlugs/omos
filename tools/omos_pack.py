#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Pack an OMOS image for a modchip's flash: the OXOS boot bank and the OMOS title (the manager), with its SHA-256.

usage: omos_pack.py [--chip xenium|aladdin1mb] --boot bios_256k.bin --title TITLE.iso --out omos.bin
       omos_pack.py --boot bios_256k.bin --no-title --out omos_empty.bin     (bank 2 left erased)
       omos_pack.py --info omos.bin                                         (check an image)
User banks and settings (milestone 2):
       --bank SLOT=FILE     a BIOS image into user slot 3-9 (its size must be the slot's: 256 KiB for 3-6, 512 KiB 7-8,
                            1 MiB 9); repeat for several. Overlapping slots are refused.
       --settings           write OMOS's settings (copy A) with --layout, --default, --timeout and --name, and the
                            SHA-256 of every --bank recorded: on the Xenium a 16 KiB envelope in slot A (0x1F8000-0x1FBFFF),
                            slot B (0x1FC000) erased. Without it the settings slots stay erased.
       --layout N           0 four 256 KiB banks, 1 slot 7 + 5 + 6, 2 slots 3 + 4 + 8, 3 slots 7 + 8, 4 slot 9 alone
       --default SLOT       the bank booted automatically;  --timeout S (0-60, default 5);  --name SLOT=TEXT (repeat)

--chip xenium (the default) makes a 2 MiB OpenXenium image; --chip aladdin1mb a 1 MiB image for the Aladdin XT on its stock
1 MB CPLD (a raw full-chip image, as PrometheOS Tools writes it). The boot bank must be built for the same chip (OXOS's
FLASHBOOT=1 with OMOS_CHIP=xenium or aladdin1mb), and must keep at least 16 KiB free, or the build fails; a serial boot bank
(make flashboot_serial, which only the test suites use) at least 8 KiB.

Flash layout (OpenXenium, 2 MiB; register 0xEF picks the bank):
  0x000000-0x0FFFFF  user banks 3-9            --bank images, else 0xFF (erased)
  0x100000-0x17FFFF  bank 2, 512 KiB           the OMOS blob, then 0xFF
  0x180000-0x1BFFFF  bank 1, 256 KiB           the OXOS boot bank (power-on default)
  0x1C0000-0x1FFFFF  bank 10, recovery         0xFF (erased), apart from OMOS's settings (--settings) in slot A at 0x1F8000

Flash layout (Aladdin 1 MB; register 0xF70F picks the bank; docs/aladdin.md):
  0x000000-0x07DFFF  slot 2, 512 KiB bank      the OMOS blob, then 0xFF
  0x07E000, 0x07F000 settings copies A and B   (--settings: copy A)
  0x080000-0x0BFFFF  slot 3, the user bank     --bank 3=FILE, else 0xFF
  0x0C0000-0x0FFFFF  slot 1, the boot bank     the OXOS boot bank (power-on default)

The OMOS blob (little-endian), read by OXOS's FLASHBOOT=1 2BL (kernel/boot/bl.cpp, BlCopyFlashTitle):
  0   u32  magic 'OMOS' (0x534F4D4F)
  4   u16  format version, 1
  6   u16  header size, 64
  8   u32  packed size: the raw deflate stream (RFC 1951) after the header
  12  u32  unpacked size: the title's Xbox disc image (XISO), a multiple of 2048 bytes
  16  32   SHA-256 of the packed bytes
  48  16   OMOS's version as text ("0.0.9"), zero-padded (all zero before 0.0.9); the 2BL does not read it
  64  ...  the packed bytes

Beside OUT go OUT.sha256 (the whole image's SHA-256, as sha256sum writes it) and OUT minus .bin plus .manifest.json, which
the flash tool reads to update a chip (format_version 1):
  format, format_version    "omos-flash-manifest", 1
  chip, image_size          "xenium" or "aladdin1mb", the image's bytes
  image_sha256              the whole image's SHA-256 (as in OUT.sha256)
  omos_version              OMOS's version ("0.0.9"); settings_format: the settings record's format version
  owned                     the regions OMOS owns, {name, offset, size, sha256}: the only ones the tool writes
  never_write               the regions no install writes, {name, offset, size}: user banks, settings sectors, the
                            Xenium's recovery area
Modelled on OXOS's tools/mkbios.py.
"""
import argparse, hashlib, json, os, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import omos_settings  # noqa: E402

BOOT_BANK_SIZE = 0x40000
# Each chip: flash size, boot bank, title bank and the title's room in it, user slots (offset, size).
CHIPS = {
    "xenium": dict(flash=0x200000, boot=0x180000, title=0x100000, title_size=0x80000,
                   slots={3: (0x000000, 0x40000), 4: (0x040000, 0x40000), 5: (0x080000, 0x40000), 6: (0x0C0000, 0x40000),
                          7: (0x000000, 0x80000), 8: (0x080000, 0x80000), 9: (0x000000, 0x100000)}),
    "aladdin1mb": dict(flash=0x100000, boot=0x0C0000, title=0x000000, title_size=0x7E000, slots={3: (0x080000, 0x40000)}),
}
MIN_TITLE_FREE = 0x8000  # the manager bank's (decision 75)
MIN_BOOT_FREE = 0x4000  # the boot bank's free space below which the build fails (room for the kernel to grow)
MIN_SERIAL_BOOT_FREE = 0x2000  # the same for a serial boot bank: only the test suites run those
VERSION_RECORD = 0x6020  # OXOS's version record in the boot bank: 'OXKV', then the version text ("0.6.10", "DEV+s" for a serial build)


def is_serial_boot(boot):
    """Whether the boot bank is a serial build (its version record's text ends in +s)."""
    if boot[VERSION_RECORD:VERSION_RECORD + 4] != b"OXKV":
        return False
    return boot[VERSION_RECORD + 4:VERSION_RECORD + 20].rstrip(b"\0").endswith(b"+s")
OPEN_PAYLOAD, PAYLOAD_MAGIC = 0x6000, 0x504B584F  # OXOS mkbios.py: the open image's payload header ('OXKP', kernel offset, packed size, ...)
MAGIC, VERSION, HEADER_SIZE = 0x534F4D4F, 1, 64
HEADER = struct.Struct("<IHHII32s16s")
MANIFEST_FORMAT, MANIFEST_VERSION = "omos-flash-manifest", 1
# Each chip's regions for the manifest: what OMOS owns (the tool's install scope, src/<chip>'s OWNED) and what it never
# writes. Offsets and sizes in bytes.
OWNED = {
    "xenium": [("manager", 0x100000, 0x80000), ("boot bank", 0x180000, 0x40000)],
    "aladdin1mb": [("manager", 0x000000, 0x7E000), ("boot bank", 0x0C0000, 0x40000)],
}
NEVER_WRITE = {
    "xenium": [("user banks", 0x000000, 0x100000), ("recovery", 0x1C0000, 0x40000), ("settings A", 0x1F8000, 0x4000), ("settings B", 0x1FC000, 0x4000)],
    "aladdin1mb": [("settings A", 0x07E000, 0x1000), ("settings B", 0x07F000, 0x1000), ("user bank", 0x080000, 0x40000)],
}
SECTOR = 0x800
# Where the 2BL unpacks the title (0x800000-0xBFFFFF, kernel/boot/bl.cpp): the largest disc image it takes.
MAX_UNPACKED = 0x400000


def boot_free(boot):
    """The boot bank's free bytes: the erased run after the packed kernel (mkbios.py's "free"), or None for an image without the open payload."""
    magic, kstart, packed = struct.unpack_from("<III", boot, OPEN_PAYLOAD)
    if magic != PAYLOAD_MAGIC or kstart + packed > len(boot):
        return None
    end = kstart + packed
    while end < len(boot) and boot[end] == 0xFF:
        end += 1
    return end - kstart - packed


def deflate(data):
    c = zlib.compressobj(9, zlib.DEFLATED, -15, 9)
    return c.compress(data) + c.flush()


def omos_version():
    """OMOS's version: the repository's VERSION file."""
    return open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "VERSION")).read().strip()


FATX_NAME_MAX = 42  # the Xbox hard disk's and memory units' longest file name: a longer one is cut, and the flash tool misses it


def check_fatx_names(*paths):
    """Exits when a file name would not fit FATX (the image and the .sha256 and manifest the flash tool looks for beside it)."""
    long = [os.path.basename(p) for p in paths if len(os.path.basename(p)) > FATX_NAME_MAX]
    if long:
        sys.exit(f"omos_pack: longer than FATX's {FATX_NAME_MAX} characters, the console would cut: {', '.join(long)}")


def manifest_path(out):
    """Where the manifest of image OUT goes: OUT without .bin, plus .manifest.json."""
    return (out[:-4] if out.endswith(".bin") else out) + ".manifest.json"


def make_manifest(chip_name, flash, version):
    """The manifest of a packed image (see the module's docstring)."""
    owned = [dict(name=n, offset=o, size=z, sha256=hashlib.sha256(flash[o:o + z]).hexdigest()) for n, o, z in OWNED[chip_name]]
    return dict(format=MANIFEST_FORMAT, format_version=MANIFEST_VERSION, chip=chip_name, image_size=len(flash),
                image_sha256=hashlib.sha256(flash).hexdigest(), omos_version=version, settings_format=omos_settings.VERSION,
                owned=owned, never_write=[dict(name=n, offset=o, size=z) for n, o, z in NEVER_WRITE[chip_name]])


def make_blob(image, room, version=""):
    if len(image) % SECTOR:
        image += b"\0" * (SECTOR - len(image) % SECTOR)
    if len(image) > MAX_UNPACKED:
        sys.exit(f"title image is {len(image):#x} bytes; the 2BL unpacks at most {MAX_UNPACKED:#x}")
    packed = deflate(image)
    text = version.encode("ascii")
    if len(text) > 15:
        sys.exit(f"version {version!r} is longer than the header's 15 characters")
    blob = HEADER.pack(MAGIC, VERSION, HEADER_SIZE, len(packed), len(image), hashlib.sha256(packed).digest(), text) + packed
    if len(blob) > room:
        sys.exit(f"packed title is {len(blob):#x} bytes; the title bank holds {room:#x}")
    return blob, len(image)


def read_blob(flash, chip):
    """(status, header fields or None): checks an image's title bank as the 2BL does."""
    title, room = chip["title"], chip["title_size"]
    magic, version, hsize, packed, unpacked, digest, _ = HEADER.unpack_from(flash, title)
    if magic != MAGIC:
        return "no title (the title bank has no OMOS header)", None
    if version != VERSION or hsize != HEADER_SIZE or packed > room - HEADER_SIZE or unpacked > MAX_UNPACKED:
        return f"bad header (version {version}, header {hsize}, packed {packed:#x}, unpacked {unpacked:#x})", None
    data = flash[title + HEADER_SIZE:title + HEADER_SIZE + packed]
    if hashlib.sha256(data).digest() != digest:
        return "SHA-256 mismatch", None
    try:
        image = zlib.decompress(data, -15)
    except zlib.error as e:
        return f"deflate error: {e}", None
    if len(image) != unpacked:
        return f"unpacks to {len(image):#x} bytes, header says {unpacked:#x}", None
    return "good", (version, packed, unpacked, digest.hex())


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--chip", default="xenium", choices=sorted(CHIPS), help="the modchip the image is for")
    ap.add_argument("--boot", help="the OXOS 256 KiB boot bank (FLASHBOOT=1 bios_256k.bin)")
    ap.add_argument("--title", help="the OMOS title's disc image (XISO, from XODK's make iso)")
    ap.add_argument("--no-title", action="store_true", help="leave the title bank erased")
    ap.add_argument("--out", help="the flash image (2 MiB for the Xenium, 1 MiB for the Aladdin); its SHA-256 goes in OUT.sha256")
    ap.add_argument("--omos-version", default=None, help="the version the manager's header records (default: the VERSION file)")
    ap.add_argument("--allow-small-free", action="store_true", help="tests only: accept a boot or manager bank with less free space than the floor")
    ap.add_argument("--info", metavar="IMAGE", help="check a packed image and print its layout")
    ap.add_argument("--bank", action="append", default=[], metavar="SLOT=FILE", help="a BIOS image into user slot 3-9")
    ap.add_argument("--settings", action="store_true", help="write OMOS's settings record")
    ap.add_argument("--layout", type=int, default=0)
    ap.add_argument("--default", type=int, default=0, metavar="SLOT")
    ap.add_argument("--timeout", type=int, default=5)
    ap.add_argument("--name", action="append", default=[], metavar="SLOT=TEXT")
    a = ap.parse_args()

    if a.info:
        flash = open(a.info, "rb").read()
        names = [name for name, c in CHIPS.items() if c["flash"] == len(flash)]
        if not names:
            sys.exit(f"{a.info}: {len(flash):#x} bytes, not a 2 MiB Xenium or 1 MiB Aladdin image")
        chip = CHIPS[names[0]]
        status, fields = read_blob(flash, chip)
        boot = flash[chip["boot"]:chip["boot"] + BOOT_BANK_SIZE]
        print(f"chip: {names[0]}; image sha256 {hashlib.sha256(flash).hexdigest()}")
        print(f"boot bank: sha256 {hashlib.sha256(boot).hexdigest()}, {boot_free(boot)} bytes free")
        print(f"title: {status}" + (f": packed {fields[1]:#x}, unpacked {fields[2]:#x}, sha256 {fields[3]}" if fields else ""))
        recorded = HEADER.unpack_from(flash, chip["title"])[6].rstrip(b"\0").decode("ascii", "replace")
        print(f"omos version: {recorded or 'not recorded (before 0.0.9)'}")
        sector_a, sector_b, _, _ = omos_settings.sectors(len(flash))
        for name, sector in (("A", sector_a), ("B", sector_b)):
            print(f"settings {name}: {omos_settings.read(flash, sector)}")
        return 0 if fields else 1

    if not a.boot or not a.out or bool(a.title) == a.no_title:
        ap.error("--boot, --out and one of --title or --no-title are needed")
    check_fatx_names(a.out, a.out + ".sha256", manifest_path(a.out))
    chip = CHIPS[a.chip]
    boot = open(a.boot, "rb").read()
    if len(boot) != BOOT_BANK_SIZE:
        sys.exit(f"{a.boot}: {len(boot):#x} bytes; the boot bank is {BOOT_BANK_SIZE:#x} (use bios_256k.bin)")
    free = boot_free(boot)
    floor = MIN_SERIAL_BOOT_FREE if is_serial_boot(boot) else MIN_BOOT_FREE
    if free is not None and free < floor and not a.allow_small_free:
        sys.exit(f"{a.boot}: only {free:#x} bytes free in the boot bank; at least {floor:#x} must stay free")
    version = a.omos_version if a.omos_version is not None else omos_version()
    flash = bytearray(b"\xFF" * chip["flash"])
    flash[chip["boot"]:chip["boot"] + BOOT_BANK_SIZE] = boot
    note = f"{a.chip}; boot bank {free if free is not None else '?'} bytes free; title bank erased"
    if a.title:
        blob, unpacked = make_blob(open(a.title, "rb").read(), chip["title_size"], version)
        title_free = chip["title_size"] - len(blob)
        if title_free < MIN_TITLE_FREE and not a.allow_small_free:
            sys.exit(f"{a.title}: only {title_free:#x} bytes free in the {a.chip}'s manager bank; at least {MIN_TITLE_FREE:#x} must stay free")
        flash[chip["title"]:chip["title"] + len(blob)] = blob
        note = (f"{a.chip}; boot bank {free if free is not None else '?'} bytes free; title {unpacked:#x} -> {len(blob) - HEADER_SIZE:#x} packed + "
                f"{HEADER_SIZE} header (manager {len(blob)} bytes), {chip['title_size'] - len(blob):#x} of the title bank free")
    hashes, used = {}, set()
    for spec in a.bank:
        slot_text, _, path = spec.partition("=")
        slot = int(slot_text)
        if slot not in chip["slots"]:
            sys.exit(f"--bank {spec}: the {a.chip}'s user slots are {sorted(chip['slots'])}")
        offset, size = chip["slots"][slot]
        data = open(path, "rb").read()
        if len(data) != size:
            sys.exit(f"--bank {spec}: {len(data):#x} bytes; slot {slot} is {size:#x}")
        span = set(range(offset // 0x40000, (offset + size) // 0x40000))
        if span & used:
            sys.exit(f"--bank {spec}: overlaps a bank placed before")
        used |= span
        flash[offset:offset + size] = data
        hashes[slot] = hashlib.sha256(data).digest()
        note += f"; slot {slot}: {os.path.basename(path)}"
    if a.settings:
        names = {int(k): v for k, _, v in (n.partition("=") for n in a.name)}
        record = omos_settings.encode(1, a.layout, a.default, a.timeout, names, hashes)
        omos_settings.place(flash, record, omos_settings.sectors(len(flash))[0])
        note += f"; settings: layout {a.layout}, default {a.default or 'none'}, timeout {a.timeout} s"
    with open(a.out, "wb") as f:
        f.write(flash)
    digest = hashlib.sha256(flash).hexdigest()
    with open(a.out + ".sha256", "w") as f:
        f.write(f"{digest}  {os.path.basename(a.out)}\n")
    with open(manifest_path(a.out), "w") as f:
        json.dump(make_manifest(a.chip, flash, version), f, indent=1)
        f.write("\n")
    print(f"{a.out}: {len(flash):#x} bytes, sha256 {digest}; {note}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
