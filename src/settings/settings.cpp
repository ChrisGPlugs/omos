// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// OMOS's settings record (settings.hpp, docs/settings_format.md). Little-endian, RECORD_SIZE bytes:
//   0  u32 magic "OMST"      4  u16 version (1)      6  u16 size (512)
//   8  u32 sequence          12 u32 CRC-32 (IEEE, as zlib) of bytes 16 to 511
//   16 u8 layout             17 u8 default slot      18 u16 timeout (s)      20-31 reserved (0)
//   32 7 names of 32 bytes (slots 3-9), zero-terminated printable ASCII
//   256 7 recorded hashes of 16 bytes (slots 3-9): the first half of the bank's SHA-256 when it was written, 0: none
//   368-511 reserved (0)
// A hash field holding the text "OMOS-UNFINISHED!" is the unfinished mark: the bank's last change did not finish. "OMOS-NO-RECORD!!" and
// "OMOS-FOUND-BANK!" are the marks of a settings reset and of missing settings (settings.hpp).
// What every later version keeps, so that this one can recognise it and leave it alone (NewerVersion): a record's magic,
// version, size and CRC-32 of bytes 16 to size - 1, its layout at 16 and its unfinished marks, with the OMOS that wrote it as text at
// 20; an envelope's magic, version, header CRC at 0x3C and commit byte, and the record at 0x40.
// The Xenium wraps the record in a 16 KiB envelope per slot (settings.hpp's ENVELOPE_ constants, docs/settings_format.md):
//   0x00 u32 magic "OMSE"  0x04 u16 version (1)  0x06 u16 header length (64)  0x08 u32 generation
//   0x0C u16 payload length  0x0E u16 flags (bit 0: EEPROM backup present)  0x10 u32 payload CRC-32
//   0x14 u32 EEPROM CRC-32 (FFFFFFFF when absent)  0x18-0x3B FF  0x3C u32 header CRC-32 of 0x00-0x3B
//   0x40 the payload (the record above), FF after it to 0x3DFF; 0x3E00 256 bytes EEPROM backup (FF when absent);
//   0x3F00-0x3FFE FF; 0x3FFF the commit byte: 0x00 committed, written last.

#include "settings.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace omos::settings {

namespace {

constexpr uint32_t OFFSET_WRITER = 20, OFFSET_NAMES = 32, NAME_FIELD = 32, OFFSET_HASHES = 256, RESERVED_FROM = OFFSET_HASHES + 7 * RECORDED_HASH_BYTES;
// Version 2: flags at 368, five addresses from 372, the time server's name at 392; then zeros again.
constexpr uint32_t OFFSET_NETWORK = RESERVED_FROM, OFFSET_ADDRESSES = 372, OFFSET_TIME_SERVER = 392, RESERVED_FROM_2 = OFFSET_TIME_SERVER + HOST_LENGTH + 1;
constexpr uint8_t FLAG_WEB_SERVER = 0x01, FLAG_FIXED_ADDRESS = 0x02;

void Put16(uint8_t *p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}

void Put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = static_cast<uint8_t>(v >> (8 * i));
}

uint16_t Get16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t Get32(const uint8_t *p)
{
    return p[0] | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

bool IsNewer(uint32_t a, uint32_t b)
{
    return static_cast<int32_t>(a - b) > 0;  // serial-number order: survives the wrap
}

bool AllFF(const uint8_t *p, uint32_t length)
{
    for (uint32_t i = 0; i < length; i++) {
        if (p[i] != 0xFF)
            return false;
    }
    return true;
}

// Erased; OMOS's (its envelope's or record's magic at the start, good or not); else another firmware's data.
Contents ContentsOf(const uint8_t *slot, uint32_t size)
{
    if (AllFF(slot, size))
        return Contents::ERASED;
    uint32_t magic = Get32(slot);
    return magic == ENVELOPE_MAGIC || magic == MAGIC ? Contents::OMOS : Contents::FOREIGN;
}

bool HasMark(const Settings &settings, uint8_t slot, const char *mark)
{
    return chip::IsSettingsSlot(slot) && std::memcmp(settings.hashes[slot - 3u].data(), mark, RECORDED_HASH_BYTES) == 0;
}

void SetMark(Settings *settings, uint8_t slot, const char *mark)
{
    if (chip::IsSettingsSlot(slot))
        std::memcpy(settings->hashes[slot - 3u].data(), mark, RECORDED_HASH_BYTES);
}

}  // namespace

