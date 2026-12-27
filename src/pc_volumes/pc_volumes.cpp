// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// FAT16, FAT32 and exFAT, read only (pc_volumes.hpp).

#include "pc_volumes.hpp"

#include <algorithm>
#include <cstring>

#include "../settings/settings.hpp"

namespace omos::pc_volumes {

namespace {

constexpr uint32_t ENTRY = 32;  // a folder entry's bytes, in all three formats
constexpr uint32_t FAT_ENTRY_MASK = 0x0FFFFFFF;
constexpr uint8_t FAT_LONG_NAME = 0x0F, FAT_VOLUME_LABEL = 0x08, FAT_FOLDER = 0x10, FAT_DELETED = 0xE5;
constexpr uint8_t EXFAT_FILE = 0x85, EXFAT_STREAM = 0xC0, EXFAT_NAME = 0xC1;
constexpr uint8_t MBR_EXTENDED = 0x05, MBR_EXTENDED_LBA = 0x0F, MBR_GPT = 0xEE, MBR_EFI_SYSTEM = 0xEF;
constexpr uint32_t GPT_ENTRY_BYTES_MAX = 512, GPT_ENTRIES_MAX = 256;
constexpr uint8_t GPT_EFI_SYSTEM[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11, 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};

constexpr char NOT_READ[] = "the stick could not be read";
constexpr char DAMAGED[] = "the stick's file system is damaged; check it on a PC";

uint32_t Get16(const uint8_t *p) { return static_cast<uint32_t>(p[0] | p[1] << 8); }
uint32_t Get32(const uint8_t *p) { return Get16(p) | Get16(p + 2) << 16; }
uint64_t Get64(const uint8_t *p) { return Get32(p) | static_cast<uint64_t>(Get32(p + 4)) << 32; }

// A part of the stick, from sector start on: refuses what lies outside it.
class Part {
public:
    Part(const Reader &reader, uint32_t start, uint32_t sectors) : reader_(reader), start_(start), sectors_(sectors) {}

