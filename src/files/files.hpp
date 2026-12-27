// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Where OMOS finds the files it writes (BIOS images for the manager, OMOS images for the flash tool): the hard disk's
// drives, the memory units on the console's ports, and USB sticks formatted by a PC there (src/pc_volumes, read only). A place is
// one string: "" for the list of all of them, "E:\BIOS" on the hard disk, "MU1:\OMOS" on memory unit 1 (the id memory_units
// gives it), "USB2:\BIOS" on stick 2, "USB2P1:\BIOS" on its first volume when it has several. Folders list and files read the
// same way on all.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace omos::files {

struct Item {
    std::string name;    // what the place adds to its own to reach it: "E:", "MU1:", "USB2:", "bios.bin"
    std::string label;   // what the list shows: "HARD DISK E:", "MEMORY UNIT  PORT 2 SLOT A", the file's name
    bool folder = false; // a drive, a unit or a folder: A opens it
    uint64_t size = 0;   // a file's size in bytes
    bool usb = false;    // a memory unit or a USB stick
};

// Maps the hard disk's drives (once). Memory units are found by the USB host the pad module starts (pad.cpp registers
// their driver before its first walk of the hubs).
void Start();

// The items at place, folders first, then by name. False with *error saying why when it cannot be listed. The list of drives and
// units reads a few sectors of each stick the first time it sees it.
[[nodiscard]] bool List(const std::string &place, std::vector<Item> *items, std::string *error);

// The place under place that item leads to, and the place above place ("" above a drive or unit).
[[nodiscard]] std::string Join(const std::string &place, const Item &item);
[[nodiscard]] std::string Parent(const std::string &place);

// What the screen shows for place: "E:\BIOS", "MEMORY UNIT A \OMOS".
[[nodiscard]] std::string Describe(const std::string &place);

// A name as the screen's font and the settings can hold it: ? for each letter that is not ASCII.
[[nodiscard]] std::string Shown(const std::string &name);

// Reads the file at path whole, when it holds at most maxBytes. False with *error saying why otherwise.
[[nodiscard]] bool Read(const std::string &path, uint32_t maxBytes, std::vector<uint8_t> *contents, std::string *error);

}  // namespace omos::files