uint32_t Crc32(const uint8_t *data, uint32_t length)
{
    uint32_t crc = 0xFFFFFFFF;
    for (uint32_t i = 0; i < length; i++) {
        crc ^= data[i];
        for (int k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
    }
    return ~crc;
}

const char *NameOf(const Settings &settings, uint8_t slot)
{
    return chip::IsSettingsSlot(slot) ? settings.names[slot - 3u].data() : "";
}

void SetName(Settings *settings, uint8_t slot, const char *name)
{
    if (!chip::IsSettingsSlot(slot))
        return;
    auto &field = settings->names[slot - 3u];
    field.fill(0);
    for (int i = 0; i < NAME_LENGTH && name[i]; i++)
        field[static_cast<size_t>(i)] = (name[i] >= 0x20 && name[i] <= 0x7E) ? name[i] : '?';
}

bool RecordedHash(const Settings &settings, uint8_t slot, const uint8_t **hash)
{
    if (!chip::IsSettingsSlot(slot))
        return false;
    if (IsUnfinished(settings, slot) || HasNoRecord(settings, slot) || IsFound(settings, slot))
        return false;
    const auto &h = settings.hashes[slot - 3u];
    for (uint8_t b : h) {
        if (b != 0) {
            *hash = h.data();
            return true;
        }
    }
    return false;
}

void RecordHash(Settings *settings, uint8_t slot, const uint8_t *sha256)
{
    if (!chip::IsSettingsSlot(slot))
        return;
    auto &h = settings->hashes[slot - 3u];
    h.fill(0);
    if (sha256)
        std::memcpy(h.data(), sha256, h.size());
}

bool IsUnfinished(const Settings &settings, uint8_t slot)
{
    return HasMark(settings, slot, UNFINISHED_MARK);
}

bool HasNoRecord(const Settings &settings, uint8_t slot)
{
    return HasMark(settings, slot, NO_RECORD_MARK);
}

bool IsFound(const Settings &settings, uint8_t slot)
{
    return HasMark(settings, slot, FOUND_MARK);
}

Settings Defaults(const chip::Chip &chip, Banks banks)
{
    Settings s{};
    std::array<uint8_t, 4> slots{};
    int count = chip.ListBanks(s.layout, &slots);
    for (int i = 0; i < count; i++)
        SetMark(&s, slots[static_cast<size_t>(i)], banks == Banks::FOUND ? FOUND_MARK : NO_RECORD_MARK);
    return s;
}

void Rename(Settings *settings, uint8_t slot, const char *name)
{
    SetName(settings, slot, name);
    if (*name && IsFound(*settings, slot))
        RecordHash(settings, slot, nullptr);
}

void MarkUnfinished(Settings *settings, uint8_t slot)
{
    SetMark(settings, slot, UNFINISHED_MARK);
}

bool IsAddressUsable(const std::array<uint8_t, 4> &address, const std::array<uint8_t, 4> &mask)
{
    auto number = [](const std::array<uint8_t, 4> &a) {
        return static_cast<uint32_t>(a[0]) << 24 | static_cast<uint32_t>(a[1]) << 16 | static_cast<uint32_t>(a[2]) << 8 | a[3];
    };
    uint32_t host = ~number(mask), own = number(address) & host;
    return (host & (host + 1)) == 0 && host >= 3 && host != 0xFFFFFFFF && own != 0 && own != host && address[0] != 0 && address[0] != 127 && address[0] < 224;
}

bool IsHostName(const char *text)
{
    size_t length = std::strlen(text);
    if (length == 0 || length > HOST_LENGTH || text[0] == '.' || text[0] == '-')
        return false;
    for (size_t i = 0; i < length; i++) {
        char c = text[i];
        bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!letter && (c != '.' || text[i + 1] == '.'))
            return false;
    }
    return true;
}