    [[nodiscard]] bool Read(uint32_t sector, uint32_t count, uint8_t *buffer) const
    {
        if (sector > sectors_ || count > sectors_ - sector)
            return false;
        while (count > 0) {
            uint32_t now = std::min(count, MAX_READ_SECTORS);
            if (!reader_(start_ + sector, now, buffer))
                return false;
            sector += now;
            count -= now;
            buffer += now * SECTOR;
        }
        return true;
    }

private:
    const Reader &reader_;
    uint32_t start_, sectors_;
};

// --- Opening a volume

// A FAT16 or FAT32 boot sector. False when b is none; true with a problem when it is one that cannot be used.
bool ParseFat(const uint8_t *b, uint32_t available, Volume *volume)
{
    uint32_t perCluster = b[13], reserved = Get16(b + 14), tables = b[16], rootEntries = Get16(b + 17);
    uint32_t total = Get16(b + 19) != 0 ? Get16(b + 19) : Get32(b + 32);
    bool narrow = Get16(b + 22) != 0;  // the 16-bit table length, 0 on FAT32
    uint32_t tableSectors = narrow ? Get16(b + 22) : Get32(b + 36);
    bool jump = b[0] == 0xE9 || (b[0] == 0xEB && b[2] == 0x90);
    bool sectorSize = Get16(b + 11) == 512 || Get16(b + 11) == 1024 || Get16(b + 11) == 2048 || Get16(b + 11) == 4096;
    if (Get16(b + 510) != 0xAA55 || !jump || !sectorSize || perCluster == 0 || (perCluster & (perCluster - 1)) != 0 || reserved == 0 || tables == 0 ||
        tables > 4 || tableSectors == 0)
        return false;
    volume->name = "FAT";
    if (Get16(b + 11) != SECTOR) {
        volume->problem = "its sectors are not 512 bytes";
        return true;
    }
    volume->problem = DAMAGED;
    uint32_t rootSectors = (rootEntries * ENTRY + SECTOR - 1) / SECTOR;
    uint64_t heap = reserved + static_cast<uint64_t>(tables) * tableSectors + rootSectors;
    if (total > available || heap >= total)
        return true;
    uint32_t clusters = (total - static_cast<uint32_t>(heap)) / perCluster;
    bool wide = !narrow && rootEntries == 0;
    if (!wide && clusters < 4085) {
        volume->name = "FAT12";
        volume->problem = "FAT12 cannot be read here; use FAT32 or exFAT";
        return true;
    }
    volume->name = wide ? "FAT32" : "FAT16";
    if (clusters == 0 || clusters >= (wide ? 0x0FFFFFF5u : 65525u) || static_cast<uint64_t>(tableSectors) * SECTOR < (clusters + 2ull) * (wide ? 4 : 2))
        return true;
    uint32_t active = 0;
    if (wide) {
        volume->rootCluster = Get32(b + 44) & FAT_ENTRY_MASK;
        if ((Get16(b + 40) & 0x80) != 0)  // one table is in use, the others are not kept
            active = Get16(b + 40) & 0x0F;
        if (Get16(b + 42) != 0 || active >= tables || volume->rootCluster < 2 || volume->rootCluster - 2 >= clusters)
            return true;
    }
    volume->fat = reserved + active * tableSectors;
    volume->rootSectors = rootSectors;
    volume->rootSector = static_cast<uint32_t>(heap) - rootSectors;
    volume->heap = static_cast<uint32_t>(heap);
    volume->clusterSectors = perCluster;
    volume->clusters = clusters;
    volume->sectors = total;
    volume->format = wide ? Format::FAT32 : Format::FAT16;
    volume->problem.clear();
    return true;
}

// The exFAT volume whose boot sector is b. False when the stick could not be read.
bool OpenExfat(const Part &part, const uint8_t *b, uint32_t available, Volume *volume)
{
    volume->name = "exFAT";
    volume->problem = DAMAGED;
    if (b[108] != 9) {
        volume->problem = "its sectors are not 512 bytes";
        return true;
    }
    std::vector<uint8_t> region(12 * SECTOR);
    if (available < 24)
        return true;
    if (!part.Read(0, 12, region.data()))
        return false;
    uint32_t sum = 0;
    for (uint32_t i = 0; i < 11 * SECTOR; i++) {
        if (i != 106 && i != 107 && i != 112)  // the volume's flags and its percentage in use change without the checksum
            sum = (sum >> 1 | sum << 31) + region[i];
    }
    for (uint32_t i = 11 * SECTOR; i < 12 * SECTOR; i += 4) {
        if (Get32(&region[i]) != sum)
            return true;
    }
    uint64_t length = Get64(b + 72);
    uint32_t fat = Get32(b + 80), fatSectors = Get32(b + 84), heap = Get32(b + 88), clusters = Get32(b + 92), root = Get32(b + 96);
    uint32_t tables = b[110], active = tables == 2 ? b[106] & 1u : 0;
    if (b[105] != 1 || b[109] > 16 || tables < 1 || tables > 2 || length > available || fat < 24 || heap >= length ||
        fat + static_cast<uint64_t>(tables) * fatSectors > heap || clusters == 0 || clusters > 0xFFFFFFF5 ||
        static_cast<uint64_t>(fatSectors) * SECTOR < (clusters + 2ull) * 4 || (static_cast<uint64_t>(clusters) << b[109]) > length - heap || root < 2 ||
        root - 2 >= clusters)
        return true;
    volume->fat = fat + active * fatSectors;
    volume->heap = heap;
    volume->clusterSectors = 1u << b[109];
    volume->clusters = clusters;
    volume->rootCluster = root;
    volume->sectors = static_cast<uint32_t>(length);
    volume->format = Format::EXFAT;
    volume->problem.clear();
    return true;
}

// What begins at sector start, sectors long at most: *found false when it is nothing known. False when the stick could not be read.
bool OpenVolume(const Reader &reader, uint32_t start, uint32_t sectors, Volume *volume, bool *found)
{
    *volume = {};
    volume->start = start;
    volume->sectors = sectors;
    *found = true;
    Part part(reader, start, sectors);
    uint8_t b[3 * SECTOR] = {};
    if (!part.Read(0, std::min(sectors, 3u), b))
        return false;
    if (std::memcmp(b + 3, "EXFAT   ", 8) == 0 && Get16(b + 510) == 0xAA55)
        return OpenExfat(part, b, sectors, volume);
    if (std::memcmp(b + 3, "NTFS    ", 8) == 0)
        volume->name = "NTFS";
    else if (ParseFat(b, sectors, volume))
        return true;
    else if (Get16(b + 2 * SECTOR + 56) == 0xEF53)
        volume->name = "LINUX";
    else if (std::memcmp(b + 32, "NXSB", 4) == 0)
        volume->name = "APFS";
    else if (std::memcmp(b + 2 * SECTOR, "H+", 2) == 0 || std::memcmp(b + 2 * SECTOR, "HX", 2) == 0)
        volume->name = "MAC OS";
    else
        *found = false;
    if (*found)
        volume->problem = std::string(volume->name) + " cannot be read here; use FAT32 or exFAT";
    return true;
}

// --- Partitions

struct Range {
    uint32_t start, sectors;
    bool system;
};

// The GPT whose header is in headerSector. False when it is not whole.
bool ReadGpt(const Part &stick, uint32_t headerSector, uint32_t stickSectors, std::vector<Range> *ranges)
{
    uint8_t header[SECTOR];
    if (!stick.Read(headerSector, 1, header) || std::memcmp(header, "EFI PART", 8) != 0)
        return false;
    uint32_t headerBytes = Get32(header + 12), headerSum = Get32(header + 16), count = Get32(header + 80), size = Get32(header + 84);
    uint64_t arraySector = Get64(header + 72);
    if (headerBytes < 92 || headerBytes > SECTOR || Get64(header + 24) != headerSector || count == 0 || count > GPT_ENTRIES_MAX || size < 128 ||
        size > GPT_ENTRY_BYTES_MAX || size % 8 != 0 || arraySector >= stickSectors)
        return false;
    std::memset(header + 16, 0, 4);
    if (settings::Crc32(header, headerBytes) != headerSum)
        return false;
    std::vector<uint8_t> array((count * size + SECTOR - 1) / SECTOR * SECTOR);
    if (!stick.Read(static_cast<uint32_t>(arraySector), static_cast<uint32_t>(array.size() / SECTOR), array.data()) ||
        settings::Crc32(array.data(), count * size) != Get32(header + 88))
        return false;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = &array[i * size];
        uint64_t first = Get64(e + 32), last = Get64(e + 40);
        bool used = std::any_of(e, e + 16, [](uint8_t byte) { return byte != 0; });
        if (used && first > 0 && first <= last && last < stickSectors)
            ranges->push_back({static_cast<uint32_t>(first), static_cast<uint32_t>(last - first + 1), std::memcmp(e, GPT_EFI_SYSTEM, 16) == 0});
    }
    return true;
}

// The partitions sector 0 (b) leads to. False with a partition table that is there but damaged.
bool ReadPartitions(const Part &stick, const uint8_t *b, uint32_t stickSectors, std::vector<Range> *ranges)
{
    if (Get16(b + 510) != 0xAA55)
        return true;
    for (int i = 0; i < 4; i++) {
        const uint8_t *e = b + 446 + 16 * i;
        uint32_t start = Get32(e + 8), sectors = Get32(e + 12);
        if (e[4] == MBR_GPT)
            return ReadGpt(stick, 1, stickSectors, ranges) || ReadGpt(stick, stickSectors - 1, stickSectors, ranges);
        if (e[4] != 0 && e[4] != MBR_EXTENDED && e[4] != MBR_EXTENDED_LBA && start > 0 && start < stickSectors && sectors > 0 &&
            sectors <= stickSectors - start)
            ranges->push_back({start, sectors, e[4] == MBR_EFI_SYSTEM});
    }
    return true;
}

// --- Clusters

// Follows a file's or folder's clusters, one after another.
class Chain {
public:
    enum class Step : uint8_t { OK, END, DAMAGED, NOT_READ };

