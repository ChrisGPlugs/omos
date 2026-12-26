// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Installing OMOS from a packed image and its manifest (install.hpp).

#include "install.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>

#include "../settings/settings.hpp"

namespace omos::install {

namespace {

constexpr uint32_t MANAGER_MAGIC = 0x534F4D4F;          // 'OMOS': the manager's header (tools/omos_pack.py)
constexpr uint32_t MANAGER_HEADER_SIZE = 64;
constexpr uint32_t MANAGER_VERSION_OFFSET = 48, MANAGER_VERSION_SIZE = 16;
constexpr uint32_t CHUNK = 0x4000;                       // bytes read from the chip at a time

// Puts the guard's scope back when an install ends, whatever path it ends by.
class ScopeKeeper {
public:
    ScopeKeeper(chip::Chip &chip, chip::WriteScope scope) : chip_(chip), saved_(chip.GetWriteScope())
    {
        chip_.SetWriteScope(scope);
    }
    ~ScopeKeeper()
    {
        chip_.SetWriteScope(saved_);
    }
    ScopeKeeper(const ScopeKeeper &) = delete;
    ScopeKeeper &operator=(const ScopeKeeper &) = delete;

private:
    chip::Chip &chip_;
    chip::WriteScope saved_;  // the scope before the install
};

// Format() is the same as the one in XODK's tests/title_helpers/main.cpp (MIT, 2026 XODK contributors;
// THIRD_PARTY_NOTICES.md).
std::string Format(const char *format, ...) __attribute__((format(printf, 1, 2)));
std::string Format(const char *format, ...)
{
    char text[256];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

// The order regions are written in: the manager first, the boot bank last, so the bank the console powers on from
// stays whole for as long as possible.
std::vector<const OwnedRegion *> WriteOrder(const Manifest &manifest)
{
    std::vector<const OwnedRegion *> order;
    for (const OwnedRegion &region : manifest.owned)
        order.push_back(&region);
    std::stable_sort(order.begin(), order.end(), [](const OwnedRegion *a, const OwnedRegion *b) {
        return (a->name != "boot bank") > (b->name != "boot bank");
    });
    return order;
}

// SHA-256 of flash [address, address + length), read in chunks; read is told the bytes read so far.
chip::Result HashFlash(chip::Chip &chip, uint32_t address, uint32_t length, const HashFunction &hash, Digest *digest,
                       const std::function<void(uint32_t)> &read)
{
    std::vector<uint8_t> bytes(length);
    for (uint32_t done = 0; done < length;) {
        uint32_t n = std::min(CHUNK, length - done);
        if (chip::Result r = chip.Read(address + done, bytes.data() + done, n); r != chip::Result::OK)
            return r;
        done += n;
        read(done);
    }
    *digest = hash(bytes.data(), bytes.size());
    return chip::Result::OK;
}

}  // namespace

const char *ChipKey(chip::Kind kind)
{
    switch (kind) {
    case chip::Kind::XENIUM: return "xenium";
    case chip::Kind::ALADDIN_1MB: return "aladdin1mb";
    }
    return "?";
}

std::string CheckImage(const chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, const Digest *sha256File,
                       const HashFunction &hash)
{
    if (sha256File == nullptr)
        return "no .sha256 file beside the image: it cannot be checked";
    Digest digest = hash(image.data(), image.size());
    if (digest != *sha256File)
        return "the image's SHA-256 does not match its .sha256 file: the image is damaged";
    if (manifest.formatVersion != MANIFEST_FORMAT_VERSION)
        return Format("the manifest's format (%u) is not one this tool reads", static_cast<unsigned>(manifest.formatVersion));
    if (manifest.imageSha256 != digest)
        return "the manifest belongs to another image: its SHA-256 differs";
    if (manifest.chip != ChipKey(chip.Kind()))
        return Format("the image is for a %s chip, but this chip is a %s", manifest.chip.c_str(), ChipKey(chip.Kind()));
    if (manifest.imageSize != image.size() || image.size() != chip.FlashSize())
        return Format("the image is %zu bytes; this chip's flash is %u", image.size(), static_cast<unsigned>(chip.FlashSize()));
    // The owned regions must be exactly the chip's own: the manifest cannot widen what an install writes.
    auto own = chip.OwnedRegions();
    if (manifest.owned.size() != own.size())
        return Format("the manifest lists %zu owned regions; OMOS owns %zu on this chip", manifest.owned.size(), own.size());
    for (const OwnedRegion &region : manifest.owned) {
        bool known = std::any_of(own.begin(), own.end(), [&](const chip::Region &r) {
            return r.offset == region.offset && r.size == region.size;
        });
        if (!known)
            return Format("the manifest's region \"%s\" (%#x, %#x bytes) is not one of OMOS's own", region.name.c_str(), static_cast<unsigned>(region.offset),
                          static_cast<unsigned>(region.size));
        if (hash(image.data() + region.offset, region.size) != region.sha256)
            return Format("region \"%s\" of the image does not match the manifest's SHA-256", region.name.c_str());
        for (const NeverWritten &never : manifest.neverWrite) {
            if (region.offset < never.offset + never.size && never.offset < region.offset + region.size)
                return Format("the manifest's region \"%s\" overlaps \"%s\", which is never written", region.name.c_str(), never.name.c_str());
        }
    }
    for (uint32_t sector : chip.SettingsSlots()) {
        bool listed = std::any_of(manifest.neverWrite.begin(), manifest.neverWrite.end(), [&](const NeverWritten &never) {
            return sector >= never.offset && sector + chip.SettingsSlotSize() <= never.offset + never.size;
        });
        if (!listed)
            return Format("the manifest does not keep the settings sector at %#x out of the install", static_cast<unsigned>(sector));
    }
    return "";
}

chip::Result MakePlan(chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, Plan *plan, const Progress &progress)
{
    *plan = Plan{};
    chip::Geometry geometry;
    if (chip::Result r = chip.QueryChip(&geometry); r != chip::Result::OK)
        return r;
    for (const OwnedRegion &region : manifest.owned)
        plan->regionBytes += region.size;
    std::vector<uint8_t> bytes(CHUNK);
    uint32_t compared = 0;
    for (int i = 0; i < geometry.sectorCount; i++) {
        const chip::Sector &sector = geometry.sectors[static_cast<size_t>(i)];
        const OwnedRegion *region = nullptr;
        for (const OwnedRegion &r : manifest.owned) {
            if (sector.start < r.offset + r.size && r.offset < sector.start + sector.size)
                region = &r;
        }
        if (region == nullptr)
            continue;
        // A sector half in an owned region would erase bytes outside it: the guard refuses that, so say so here.
        if (sector.start < region->offset || sector.start + sector.size > region->offset + region->size)
            return chip::Result::OUT_OF_RANGE;
        SectorPlan entry{sector.start, sector.size, false};
        for (uint32_t done = 0; done < sector.size && !entry.differs;) {
            uint32_t n = std::min(CHUNK, sector.size - done);
            if (chip::Result r = chip.Read(sector.start + done, bytes.data(), n); r != chip::Result::OK)
                return r;
            entry.differs = std::memcmp(bytes.data(), image.data() + sector.start + done, n) != 0;
            done += n;
        }
        compared += sector.size;
        if (progress)
            progress({"COMPARING", region->name.c_str(), 0, 0, compared, plan->regionBytes});
        if (entry.differs)
            plan->changedBytes += sector.size;
        plan->sectors.push_back(entry);
    }
    return chip::Result::OK;
}

Outcome Apply(chip::Chip &chip, const Manifest &manifest, const std::vector<uint8_t> &image, const Plan &plan, const HashFunction &hash,
              const Progress &progress, const Log &log)
{
    Outcome outcome;
    ScopeKeeper scope(chip, chip::WriteScope::INSTALL);
    log(Format("install: %u of %u bytes differ, guard scope %s", static_cast<unsigned>(plan.changedBytes), static_cast<unsigned>(plan.regionBytes),
               chip::WriteScopeName(chip.GetWriteScope())));
    uint32_t written = 0;
    uint32_t sectors = static_cast<uint32_t>(std::count_if(plan.sectors.begin(), plan.sectors.end(), [](const SectorPlan &s) { return s.differs; }));
    for (const OwnedRegion *region : WriteOrder(manifest)) {
        for (const SectorPlan &sector : plan.sectors) {
            if (!sector.differs || sector.start < region->offset || sector.start >= region->offset + region->size)
                continue;
            const uint8_t *data = image.data() + sector.start;
            auto fail = [&](const char *step, chip::Result result) {
                outcome.result = result;
                outcome.failedAddress = sector.start;
                outcome.message = Format("%s failed at sector %#08x (%s): %s", step, static_cast<unsigned>(sector.start), region->name.c_str(),
                                         chip::ResultName(result));
                log("install: " + outcome.message);
                return outcome;
            };
            auto tell = [&](const char *phase, uint32_t inSector) {
                if (progress)
                    progress({phase, region->name.c_str(), outcome.sectorsWritten + 1, sectors, written + inSector, plan.changedBytes});
            };
            tell("ERASING", 0);
            if (chip::Result r = chip.EraseSector(sector.start); r != chip::Result::OK)
                return fail("erasing", r);
            tell("WRITING", 0);
            for (uint32_t done = 0; done < sector.size;) {
                uint32_t n = std::min(CHUNK, sector.size - done);
                if (chip::Result r = chip.Program(sector.start + done, data + done, n); r != chip::Result::OK)
                    return fail("writing", r);
                done += n;
                tell(done < sector.size ? "WRITING" : "CHECKING", done);
            }
            uint32_t difference = 0;
            if (chip::Result r = chip.Verify(sector.start, data, sector.size, &difference); r != chip::Result::OK)
                return fail("checking", r);
            written += sector.size;
            outcome.sectorsWritten++;
            log(Format("sector %#08x (%s, %#x bytes): erased, written, checked", static_cast<unsigned>(sector.start), region->name.c_str(),
                       static_cast<unsigned>(sector.size)));
        }
    }
    uint32_t readBack = 0;
    for (const OwnedRegion &region : manifest.owned) {
        Digest digest{};
        auto read = [&](uint32_t done) {
            if (progress)
                progress({"READING BACK", region.name.c_str(), 0, 0, readBack + done, plan.regionBytes});
        };
        if (chip::Result r = HashFlash(chip, region.offset, region.size, hash, &digest, read); r != chip::Result::OK) {
            outcome.result = r;
            outcome.message = Format("reading %s back failed: %s", region.name.c_str(), chip::ResultName(r));
            log("install: " + outcome.message);
            return outcome;
        }
        if (digest != region.sha256) {
            outcome.result = chip::Result::MISMATCH;
            outcome.failedAddress = region.offset;
            outcome.message = Format("%s reads back different from the image", region.name.c_str());
            log("install: " + outcome.message);
            return outcome;
        }
        log(Format("%s: SHA-256 matches the manifest", region.name.c_str()));
        readBack += region.size;
    }
    log(Format("install: done, %u sectors written", static_cast<unsigned>(outcome.sectorsWritten)));
    return outcome;
}

std::string InstalledVersion(chip::Chip &chip)
{
    uint8_t header[MANAGER_HEADER_SIZE] = {};
    if (chip.Read(chip.ManagerAddress(), header, sizeof(header)) != chip::Result::OK)
        return "";
    uint32_t magic = 0;
    std::memcpy(&magic, header, sizeof(magic));
    if (magic != MANAGER_MAGIC)
        return "";
    std::string version;
    for (uint32_t i = 0; i < MANAGER_VERSION_SIZE && header[MANAGER_VERSION_OFFSET + i] != 0; i++) {
        char c = static_cast<char>(header[MANAGER_VERSION_OFFSET + i]);
        if (c < 0x20 || c > 0x7E)
            return "unknown";
        version += c;
    }
    return version.empty() ? "unknown" : version;
}

int CompareVersions(const std::string &a, const std::string &b)
{
    auto parse = [](const std::string &text, std::array<long, 3> *parts) {
        return std::sscanf(text.c_str(), "%ld.%ld.%ld", &(*parts)[0], &(*parts)[1], &(*parts)[2]) == 3;
    };
    std::array<long, 3> x{}, y{};
    bool goodA = parse(a, &x), goodB = parse(b, &y);
    if (goodA != goodB)
        return goodA ? 1 : -1;
    for (size_t i = 0; i < 3; i++) {
        if (x[i] != y[i])
            return x[i] < y[i] ? -1 : 1;
    }
    return 0;
}

uint16_t StoredSettingsFormat(chip::Chip &chip)
{
    settings::Loaded loaded{};
    if (settings::Load(chip, &loaded) != chip::Result::OK)
        return 0;
    if (loaded.Newer())
        return std::max(loaded.newerA, loaded.newerB);
    uint16_t highest = 0;
    for (uint32_t slot : chip.SettingsSlots()) {
        uint8_t head[settings::ENVELOPE_PAYLOAD + 8] = {};
        if (chip.Read(slot, head, sizeof(head)) != chip::Result::OK)
            continue;
        uint32_t magic = 0;
        std::memcpy(&magic, head, sizeof(magic));
        const uint8_t *record = head;
        if (chip.SettingsEnvelope() && magic == settings::ENVELOPE_MAGIC) {  // the record inside the envelope
            record = head + settings::ENVELOPE_PAYLOAD;
            std::memcpy(&magic, record, sizeof(magic));
        }
        uint16_t version = 0;
        std::memcpy(&version, record + 4, sizeof(version));
        if (magic == settings::MAGIC && version > highest)
            highest = version;
    }
    return highest;
}

bool ForeignSettingsData(chip::Chip &chip)
{
    if (!chip.SettingsEnvelope())
        return false;
    settings::Loaded loaded{};
    if (settings::Load(chip, &loaded) != chip::Result::OK)
        return false;
    return loaded.foreignA || loaded.foreignB;
}

chip::Result ResetSettings(chip::Chip &chip, const Log &log, bool replaceForeign, bool replaceNewer, settings::Banks banks)
{
    ScopeKeeper scope(chip, chip::WriteScope::SETTINGS);
    // The defaults first, as a new copy in the slot without the newest good (or newer OMOS's) one; only then the other slot erased.
    uint32_t written = 0;
    chip::Result r = settings::Save(chip, settings::Defaults(chip, banks), &written, replaceForeign, replaceNewer);
    log(Format("settings: defaults written to slot %#08x: %s", static_cast<unsigned>(written), chip::ResultName(r)));
    if (r != chip::Result::OK)
        return r;
    std::array<uint32_t, 2> slots = chip.SettingsSlots();
    uint32_t other = written == slots[0] ? slots[1] : slots[0];
    settings::Loaded loaded{};
    if (r = settings::Load(chip, &loaded); r != chip::Result::OK)
        return r;
    settings::Contents contents = other == slots[0] ? loaded.contentsA : loaded.contentsB;
    bool foreign = other == slots[0] ? loaded.foreignA : loaded.foreignB;
    if (contents == settings::Contents::ERASED)
        return chip::Result::OK;
    if (foreign && !replaceForeign) {
        log(Format("settings slot %#08x: another firmware's data, left as it is", static_cast<unsigned>(other)));
        return chip::Result::OK;
    }
    r = chip.EraseRange(other, chip.SettingsSlotSize());
    log(Format("settings slot %#08x: erase %s", static_cast<unsigned>(other), chip::ResultName(r)));
    return r;
}

}  // namespace omos::install