namespace {

void EncodeNetwork(const Network &network, uint8_t *record)
{
    Put16(record + 4, 2);
    std::memcpy(record + OFFSET_WRITER, writer, std::min(std::strlen(writer), static_cast<size_t>(WRITER_LENGTH)));
    record[OFFSET_NETWORK] = static_cast<uint8_t>((network.webServer ? FLAG_WEB_SERVER : 0) | (network.fixedAddress ? FLAG_FIXED_ADDRESS : 0));
    uint8_t *at = record + OFFSET_ADDRESSES;
    for (const auto *address : {&network.address, &network.mask, &network.gateway, &network.dns1, &network.dns2}) {
        std::memcpy(at, address->data(), 4);
        at += 4;
    }
    std::memcpy(record + OFFSET_TIME_SERVER, network.timeServer.data(), HOST_LENGTH);
}

// False when a field is out of range.
bool DecodeNetwork(const uint8_t *record, Network *network)
{
    uint8_t flags = record[OFFSET_NETWORK];
    if ((flags & ~(FLAG_WEB_SERVER | FLAG_FIXED_ADDRESS)) != 0 || record[OFFSET_NETWORK + 1] != 0 || record[OFFSET_NETWORK + 2] != 0 ||
        record[OFFSET_NETWORK + 3] != 0 || record[RESERVED_FROM_2 - 1] != 0)
        return false;
    network->webServer = (flags & FLAG_WEB_SERVER) != 0;
    network->fixedAddress = (flags & FLAG_FIXED_ADDRESS) != 0;
    const uint8_t *at = record + OFFSET_ADDRESSES;
    for (auto *address : {&network->address, &network->mask, &network->gateway, &network->dns1, &network->dns2}) {
        std::memcpy(address->data(), at, 4);
        at += 4;
    }
    std::memcpy(network->timeServer.data(), record + OFFSET_TIME_SERVER, network->timeServer.size());
    return (!network->fixedAddress || IsAddressUsable(network->address, network->mask)) &&
           (network->timeServer[0] == 0 || IsHostName(network->timeServer.data()));
}

}  // namespace

void Encode(const Settings &settings, uint8_t *record)
{
    std::memset(record, 0, RECORD_SIZE);
    Put32(record + 0, MAGIC);
    Put16(record + 4, 1);
    Put16(record + 6, RECORD_SIZE);
    Put32(record + 8, settings.sequence);
    record[16] = settings.layout;
    record[17] = settings.defaultSlot;
    Put16(record + 18, settings.timeoutSeconds);
    for (size_t s = 0; s < settings.names.size(); s++) {
        for (int i = 0; i < NAME_LENGTH && settings.names[s][static_cast<size_t>(i)]; i++)
            record[OFFSET_NAMES + s * NAME_FIELD + static_cast<size_t>(i)] = static_cast<uint8_t>(settings.names[s][static_cast<size_t>(i)]);
        std::memcpy(record + OFFSET_HASHES + s * RECORDED_HASH_BYTES, settings.hashes[s].data(), RECORDED_HASH_BYTES);
    }
    if (settings.network != Network{})
        EncodeNetwork(settings.network, record);
    Put32(record + 12, Crc32(record + 16, RECORD_SIZE - 16));
}

bool Decode(const uint8_t *record, const chip::Chip &chip, Settings *settings)
{
    uint16_t version = Get16(record + 4);
    if (Get32(record) != MAGIC || version < 1 || version > VERSION || Get16(record + 6) != RECORD_SIZE)
        return false;
    if (Get32(record + 12) != Crc32(record + 16, RECORD_SIZE - 16))
        return false;
    Settings s{};
    s.sequence = Get32(record + 8);
    s.layout = record[16];
    s.defaultSlot = record[17];
    s.timeoutSeconds = Get16(record + 18);
    if (!chip.IsLayoutValid(s.layout) || s.timeoutSeconds > MAX_TIMEOUT || (s.defaultSlot != 0 && !chip.IsShown(s.layout, s.defaultSlot)))
        return false;
    for (size_t n = 0; n < s.names.size(); n++) {
        const uint8_t *field = record + OFFSET_NAMES + n * NAME_FIELD;
        if (field[NAME_FIELD - 1] != 0)
            return false;
        for (int i = 0; i < NAME_LENGTH && field[i]; i++) {
            if (field[i] < 0x20 || field[i] > 0x7E)
                return false;
            s.names[n][static_cast<size_t>(i)] = static_cast<char>(field[i]);
        }
        std::memcpy(s.hashes[n].data(), record + OFFSET_HASHES + n * RECORDED_HASH_BYTES, RECORDED_HASH_BYTES);
    }
    if (version == 2 && !DecodeNetwork(record, &s.network))
        return false;
    for (uint32_t i = version == 2 ? RESERVED_FROM_2 : RESERVED_FROM; i < RECORD_SIZE; i++) {
        if (record[i] != 0)  // a later version's fields: not this version's record
            return false;
    }
    *settings = s;
    return true;
}