    Chain(const Part &part, const Volume &volume, uint32_t first, bool contiguous) : part_(part), volume_(volume), next_(first), contiguous_(contiguous) {}

    // The next cluster's first sector. A cluster met twice is damage: the chain would never end.
    Step Next(uint32_t *sector)
    {
        if (ended_)
            return Step::END;
        if (next_ < 2 || next_ - 2 >= volume_.clusters)
            return Step::DAMAGED;
        if (!contiguous_ && std::find(seen_.begin(), seen_.end(), next_) != seen_.end())
            return Step::DAMAGED;
        uint32_t cluster = next_;
        *sector = volume_.heap + (cluster - 2) * volume_.clusterSectors;
        if (contiguous_) {
            next_++;
            return Step::OK;
        }
        seen_.push_back(cluster);
        uint32_t width = volume_.format == Format::FAT16 ? 2 : 4;
        uint32_t tableSector = volume_.fat + cluster / (SECTOR / width);
        if (tableSector != cached_) {
            cached_ = 0;
            if (!part_.Read(tableSector, 1, table_))
                return Step::NOT_READ;
            cached_ = tableSector;
        }
        const uint8_t *e = table_ + cluster % (SECTOR / width) * width;
        if (volume_.format == Format::FAT16) {
            next_ = Get16(e);
            ended_ = next_ >= 0xFFF8;
        } else if (volume_.format == Format::FAT32) {
            next_ = Get32(e) & FAT_ENTRY_MASK;
            ended_ = next_ >= 0x0FFFFFF8;
        } else {
            next_ = Get32(e);
            ended_ = next_ == 0xFFFFFFFF;
        }
        return Step::OK;
    }

private:
    const Part &part_;
    const Volume &volume_;
    uint32_t next_;
    bool contiguous_, ended_ = false;
    std::vector<uint32_t> seen_;
    uint32_t cached_ = 0;  // the table sector in table_; 0 is never one
    uint8_t table_[SECTOR];
};

const char *Reason(Chain::Step step) { return step == Chain::Step::NOT_READ ? NOT_READ : DAMAGED; }

// --- Names

void AddUtf8(std::string *text, uint32_t c)
{
    if (c < 0x80) {
        *text += static_cast<char>(c);
        return;
    }
    int more = c < 0x800 ? 1 : c < 0x10000 ? 2 : 3;
    constexpr uint8_t LEAD[] = {0, 0xC0, 0xE0, 0xF0};
    *text += static_cast<char>(LEAD[more] | c >> (6 * more));
    while (more-- > 0)
        *text += static_cast<char>(0x80 | (c >> (6 * more) & 0x3F));
}

std::string Utf8(const std::vector<uint16_t> &units)
{
    std::string text;
    for (size_t i = 0; i < units.size(); i++) {
        uint32_t c = units[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size() && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (units[++i] - 0xDC00u);
        AddUtf8(&text, c);
    }
    return text;
}

// A name that would break a path, or that no system writes.
bool IsNameUsable(const std::string &name)
{
    return !name.empty() && name != "." && name != ".." &&
           std::none_of(name.begin(), name.end(), [](char c) { return static_cast<uint8_t>(c) < 0x20 || std::strchr("\\/:", c) != nullptr; });
}

// --- Folders

// A folder's entries as they come, in either format.
class Folder {
public:
    Folder(bool exfat, std::vector<Entry> *entries) : exfat_(exfat), entries_(entries) {}

    // Takes the next bytes (a multiple of ENTRY). False at the folder's end.
    bool Take(const uint8_t *bytes, uint32_t length)
    {
        for (uint32_t i = 0; i < length; i += ENTRY) {
            if (bytes[i] == 0)
                return false;
            if (entries_->size() >= MAX_ENTRIES) {
                full = true;
                return false;
            }
            if (exfat_)
                TakeExfat(bytes + i);
            else
                TakeFat(bytes + i);
        }
        return true;
    }

    bool full = false;     // more entries than MAX_ENTRIES
    uint32_t skipped = 0;  // damaged entries

private:
    void Add(Entry entry)
    {
        if (IsNameUsable(entry.name))
            entries_->push_back(std::move(entry));
        else
            skipped++;
    }

    void TakeFat(const uint8_t *e)
    {
        if (e[0] == FAT_DELETED) {
            long_.clear();
            return;
        }
        if ((e[11] & 0x3F) == FAT_LONG_NAME) {
            TakeLongName(e);
            return;
        }
        uint8_t sum = 0;
        for (int i = 0; i < 11; i++)
            sum = static_cast<uint8_t>((sum >> 1 | sum << 7) + e[i]);
        bool longFits = !long_.empty() && longNext_ == 0 && sum == longSum_;
        std::vector<uint16_t> units = std::move(long_);
        long_.clear();
        if ((e[11] & FAT_VOLUME_LABEL) != 0 || e[0] == '.')  // the label, "." and ".."
            return;
        Entry entry;
        entry.name = longFits ? Utf8(units) : ShortName(e);
        entry.folder = (e[11] & FAT_FOLDER) != 0;
        entry.size = entry.validSize = entry.folder ? 0 : Get32(e + 28);
        entry.cluster = Get16(e + 26) | Get16(e + 20) << 16;
        Add(std::move(entry));
    }

    // One of a long name's parts, which stand before their file, the last part first.
    void TakeLongName(const uint8_t *e)
    {
        uint8_t number = e[0] & 0x3F;
        if ((e[0] & 0x40) != 0) {
            long_.clear();
            longSum_ = e[13];
        } else if (number != longNext_ || e[13] != longSum_) {
            long_.clear();
            longNext_ = 0xFF;
            return;
        }
        if (number == 0 || number > 20) {
            long_.clear();
            longNext_ = 0xFF;
            return;
        }
        longNext_ = static_cast<uint8_t>(number - 1);
        std::vector<uint16_t> part;
        constexpr uint8_t PLACES[] = {1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30};
        for (uint8_t at : PLACES) {
            uint16_t c = static_cast<uint16_t>(Get16(e + at));
            if (c == 0)
                break;
            part.push_back(c);
        }
        long_.insert(long_.begin(), part.begin(), part.end());
    }

    static std::string ShortName(const uint8_t *e)
    {
        std::string name;
        for (int i = 0; i < 11; i++) {
            if (i == 8 && e[8] != ' ')
                name += '.';
            uint8_t c = i == 0 && e[0] == 0x05 ? 0xE5 : e[i];  // 0x05 stands for a first letter of 0xE5
            if (c == ' ')
                continue;
            bool lower = (e[12] & (i < 8 ? 0x08 : 0x10)) != 0 && c >= 'A' && c <= 'Z';
            AddUtf8(&name, lower ? c + 32u : c);  // letters past ASCII depend on the PC's code page: shown as Latin-1
        }
        return name;
    }

    // An exFAT entry set: the file, its stream and its name's parts, all under one checksum.
    void TakeExfat(const uint8_t *e)
    {
        if (e[0] == EXFAT_FILE) {
            if (setLeft_ > 0)
                skipped++;  // the set before it ended early
            set_.assign(e, e + ENTRY);
            setLeft_ = e[1];
            if (setLeft_ < 2 || setLeft_ > 18) {
                skipped++;
                setLeft_ = 0;
            }
            return;
        }
        if (setLeft_ == 0)
            return;  // the volume's own entries, deleted ones, leftovers
        if ((e[0] & 0xC0) != 0xC0) {
            skipped++;
            setLeft_ = 0;
            return;
        }
        set_.insert(set_.end(), e, e + ENTRY);
        if (--setLeft_ == 0)
            AddSet();
    }

    void AddSet()
    {
        uint32_t sum = 0;
        for (uint32_t i = 0; i < set_.size(); i++) {
            if (i != 2 && i != 3)
                sum = ((sum >> 1 | sum << 15) + set_[i]) & 0xFFFF;
        }
        const uint8_t *stream = &set_[ENTRY];
        uint32_t length = stream[3], parts = (length + 14) / 15;
        if (sum != Get16(&set_[2]) || stream[0] != EXFAT_STREAM || length == 0 || set_.size() < (2 + parts) * ENTRY) {
            skipped++;
            return;
        }
        std::vector<uint16_t> units;
        for (uint32_t i = 0; i < length; i++) {
            const uint8_t *part = &set_[(2 + i / 15) * ENTRY];
            if (part[0] != EXFAT_NAME) {
                skipped++;
                return;
            }
            units.push_back(static_cast<uint16_t>(Get16(part + 2 + i % 15 * 2)));
        }
        Entry entry;
        entry.name = Utf8(units);
        entry.folder = (Get16(&set_[4]) & FAT_FOLDER) != 0;
        entry.size = Get64(stream + 24);
        entry.validSize = Get64(stream + 8);
        entry.cluster = Get32(stream + 20);
        entry.contiguous = (stream[1] & 2) != 0;
        if (entry.validSize > entry.size) {
            skipped++;
            return;
        }
        Add(std::move(entry));
    }

    bool exfat_;
    std::vector<Entry> *entries_;
    std::vector<uint16_t> long_;  // FAT: the long name's parts so far
    uint8_t longNext_ = 0xFF, longSum_ = 0;  // the part expected next; its short name's checksum
    std::vector<uint8_t> set_;    // exFAT: the entry set so far
    uint32_t setLeft_ = 0;
};

// The entries of folder, or of the top folder when it is null.
bool ListFolder(const Part &part, const Volume &volume, const Entry *folder, std::vector<Entry> *entries, std::string *note, std::string *error)
{
    entries->clear();
    Folder reader(volume.format == Format::EXFAT, entries);
    std::vector<uint8_t> buffer(MAX_READ_SECTORS * SECTOR);
    uint32_t left = MAX_FOLDER_BYTES / SECTOR;
    bool contiguous = folder != nullptr && folder->contiguous;
    if (contiguous)  // without a chain, only its size says where it ends
        left = static_cast<uint32_t>(std::min<uint64_t>(left, folder->size / SECTOR));
    // Reads sectors on to the folder's end: false with *error, or with *error empty at the end.
    auto take = [&](uint32_t sector, uint32_t sectors) {
        while (sectors > 0 && left > 0) {
            uint32_t now = std::min({sectors, left, 32u});
            if (!part.Read(sector, now, buffer.data())) {
                *error = NOT_READ;
                return false;
            }
            if (!reader.Take(buffer.data(), now * SECTOR))
                return false;
            sector += now;
            sectors -= now;
            left -= now;
        }
        return left > 0;
    };
    error->clear();
    if (folder == nullptr && volume.format == Format::FAT16) {
        (void)take(volume.rootSector, volume.rootSectors);
    } else {
        Chain chain(part, volume, folder != nullptr ? folder->cluster : volume.rootCluster, contiguous);
        for (uint32_t sector = 0; left > 0;) {
            Chain::Step step = chain.Next(&sector);
            if (step == Chain::Step::END)
                break;
            if (step != Chain::Step::OK) {
                *error = Reason(step);
                return false;
            }
            if (!take(sector, volume.clusterSectors))
                break;
        }
    }
    if (!error->empty())
        return false;
    note->clear();
    if (reader.full || (left == 0 && !contiguous))
        *note = "this folder is too long: only its first " + std::to_string(entries->size()) + " entries are shown";
    else if (reader.skipped > 0)
        *note = std::to_string(reader.skipped) + (reader.skipped == 1 ? " damaged entry is not shown" : " damaged entries are not shown");
    return true;
}

bool SameName(const std::string &a, const std::string &b)
{
    auto upper = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; };
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](char x, char y) { return upper(x) == upper(y); });
}

