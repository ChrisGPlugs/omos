#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""src/pc_volumes against stick images made by the usual tools (tools/tests/pc_sticks.py): FAT16, FAT32 and exFAT with several cluster
sizes, without partitions, with an MBR and with a GPT. Every folder and file must be there, with its bytes. Then the same reader on
damaged sticks: every field to its extremes, random damage, and sticks that end early (pc_volumes_tool.cpp).
PROTECTED: the damaged sticks' rules (docs/testing.md).

usage: check_pc_volumes.py TOOL [--damages N] [--fields-every N] [--keep DIR]     prints PASS/FAIL lines and RESULT: PASSED or FAILED"""
import argparse
import concurrent.futures
import hashlib
import os
import random
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "tests"))
import pc_sticks  # noqa: E402

KIB, MIB = 1024, 1024 * 1024


def data(size, seed):
    return random.Random(seed).randbytes(size)


FILES = {
    "red.bin": data(256 * KIB, 1),
    "BIOS/blue.bin": data(512 * KIB, 2),
    "BIOS/green.bin": data(MIB, 3),
    "BIOS/a bios with quite a long name, version 1.0 (final).bin": data(3000, 4),
    "BIOS/old/older/deep.bin": data(700, 5),
    "empty.bin": b"",
    "one.bin": data(1, 6),
    "sector.bin": data(512, 7),
    "SHORT.BIN": data(5000, 8),
    "größe – 日本.bin": data(900, 9),
    "scattered.bin": data(200 * KIB, 10),
    "too big.bin": data(MIB + 1, 11),
}
SMALL = {"BIOS/blue.bin": data(9000, 2), "BIOS/a name of several parts, to be damaged.bin": data(1500, 4), "red.bin": data(4096, 1), "x/y/z.bin": data(10, 5)}
MANY = {f"many/file number {i:03}.bin": data(i, i) for i in range(300)}


def lines(tool, *args):
    r = subprocess.run([tool, *map(str, args)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=600)
    return r.returncode, r.stdout.decode("utf-8", "replace").splitlines()


def expected(volumes):
    out = set()
    for i, (name, files) in enumerate(volumes):
        out.add(f"volume\t{i}\t{name}\t")
        for path, content in files.items():
            parts = path.split("/")
            for k in range(1, len(parts)):
                out.add(f"folder\t{i}\t" + "".join("\\" + p for p in parts[:k]))
            result = hashlib.sha256(content).hexdigest() if len(content) <= MIB else "the file is too large"
            out.add(f"file\t{i}\t" + "".join("\\" + p for p in parts) + f"\t{len(content)}\t{result}")
    return out


def compare(tool, path, volumes):
    code, got = lines(tool, "dump", path)
    want = expected(volumes)
    if code == 0 and set(got) == want and len(got) == len(want):
        return True, f"{sum(l.startswith('file') for l in got)} files"
    return False, f"missing {sorted(want - set(got))[:3]}, not expected {sorted(set(got) - want)[:3]}"


def patch(path, at, content):
    with open(path, "r+b") as f:
        f.seek(at)
        f.write(content)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tool")
    parser.add_argument("--damages", type=int, default=100000)
    parser.add_argument("--fields-every", type=int, default=1, help="try one in N of the field extremes (the fast tier: 13)")
    parser.add_argument("--keep", metavar="DIR", help="leave the images there")
    a = parser.parse_args()
    folder = a.keep or tempfile.mkdtemp(prefix="omos_pc_volumes_")
    os.makedirs(folder, exist_ok=True)
    clean, damaged = [], []

    def case(name, volumes, build):
        """build(path) makes the image; volumes are what must be read: [(name, files)]."""
        clean.append((name, volumes, build, os.path.join(folder, name.replace(" ", "_") + ".img")))

    scatter = ("scattered.bin",)
    for kind, name, sizes in (("fat16", "FAT16", ((2048, 16), (16384, 128), (32768, 256))), ("fat32", "FAT32", ((512, 64), (4096, 300), (32768, 2200))),
                              ("exfat", "exFAT", ((512, 32), (4096, 32), (131072, 128), (1 << 20, 256)))):
        for i, (cluster, megabytes) in enumerate(sizes):
            table = (None, "mbr", "gpt", None)[i]
            case(f"{kind} {cluster} {table or 'none'}", [(name, FILES)],
                 lambda p, k=kind, c=cluster, m=megabytes, t=table: pc_sticks.make_stick(p, k, FILES, t, m, cluster=c, scatter=scatter))
        case(f"{kind} many", [(name, MANY)], lambda p, k=kind, c=sizes[0][0], m=sizes[0][1]: pc_sticks.make_stick(p, k, MANY, None, m, cluster=c))
    case("two volumes mbr", [("FAT32", SMALL), ("exFAT", FILES)],
         lambda p: pc_sticks.make_sticks(p, [("fat32", SMALL, 64, {"cluster": 512}), ("exfat", FILES, 32, {})], "mbr"))
    case("mac gpt", [("exFAT", SMALL)], lambda p: pc_sticks.make_sticks(p, [("efi", {}, 200, {}), ("exfat", SMALL, 32, {})], "gpt"))

    def backup_gpt(p):
        pc_sticks.make_stick(p, "fat32", SMALL, "gpt", 64, cluster=512)
        patch(p, 512 + 40, b"\x99")  # the first header's checksum is wrong: the one at the stick's end is used
    case("gpt second copy", [("FAT32", SMALL)], backup_gpt)

    def tail(p):
        pc_sticks.make_stick(p, "exfat", {"tail.bin": FILES["red.bin"]}, None, 32, valid={"tail.bin": 100000})
    case("exfat valid length", [("exFAT", {"tail.bin": FILES["red.bin"][:100000] + bytes(256 * KIB - 100000)})], tail)

    for kind, megabytes in (("fat16", 16), ("fat32", 64), ("exfat", 32)):
        for table in (None, "gpt", "mbr"):
            damaged.append((f"{kind} {table or 'none'}", os.path.join(folder, f"small_{kind}_{table}.img"), kind, table, megabytes))

    failures = 0

    def report(ok, name, text):
        nonlocal failures
        failures += 0 if ok else 1
        print(f"{'PASS' if ok else 'FAIL'} {name}: {text}", flush=True)

    workers = max(2, min(8, (os.cpu_count() or 2) // 2))
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        def run_clean(entry):
            name, volumes, build, path = entry
            build(path)
            before = os.stat(path).st_mtime_ns
            result = compare(a.tool, path, volumes)
            assert os.stat(path).st_mtime_ns == before
            if not a.keep:
                os.remove(path)
            return result
        for entry, (ok, text) in zip(clean, pool.map(run_clean, clean)):
            report(ok, entry[0], text)

        list(pool.map(lambda d: pc_sticks.make_stick(d[1], d[2], SMALL, d[3], d[4], cluster=2048 if d[2] == "fat16" else 512,
                                                     scatter=("BIOS/blue.bin",) if d[2] == "exfat" else ()), damaged))
        share = max(1, a.damages // (len(damaged) * 2))
        jobs = []
        for name, path, *_ in damaged:
            jobs.append((f"{name}, fields", ("fields", path, a.fields_every)))
            jobs.append((f"{name}, cut short", ("cut", path, 1, max(50, share // 10))))
            jobs += [(f"{name}, random {seed}", ("random", path, seed, share)) for seed in (1, 2)]
        for (name, _), (code, got) in zip(jobs, pool.map(lambda j: lines(a.tool, *j[1]), jobs)):
            report(code == 0, name, got[-1] if got else "no answer")

    # What is there but cannot be read says so.
    path = os.path.join(folder, "other.img")
    for name, make, want in (
            ("ntfs", lambda: patch(path, 3, b"NTFS    "), "volume\t0\tNTFS\tNTFS cannot be read here; use FAT32 or exFAT"),
            ("ext4", lambda: patch(path, 1024 + 56, b"\x53\xef"), "volume\t0\tLINUX\tLINUX cannot be read here; use FAT32 or exFAT"),
            ("nothing", lambda: None, None),
            ("fat12", lambda: pc_sticks.run("mkfs.fat", "-F", "12", "-s", "32", path), "volume\t0\tFAT12\tFAT12 cannot be read here; use FAT32 or exFAT"),
            ("damaged gpt", lambda: patch(path, 446, struct.pack("<4xB3xII", 0xEE, 1, 0xFFFFFFFF) + bytes(48) + b"\x55\xaa"),
             "volume\t0\tGPT\tthe stick's partition table is damaged; check it on a PC")):
        with open(path, "wb") as f:
            f.truncate(16 * MIB)
        make()
        _, got = lines(a.tool, "dump", path)
        report(got == ([want] if want else []), name, repr(got))
    if not a.keep:
        shutil.rmtree(folder)
    print(f"RESULT: {'FAILED' if failures else 'PASSED'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