void EncodeEnvelope(const Settings &settings, uint32_t generation, uint8_t *slot, bool otherSlotOmos, const Backup *backup)
{
    std::memset(slot, 0xFF, ENVELOPE_SIZE);
    Settings copy = settings;
    copy.sequence = generation;
    uint8_t *payload = slot + ENVELOPE_PAYLOAD;
    Encode(copy, payload);
    Put32(slot + 0x00, ENVELOPE_MAGIC);
    Put16(slot + 0x04, ENVELOPE_VERSION);
    Put16(slot + 0x06, ENVELOPE_HEADER);
    Put32(slot + 0x08, generation);
    Put16(slot + 0x0C, RECORD_SIZE);
    Put16(slot + 0x0E, static_cast<uint16_t>((otherSlotOmos ? FLAG_OTHER_SLOT_OMOS : 0) | (backup ? FLAG_EEPROM : 0)));
    Put32(slot + 0x10, Crc32(payload, RECORD_SIZE));
    if (backup) {
        std::memcpy(slot + ENVELOPE_EEPROM, backup->data(), ENVELOPE_EEPROM_SIZE);
        Put32(slot + 0x14, Crc32(backup->data(), ENVELOPE_EEPROM_SIZE));
    } else {
        Put32(slot + 0x14, 0xFFFFFFFF);
    }
    Put32(slot + 0x3C, Crc32(slot, 0x3C));
    slot[ENVELOPE_COMMIT] = COMMITTED;
}

bool DecodeEnvelope(const uint8_t *slot, const chip::Chip &chip, Settings *settings, uint16_t *flagsOut, Backup *backup)
{
    if (slot[ENVELOPE_COMMIT] != COMMITTED)  // not committed (FF) or torn
        return false;
    if (Get32(slot) != ENVELOPE_MAGIC || Get16(slot + 0x04) != ENVELOPE_VERSION || Get16(slot + 0x06) != ENVELOPE_HEADER)
        return false;
    if (Get32(slot + 0x3C) != Crc32(slot, 0x3C) || !AllFF(slot + 0x18, 0x3C - 0x18))
        return false;
    uint16_t length = Get16(slot + 0x0C), flags = Get16(slot + 0x0E);
    if (length != RECORD_SIZE || (flags & ~(FLAG_EEPROM | FLAG_OTHER_SLOT_OMOS)) != 0)  // format 1 payloads are one record
        return false;
    const uint8_t *payload = slot + ENVELOPE_PAYLOAD;
    if (Get32(slot + 0x10) != Crc32(payload, length) || !AllFF(payload + length, ENVELOPE_PAYLOAD_MAX - length))
        return false;
    if ((flags & FLAG_EEPROM) != 0) {
        if (Get32(slot + 0x14) != Crc32(slot + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE))
            return false;
    } else if (Get32(slot + 0x14) != 0xFFFFFFFF || !AllFF(slot + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE)) {
        return false;
    }
    if (!AllFF(slot + ENVELOPE_EEPROM + ENVELOPE_EEPROM_SIZE, ENVELOPE_COMMIT - ENVELOPE_EEPROM - ENVELOPE_EEPROM_SIZE))
        return false;
    Settings s{};
    if (!Decode(payload, chip, &s))
        return false;
    s.sequence = Get32(slot + 0x08);  // the envelope's generation counts; the record's own number is not used
    *settings = s;
    if (flagsOut)
        *flagsOut = flags;
    if (backup && (flags & FLAG_EEPROM) != 0)
        std::memcpy(backup->data(), slot + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE);
    return true;
}

