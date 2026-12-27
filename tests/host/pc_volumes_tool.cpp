// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Runs src/pc_volumes on stick images, for check_pc_volumes.py:
//   omos_pc_volumes dump IMAGE [SECTORS]        every volume, folder and file (with its SHA-256), a line each, tabs between
//   omos_pc_volumes fields IMAGE EVERY          every byte and 32-bit field of the sectors that hold no file data, set to its extremes;
//                                               EVERY N: one in N of them
//   omos_pc_volumes random IMAGE SEED COUNT     COUNT random damages, one to four fields each, half of them with checksums made right again
//   omos_pc_volumes cut IMAGE SEED COUNT        the stick ending early at COUNT places
// fields, random and cut print what they did and exit with 1 when a rule was broken: no read outside the stick or longer than allowed, a
// bounded number of reads, and a file only ever at the size its folder says.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <fcntl.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>

#include "../../src/pc_volumes/pc_volumes.hpp"
#include "../../src/settings/settings.hpp"
#include "sha256.hpp"

using namespace omos;

namespace {

constexpr uint32_t MAX_FILE = 1u << 20;
constexpr long MAX_READS = 60000;  // of one walk of a whole stick

uint8_t *image;
uint32_t sectors;
long reads;
std::string broken;
std::set<uint32_t> touched;  // sectors read outside files
bool inFile = false;

bool ReadSectors(uint32_t sector, uint32_t count, void *buffer)
{
    reads++;
    if (count == 0 || count > pc_volumes::MAX_READ_SECTORS || sector >= sectors || count > sectors - sector) {
        broken = "a read of " + std::to_string(count) + " sectors at " + std::to_string(sector);
        return false;
    }
    if (!inFile) {
        for (uint32_t i = 0; i < count; i++)
            touched.insert(sector + i);
    }
    std::memcpy(buffer, image + static_cast<size_t>(sector) * 512, count * 512);
    return true;
}

const pc_volumes::Reader reader = ReadSectors;

std::string Hex(const std::vector<uint8_t> &data)
{
    std::string text;
    static const uint8_t none = 0;
    char pair[3];
    for (uint8_t byte : test::Sha256(data.empty() ? &none : data.data(), data.size())) {
        std::snprintf(pair, sizeof(pair), "%02x", byte);
        text += pair;
    }
    return text;
}

void Walk(const pc_volumes::Volume &volume, size_t number, const std::string &folder, int depth, bool print, int *files)
{
    std::vector<pc_volumes::Entry> entries;
    std::string note, error;
    if (!pc_volumes::List(reader, volume, folder, &entries, &note, &error)) {
        if (error.empty())
            broken = "a failure without a reason";
        if (print)
            std::printf("error\t%zu\t%s\t%s\n", number, folder.c_str(), error.c_str());
        return;
    }
    if (print && !note.empty())
        std::printf("note\t%zu\t%s\t%s\n", number, folder.c_str(), note.c_str());
    for (const pc_volumes::Entry &entry : entries) {
        std::string path = (folder == "\\" ? "" : folder) + "\\" + entry.name;
        if (entry.folder) {
            if (print)
                std::printf("folder\t%zu\t%s\n", number, path.c_str());
            if (depth < (print ? 8 : 2))
                Walk(volume, number, path, depth + 1, print, files);
            continue;
        }
        if (!print && ++*files > 12)  // enough of a damaged stick
            return;
        std::vector<uint8_t> data;
        inFile = true;
        bool ok = pc_volumes::ReadFile(reader, volume, path, MAX_FILE, &data, &error);
        inFile = false;
        // Two entries of one name are damage: the first is the one opened.
        auto first = std::find_if(entries.begin(), entries.end(), [&](const pc_volumes::Entry &e) { return strcasecmp(e.name.c_str(), entry.name.c_str()) == 0; });
        if (ok ? data.size() != first->size : !data.empty() || error.empty())
            broken = "file " + path + ": " + std::to_string(data.size()) + " bytes for " + std::to_string(entry.size);
        if (print)
            std::printf("file\t%zu\t%s\t%llu\t%s\n", number, path.c_str(), static_cast<unsigned long long>(entry.size), ok ? Hex(data).c_str() : error.c_str());
    }
}

bool WalkStick(bool print)
{
    reads = 0;
    broken.clear();
    std::vector<pc_volumes::Volume> volumes;
    if (!pc_volumes::FindVolumes(reader, sectors, &volumes)) {
        if (print)
            std::printf("not read\n");
        return broken.empty();
    }
    for (size_t i = 0; i < volumes.size(); i++) {
        const pc_volumes::Volume &v = volumes[i];
        if (print)
            std::printf("volume\t%zu\t%s\t%s\n", i, v.name, v.problem.c_str());
        int files = 0;
        if (v.format != pc_volumes::Format::NONE)
            Walk(v, i, "\\", 0, print, &files);
        else if (v.problem.empty())
            broken = "an unreadable volume without a reason";
    }
    if (reads > MAX_READS)
        broken = std::to_string(reads) + " reads";
    return broken.empty();
}

void Put32(uint8_t *p, uint32_t value) { std::memcpy(p, &value, 4); }
uint32_t Get32(const uint8_t *p)
{
    uint32_t value;
    std::memcpy(&value, p, 4);
    return value;
}

// Makes the checksums over a changed sector right again, so the damage gets past them: an exFAT boot region, a GPT, entry sets.
void FixSums(uint32_t sector)
{
    for (uint32_t start : {sector, sector >= 11 ? sector - 11 : 0u}) {
        for (uint32_t s = start; s <= sector; s++) {
            uint8_t *b = image + static_cast<size_t>(s) * 512;
            if (std::memcmp(b + 3, "EXFAT   ", 8) != 0 || s + 12 > sectors)
                continue;
            uint32_t sum = 0;
            for (uint32_t i = 0; i < 11 * 512; i++) {
                if (i != 106 && i != 107 && i != 112)
                    sum = (sum >> 1 | sum << 31) + b[i];
            }
            for (uint32_t i = 0; i < 128; i++)
                Put32(b + 11 * 512 + i * 4, sum);
        }
    }
    uint8_t *header = image + 512;
    if (std::memcmp(header, "EFI PART", 8) == 0 && sector >= 1 && sector < 34) {
        uint32_t array = Get32(header + 72), bytes = Get32(header + 80) * Get32(header + 84), length = Get32(header + 12);
        if (array < sectors && bytes <= (sectors - array) * 512ull && bytes < 1u << 20)
            Put32(header + 88, settings::Crc32(image + static_cast<size_t>(array) * 512, bytes));
        Put32(header + 16, 0);
        if (length <= 512)
            Put32(header + 16, settings::Crc32(header, length));
    }
    uint8_t *b = image + static_cast<size_t>(sector) * 512;
    for (uint32_t i = 0; i < 512; i += 32) {
        uint32_t bytes = (b[i + 1] + 1u) * 32;
        if (b[i] != 0x85 || i + bytes > 512)
            continue;
        uint32_t sum = 0;
        for (uint32_t k = 0; k < bytes; k++) {
            if (k != 2 && k != 3)
                sum = ((sum >> 1 | sum << 15) + b[i + k]) & 0xFFFF;
        }
        b[i + 2] = static_cast<uint8_t>(sum);
        b[i + 3] = static_cast<uint8_t>(sum >> 8);
    }
}

// The clean image's sectors, put back after each damage: those near the damage and what FixSums changes.
class Undo {
public:
    void Keep(uint32_t sector)
    {
        for (uint32_t s = sector >= 11 ? sector - 11 : 0; s < std::min(sectors, sector + 12); s++) {
            if (!std::any_of(kept_.begin(), kept_.end(), [&](auto &k) { return k.first == s; }))
                kept_.emplace_back(s, std::vector<uint8_t>(image + s * 512ull, image + s * 512ull + 512));
        }
    }
    ~Undo()
    {
        for (auto &[sector, bytes] : kept_)
            std::memcpy(image + sector * 512ull, bytes.data(), 512);
    }

private:
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> kept_;
};

constexpr uint32_t EXTREMES[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFF7, 0xFFFFFFFE, 0xFFFFFFFF};

int Fail(const std::string &what)
{
    std::printf("BROKEN %s: %s\n", what.c_str(), broken.c_str());
    return 1;
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    std::string verb = argv[1];
    int file = open(argv[2], O_RDONLY);
    struct stat info = {};
    if (file < 0 || fstat(file, &info) != 0)
        return 2;
    sectors = static_cast<uint32_t>(info.st_size / 512);
    image = static_cast<uint8_t *>(mmap(nullptr, static_cast<size_t>(info.st_size), PROT_READ | PROT_WRITE, MAP_PRIVATE, file, 0));
    if (image == MAP_FAILED)
        return 2;
    if (verb == "dump") {
        if (argc > 3)
            sectors = static_cast<uint32_t>(std::atoi(argv[3]));
        return WalkStick(true) ? 0 : Fail("clean");
    }
    if (!WalkStick(false))
        return Fail("clean");
    std::vector<uint32_t> places(touched.begin(), touched.end());
    long done = 0, places_tried = 0;
    if (verb == "fields" && argc == 4) {
        long every = std::max(1L, std::atol(argv[3]));
        // Of long tables and empty folder ends, the sectors that say something.
        std::erase_if(places, [](uint32_t s) { return std::all_of(image + s * 512ull, image + s * 512ull + 512, [](uint8_t b) { return b == 0; }); });
        for (uint32_t sector : places) {
            for (uint32_t offset = 0; offset < 512; offset++) {
                for (uint32_t value : EXTREMES) {
                    bool wide = value > 0xFF;
                    if ((wide && offset % 4 != 0) || places_tried++ % every != 0)
                        continue;
                    Undo undo;
                    undo.Keep(sector);
                    std::memcpy(image + sector * 512ull + offset, &value, wide ? 4 : 1);
                    FixSums(sector);
                    done++;
                    if (!WalkStick(false))
                        return Fail("sector " + std::to_string(sector) + " offset " + std::to_string(offset) + " value " + std::to_string(value));
                }
            }
        }
    } else if (argc == 5) {
        unsigned seed = static_cast<unsigned>(std::atoi(argv[3]));
        std::mt19937 random(seed);
        uint32_t whole = sectors;
        for (long count = std::atol(argv[4]); done < count; done++) {
            if (verb == "cut") {
                uint32_t near = places[random() % places.size()], after = static_cast<uint32_t>(random() % 3);
                sectors = std::min(whole, random() % 2 != 0 ? near + after : static_cast<uint32_t>(random() % whole));
                if (!WalkStick(false))
                    return Fail("cut at " + std::to_string(sectors));
                continue;
            }
            Undo undo;
            for (uint32_t n = 1 + random() % 4; n > 0; n--) {
                uint32_t sector = places[random() % places.size()], offset = random() % 128 * 4;
                undo.Keep(sector);
                uint8_t *at = image + sector * 512ull + offset;
                switch (random() % 4) {
                case 0: at[random() % 4] = static_cast<uint8_t>(random()); break;
                case 1: Put32(at, static_cast<uint32_t>(random())); break;
                case 2: Put32(at, EXTREMES[random() % std::size(EXTREMES)]); break;
                default: Put32(at, Get32(at) + static_cast<uint32_t>(random() % 9) - 4); break;
                }
                if (random() % 2 != 0)
                    FixSums(sector);
            }
            if (!WalkStick(false))
                return Fail("seed " + std::to_string(seed) + " damage " + std::to_string(done));
        }
    } else {
        return 2;
    }
    std::printf("%s: %ld damages, every rule kept\n", verb.c_str(), done);
    return 0;
}