// The entry at path; *top when path is the top folder.
bool Find(const Part &part, const Volume &volume, const std::string &path, Entry *entry, bool *top, std::string *error)
{
    *top = true;
    std::vector<Entry> entries;
    std::string note;
    for (size_t at = 0; at < path.size();) {
        size_t end = std::min(path.find('\\', at), path.size());
        std::string name = path.substr(at, end - at);
        at = end + 1;
        if (name.empty())
            continue;
        if (!*top && !entry->folder) {
            *error = "no such folder";
            return false;
        }
        if (!ListFolder(part, volume, *top ? nullptr : entry, &entries, &note, error))
            return false;
        auto found = std::find_if(entries.begin(), entries.end(), [&](const Entry &e) { return SameName(e.name, name); });
        if (found == entries.end()) {
            *error = "no such file or folder";
            return false;
        }
        *entry = *found;
        *top = false;
    }
    return true;
}

bool Readable(const Volume &volume, std::string *error)
{
    *error = volume.problem;
    return volume.format != Format::NONE;
}

}  // namespace

bool FindVolumes(const Reader &reader, uint32_t stickSectors, std::vector<Volume> *volumes)
{
    volumes->clear();
    if (stickSectors == 0)
        return true;
    Volume volume;
    bool found = false;
    if (!OpenVolume(reader, 0, stickSectors, &volume, &found))
        return false;
    if (found) {  // no partitions: the whole stick is one volume
        volumes->push_back(volume);
        return true;
    }
    Part stick(reader, 0, stickSectors);
    uint8_t b[SECTOR];
    if (!stick.Read(0, 1, b))
        return false;
    std::vector<Range> ranges;
    if (!ReadPartitions(stick, b, stickSectors, &ranges)) {
        volume.name = "GPT";
        volume.problem = "the stick's partition table is damaged; check it on a PC";
        volumes->push_back(volume);
        return true;
    }
    for (const Range &range : ranges) {
        if (!OpenVolume(reader, range.start, range.sectors, &volume, &found))
            return false;
        volume.system = range.system;
        if (found)
            volumes->push_back(volume);
    }
    // Only what is of use: no system partition or unreadable one beside a volume that can be read.
    auto good = [](const Volume &v) { return v.format != Format::NONE && !v.system; };
    if (std::any_of(volumes->begin(), volumes->end(), good))
        std::erase_if(*volumes, [&](const Volume &v) { return !good(v); });
    if (volumes->size() > MAX_VOLUMES)
        volumes->resize(MAX_VOLUMES);
    return true;
}