namespace {

// Both slots as Load sees them (the whole slot: an envelope's checks cover every byte of both of slot A's sectors).
chip::Result ReadSlots(chip::Chip &chip, std::vector<uint8_t> *a, std::vector<uint8_t> *b)
{
    uint32_t size = chip.SettingsEnvelope() ? chip.SettingsSlotSize() : RECORD_SIZE;
    std::array<uint32_t, 2> slots = chip.SettingsSlots();
    a->assign(size, 0xFF);
    b->assign(size, 0xFF);
    if (chip::Result r = chip.Read(slots[0], a->data(), size); r != chip::Result::OK)
        return r;
    return chip.Read(slots[1], b->data(), size);
}

// The fields a later format keeps, from its record (whole: its CRC was right).
void ReadNewerFields(const uint8_t *record, uint32_t size, const chip::Chip &chip, Loaded *loaded)
{
    if (size < RESERVED_FROM)
        return;
    loaded->newerWriter.fill(0);
    for (int i = 0; i < WRITER_LENGTH && record[OFFSET_WRITER + i] != 0; i++) {
        char c = static_cast<char>(record[OFFSET_WRITER + i]);
        if ((c < '0' || c > '9') && c != '.') {  // not a version: the format uses the field for something else
            loaded->newerWriter.fill(0);
            break;
        }
        loaded->newerWriter[static_cast<size_t>(i)] = c;
    }
    loaded->newerLayoutKnown = chip.IsLayoutValid(record[16]);
    loaded->newerLayout = loaded->newerLayoutKnown ? record[16] : 0;
    loaded->newerUnfinished = 0;
    for (uint32_t s = 0; s < 7; s++) {
        if (std::memcmp(record + OFFSET_HASHES + s * RECORDED_HASH_BYTES, UNFINISHED_MARK, RECORDED_HASH_BYTES) == 0)
            loaded->newerUnfinished |= static_cast<uint8_t>(1u << s);
    }
}

// The backup of a newer copy in slot: readable while the envelope around the newer record is this version's.
NewerBackup ReadNewerBackup(const uint8_t *slot, Backup *backup)
{
    if (Get16(slot + 0x04) != ENVELOPE_VERSION)
        return NewerBackup::UNKNOWN;
    if ((Get16(slot + 0x0E) & FLAG_EEPROM) == 0)
        return NewerBackup::NONE;
    if (Get32(slot + 0x14) != Crc32(slot + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE))
        return NewerBackup::UNKNOWN;
    std::memcpy(backup->data(), slot + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE);
    return NewerBackup::READABLE;
}

// The version of the record at record (available bytes long) when a newer OMOS wrote it whole, else 0. A torn or damaged one
// is not newer: its CRC is wrong.
uint16_t NewerRecord(const uint8_t *record, uint32_t available)
{
    uint16_t version = Get16(record + 4), size = Get16(record + 6);
    if (Get32(record) != MAGIC || version <= VERSION || size <= 16 || size > available)
        return 0;
    return Get32(record + 12) == Crc32(record + 16, size - 16u) ? version : 0;
}

// The same for the slot at address, whose first bytes ReadSlots gave: a newer envelope, or a newer record in one of ours.
// *loaded gets the fields it keeps.
chip::Result NewerVersion(chip::Chip &chip, uint32_t address, const std::vector<uint8_t> &bytes, uint16_t *version, Loaded *loaded)
{
    *version = 0;
    const uint8_t *slot = bytes.data();
    if (!chip.SettingsEnvelope()) {
        if (Get32(slot) != MAGIC || Get16(slot + 4) <= VERSION)
            return chip::Result::OK;
        std::vector<uint8_t> whole(chip.SettingsSlotSize());  // a newer record may be longer than ours
        if (chip::Result r = chip.Read(address, whole.data(), static_cast<uint32_t>(whole.size())); r != chip::Result::OK)
            return r;
        *version = NewerRecord(whole.data(), static_cast<uint32_t>(whole.size()));
        if (*version != 0)
            ReadNewerFields(whole.data(), Get16(whole.data() + 6), chip, loaded);
        return chip::Result::OK;
    }
    if (slot[ENVELOPE_COMMIT] != COMMITTED || Get32(slot) != ENVELOPE_MAGIC || Get32(slot + 0x3C) != Crc32(slot, 0x3C))
        return chip::Result::OK;
    const uint8_t *record = slot + ENVELOPE_PAYLOAD;
    uint16_t size = Get16(record + 6);
    if (Get16(slot + 0x04) > ENVELOPE_VERSION)
        *version = Get16(slot + 0x04);
    else
        *version = NewerRecord(record, ENVELOPE_PAYLOAD_MAX);
    if (*version != 0 && Get32(record) == MAGIC && size > 16 && size <= ENVELOPE_PAYLOAD_MAX && Get32(record + 12) == Crc32(record + 16, size - 16u))
        ReadNewerFields(record, size, chip, loaded);
    return chip::Result::OK;
}

}  // namespace

