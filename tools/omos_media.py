#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Make the media the manager's write-from-file tests read BIOS images from: a hard disk or a memory unit, as raw images with FATX volumes, holding
the files given.

usage: omos_media.py disk OUT.img [--file HOST=E:\\FOLDER\\NAME ...]
       omos_media.py unit OUT.img [--file HOST=\\FOLDER\\NAME ...]
       omos_media.py read DISK.img E:\\FOLDER\\NAME [--to HOST]   (a file back off a disk this tool made, after a run wrote it)

disk: a sparse raw image of a retail 8 GB disk (0xEE8AB0 sectors, so no F:), with empty FATX volumes on C: and E: at the retail partitions' places
(https://xboxdevwiki.net/Xbox_Hard_Drive) and the cache partitions left blank. unit: an 8 MB memory unit, one FATX volume from its first byte. Each
volume is laid out as the dashboard formats one (https://xboxdevwiki.net/FATX): a 4 KiB superblock, the cluster table (16-bit entries below 65520
clusters, else 32-bit) rounded up to 4 KiB, then 16 KiB clusters numbered from 1, the top folder in cluster 1. Folders on the way to a file are made.
xemu takes the disk as -drive index=0,media=disk,format=raw,file=OUT.img and the unit as a usb-storage device (omos_xemu.py --usb-storage)."""
import argparse, os, struct, sys

SECTOR = 512
CLUSTER = 16384
DISK_SECTORS = 0xEE8AB0
# The retail partitions the kernel mounts: drive -> (first sector, bytes).
DISK_PARTITIONS = {"E": (0x55F400, 0x1312D6000), "C": (0x465400, 0x1F400000)}
UNIT_BYTES = 8 * 1024 * 1024
ENTRY = 64
DIRECTORY = 0x10
STAMP = ((2026 - 2000) << 9 | 12 << 5 | 13) << 16 | 12 << 11  # 2026-12-13 12:00, date in the high word, year from 2000


class Volume:
    """A FATX volume of LENGTH bytes at BASE in the image file: files added in memory, written by finish()."""

    def __init__(self, image, base, length, header_sector=SECTOR):
        self.image, self.base, self.header_sector = image, base, header_sector
        self.count = length // CLUSTER + 1  # table entries, the reserved first one included
        self.wide = self.count >= 0xFFF0
        self.end = 0xFFFFFFFF if self.wide else 0xFFFF
        self.table_bytes = (self.count * (4 if self.wide else 2) + 4095) // 4096 * 4096
        self.data = base + 4096 + self.table_bytes
        self.table = {0: 0xFFFFFFF8 if self.wide else 0xFFF8, 1: self.end}
        self.folders = {"": (1, [])}  # lower-case path -> (first cluster, entries)
        self.next = 2

    def allocate(self, count):
        clusters = list(range(self.next, self.next + count))
        self.next += count
        if self.next > self.count:
            sys.exit("the files do not fit")
        for i, c in enumerate(clusters):
            self.table[c] = clusters[i + 1] if i + 1 < len(clusters) else self.end
        return clusters

    def write_at(self, cluster, data):
        self.image.seek(self.data + (cluster - 1) * CLUSTER)
        self.image.write(data)

    def folder(self, path):
        key = path.lower()
        if key not in self.folders:
            parent, _, name = path.rpartition("\\")
            self.folder(parent)
            cluster = self.allocate(1)[0]
            self.folders[key] = (cluster, [])
            self.folders[parent.lower()][1].append((name, DIRECTORY, cluster, 0))
        return self.folders[key][0]

    def add(self, path, data):
        folder, _, name = path.strip("\\").rpartition("\\")
        self.folder(folder)
        clusters = self.allocate(max(1, -(-len(data) // CLUSTER)))
        self.write_at(clusters[0], data)  # allocated in a row: one write
        self.folders[folder.lower()][1].append((name, 0, clusters[0], len(data)))

    def finish(self):
        self.image.seek(self.base)
        header = struct.pack("<4sIII", b"FATX", 0x4F4D4F53, CLUSTER // self.header_sector, 1)
        self.image.write(header + b"\xff" * (4096 - len(header)))
        last = max(self.table)
        packed = struct.pack(f"<{last + 1}{'I' if self.wide else 'H'}", *(self.table.get(i, 0) for i in range(last + 1)))
        self.image.write(packed)  # the rest of the table stays zero (free) in the sparse file
        for cluster, entries in self.folders.values():
            block = bytearray(b"\xff" * CLUSTER)
            for i, (name, attributes, first, size) in enumerate(entries):
                encoded = name.encode("ascii")
                if not 0 < len(encoded) <= 42:
                    sys.exit(f"a FATX name has 1 to 42 characters: {name}")
                block[i * ENTRY:(i + 1) * ENTRY] = struct.pack("<BB42sIIIII", len(encoded), attributes, encoded.ljust(42, b"\xff"), first, size,
                                                               STAMP, STAMP, STAMP)
            self.write_at(cluster, bytes(block))


def read_file(image_path, path):
    """The bytes of PATH (E:\\FOLDER\\NAME) on a disk image laid out as Volume lays one out, following the cluster table, so files the console
    wrote after the image was made read too. None when it is not there."""
    drive, _, rest = path.partition(":")
    first, length = DISK_PARTITIONS[drive.upper()]
    base = first * SECTOR
    count = length // CLUSTER + 1
    wide = count >= 0xFFF0
    table_bytes = (count * (4 if wide else 2) + 4095) // 4096 * 4096
    data = base + 4096 + table_bytes
    with open(image_path, "rb") as f:
        def entry(cluster):
            size = 4 if wide else 2
            f.seek(base + 4096 + cluster * size)
            value = int.from_bytes(f.read(size), "little")
            return value if value < (0xFFFFFFF0 if wide else 0xFFF0) else None

        def chain(cluster):
            seen = []
            while cluster is not None and cluster not in seen and len(seen) < count:
                seen.append(cluster)
                cluster = entry(cluster)
            return seen

        def read(cluster):
            f.seek(data + (cluster - 1) * CLUSTER)
            return f.read(CLUSTER)

        cluster, size = 1, None
        for name in [n for n in rest.split("\\") if n]:
            found = None
            for folder_cluster in chain(cluster):
                block = read(folder_cluster)
                for i in range(0, CLUSTER, ENTRY):
                    length_byte = block[i]
                    if length_byte in (0x00, 0xFF):
                        break
                    if length_byte == 0xE5 or length_byte > 42:
                        continue
                    if block[i + 2:i + 2 + length_byte].decode("latin-1").lower() == name.lower():
                        found = struct.unpack_from("<II", block, i + 44)
                        break
                if found:
                    break
            if not found:
                return None
            cluster, size = found
        return b"".join(read(c) for c in chain(cluster))[:size] if size is not None else None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("kind", choices=["disk", "unit", "read"])
    parser.add_argument("out")
    parser.add_argument("path", nargs="?", help="read: the file on the disk (E:\\...)")
    parser.add_argument("--file", action="append", default=[], help="HOST=PATH on the medium (E:\\... on a disk)")
    parser.add_argument("--to", help="read: write the file here instead of to standard output")
    a = parser.parse_args()
    if a.kind == "read":
        data = read_file(a.out, a.path)
        if data is None:
            sys.exit(f"{a.path}: not on {a.out}")
        if a.to:
            with open(a.to, "wb") as f:
                f.write(data)
        else:
            sys.stdout.buffer.write(data)
        return 0
    with open(a.out, "wb") as image:
        image.truncate(DISK_SECTORS * SECTOR if a.kind == "disk" else UNIT_BYTES)
        if a.kind == "disk":
            volumes = {drive: Volume(image, first * SECTOR, length) for drive, (first, length) in DISK_PARTITIONS.items()}
        else:
            # A memory unit's superblock counts clusters in 4 KiB sectors (4 for 16 KiB), as the console formats one.
            volumes = {"": Volume(image, 0, UNIT_BYTES, header_sector=4096)}
        for spec in a.file:
            host, _, path = spec.partition("=")
            drive, _, rest = path.rpartition(":") if a.kind == "disk" else ("", "", path)
            if drive.upper() not in volumes:
                sys.exit(f"no volume for {path}")
            with open(host, "rb") as f:
                volumes[drive.upper()].add(rest, f.read())
        for volume in volumes.values():
            volume.finish()
    return 0


if __name__ == "__main__":
    sys.exit(main())
