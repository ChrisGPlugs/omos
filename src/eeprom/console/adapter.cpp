// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The EEPROM operations' console side (adapter.hpp). The kernel exports are declared here, as libprobe and src/console
// do: they resolve by name through libxodk.a, and all are retail ordinals. What each does on the pinned kernel was
// confirmed by libprobe (L12-L14) and by eepromtest in xemu (L17).

#include "adapter.hpp"

#include <cerrno>
#include <cstring>
#include <strings.h>
#include <ctime>
#include <sys/stat.h>
#include <xodk.hpp>

#include "../../files/files.hpp"

extern "C" {
__declspec(dllimport) long __stdcall ExQueryNonVolatileSetting(unsigned long ValueIndex, unsigned long *Type, void *Value,
                                                               unsigned long ValueLength, unsigned long *ResultLength);
__declspec(dllimport) long __stdcall ExSaveNonVolatileSetting(unsigned long ValueIndex, unsigned long Type, void *Value,
                                                              unsigned long ValueLength);
__declspec(dllimport) long __stdcall HalReadSMBusValue(unsigned char Address, unsigned char Command, unsigned char ReadWord,
                                                       unsigned long *Value);
}

namespace omos::eeprom::console {

namespace {

constexpr unsigned long REG_BINARY = 3;
constexpr unsigned long REG_DWORD = 4;
constexpr unsigned char EEPROM_SMBUS_ADDRESS = 0xA8;
constexpr unsigned long EEPROM_WHOLE = 0xFFFF;

namespace safe_save = xodk::runtime::files::safe_save;
namespace hash = xodk::crypto::hash;

bool OnMemoryUnit(const std::string &path)
{
    return path.rfind("MU", 0) == 0;
}

}  // namespace

Result KernelTransport::ReadKernelCopy(Image *image)
{
    unsigned long type = 0, length = 0;
    long status = ExQueryNonVolatileSetting(EEPROM_WHOLE, &type, image->data(), SIZE, &length);
    return status >= 0 && length == SIZE ? Result::OK : Result::TRANSPORT_FAILED;
}

Result KernelTransport::ReadChip(Image *image)
{
    for (size_t i = 0; i < SIZE; i++) {
        unsigned long value = 0;
        if (HalReadSMBusValue(EEPROM_SMBUS_ADDRESS, static_cast<unsigned char>(i), 0, &value) < 0)
            return Result::TRANSPORT_FAILED;
        (*image)[i] = static_cast<uint8_t>(value);
    }
    return Result::OK;
}

Result KernelTransport::WriteSetting(uint16_t settingIndex, std::span<const uint8_t> value)
{
    uint8_t buffer[16] = {};
    if (value.size() > sizeof(buffer))
        return Result::INVALID_INPUT;
    std::memcpy(buffer, value.data(), value.size());
    long status = ExSaveNonVolatileSetting(settingIndex, value.size() == 4 ? REG_DWORD : REG_BINARY, buffer,
                                           static_cast<unsigned long>(value.size()));
    secure::Wipe(buffer, sizeof(buffer));
    return status >= 0 ? Result::OK : Result::TRANSPORT_FAILED;
}

Result KernelTransport::WriteImage(const Image &image)
{
    Image buffer = image;  // the kernel takes a non-const pointer
    long status = ExSaveNonVolatileSetting(EEPROM_WHOLE, REG_BINARY, buffer.data(), SIZE);
    secure::Wipe(buffer.data(), SIZE);
    return status >= 0 ? Result::OK : Result::TRANSPORT_FAILED;
}

bool HardDiskStorage::Exists(const std::string &path)
{
    if (OnMemoryUnit(path)) {
        // A memory unit's files are seen through its folder's listing.
        std::vector<files::Item> items;
        std::string error;
        std::string parent = files::Parent(path);
        std::string name = path.substr(parent.size() + 1);
        if (!files::List(parent, &items, &error))
            return false;
        for (const files::Item &item : items)
            if (strcasecmp(item.name.c_str(), name.c_str()) == 0)
                return true;
        return false;
    }
    struct stat status;
    return stat(path.c_str(), &status) == 0;
}

Result HardDiskStorage::MakeFolder(const std::string &folder)
{
    if (OnMemoryUnit(folder))
        return Result::STORAGE_FAILED;
    struct stat status;
    if (stat(folder.c_str(), &status) == 0)
        return S_ISDIR(status.st_mode) ? Result::OK : Result::STORAGE_FAILED;
    // Its parents first ("E:\OMOS" before "E:\OMOS\EEPROM"); a drive's root is there.
    size_t separator = folder.rfind('\\');
    if (separator != std::string::npos && separator > 2) {
        if (Result parent = MakeFolder(folder.substr(0, separator)); parent != Result::OK)
            return parent;
    }
    return mkdir(folder.c_str(), 0777) == 0 || errno == EEXIST ? Result::OK : Result::STORAGE_FAILED;
}

Result HardDiskStorage::WriteNew(const std::string &path, std::span<const uint8_t> contents)
{
    if (OnMemoryUnit(path))
        return Result::STORAGE_FAILED;
    if (Exists(path))
        return Result::ALREADY_EXISTS;
    safe_save::Result saved = safe_save::ReplaceFileContents(path.c_str(), std::as_bytes(contents));
    return saved == safe_save::Result::SUCCESS ? Result::OK : Result::STORAGE_FAILED;
}

Result HardDiskStorage::Read(const std::string &path, size_t maxBytes, std::vector<uint8_t> *contents)
{
    contents->clear();
    struct stat status;
    if (!OnMemoryUnit(path) && stat(path.c_str(), &status) == 0 && static_cast<uint64_t>(status.st_size) > maxBytes)
        return Result::INVALID_INPUT;
    std::string error;
    return files::Read(path, static_cast<uint32_t>(maxBytes), contents, &error) ? Result::OK : Result::STORAGE_FAILED;
}

BackupContext MakeBackupContext(std::string_view omosVersion)
{
    BackupContext context;
    std::time_t now = std::time(nullptr);
    std::tm utc{};
    gmtime_r(&now, &utc);
    context.when = {static_cast<uint16_t>(utc.tm_year + 1900), static_cast<uint8_t>(utc.tm_mon + 1), static_cast<uint8_t>(utc.tm_mday),
                    static_cast<uint8_t>(utc.tm_hour), static_cast<uint8_t>(utc.tm_min), static_cast<uint8_t>(utc.tm_sec)};
    context.sha256 = [](std::span<const uint8_t> data) {
        hash::SHA256Digest digest = hash::HashBytesSHA256(std::as_bytes(data));
        std::array<uint8_t, 32> out{};
        std::memcpy(out.data(), digest.data(), out.size());
        return out;
    };
    context.omosVersion = std::string(omosVersion);
    return context;
}

}  // namespace omos::eeprom::console