chip::Result Load(chip::Chip &chip, Loaded *loaded)
{
    std::vector<uint8_t> a, b;
    if (chip::Result r = ReadSlots(chip, &a, &b); r != chip::Result::OK)
        return r;
    loaded->newerWriter.fill(0);
    loaded->newerLayoutKnown = false;
    loaded->newerLayout = loaded->newerUnfinished = 0;
    loaded->newerBackup = NewerBackup::NONE;
    loaded->newerBackupImage.fill(0xFF);
    // The newest one's fields are read last and stay (the generation is at 8 in an envelope, and in a record on its own).
    loaded->newestIsA = false;
    for (bool toB : {false, true}) {
        if (chip::Result r = NewerVersion(chip, chip.SettingsSlots()[toB], toB ? b : a, toB ? &loaded->newerB : &loaded->newerA, loaded);
            r != chip::Result::OK)
            return r;
    }
    if (loaded->Newer()) {
        loaded->newestIsA = loaded->newerA != 0 && (loaded->newerB == 0 || IsNewer(Get32(a.data() + 8), Get32(b.data() + 8)));
        if (loaded->newestIsA && loaded->newerB != 0) {
            loaded->newerWriter.fill(0);
            loaded->newerLayoutKnown = false;
            loaded->newerLayout = loaded->newerUnfinished = 0;
            if (chip::Result r = NewerVersion(chip, chip.SettingsSlots()[0], a, &loaded->newerA, loaded); r != chip::Result::OK)
                return r;
        }
        if (chip.SettingsEnvelope())
            loaded->newerBackup = ReadNewerBackup(loaded->newestIsA ? a.data() : b.data(), &loaded->newerBackupImage);
    }
    Settings sa{}, sb{};
    uint16_t flagsA = 0, flagsB = 0;
    Backup backupA{}, backupB{};
    bool envelope = chip.SettingsEnvelope();
    loaded->goodA = envelope ? DecodeEnvelope(a.data(), chip, &sa, &flagsA, &backupA) : Decode(a.data(), chip, &sa);
    loaded->goodB = envelope ? DecodeEnvelope(b.data(), chip, &sb, &flagsB, &backupB) : Decode(b.data(), chip, &sb);
    loaded->sameGeneration = loaded->goodA && loaded->goodB && sa.sequence == sb.sequence;
    loaded->contentsA = ContentsOf(a.data(), static_cast<uint32_t>(a.size()));
    loaded->contentsB = ContentsOf(b.data(), static_cast<uint32_t>(b.size()));
    // Foreign only on the envelope's chips, and only when no good copy in the other slot declares this one OMOS's.
    loaded->foreignA = envelope && loaded->contentsA == Contents::FOREIGN && !(loaded->goodB && (flagsB & FLAG_OTHER_SLOT_OMOS));
    loaded->foreignB = envelope && loaded->contentsB == Contents::FOREIGN && !(loaded->goodA && (flagsA & FLAG_OTHER_SLOT_OMOS));
    if (loaded->goodA && (!loaded->goodB || !IsNewer(sb.sequence, sa.sequence))) {
        loaded->settings = sa;
        loaded->source = Source::COPY_A;
    } else if (loaded->goodB) {
        loaded->settings = sb;
        loaded->source = Source::COPY_B;
    } else {
        loaded->settings = Defaults(chip, Banks::FOUND);
        loaded->source = Source::DEFAULTS;
    }
    loaded->backup = false;
    loaded->backupImage.fill(0xFF);
    loaded->backupConflict = false;
    loaded->backupResidual = false;
    if (envelope) {
        bool hasA = loaded->goodA && (flagsA & FLAG_EEPROM) != 0, hasB = loaded->goodB && (flagsB & FLAG_EEPROM) != 0;
        loaded->backupConflict = loaded->sameGeneration && (hasA != hasB || (hasA && backupA != backupB));
        if (loaded->source == Source::COPY_A && hasA) {
            loaded->backup = true;
            loaded->backupImage = backupA;
        } else if (loaded->source == Source::COPY_B && hasB) {
            loaded->backup = true;
            loaded->backupImage = backupB;
        }
        // Bytes left in the backup area of a slot that is not the copy taken and not another firmware's.
        auto leftIn = [&](const std::vector<uint8_t> &slot, bool foreign) {
            return !foreign && !AllFF(slot.data() + ENVELOPE_EEPROM, ENVELOPE_EEPROM_SIZE);
        };
        if (!loaded->backup) {
            loaded->backupResidual = (loaded->source != Source::COPY_A && leftIn(a, loaded->foreignA)) ||
                                     (loaded->source != Source::COPY_B && leftIn(b, loaded->foreignB));
        }
    }
    return chip::Result::OK;
}

