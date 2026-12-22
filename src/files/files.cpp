// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The manager's file sources (files.hpp): the hard disk through XODK's storage API and C files, memory units through
// XODK's memory_units API.

#include "files.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <xodk.hpp>

namespace omos::files {

namespace {

namespace storage = xodk::console::storage;
namespace memory_units = xodk::console::memory_units;

constexpr char UNIT_PREFIX[] = "MU";
// The hard disk drives offered: the caches (X:, Y:, Z:) hold nothing of the user's.
constexpr char OFFERED_DRIVES[] = "CEFG";

std::string driveLetters;  // the hard disk drives mapped by Start

// A place on a memory unit: its id and the path on it ("\" at its top). False for a hard disk place.
bool SplitUnitPlace(const std::string &place, uint32_t *unitId, std::string *path)
{
    if (place.rfind(UNIT_PREFIX, 0) != 0)
        return false;
    size_t colon = place.find(':');
    if (colon == std::string::npos)
        return false;
    *unitId = static_cast<uint32_t>(std::strtoul(place.c_str() + 2, nullptr, 10));
    *path = place.substr(colon + 1);
    if (path->empty())
        *path = "\\";
    return true;
}

bool LessByName(const Item &left, const Item &right)
{
    if (left.folder != right.folder)
        return left.folder;
    return std::lexicographical_compare(left.name.begin(), left.name.end(), right.name.begin(), right.name.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) < std::tolower(static_cast<unsigned char>(b));
    });
}

// After a memory unit call failed: what the unit answered or what was wrong with its volume, added to error and logged,
// so a unit that cannot be read says why on the screen.
void AddUnitFailure(const std::string &place, std::string *error)
{
    std::string failure = memory_units::LastFailure();
    uint32_t unitId = 0;
    std::string path;
    if (failure.empty() || !SplitUnitPlace(place, &unitId, &path))
        return;
    std::printf("OMOS: memory unit %lu %s: %s: %s\n", static_cast<unsigned long>(unitId), path.c_str(), error->c_str(), failure.c_str());
    *error += ": " + failure;
}

const memory_units::MemoryUnit *FindUnit(const std::vector<memory_units::MemoryUnit> &units, uint32_t unitId)
{
    for (const memory_units::MemoryUnit &unit : units) {
        if (unit.id == unitId)
            return &unit;
    }
    return nullptr;
}

std::string UnitLabel(const memory_units::MemoryUnit &unit)
{
    char label[48];
    if (unit.slot != 0)
        std::snprintf(label, sizeof(label), "MEMORY UNIT  PORT %d SLOT %c", unit.port, unit.slot);
    else
        std::snprintf(label, sizeof(label), "MEMORY UNIT  PORT %d", unit.port);
    return label;
}

void ListSources(std::vector<Item> *items)
{
    for (char letter : driveLetters) {
        Item item;
        item.name = std::string(1, letter) + ":";
        item.label = "HARD DISK " + item.name;
        item.folder = true;
        items->push_back(item);
    }
    for (const memory_units::MemoryUnit &unit : memory_units::ListMemoryUnits()) {
        Item item;
        item.name = UNIT_PREFIX + std::to_string(unit.id) + ":";
        item.label = UnitLabel(unit);
        item.folder = true;
        items->push_back(item);
    }
}

}  // namespace

void Start()
{
    if (!driveLetters.empty())
        return;
    std::string mapped = storage::MountHardDiskDrives();
    for (char letter : OFFERED_DRIVES) {
        if (letter != 0 && mapped.find(letter) != std::string::npos)
            driveLetters += letter;
    }
    std::printf("OMOS: files: hard disk drives %s\n", driveLetters.empty() ? "none" : driveLetters.c_str());
}

bool List(const std::string &place, std::vector<Item> *items, std::string *error)
{
    items->clear();
    if (place.empty()) {
        ListSources(items);
        return true;
    }
    std::vector<storage::DirectoryEntry> entries;
    uint32_t unitId = 0;
    std::string path;
    storage::ListResult result = SplitUnitPlace(place, &unitId, &path) ? memory_units::ListDirectory(unitId, path.c_str(), &entries)
                                                                        : storage::ListDirectory((place + "\\").c_str(), &entries);
    if (result != storage::ListResult::SUCCESS) {
        *error = storage::DescribeListResult(result);
        AddUnitFailure(place, error);
        return false;
    }
    // A unit laid out by another formatter lists, and says how its layout was found (in error, which a listing that
    // worked shows as a note).
    if (std::string note = memory_units::LastNote(); !note.empty() && SplitUnitPlace(place, &unitId, &path)) {
        std::printf("OMOS: memory unit %lu %s: %s\n", static_cast<unsigned long>(unitId), path.c_str(), note.c_str());
        *error = note;
    }
    for (const storage::DirectoryEntry &entry : entries) {
        Item item;
        item.name = entry.name;
        item.label = entry.name;
        item.folder = entry.isDirectory;
        item.size = entry.size;
        items->push_back(item);
    }
    std::sort(items->begin(), items->end(), LessByName);
    return true;
}

std::string Join(const std::string &place, const Item &item)
{
    return place.empty() ? item.name : place + "\\" + item.name;
}

std::string Parent(const std::string &place)
{
    size_t separator = place.rfind('\\');
    return separator == std::string::npos ? std::string() : place.substr(0, separator);
}

std::string Describe(const std::string &place)
{
    if (place.empty())
        return "DRIVES AND MEMORY UNITS";
    uint32_t unitId = 0;
    std::string path;
    if (!SplitUnitPlace(place, &unitId, &path))
        return place.size() == 2 ? place + "\\" : place;
    std::vector<memory_units::MemoryUnit> units = memory_units::ListMemoryUnits();
    const memory_units::MemoryUnit *unit = FindUnit(units, unitId);
    if (unit == nullptr)
        return "MEMORY UNIT (UNPLUGGED) " + path;
    char name[32];
    if (unit->slot != 0)
        std::snprintf(name, sizeof(name), "MEMORY UNIT %d%c ", unit->port, unit->slot);
    else
        std::snprintf(name, sizeof(name), "MEMORY UNIT PORT %d ", unit->port);
    return name + path;
}

bool Read(const std::string &path, uint32_t maxBytes, std::vector<uint8_t> *contents, std::string *error)
{
    contents->clear();
    uint32_t unitId = 0;
    std::string unitPath;
    if (SplitUnitPlace(path, &unitId, &unitPath)) {
        memory_units::ReadFileResult result = memory_units::ReadFile(unitId, unitPath.c_str(), maxBytes, contents);
        if (result != memory_units::ReadFileResult::SUCCESS) {
            *error = memory_units::DescribeReadFileResult(result);
            AddUnitFailure(path, error);
            return false;
        }
        return true;
    }
    FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        *error = "the file does not open";
        return false;
    }
    contents->resize(static_cast<size_t>(maxBytes) + 1);
    size_t read = std::fread(contents->data(), 1, contents->size(), file);
    bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed || read > maxBytes) {
        *error = failed ? "the file could not be read" : "the file is too large";
        contents->clear();
        return false;
    }
    contents->resize(read);
    return true;
}

}  // namespace omos::files
