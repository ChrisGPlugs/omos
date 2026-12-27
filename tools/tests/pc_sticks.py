#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""PC-formatted USB stick images for the tests (docs/usb_sticks.md), as raw files, without root rights.

The formats come from the usual tools, not from OMOS's code: sfdisk (MBR), sgdisk (GPT), mkfs.fat with mtools' mcopy for FAT, and
mkfs.exfat. No tool copies files into an exFAT image, so ExfatWriter here does; fsck.exfat then checks what it wrote.

    make_stick(path, "fat32", {"BIOS/red.bin": data, ...}, table="mbr", megabytes=64, cluster=4096)

MTOOLS_BIN names a folder with mtools when it is not installed."""
import os
import shutil
import struct
import subprocess
import tempfile

SECTOR = 512
ENV = dict(os.environ, PATH=os.pathsep.join(filter(None, [os.environ.get("MTOOLS_BIN"), os.environ.get("PATH", ""), "/usr/sbin", "/sbin"])),
           MTOOLS_SKIP_CHECK="1", LC_ALL="C.UTF-8")
PART_START = 2048  # the first partition's sector, as every partitioning tool of today puts it
MBR_TYPE = {"fat16": "0e", "fat32": "0c", "exfat": "07"}


def run(*command, **more):
    if shutil.which(command[0], path=ENV["PATH"]) is None:
        raise SystemExit(f"{command[0]} is not installed (sudo apt install mtools exfatprogs dosfstools fdisk gdisk)")
    r = subprocess.run(command, env=ENV, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120, **more)
    if r.returncode != 0:
        raise SystemExit(f"{' '.join(command)}: {r.stdout.decode('utf-8', 'replace')}")
    return r.stdout.decode("utf-8", "replace")


class ExfatWriter:
    """Adds files and folders to the exFAT volume in a file, as mkfs.exfat left it. scatter leaves a cluster free between a
    file's, so it needs its chain; otherwise a file is written the way Windows does, consecutive and without one."""

    def __init__(self, path):
        self.f = open(path, "r+b")
        b = self.read(0, SECTOR)
        self.fat, _, self.heap, self.clusters, self.root = struct.unpack_from("<5I", b, 80)
        self.size = SECTOR << b[109]
        self.folders = {(): self.root}
        top = self.read(self.at(self.root), self.size)
        entries = [top[i:i + 32] for i in range(0, self.size, 32)]
        self.bitmap_at = self.at(struct.unpack_from("<I", next(e for e in entries if e[0] == 0x81), 20)[0])
        self.bitmap = bytearray(self.read(self.bitmap_at, (self.clusters + 7) // 8))
        first, length = struct.unpack_from("<IQ", next(e for e in entries if e[0] == 0x82), 20)
        self.upcase = self.read_upcase(self.read(self.at(first), length))
        self.next = 2 + max(i for i in range(self.clusters) if self.bitmap[i // 8] >> (i % 8) & 1) + 1
        self.used = {self.root: sum(1 for e in entries if e[0]) * 32}  # each folder cluster's bytes in use
        self.last = {(): self.root}

    def read(self, at, length):
        self.f.seek(at)
        return self.f.read(length)

    def write(self, at, data):
        self.f.seek(at)
        self.f.write(data)

    def at(self, cluster):
        return self.heap * SECTOR + (cluster - 2) * self.size

    @staticmethod
    def read_upcase(raw):
        table, i, words = {}, 0, struct.unpack(f"<{len(raw) // 2}H", raw)
        k = 0
        while k < len(words):
            if words[k] == 0xFFFF and k + 1 < len(words):
                i += words[k + 1]
                k += 2
            else:
                table[i] = words[k]
                i += 1
                k += 1
        return table

    def take(self, count, scatter=False):
        clusters = [self.next + i * (2 if scatter else 1) for i in range(count)]
        self.next = clusters[-1] + 2 if scatter else clusters[-1] + 1
        for c in clusters:
            self.bitmap[(c - 2) // 8] |= 1 << ((c - 2) % 8)
        return clusters

    def chain(self, clusters):
        for c, following in zip(clusters, clusters[1:] + [0xFFFFFFFF]):
            self.write(self.fat * SECTOR + c * 4, struct.pack("<I", following))

    def add_entries(self, folder, data):
        """Appends an entry set to a folder, which grows by a chained cluster when it is full."""
        cluster = self.last[folder]
        for i in range(0, len(data), 32):
            if self.used[cluster] == self.size:
                new, = self.take(1)
                self.write(self.at(new), bytes(self.size))
                self.chain([new])
                self.write(self.fat * SECTOR + cluster * 4, struct.pack("<I", new))
                self.used[new] = 0
                self.last[folder] = cluster = new
                self.grown.setdefault(folder, 1)
                self.grown[folder] += 1
            self.write(self.at(cluster) + self.used[cluster], data[i:i + 32])
            self.used[cluster] += 32

    grown = {}

    def entry_set(self, name, folder, cluster, size, valid, contiguous):
        units = struct.unpack(f"<{len(name.encode('utf-16-le')) // 2}H", name.encode("utf-16-le"))
        value = 0
        for u in units:
            for byte in struct.pack("<H", self.upcase.get(u, u)):
                value = ((value >> 1 | value << 15) + byte) & 0xFFFF
        parts = [units[i:i + 15] for i in range(0, len(units), 15)]
        stamp = (2026 - 1980) << 25 | 12 << 21 | 26 << 16 | 12 << 11
        s = bytearray(struct.pack("<BBHHHIIIBBBBB7x", 0x85, 1 + len(parts), 0, 0x10 if folder else 0x20, 0, stamp, stamp, stamp, 0, 0, 0x80, 0x80, 0x80))
        s += struct.pack("<BBBBHHQIIQ", 0xC0, 3 if contiguous else 1, 0, len(units), value, 0, valid, 0, cluster, size)
        for part in parts:
            s += struct.pack("<BB15H", 0xC1, 0, *(list(part) + [0] * (15 - len(part))))
        total = 0
        for i, byte in enumerate(s):
            if i not in (2, 3):
                total = ((total >> 1 | total << 15) + byte) & 0xFFFF
        struct.pack_into("<H", s, 2, total)
        return bytes(s)

    def folder(self, path):
        path = tuple(path)
        if path not in self.folders:
            parent = self.folder(path[:-1])
            cluster, = self.take(1)
            self.write(self.at(cluster), bytes(self.size))
            self.used[cluster] = 0
            self.folders[path] = self.last[path] = cluster
            self.chain([cluster])
            self.add_entries(parent, self.entry_set(path[-1], True, cluster, self.size, self.size, False))
        return path

    def add(self, name, data, scatter=False, valid=None):
        *path, name = name.split("/")
        folder = self.folder(path)
        clusters = self.take(-(-len(data) // self.size), scatter) if data else []
        for i, c in enumerate(clusters):
            self.write(self.at(c), data[i * self.size:(i + 1) * self.size])
        if scatter and clusters:
            self.chain(clusters)
        self.add_entries(folder, self.entry_set(name, False, clusters[0] if clusters else 0, len(data), len(data) if valid is None else valid,
                                                bool(clusters) and not scatter))

    def close(self):
        self.write(self.bitmap_at, self.bitmap)
        self.f.close()


def make_volume(path, kind, files, megabytes, cluster=None, scatter=(), valid=None):
    """A volume of kind in a file of its own. scatter: names whose clusters are apart. valid: name -> exFAT's valid length."""
    with open(path, "wb") as f:
        f.truncate(megabytes << 20)
    if kind == "exfat":
        run("mkfs.exfat", *(["-c", str(cluster)] if cluster else []), path)
        writer = ExfatWriter(path)
        writer.grown = {}
        for name, data in files.items():
            writer.add(name, data, name in scatter, (valid or {}).get(name))
        writer.close()
        if not writer.grown:  # a grown folder's own entry would need its new size, which fsck checks and a reader does not use
            run("fsck.exfat", "-n", path)
        return path
    sectors = ["-s", str(cluster // SECTOR)] if cluster else []
    run("mkfs.fat", "-F", kind[3:], *sectors, "-n", "OMOSTEST", path)
    folders = sorted({"/".join(name.split("/")[:i]) for name in files for i in range(1, name.count("/") + 1)}, key=lambda n: n.count("/"))
    for folder in folders:
        run("mmd", "-i", path, "::" + folder)
    with tempfile.TemporaryDirectory() as folder:
        source, hole = os.path.join(folder, "source"), os.path.join(folder, "hole")
        for name, data in files.items():
            if name in scatter:  # two halves of a hole-riddled volume: small files are laid down, every other one deleted, then the file goes between
                size = cluster or 4096
                with open(hole, "wb") as f:
                    f.write(bytes(size))
                count = min(64, len(data) // size)
                many = [os.path.join(folder, f"h{i}") for i in range(2 * count)]
                for h in many:
                    shutil.copy(hole, h)
                run("mcopy", "-i", path, *many, "::")
                run("mdel", "-i", path, *(f"::h{i}" for i in range(0, 2 * count, 2)))
                # mtools places new files after the last one written; FAT32's hint sends it back to the start.
                reset_free_hint(path, kind)
            with open(source, "wb") as f:
                f.write(data)
            run("mcopy", "-i", path, source, "::" + name)
            if name in scatter:
                run("mdel", "-i", path, *(f"::h{i}" for i in range(1, 2 * count, 2)))
                places = run("mshowfat", "-i", path, "::" + name)
                if places.count("<") < 3:
                    raise SystemExit(f"{name} is not scattered: {places}")
    return path


def reset_free_hint(path, kind):
    if kind != "fat32":
        return
    with open(path, "r+b") as f:
        info = struct.unpack_from("<H", f.read(SECTOR), 48)[0]
        f.seek(info * SECTOR + 488)
        f.write(b"\xff" * 8)


def make_stick(path, kind, files, table=None, megabytes=64, **more):
    """A stick with one volume of kind: without a partition table, or table "mbr" or "gpt"."""
    return make_sticks(path, [(kind, files, megabytes, more)], table)


def make_sticks(path, volumes, table):
    """A stick with several volumes: [(kind, files, megabytes, options of make_volume)]. kind "efi": a small EFI system partition."""
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    if table is None:
        kind, files, megabytes, more = volumes[0]
        return make_volume(path, kind, files, megabytes, **more)
    starts, at = [], PART_START
    for _, _, megabytes, _ in volumes:
        starts.append(at)
        at += megabytes << 11
    with open(path, "wb") as f:
        f.truncate((at + PART_START) * SECTOR)
    if table == "mbr":
        lines = "label: dos\n" + "".join(f"start={s}, size={m << 11}, type={'ef' if k == 'efi' else MBR_TYPE[k]}\n"
                                          for s, (k, _, m, _) in zip(starts, volumes))
        run("sfdisk", "-q", path, input=lines.encode())
    else:
        run("sgdisk", *(a for i, (s, (k, _, m, _)) in enumerate(zip(starts, volumes), 1)
                        for a in ("-n", f"{i}:{s}:{s + (m << 11) - 1}", "-t", f"{i}:{'ef00' if k == 'efi' else '0700'}")), path)
    with open(path, "r+b") as f:
        for start, (kind, files, megabytes, more) in zip(starts, volumes):
            part = path + ".part"
            make_volume(part, "fat32" if kind == "efi" else kind, files, megabytes, **more)
            with open(part, "rb") as p:
                for offset in range(0, megabytes << 20, 1 << 20):
                    block = p.read(1 << 20)
                    if block.strip(b"\0"):
                        f.seek(start * SECTOR + offset)
                        f.write(block)
            os.remove(part)
    return path