Settings Usable(const Loaded &loaded)
{
    if (!loaded.Newer())
        return loaded.settings;
    Settings s{};
    s.sequence = loaded.settings.sequence;
    s.layout = loaded.newerLayoutKnown ? loaded.newerLayout : loaded.settings.layout;
    for (uint8_t slot = 3; slot <= 9; slot++) {
        if (loaded.newerUnfinished & (1u << (slot - 3)))
            MarkUnfinished(&s, slot);
    }
    return s;
}

namespace {

// What a save does with the EEPROM backup.
enum class BackupPlan : uint8_t {
    KEEP,   // the newest good copy's, byte for byte (none: none)
    SET,    // the image given
    CLEAR,  // none
};

// One copy written as Save describes, from the state Load gave (now).
chip::Result SaveCopy(chip::Chip &chip, const Loaded &now, const Settings &settings, uint32_t *written, bool replaceForeign,
                      BackupPlan plan, const Backup *image)
{
    // The slot that does not hold the newest good copy (A when neither is good). In a reset of a newer OMOS's settings, the slot without
    // them (without the newest): they stay in charge until the new copy is whole, never an out-of-date older one.
    std::array<uint32_t, 2> slots = chip.SettingsSlots();
    bool toB = now.Newer() ? now.newestIsA : now.source == Source::COPY_A;
    uint32_t target = toB ? slots[1] : slots[0];
    if ((toB ? now.foreignB : now.foreignA) && !replaceForeign)
        return chip::Result::FOREIGN_DATA;
    // The new copy declares the other slot OMOS's unless that slot holds another firmware's data the owner did not release.
    bool otherSlotOmos = !(toB ? now.foreignA : now.foreignB) || replaceForeign;
    uint32_t generation = now.source == Source::DEFAULTS ? 1 : now.settings.sequence + 1;
    if (!chip.SettingsEnvelope()) {
        Settings copy = settings;
        copy.sequence = generation;
        uint8_t record[RECORD_SIZE];
        Encode(copy, record);
        if (chip::Result r = chip.EraseSector(target); r != chip::Result::OK)
            return r;
        if (chip::Result r = chip.Program(target, record, RECORD_SIZE); r != chip::Result::OK)
            return r;
        if (chip::Result r = chip.Verify(target, record, RECORD_SIZE); r != chip::Result::OK)
            return r;
    } else {
        uint32_t size = chip.SettingsSlotSize();
        std::vector<uint8_t> slot(size);
        const Backup *backup = plan == BackupPlan::SET ? image : plan == BackupPlan::KEEP && now.backup ? &now.backupImage : nullptr;
        EncodeEnvelope(settings, generation, slot.data(), otherSlotOmos, backup);
        // Each erase sector of the slot on its own (slot A: two 8 KiB erases, never one 16 KiB erase), each read back FF.
        if (chip::Result r = chip.EraseRange(target, size); r != chip::Result::OK)
            return r;
        // Everything but the commit byte (FF bytes are skipped), checked, then the commit byte, then the whole copy.
        if (chip::Result r = chip.Program(target, slot.data(), ENVELOPE_COMMIT); r != chip::Result::OK)
            return r;
        if (chip::Result r = chip.Verify(target, slot.data(), ENVELOPE_COMMIT); r != chip::Result::OK)
            return r;
        uint8_t commit = 0;
        if (chip::Result r = chip.Read(target + ENVELOPE_COMMIT, &commit, 1); r != chip::Result::OK)
            return r;
        if (commit != 0xFF)
            return chip::Result::MISMATCH;
        if (chip::Result r = chip.Program(target + ENVELOPE_COMMIT, &slot[ENVELOPE_COMMIT], 1); r != chip::Result::OK)
            return r;
        std::vector<uint8_t> back(size);
        if (chip::Result r = chip.Read(target, back.data(), size); r != chip::Result::OK)
            return r;
        Settings check{};
        if (back != slot || !DecodeEnvelope(back.data(), chip, &check))
            return chip::Result::MISMATCH;
    }
    if (written)
        *written = target;
    return chip::Result::OK;
}

}  // namespace

chip::Result Save(chip::Chip &chip, const Settings &settings, uint32_t *written, bool replaceForeign, bool replaceNewer)
{
    Loaded now{};
    if (chip::Result r = Load(chip, &now); r != chip::Result::OK)
        return r;
    if (now.Newer() && !replaceNewer)
        return chip::Result::NEWER_SETTINGS;
    if (now.backupConflict)  // which backup to carry forward is the owner's to settle, by a removal
        return chip::Result::BACKUP_CONFLICT;
    // A newer OMOS's backup is kept when it can be read. One in an older copy beside it may be one that OMOS removed: it does not come back.
    BackupPlan plan = !now.Newer() ? BackupPlan::KEEP : now.newerBackup == NewerBackup::READABLE ? BackupPlan::SET : BackupPlan::CLEAR;
    return SaveCopy(chip, now, settings, written, replaceForeign, plan, &now.newerBackupImage);
}

