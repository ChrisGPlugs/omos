<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# PC-formatted USB sticks (0.2 design)

**Status: proposed 2026-12-26, nothing built. The open questions are in section 7.** Networking has its own design: [`network.md`](network.md).

The aim: put a BIOS file on an ordinary stick on a PC, plug it into the console and pick it in ADD A BIOS. Today a stick must hold the Xbox's
own FATX format.

**The design in short**

- OMOS reads FAT16, FAT32 and exFAT, next to FATX. **It never writes to a stick.** The new code has no write call at all.
- The file browser stays as it is; a PC stick is one more place in its list.
- A damaged stick gives a message, never a hang or a wrong file.
- It adds about 12 KB to the packed manager, 7 KB with `-Oz`.

**Size of each format** (throwaway code, packed bytes added to the manager, measured 2026-12-26):

| Formats | As built now | With `-Oz` |
|---|---:|---:|
| exFAT only | 9,907 | 5,688 |
| FAT32 only | 10,326 | 5,990 |
| FAT16 only | 10,575 | 6,030 |
| FAT16 + FAT32 | 10,660 | 6,107 |
| FAT32 + exFAT | 11,492 | 6,756 |
| all three | 11,859 | 6,968 |

Most of it is shared: partitions, following clusters, listing. So all three cost about 2 KB more than exFAT alone.

## 1. What is read

| | Read | Not read |
|---|---|---|
| Partitions | none (the whole stick is one volume), MBR (its 4 main entries), GPT | logical partitions, dynamic disks |
| File systems | FATX, FAT16, FAT32, exFAT | FAT12, NTFS, ext4, APFS: the list says which was found, and to use FAT32 or exFAT |
| Sectors | 512 bytes | others: XODK does not take such units |
| Volumes | the first 4 readable on a stick, each its own place | more |

The formats come from Microsoft's published FAT and exFAT specifications and the UEFI specification (GPT). OXOS's exFAT notes are followed as a
design (method credit); no code is taken from its driver.

## 2. How it fits together

```
file browser (src/files)             places, folders, files: as now
  FATX: xodk memory_units            as now
  PC volumes: src/pc_volumes (new)
    partitions                       MBR and GPT to a list of volumes
    fat, exfat                       open, list a folder, read a file
    a sector reader                  a function: first sector, count, buffer
```

- **The sector reader is the only link to the console.** It wraps `memory_units::ReadSectors`; the host tests give it an image file instead. There
  is no sector writer to pass.
- **Which format:** sector 0 is read once. A FATX unit stays with XODK's reader, so memory units behave as before. Otherwise partitions, then each
  volume's own boot sector; the partition's type number is not trusted.
- **Places** are named like the others: `USB1:\BIOS`, shown as "USB STICK  PORT 2  FAT32". Two volumes: "PART 1", "PART 2".
- **When:** a stick is examined when the browser shows its list, not when it is plugged in, so nothing waits at the start.

## 3. Reading rules

- **Everything from the stick is checked before it is used:** sizes against the partition and the partition against the stick, cluster numbers
  against the volume, sums without overflow. A partition that ends past the stick is not opened.
- **Chains end.** A folder or file never follows more clusters than the volume has, so a loop is found and reported as damage.
- **Folders:** at most 4,096 entries and 1 MiB are read; a longer one is shown cut, and says so.
- **Checksums:** exFAT's boot region and each file's entry set must match. A FAT long name whose checksum does not match its file is ignored and the
  short name shown.
- **A file is read whole into memory, by its size.** A chain that ends early is an error, never a shorter file. A bank image is then checked as now:
  its size, then the plan, then the flash is read back and compared with memory.
- **Names:** letters outside the console's font are shown as `?`. A file is opened by its entry, not by its name, so it still opens.
- **exFAT:** files with and without a cluster chain; the "valid length" is respected, so bytes never written read as zero. A dirty flag is
  noted in the log and does not stop reading, as nothing is written.
- **Pulled out while reading:** an error, and the browser goes back to its list. A stick that comes back is a new one.

## 4. Speed

The console's USB is version 1.1: 1 MiB takes at least a second, probably two. Reads go in whole clusters, up to 64 KiB at once. The FAT is read one
sector at a time and the last kept. The browser shows READING meanwhile. Measured in phase C.

## 5. For XODK later

These readers would suit XODK: they need only a function that reads sectors, and XODK has raw sector reads but no PC formats. A pull request would
offer them under XODK's MIT licence, after OMOS has used them on real sticks. That is a separate step with its own yes.

## 6. Tests

**Images are made by the usual Linux tools** (`mkfs.vfat`, `mkfs.exfat`, `sfdisk`, `sgdisk`), not by our own code, so the reader is not checked only
against our own idea of the format. Files are put in without root rights: FAT with mtools (not installed here yet), exFAT by a small writer in the tests,
as there is no such tool for it. The images are small and hold made-up files.

| Level | What |
|---|---|
| Host | each format, cluster sizes from 512 bytes to the largest, no partitions, MBR and GPT; long, short and foreign names; nested folders; files of 0 bytes, one cluster, 256 KiB, 1 MiB, in one piece and scattered |
| Host, damaged | every field of the boot sector, partition table and a folder set to its extremes, chains that loop, end early or leave the volume, images cut short, and 100,000 random changes from fixed seeds: always an answer, never an endless read or a read outside the image |
| xemu, `test_media` | a FAT32 and an exFAT stick in port 2: listed, a BIOS added from each and the flash compared; a FATX unit still works; a stick with nothing readable gives its message; pulled out while reading |

**PROTECTED cases:** the stick's image is byte for byte the same after every case; a damaged stick changes nothing in the flash; FATX memory units
still read as before.

**Hardware checklist** (each chip once with one FAT32 and one exFAT stick; the rest on any one console):

1. Add a GPL image from each stick, VERIFY it and boot it.
2. Sticks of at least four makes and of several sizes, one of 64 GB or more; note make, size, format and whether each is listed.
3. A stick formatted by Windows, and one by a Mac or Linux.
4. Pull a stick out while a 1 MiB file is read: a message, nothing written.
5. An Xbox memory unit and a PC stick together: both are listed and both read.
6. Note the time from A on a 1 MiB file to the plan.

Some sticks may never be listed, as the console's USB driver takes only certain ones. That is found out here, not in xemu.

## 7. Open questions

1. **FAT16 as well?** It adds under 400 bytes beside FAT32 and exFAT, and small old sticks use it. *Recommended: yes.*
2. **PC sticks in the flash tool too?** It uses the same file code, so it comes with it. *Recommended: yes, with its own test.*
3. **Install mtools on this PC** for the FAT tests? It needs `sudo apt install mtools`, which the owner runs. Without it the tests' own writer makes
   the FAT images' files too. *Recommended: yes.*
