// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The EEPROM's operations (service.hpp).

#include "service.hpp"

#include <cstring>

namespace omos::eeprom {

namespace {

std::string Join(const std::string &folder, const std::string &name)
{
    return folder.empty() ? name : folder + "\\" + name;
}

// "<name>.json" for "<name>.bin".
std::string MetadataPath(const std::string &binPath)
{
    return binPath.substr(0, binPath.size() - 4) + ".json";
}

// The chip read now, against expected: OK when the chip and the kernel's copy both hold it.
Result CheckChip(ITransport &transport, const Image &expected)
{
    Image chip{}, copy{};
    if (transport.ReadChip(&chip) != Result::OK || transport.ReadKernelCopy(&copy) != Result::OK)
        return Result::TRANSPORT_FAILED;
    return chip == expected && copy == expected ? Result::OK : Result::VERIFY_MISMATCH;
}

// Only fields on the allow-list differ, and of MISC_FLAGS only its daylight-saving bit.
Result CheckOnlyEditable(const Image &original, const Image &edited, const Difference &difference)
{
    if (difference.encryptedDiffers || difference.otherBytesDiffer)
        return Result::NOT_EDITABLE;
    Range factory = RangeOf(Section::FACTORY);
    if (std::memcmp(original.data() + factory.offset, edited.data() + factory.offset, factory.length) != 0)
        return Result::NOT_EDITABLE;
    for (Field field : difference.fields) {
        if (field == Field::MISC_FLAGS) {
            if (((ReadDword(original, field) ^ ReadDword(edited, field)) & ~misc_flags::DISABLE_DST) != 0)
                return Result::NOT_EDITABLE;
        } else if (!InfoOf(field).editable) {
            return Result::NOT_EDITABLE;
        }
    }
    return Result::OK;
}

}  // namespace

Result ReadCurrent(ITransport &transport, Image *image, Validation *validation)
{
    Image copy{}, first{}, second{};
    if (transport.ReadKernelCopy(&copy) != Result::OK || transport.ReadChip(&first) != Result::OK ||
        transport.ReadChip(&second) != Result::OK)
        return Result::TRANSPORT_FAILED;
    if (first != second || first != copy)
        return Result::VERIFY_MISMATCH;
    *image = first;
    *validation = Validate(first);
    return validation->Usable() ? Result::OK : Result::VALIDATION_FAILED;
}

Result SaveBackup(IStorage &storage, const std::string &folder, const Image &image, const BackupContext &context, std::string *path)
{
    path->clear();
    if (!Validate(image).Usable() || !context.sha256)
        return Result::INVALID_INPUT;
    if (Result made = storage.MakeFolder(folder); made != Result::OK)
        return made;
    std::string name = UniqueBackupName(BackupBaseName(image, context.when), [&](const std::string &candidate) {
        std::string candidatePath = Join(folder, candidate);
        return storage.Exists(candidatePath) || storage.Exists(MetadataPath(candidatePath));
    });
    if (name.empty())
        return Result::ALREADY_EXISTS;
    std::string binPath = Join(folder, name);
    if (Result written = storage.WriteNew(binPath, image); written != Result::OK)
        return written;
    std::vector<uint8_t> back;
    if (storage.Read(binPath, SIZE + 1, &back) != Result::OK || back.size() != SIZE || std::memcmp(back.data(), image.data(), SIZE) != 0)
        return Result::VERIFY_MISMATCH;
    std::array<uint8_t, 32> digest = context.sha256(image);
    std::string metadata = BackupMetadata(image, context.when, digest, context.omosVersion);
    if (Result written = storage.WriteNew(MetadataPath(binPath), std::span(reinterpret_cast<const uint8_t *>(metadata.data()), metadata.size()));
        written != Result::OK)
        return written;
    *path = binPath;
    return Result::OK;
}

Result LoadBackup(IStorage &storage, const std::string &path, Image *image, Validation *validation)
{
    std::vector<uint8_t> contents;
    // One byte more than an image: a longer file is not taken for one.
    if (Result read = storage.Read(path, SIZE + 1, &contents); read != Result::OK)
        return read == Result::INVALID_INPUT ? Result::INVALID_INPUT : Result::STORAGE_FAILED;
    return ParseBackup(contents, image, validation);
}

WriteReport ApplyEdits(ITransport &transport, const Image &original, const Image &edited)
{
    WriteReport report;
    Difference difference = Compare(original, edited);
    if (!Validate(original).Usable() || !Validate(edited).Usable()) {
        report.result = Result::INVALID_INPUT;
        return report;
    }
    if (!difference.Any()) {
        report.result = Result::INVALID_INPUT;
        return report;
    }
    if ((report.result = CheckOnlyEditable(original, edited, difference)) != Result::OK)
        return report;
    // The chip must still hold what the user edited (spec 02 §6.3: no write over contents nobody saw).
    if ((report.result = CheckChip(transport, original)) != Result::OK)
        return report;
    for (Field field : difference.fields) {
        const FieldInfo &info = InfoOf(field);
        report.chipWritten = true;
        if (transport.WriteSetting(info.settingIndex, ReadBytes(edited, field)) != Result::OK) {
            report.result = Result::TRANSPORT_FAILED;
            return report;
        }
    }
    report.result = CheckChip(transport, edited);
    return report;
}

WriteReport Restore(ITransport &transport, IStorage &storage, const std::string &backupFolder, const Image &backup, const BackupContext &context)
{
    WriteReport report;
    if (!Validate(backup).Usable()) {
        report.result = Result::INVALID_INPUT;
        return report;
    }
    Image current{};
    Validation validation;
    if ((report.result = ReadCurrent(transport, &current, &validation)) != Result::OK)
        return report;
    if ((report.result = SaveBackup(storage, backupFolder, current, context, &report.backupPath)) != Result::OK)
        return report;
    report.chipWritten = true;
    if (transport.WriteImage(backup) != Result::OK) {
        report.result = Result::TRANSPORT_FAILED;
        return report;
    }
    report.result = CheckChip(transport, backup);
    return report;
}

}  // namespace omos::eeprom
