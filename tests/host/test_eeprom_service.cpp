// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host tests of the EEPROM operations (src/eeprom/service): reading, backups, edits and restores, against a fake chip
// that saves the way the kernel does (described in docs/libraries_plan.md §1: an indexed save rewrites the user section
// from the kernel's copy with the checksum resealed; every save writes only the 16-bit words that changed, into the chip
// and the kernel's copy) and a fake folder, both of which can be made to fail. Every image is synthetic (MakeImage).

#include <cstring>
#include <map>
#include <set>
#include <string>

#include "../../src/eeprom/eeprom.hpp"
#include "../../src/eeprom/service.hpp"
#include "sha256.hpp"
#include "test.hpp"

using namespace omos;
using eeprom::Field;
using eeprom::Image;
using eeprom::Section;
using secure::Result;

namespace {

void Put32(Image *image, size_t offset, uint32_t value)
{
    for (int i = 0; i < 4; i++)
        (*image)[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

// The same made-up console as test_eeprom.cpp's, with another serial.
Image MakeImage()
{
    Image image{};
    for (size_t i = 0; i < 0x30; i++)
        image[i] = static_cast<uint8_t>(0x3C ^ (i * 5));
    std::memcpy(image.data() + 0x34, "987654321098", 12);
    for (size_t i = 0; i < 16; i++)
        image[0x48 + i] = static_cast<uint8_t>(0x11 + i * 7);
    Put32(&image, 0x58, static_cast<uint32_t>(eeprom::VideoStandard::PAL_I));
    Put32(&image, 0x64, 0);
    std::memcpy(image.data() + 0x68, "GMT", 3);
    std::memcpy(image.data() + 0x6C, "BST", 3);
    Put32(&image, 0x8C, static_cast<uint32_t>(-60));
    Put32(&image, 0x90, 1);
    Put32(&image, 0x94, eeprom::video_flags::WIDESCREEN);
    Put32(&image, 0xBC, 2);
    for (size_t i = 0xC0; i < 0x100; i++)
        image[i] = static_cast<uint8_t>(0xFF - i);
    eeprom::SealSection(&image, Section::FACTORY);
    eeprom::SealSection(&image, Section::USER);
    return image;
}

// A section's 32-bit words added, the carries counted apart and folded back in at the end: written apart from the
// library's own, so the fake's reseal checks it.
uint32_t KernelStyleSum(const uint8_t *p, size_t length)
{
    uint32_t sum = 0, carries = 0;
    for (size_t i = 0; i + 4 <= length; i += 4) {
        uint32_t word = p[i] | (p[i + 1] << 8) | (p[i + 2] << 16) | (static_cast<uint32_t>(p[i + 3]) << 24);
        uint32_t next = sum + word;
        carries += next < sum;
        sum = next;
    }
    uint32_t folded = sum + carries;
    return folded + (folded < sum);
}

class FakeChip : public eeprom::ITransport {
public:
    explicit FakeChip(const Image &image) : chip(image), copy(image) {}

    Image chip, copy;
    std::vector<uint16_t> settingsWritten;
    int wordsWritten = 0;
    int failAfterWords = -1;       // the save fails once this many words are written (-1: never)
    int badCell = -1;              // a byte the chip does not keep: it reads as written ^ 0x01
    bool readsFail = false;
    bool chipReadsDiffer = false;  // the second and later chip reads see a byte change (a noisy bus)
    int chipReads = 0;

    Result ReadKernelCopy(Image *image) override
    {
        if (readsFail)
            return Result::TRANSPORT_FAILED;
        *image = copy;
        return Result::OK;
    }
    Result ReadChip(Image *image) override
    {
        if (readsFail)
            return Result::TRANSPORT_FAILED;
        *image = chip;
        if (chipReadsDiffer && chipReads > 0)
            (*image)[0x70] ^= 0x80;
        chipReads++;
        return Result::OK;
    }
    Result WriteSetting(uint16_t index, std::span<const uint8_t> value) override
    {
        settingsWritten.push_back(index);
        const eeprom::FieldInfo *info = nullptr;
        for (const eeprom::FieldInfo &f : eeprom::Fields())
            if (f.settingIndex == index && f.section == Section::USER)
                info = &f;
        if (info == nullptr || value.size() > info->size)
            return Result::COMMAND_REJECTED;
        uint8_t section[0x60];
        std::memcpy(section, copy.data() + 0x60, 0x60);
        std::memset(section + (info->offset - 0x60), 0, info->size);
        std::memcpy(section + (info->offset - 0x60), value.data(), value.size());
        std::memset(section, 0, 4);
        uint32_t check = ~KernelStyleSum(section, 0x60);
        for (int i = 0; i < 4; i++)
            section[i] = static_cast<uint8_t>(check >> (8 * i));
        return WriteWords(0x60, section, 0x60);
    }
    Result WriteImage(const Image &image) override { return WriteWords(0, image.data(), eeprom::SIZE); }

private:
    Result WriteWords(size_t offset, const uint8_t *data, size_t length)
    {
        for (size_t i = 0; i < length; i += 2) {
            if (copy[offset + i] == data[i] && copy[offset + i + 1] == data[i + 1])
                continue;
            if (failAfterWords >= 0 && wordsWritten >= failAfterWords)
                return Result::TRANSPORT_FAILED;
            for (size_t b = 0; b < 2; b++) {
                size_t at = offset + i + b;
                copy[at] = data[i + b];
                chip[at] = static_cast<int>(at) == badCell ? data[i + b] ^ 0x01 : data[i + b];
            }
            wordsWritten++;
        }
        return Result::OK;
    }
};

class FakeFolder : public eeprom::IStorage {
public:
    std::map<std::string, std::vector<uint8_t>> files;
    std::set<std::string> folders;
    bool writesFail = false;
    bool corruptReads = false;
    bool foldersFail = false;

    bool Exists(const std::string &path) override { return files.count(path) != 0 || folders.count(path) != 0; }
    Result MakeFolder(const std::string &folder) override
    {
        if (foldersFail)
            return Result::STORAGE_FAILED;
        folders.insert(folder);
        return Result::OK;
    }
    Result WriteNew(const std::string &path, std::span<const uint8_t> contents) override
    {
        if (files.count(path) != 0)
            return Result::ALREADY_EXISTS;
        if (writesFail)
            return Result::STORAGE_FAILED;
        files[path].assign(contents.begin(), contents.end());
        return Result::OK;
    }
    Result Read(const std::string &path, size_t maxBytes, std::vector<uint8_t> *contents) override
    {
        auto found = files.find(path);
        if (found == files.end())
            return Result::STORAGE_FAILED;
        if (found->second.size() > maxBytes)
            return Result::INVALID_INPUT;
        *contents = found->second;
        if (corruptReads && !contents->empty())
            (*contents)[contents->size() / 2] ^= 0x10;
        return Result::OK;
    }
};

eeprom::BackupContext Context(uint8_t second = 7)
{
    eeprom::BackupContext context;
    context.when = {2026, 12, 18, 10, 30, second};
    context.sha256 = [](std::span<const uint8_t> data) { return test::Sha256(data.data(), data.size()); };
    context.omosVersion = "0.0.12";
    return context;
}

const char FOLDER[] = "E:\\OMOS\\EEPROM";
const char BIN[] = "E:\\OMOS\\EEPROM\\987654321098_20261218-103007.bin";
const char JSON[] = "E:\\OMOS\\EEPROM\\987654321098_20261218-103007.json";

// An edit of the language (index 0x07) and the DVD region (index 0x12), on a copy.
Image Edited(const Image &original)
{
    Image edited = original;
    CHECK(eeprom::SetDword(&edited, Field::LANGUAGE, static_cast<uint32_t>(eeprom::Language::FRENCH)) == Result::OK);
    CHECK(eeprom::SetDword(&edited, Field::DVD_REGION, 4) == Result::OK);
    return edited;
}

}  // namespace

TEST(eeprom_service_read_current)
{
    const Image image = MakeImage();
    Image read{};
    eeprom::Validation v;
    FakeChip chip(image);
    CHECK(eeprom::ReadCurrent(chip, &read, &v) == Result::OK && read == image && v.Usable());

    FakeChip stale(image);  // the kernel's copy is not the chip (written behind the kernel's back)
    stale.chip[0x91] ^= 1;
    CHECK(eeprom::ReadCurrent(stale, &read, &v) == Result::VERIFY_MISMATCH);
    FakeChip noisy(image);
    noisy.chipReadsDiffer = true;
    CHECK(eeprom::ReadCurrent(noisy, &read, &v) == Result::VERIFY_MISMATCH);
    FakeChip silent(image);
    silent.readsFail = true;
    CHECK(eeprom::ReadCurrent(silent, &read, &v) == Result::TRANSPORT_FAILED);

    Image blank;
    blank.fill(0xFF);
    FakeChip empty(blank);
    CHECK(eeprom::ReadCurrent(empty, &read, &v) == Result::VALIDATION_FAILED && v.blank);
    Image corrupt = image;
    corrupt[0x40] ^= 2;  // the factory section's MAC: its checksum fails
    FakeChip bad(corrupt);
    CHECK(eeprom::ReadCurrent(bad, &read, &v) == Result::VALIDATION_FAILED && !v.factoryValid && v.userValid);
}

TEST(eeprom_service_backup)
{
    const Image image = MakeImage();
    FakeFolder folder;
    std::string path;
    CHECK(eeprom::SaveBackup(folder, FOLDER, image, Context(), &path) == Result::OK);
    CHECK(path == BIN && folder.folders.count(FOLDER) == 1);
    CHECK(folder.files[BIN] == std::vector<uint8_t>(image.begin(), image.end()));
    std::string json(folder.files[JSON].begin(), folder.files[JSON].end());
    CHECK(json.find("\"serial\": \"987654321098\"") != std::string::npos);

    // The same second again: a new name, the first backup untouched.
    CHECK(eeprom::SaveBackup(folder, FOLDER, image, Context(), &path) == Result::OK);
    CHECK(path == "E:\\OMOS\\EEPROM\\987654321098_20261218-103007-2.bin" && folder.files.size() == 4);
    // A metadata file alone also takes the name.
    FakeFolder leftover;
    leftover.files[JSON] = {'{', '}'};
    CHECK(eeprom::SaveBackup(leftover, FOLDER, image, Context(), &path) == Result::OK && path.ends_with("-2.bin"));

    Image loaded{};
    eeprom::Validation v;
    CHECK(eeprom::LoadBackup(folder, BIN, &loaded, &v) == Result::OK && loaded == image);
    folder.files["E:\\short.bin"] = {1, 2, 3};
    CHECK(eeprom::LoadBackup(folder, "E:\\short.bin", &loaded, &v) == Result::INVALID_INPUT);
    folder.files["E:\\long.bin"] = std::vector<uint8_t>(4096, 0);
    CHECK(eeprom::LoadBackup(folder, "E:\\long.bin", &loaded, &v) == Result::INVALID_INPUT);
    CHECK(eeprom::LoadBackup(folder, "E:\\missing.bin", &loaded, &v) == Result::STORAGE_FAILED);

    // Failures: the read-back differs, the folder cannot be made or written, the image is not usable.
    FakeFolder corrupting;
    corrupting.corruptReads = true;
    CHECK(eeprom::SaveBackup(corrupting, FOLDER, image, Context(), &path) == Result::VERIFY_MISMATCH && path.empty());
    FakeFolder full;
    full.writesFail = true;
    CHECK(eeprom::SaveBackup(full, FOLDER, image, Context(), &path) == Result::STORAGE_FAILED);
    FakeFolder noFolder;
    noFolder.foldersFail = true;
    CHECK(eeprom::SaveBackup(noFolder, FOLDER, image, Context(), &path) == Result::STORAGE_FAILED && noFolder.files.empty());
    Image blank;
    blank.fill(0xFF);
    FakeFolder unused;
    CHECK(eeprom::SaveBackup(unused, FOLDER, blank, Context(), &path) == Result::INVALID_INPUT && unused.files.empty());
}

TEST(eeprom_service_apply_edits)
{
    const Image original = MakeImage();
    const Image edited = Edited(original);
    FakeChip chip(original);
    eeprom::WriteReport report = eeprom::ApplyEdits(chip, original, edited);
    CHECK(report.result == Result::OK && report.chipWritten);
    // Each changed field through its own index, the kernel's reseal equal to the library's: the chip is edited, exactly.
    CHECK((chip.settingsWritten == std::vector<uint16_t>{eeprom::InfoOf(Field::LANGUAGE).settingIndex, eeprom::InfoOf(Field::DVD_REGION).settingIndex}));
    CHECK(chip.chip == edited && chip.copy == edited);

    // The daylight-saving switch goes through MISC_FLAGS's index.
    Image dst = original;
    CHECK(eeprom::SetDaylightSaving(&dst, false) == Result::OK);
    FakeChip dstChip(original);
    CHECK(eeprom::ApplyEdits(dstChip, original, dst).result == Result::OK && dstChip.chip == dst);
    CHECK(dstChip.settingsWritten == std::vector<uint16_t>{eeprom::InfoOf(Field::MISC_FLAGS).settingIndex});
}

TEST(eeprom_service_apply_edits_refusals)
{
    const Image original = MakeImage();
    const Image edited = Edited(original);
    auto refused = [&](const Image &before, const Image &after, Result expected) {
        FakeChip chip(original);
        eeprom::WriteReport report = eeprom::ApplyEdits(chip, before, after);
        return report.result == expected && !report.chipWritten && chip.wordsWritten == 0 && chip.chip == original;
    };
    CHECK(refused(original, original, Result::INVALID_INPUT));  // nothing to write

    // Anything off the allow-list, even with valid checksums: a factory field, the encrypted section, a byte in no
    // field, the other bits of MISC_FLAGS, a parental setting.
    Image factory = original;
    factory[0x34] = 'X';
    eeprom::SealSection(&factory, Section::FACTORY);
    CHECK(refused(original, factory, Result::NOT_EDITABLE));
    Image encrypted = original;
    encrypted[0x05] ^= 1;
    CHECK(refused(original, encrypted, Result::NOT_EDITABLE));
    Image unchecked = original;
    unchecked[0xD0] ^= 1;
    CHECK(refused(original, unchecked, Result::NOT_EDITABLE));
    Image misc = original;
    Put32(&misc, eeprom::InfoOf(Field::MISC_FLAGS).offset, 0x00000100);
    eeprom::SealSection(&misc, Section::USER);
    CHECK(refused(original, misc, Result::NOT_EDITABLE));
    Image parental = original;
    Put32(&parental, eeprom::InfoOf(Field::PARENTAL_GAMES).offset, 3);
    eeprom::SealSection(&parental, Section::USER);
    CHECK(refused(original, parental, Result::NOT_EDITABLE));
    // An edited image whose checksum is wrong.
    Image unsealed = edited;
    unsealed[0x60] ^= 1;
    CHECK(refused(original, unsealed, Result::INVALID_INPUT));

    // The chip changed since it was read: nothing is written over it.
    FakeChip moved(original);
    moved.chip[0x90] = 3;
    moved.copy[0x90] = 3;
    eeprom::WriteReport report = eeprom::ApplyEdits(moved, original, edited);
    CHECK(report.result == Result::VERIFY_MISMATCH && !report.chipWritten && moved.wordsWritten == 0);
}

TEST(eeprom_service_apply_edits_failures)
{
    const Image original = MakeImage();
    const Image edited = Edited(original);
    // The save fails partway: reported as written in part, not retried.
    FakeChip failing(original);
    failing.failAfterWords = 1;
    eeprom::WriteReport report = eeprom::ApplyEdits(failing, original, edited);
    CHECK(report.result == Result::TRANSPORT_FAILED && report.chipWritten && failing.settingsWritten.size() == 1);
    // The chip does not keep a byte: the kernel's copy says written, the read-back of the chip does not.
    FakeChip weak(original);
    weak.badCell = 0x90;
    report = eeprom::ApplyEdits(weak, original, edited);
    CHECK(report.result == Result::VERIFY_MISMATCH && report.chipWritten && weak.copy == edited && weak.chip != edited);
}

TEST(eeprom_service_restore)
{
    const Image original = MakeImage();
    const Image backup = Edited(original);  // a backup whose settings differ, and whose encrypted section differs too
    Image other = backup;
    other[0x00] ^= 0x55;
    CHECK(eeprom::Compare(original, other).encryptedDiffers);

    FakeChip chip(original);
    FakeFolder folder;
    eeprom::WriteReport report = eeprom::Restore(chip, folder, FOLDER, other, Context());
    CHECK(report.result == Result::OK && report.chipWritten && chip.chip == other && chip.copy == other);
    // The chip as it was is saved first, and can be restored in its turn.
    CHECK(report.backupPath == BIN && folder.files[BIN] == std::vector<uint8_t>(original.begin(), original.end()));
    Image saved{};
    eeprom::Validation v;
    CHECK(eeprom::LoadBackup(folder, report.backupPath, &saved, &v) == Result::OK);
    report = eeprom::Restore(chip, folder, FOLDER, saved, Context(8));
    CHECK(report.result == Result::OK && chip.chip == original);

    // Restoring what the chip already holds writes nothing (the kernel skips equal words) and verifies.
    FakeChip same(original);
    FakeFolder sameFolder;
    CHECK(eeprom::Restore(same, sameFolder, FOLDER, original, Context()).result == Result::OK && same.wordsWritten == 0);
}

TEST(eeprom_service_restore_refusals_and_failures)
{
    const Image original = MakeImage();
    const Image backup = Edited(original);
    // No pre-restore backup, no restore: the chip is untouched.
    FakeChip chip(original);
    FakeFolder full;
    full.writesFail = true;
    eeprom::WriteReport report = eeprom::Restore(chip, full, FOLDER, backup, Context());
    CHECK(report.result == Result::STORAGE_FAILED && !report.chipWritten && chip.wordsWritten == 0);
    FakeFolder corrupting;
    corrupting.corruptReads = true;
    report = eeprom::Restore(chip, corrupting, FOLDER, backup, Context());
    CHECK(report.result == Result::VERIFY_MISMATCH && !report.chipWritten && chip.wordsWritten == 0);
    // An unusable backup, a chip that does not read the same twice.
    Image broken = backup;
    broken[0x92] ^= 1;
    FakeFolder folder;
    report = eeprom::Restore(chip, folder, FOLDER, broken, Context());
    CHECK(report.result == Result::INVALID_INPUT && !report.chipWritten && folder.files.empty());
    FakeChip noisy(original);
    noisy.chipReadsDiffer = true;
    report = eeprom::Restore(noisy, folder, FOLDER, backup, Context());
    CHECK(report.result == Result::VERIFY_MISMATCH && !report.chipWritten && noisy.wordsWritten == 0);

    // Failures after the write began: partly written, the pre-restore backup kept and named.
    FakeChip failing(original);
    failing.failAfterWords = 2;
    FakeFolder kept;
    report = eeprom::Restore(failing, kept, FOLDER, backup, Context());
    CHECK(report.result == Result::TRANSPORT_FAILED && report.chipWritten && report.backupPath == BIN && kept.files.count(BIN) == 1);
    FakeChip weak(original);
    weak.badCell = 0xBC;
    FakeFolder kept2;
    report = eeprom::Restore(weak, kept2, FOLDER, backup, Context());
    CHECK(report.result == Result::VERIFY_MISMATCH && report.chipWritten && kept2.files.count(BIN) == 1);
}
