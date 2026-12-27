// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Reads the file systems a PC puts on a USB stick: FAT16, FAT32 and exFAT, on a stick without partitions, with an MBR or with a
// GPT (docs/usb_sticks.md). Read only: there is no way to hand it a sector writer. Everything the stick says is checked before
// it is used, so a damaged stick gives an error, never an endless read, a read outside the stick or a shorter file.
// Portable: the host tests give it an image file. Written from Microsoft's published FAT and exFAT specifications and the UEFI
// specification (GPT).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace omos::pc_volumes {

constexpr uint32_t SECTOR = 512;             // the only sector size read, as XODK takes no other units
constexpr size_t MAX_VOLUMES = 4;            // of one stick
constexpr size_t MAX_ENTRIES = 4096;         // of one folder
constexpr uint32_t MAX_FOLDER_BYTES = 1u << 20;
constexpr uint32_t MAX_READ_SECTORS = 128;   // in one call of the reader

// Reads count sectors from sector into buffer; false when the stick does not give them. Called only inside the stick's size.
using Reader = std::function<bool(uint32_t sector, uint32_t count, void *buffer)>;

enum class Format : uint8_t { FAT16, FAT32, EXFAT, NONE };

// A volume of the stick. Sector numbers count from the volume's start.
struct Volume {
    Format format = Format::NONE;
    const char *name = "";      // what to call it: "FAT32", "NTFS"
    std::string problem;        // why it cannot be read; empty when it can
    bool system = false;        // an EFI system partition: a Mac adds one that holds nothing of the owner's
    uint32_t start = 0, sectors = 0;
    uint32_t fat = 0, heap = 0, clusterSectors = 0, clusters = 0;  // the cluster table in use, cluster 2, sizes
    uint32_t rootCluster = 0;                 // FAT32 and exFAT
    uint32_t rootSector = 0, rootSectors = 0; // FAT16's top folder
};

struct Entry {
    std::string name;           // UTF-8
    bool folder = false;
    uint64_t size = 0;
    uint64_t validSize = 0;     // exFAT: bytes from here to size were never written and read as zero
    uint32_t cluster = 0;       // the first
    bool contiguous = false;    // exFAT: consecutive clusters, without a chain
};

// The stick's volumes: those that can be read, or, with none, those that cannot and why. An empty list: nothing a PC uses was
// found. False when the stick could not be read.
[[nodiscard]] bool FindVolumes(const Reader &reader, uint32_t stickSectors, std::vector<Volume> *volumes);

// The entries of the folder at path ("\" the top, "\BIOS\OLD"), in the stick's order. *note says what was left out, or is empty.
[[nodiscard]] bool List(const Reader &reader, const Volume &volume, const std::string &path, std::vector<Entry> *entries, std::string *note,
                        std::string *error);

// The whole file at path, when it holds at most maxBytes. Names match without regard to the case of A-Z.
[[nodiscard]] bool ReadFile(const Reader &reader, const Volume &volume, const std::string &path, uint32_t maxBytes, std::vector<uint8_t> *contents,
                            std::string *error);

}  // namespace omos::pc_volumes