bool List(const Reader &reader, const Volume &volume, const std::string &path, std::vector<Entry> *entries, std::string *note, std::string *error)
{
    entries->clear();
    note->clear();
    Part part(reader, volume.start, volume.sectors);
    Entry folder;
    bool top = true;
    if (!Readable(volume, error) || !Find(part, volume, path, &folder, &top, error))
        return false;
    if (!top && !folder.folder) {
        *error = "this is not a folder";
        return false;
    }
    if (ListFolder(part, volume, top ? nullptr : &folder, entries, note, error))
        return true;
    entries->clear();
    return false;
}

bool ReadFile(const Reader &reader, const Volume &volume, const std::string &path, uint32_t maxBytes, std::vector<uint8_t> *contents, std::string *error)
{
    contents->clear();
    Part part(reader, volume.start, volume.sectors);
    Entry file;
    bool top = true;
    if (!Readable(volume, error) || !Find(part, volume, path, &file, &top, error))
        return false;
    if (top || file.folder) {
        *error = "this is a folder";
        return false;
    }
    if (file.size > maxBytes) {
        *error = "the file is too large";
        return false;
    }
    uint32_t size = static_cast<uint32_t>(file.size);
    // Consecutive clusters are read together. The buffer holds whole sectors until the end.
    std::vector<uint8_t> bytes((size + SECTOR - 1) / SECTOR * SECTOR);
    uint32_t sectors = static_cast<uint32_t>(bytes.size() / SECTOR), done = 0, runStart = 0, runSectors = 0;
    Chain chain(part, volume, file.cluster, file.contiguous);
    auto flush = [&] {
        bool ok = runSectors == 0 || part.Read(runStart, runSectors, &bytes[(done - runSectors) * SECTOR]);
        runSectors = 0;
        return ok;
    };
    while (done < sectors) {
        uint32_t sector = 0;
        Chain::Step step = chain.Next(&sector);
        if (step != Chain::Step::OK) {
            *error = Reason(step);
            return false;
        }
        if (runSectors > 0 && sector != runStart + runSectors && !flush()) {
            *error = NOT_READ;
            return false;
        }
        if (runSectors == 0)
            runStart = sector;
        uint32_t now = std::min(volume.clusterSectors, sectors - done);
        runSectors += now;
        done += now;
    }
    if (!flush()) {
        *error = NOT_READ;
        return false;
    }
    bytes.resize(size);
    if (file.validSize < size)
        std::fill(bytes.begin() + static_cast<long>(file.validSize), bytes.end(), uint8_t{0});
    *contents = std::move(bytes);
    return true;
}

}  // namespace omos::pc_volumes
