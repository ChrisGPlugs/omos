// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Finding and loading OMOS images (images.hpp).

#include "images.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <xodk.hpp>

#include "../../src/files/files.hpp"

namespace omos::images {

namespace {

namespace json = xodk::runtime::files::json;
namespace hash = xodk::crypto::hash;

constexpr uint32_t MAX_IMAGE_BYTES = 0x200000;    // the largest flash OMOS installs on (the Xenium's 2 MiB)
constexpr uint32_t MAX_SHA256_BYTES = 1024;
constexpr uint32_t MAX_MANIFEST_BYTES = 64 * 1024;
constexpr char SHA256_SUFFIX[] = ".sha256";
constexpr char MANIFEST_SUFFIX[] = ".manifest.json";

// What hand-off names an image for chipKey: "omos_xenium_2mb_v" then the version and ".bin".
std::string FilePrefix(const std::string &chipKey)
{
    if (chipKey == "xenium")
        return "omos_xenium_2mb_v";
    if (chipKey == "aladdin1mb")
        return "omos_aladdin_1mb_v";
    return "omos_" + chipKey + "_v";
}

std::string Lower(std::string text)
{
    for (char &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool EndsWith(const std::string &text, const std::string &end)
{
    return text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// The manifest's name for image name ("x.bin" -> "x.manifest.json"), as tools/omos_pack.py's manifest_path.
std::string ManifestName(const std::string &name)
{
    return (EndsWith(Lower(name), ".bin") ? name.substr(0, name.size() - 4) : name) + MANIFEST_SUFFIX;
}

std::string Join(const std::string &folder, const std::string &name)
{
    return folder + "\\" + name;
}

// The folders searched, in order: the tool's own (D:), E: and E:\OMOS, then each memory unit's top folder and \OMOS.
std::vector<std::pair<std::string, std::string>> Places()
{
    std::vector<std::pair<std::string, std::string>> places = {{"D:", "THIS FOLDER"}, {"E:", "E:\\"}, {"E:\\OMOS", "E:\\OMOS"}};
    std::vector<files::Item> sources;
    std::string error;
    if (files::List("", &sources, &error)) {
        for (const files::Item &source : sources) {
            if (source.name.rfind("MU", 0) != 0)
                continue;
            places.emplace_back(source.name, files::Describe(source.name));
            places.emplace_back(source.name + "\\OMOS", files::Describe(source.name + "\\OMOS"));
        }
    }
    return places;
}

bool ReadText(const std::string &path, uint32_t maxBytes, std::string *text, std::string *error)
{
    std::vector<uint8_t> bytes;
    if (!files::Read(path, maxBytes, &bytes, error))
        return false;
    text->assign(bytes.begin(), bytes.end());
    return true;
}

bool ParseHex(const std::string &text, install::Digest *digest)
{
    hash::SHA256Digest parsed;
    if (text.size() < 64 || !hash::ParseDigestHex(std::string_view(text).substr(0, 64), &parsed))
        return false;
    for (size_t i = 0; i < digest->size(); i++)
        (*digest)[i] = static_cast<uint8_t>(parsed[i]);
    return true;
}

bool ReadNumber(json::Value value, const char *field, uint32_t *number, std::string *error)
{
    json::Value member = value.GetMember(field);
    if (member.GetType() != json::ValueType::INTEGER || member.GetIntegerValue(-1) < 0 || member.GetIntegerValue(-1) > 0xFFFFFFFF) {
        *error = std::string("THE MANIFEST'S \"") + field + "\" IS MISSING OR NOT A NUMBER";
        return false;
    }
    *number = static_cast<uint32_t>(member.GetIntegerValue(0));
    return true;
}

bool ReadString(json::Value value, const char *field, std::string *text, std::string *error)
{
    json::Value member = value.GetMember(field);
    if (member.GetType() != json::ValueType::STRING) {
        *error = std::string("THE MANIFEST'S \"") + field + "\" IS MISSING";
        return false;
    }
    *text = member.GetStringValue("");
    return true;
}

}  // namespace

std::vector<Found> Find(const std::string &chipKey, std::string *looked)
{
    std::vector<Found> found;
    looked->clear();
    std::string prefix = FilePrefix(chipKey);
    for (const auto &[folder, where] : Places()) {
        std::vector<files::Item> items;
        std::string error;
        looked->append(looked->empty() ? "" : ", ").append(where);
        if (!files::List(folder, &items, &error))
            continue;
        auto has = [&](const std::string &name) {
            return std::any_of(items.begin(), items.end(), [&](const files::Item &item) {
                return !item.folder && Lower(item.name) == Lower(name);
            });
        };
        for (const files::Item &item : items) {
            std::string lower = Lower(item.name);
            if (item.folder || lower.rfind(prefix, 0) != 0 || !EndsWith(lower, ".bin"))
                continue;
            Found image;
            image.folder = folder;
            image.name = item.name;
            image.where = where;
            image.version = item.name.substr(prefix.size(), item.name.size() - prefix.size() - 4);
            image.hasSha256 = has(item.name + SHA256_SUFFIX);
            image.hasManifest = has(ManifestName(item.name));
            if (image.hasManifest) {
                std::string text;
                install::Manifest manifest;
                if (ReadText(Join(folder, ManifestName(item.name)), MAX_MANIFEST_BYTES, &text, &error) && ParseManifest(text, &manifest, &error))
                    image.version = manifest.omosVersion;
            }
            found.push_back(image);
        }
    }
    std::stable_sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
        return install::CompareVersions(a.version, b.version) > 0;
    });
    for (Found &image : found)
        image.newest = install::CompareVersions(image.version, found.front().version) == 0;
    return found;
}

bool Load(const Found &image, Loaded *loaded, std::string *error)
{
    *loaded = Loaded{};
    std::string text;
    if (!image.hasSha256 || !ReadText(Join(image.folder, image.name + SHA256_SUFFIX), MAX_SHA256_BYTES, &text, error)) {
        *error = "NO " + image.name + SHA256_SUFFIX + " BESIDE THE IMAGE: IT CANNOT BE CHECKED, SO IT IS NOT WRITTEN";
        return false;
    }
    if (!ParseHex(text, &loaded->sha256)) {
        *error = "THE .SHA256 FILE DOES NOT START WITH A SHA-256";
        return false;
    }
    loaded->haveSha256 = true;
    if (!image.hasManifest || !ReadText(Join(image.folder, ManifestName(image.name)), MAX_MANIFEST_BYTES, &text, error)) {
        *error = "NO " + ManifestName(image.name) + " BESIDE THE IMAGE: THE TOOL WRITES ONLY WHAT A MANIFEST LISTS";
        return false;
    }
    if (!ParseManifest(text, &loaded->manifest, error))
        return false;
    std::string readError;
    if (!files::Read(Join(image.folder, image.name), MAX_IMAGE_BYTES, &loaded->image, &readError)) {
        *error = "THE IMAGE COULD NOT BE READ: " + readError;
        return false;
    }
    return true;
}

bool ParseManifest(const std::string &text, install::Manifest *manifest, std::string *error)
{
    *manifest = install::Manifest{};
    json::Document document;
    json::ParseError parseError;
    if (json::Document::ParseText(text, {}, &document, &parseError) != json::Result::SUCCESS) {
        *error = "THE MANIFEST IS NOT JSON";
        return false;
    }
    json::Value root = document.GetRoot();
    std::string format, sha256;
    if (!ReadString(root, "format", &format, error) || format != "omos-flash-manifest") {
        *error = "THE MANIFEST IS NOT AN OMOS FLASH MANIFEST";
        return false;
    }
    if (!ReadNumber(root, "format_version", &manifest->formatVersion, error) || !ReadString(root, "chip", &manifest->chip, error) ||
        !ReadNumber(root, "image_size", &manifest->imageSize, error) || !ReadString(root, "image_sha256", &sha256, error) ||
        !ReadString(root, "omos_version", &manifest->omosVersion, error) || !ReadNumber(root, "settings_format", &manifest->settingsFormat, error))
        return false;
    if (!ParseHex(sha256, &manifest->imageSha256)) {
        *error = "THE MANIFEST'S \"image_sha256\" IS NOT A SHA-256";
        return false;
    }
    json::Value owned = root.GetMember("owned");
    json::Value never = root.GetMember("never_write");
    if (owned.GetType() != json::ValueType::ARRAY || never.GetType() != json::ValueType::ARRAY) {
        *error = "THE MANIFEST HAS NO \"owned\" OR \"never_write\" LIST";
        return false;
    }
    for (size_t i = 0; i < owned.CountItems(); i++) {
        json::Value region = owned.GetElement(i);
        install::OwnedRegion entry;
        if (!ReadString(region, "name", &entry.name, error) || !ReadNumber(region, "offset", &entry.offset, error) ||
            !ReadNumber(region, "size", &entry.size, error) || !ReadString(region, "sha256", &sha256, error))
            return false;
        if (!ParseHex(sha256, &entry.sha256)) {
            *error = "AN OWNED REGION'S \"sha256\" IS NOT A SHA-256";
            return false;
        }
        manifest->owned.push_back(entry);
    }
    for (size_t i = 0; i < never.CountItems(); i++) {
        json::Value region = never.GetElement(i);
        install::NeverWritten entry;
        if (!ReadString(region, "name", &entry.name, error) || !ReadNumber(region, "offset", &entry.offset, error) ||
            !ReadNumber(region, "size", &entry.size, error))
            return false;
        manifest->neverWrite.push_back(entry);
    }
    return true;
}

}  // namespace omos::images