chip::Result StoreBackup(chip::Chip &chip, const Backup &image, bool replace, bool *unchanged, uint32_t *written)
{
    if (unchanged)
        *unchanged = false;
    if (!chip.SettingsEnvelope())
        return chip::Result::UNSUPPORTED;
    bool blank = true, zero = true;
    for (uint8_t byte : image) {
        blank = blank && byte == 0xFF;
        zero = zero && byte == 0x00;
    }
    if (blank || zero)
        return chip::Result::NOT_USABLE;
    Loaded now{};
    if (chip::Result r = Load(chip, &now); r != chip::Result::OK)
        return r;
    if (now.Newer())
        return chip::Result::NEWER_SETTINGS;
    if (now.backupConflict)
        return chip::Result::BACKUP_CONFLICT;
    if (now.backup && now.backupImage == image) {
        if (unchanged)
            *unchanged = true;
        return chip::Result::OK;
    }
    if (now.backup && !replace)
        return chip::Result::BACKUP_DIFFERS;
    // The current settings, unchanged; the target slot's foreign data was settled by the settings saves before (an
    // unreleased one refuses here as FOREIGN_DATA).
    return SaveCopy(chip, now, now.settings, written, false, BackupPlan::SET, &image);
}

chip::Result RemoveBackup(chip::Chip &chip, Removal *removal)
{
    Removal report{};
    if (removal)
        *removal = report;
    if (!chip.SettingsEnvelope())
        return chip::Result::UNSUPPORTED;
    Loaded now{};
    if (chip::Result r = Load(chip, &now); r != chip::Result::OK)
        return r;
    if (now.Newer())
        return chip::Result::NEWER_SETTINGS;
    if (!now.backup && !now.backupConflict && !now.backupResidual) {
        report.nothingToRemove = true;
        if (removal)
            *removal = report;
        return chip::Result::OK;
    }
    // Step 1: a copy of the settings without the backup, verified (Save's checks), in the slot the newest copy is not in.
    if (now.backup || now.backupConflict) {
        if (chip::Result r = SaveCopy(chip, now, now.settings, &report.written, false, BackupPlan::CLEAR, nullptr); r != chip::Result::OK) {
            if (removal)
                *removal = report;
            return r;
        }
        report.saved = true;
        if (chip::Result r = Load(chip, &now); r != chip::Result::OK)
            return r;
        if (now.backup) {  // the copy just written must be the newest, without a backup
            if (removal)
                *removal = report;
            return chip::Result::MISMATCH;
        }
    }
    // Step 2: every other slot of OMOS's that is not erased, erased (each sector read back FF by EraseRange).
    std::array<uint32_t, 2> slots = chip.SettingsSlots();
    for (int i = 0; i < 2; i++) {
        bool active = now.source == (i == 0 ? Source::COPY_A : Source::COPY_B);
        Contents contents = i == 0 ? now.contentsA : now.contentsB;
        bool foreign = i == 0 ? now.foreignA : now.foreignB;
        if (active || contents == Contents::ERASED || foreign)
            continue;
        if (chip::Result r = chip.EraseRange(slots[static_cast<size_t>(i)], chip.SettingsSlotSize()); r != chip::Result::OK) {
            if (removal)
                *removal = report;
            return r;
        }
        report.erased++;
    }
    if (removal)
        *removal = report;
    // Step 3: checked from the flash again.
    Loaded after{};
    if (chip::Result r = Load(chip, &after); r != chip::Result::OK)
        return r;
    if (after.backup || after.backupConflict || after.backupResidual)
        return chip::Result::MISMATCH;
    for (int i = 0; i < 2; i++) {
        bool active = after.source == (i == 0 ? Source::COPY_A : Source::COPY_B);
        Contents contents = i == 0 ? after.contentsA : after.contentsB;
        bool foreign = i == 0 ? after.foreignA : after.foreignB;
        if (!active && !foreign && contents != Contents::ERASED)
            return chip::Result::MISMATCH;
    }
    return chip::Result::OK;
}

}  // namespace omos::settings
