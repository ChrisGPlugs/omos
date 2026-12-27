// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// OMOS's settings in the chip's flash (docs/settings_format.md): two copies, one in each of the chip's two settings slots.
// On the Xenium each slot holds a 16 KiB envelope (slot A: 0x1F8000 + 0x1FA000, slot B: 0x1FC000; settings addendum
// v0.2) around the settings record, committed by its last byte; on the Aladdin the record sits at the start of each
// 4 KiB sector (0x07E000, 0x07F000). A write goes to the slot that does not hold the newest good copy, so a power cut
// during it leaves the other copy whole; a read takes the newest good copy, and the defaults when neither is good, and
// never writes. tools/omos_settings.py writes the same formats for the packer.
#pragma once

#include <array>
#include <cstdint>

#include "../chip/chip.hpp"

namespace omos::settings {

constexpr uint32_t MAGIC = 0x54534D4F;  // "OMST"
constexpr uint16_t VERSION = 2;         // the newest record read; written only when it is needed, else 1 (Encode)
constexpr uint16_t RECORD_SIZE = 512;
constexpr int NAME_LENGTH = 31;         // characters, without the terminating zero
constexpr int RECORDED_HASH_BYTES = 16; // the first half of a bank's SHA-256, recorded when OMOS (or the packer) wrote it
constexpr uint16_t MAX_TIMEOUT = 60;    // seconds
constexpr uint16_t DEFAULT_TIMEOUT = 5;
constexpr int WRITER_LENGTH = 12;       // the field naming the OMOS that wrote a record ("0.3.0"); 0 in version 1

// The Xenium's envelope (docs/settings_format.md): offsets inside a 16 KiB slot, little-endian.
constexpr uint32_t ENVELOPE_MAGIC = 0x45534D4F;  // "OMSE"
constexpr uint16_t ENVELOPE_VERSION = 1, ENVELOPE_HEADER = 64;
constexpr uint32_t ENVELOPE_SIZE = 0x4000;
constexpr uint32_t ENVELOPE_PAYLOAD = 0x0040, ENVELOPE_PAYLOAD_MAX = 0x3DC0;  // the settings record, then FF
constexpr uint32_t ENVELOPE_EEPROM = 0x3E00, ENVELOPE_EEPROM_SIZE = 256;      // the EEPROM backup (FF when absent)
constexpr uint32_t ENVELOPE_COMMIT = 0x3FFF;                                  // 0x00 committed, written last
constexpr uint8_t COMMITTED = 0x00;
constexpr uint16_t FLAG_EEPROM = 0x0001;
// The other slot is OMOS's: it was erased or OMOS's, or the owner agreed to replace what it held, when this copy was
// written. A torn OMOS write there then cannot be mistaken for another firmware's data.
constexpr uint16_t FLAG_OTHER_SLOT_OMOS = 0x0002;

// A copy of the console's EEPROM kept in the envelope (OMOS EEPROM backup design v2): stored only when the owner asks,
// carried forward byte for byte by every later save, never shown or logged. Its bytes are opaque here: whether they make
// a usable EEPROM is the caller's check (src/eeprom's Validate), done before StoreBackup and for the "usable" label.
using Backup = std::array<uint8_t, ENVELOPE_EEPROM_SIZE>;

// The network's settings (record version 2). A console whose owner changed none of them keeps a version 1 record, which 0.1.x reads.
constexpr int HOST_LENGTH = 63;  // characters of the time server's name, without the terminating zero
struct Network {
    bool webServer = false;
    bool fixedAddress = false;                     // the five below are used instead of the hard disk's settings or DHCP
    std::array<uint8_t, 4> address{}, mask{}, gateway{}, dns1{}, dns2{};
    std::array<char, HOST_LENGTH + 1> timeServer{};  // "": the default
    bool operator==(const Network &) const = default;
};
// Whether address and mask can be a console's (an address of its own, a mask of leading ones), and text can be a host's name or address.
[[nodiscard]] bool IsAddressUsable(const std::array<uint8_t, 4> &address, const std::array<uint8_t, 4> &mask);
[[nodiscard]] bool IsHostName(const char *text);

struct Settings {
    uint32_t sequence = 0;                 // the copy's number: the newer of two good copies has the higher one
    uint8_t layout = 0;                    // the chip's layout (the Xenium's xenium::Layout bits; 0 on the Aladdin)
    uint8_t defaultSlot = 0;               // the bank booted automatically (shown by the layout); 0: none
    uint16_t timeoutSeconds = DEFAULT_TIMEOUT;  // how long a button can stop the automatic boot
    std::array<std::array<char, NAME_LENGTH + 1>, 7> names{};  // slots 3-9, zero-terminated ASCII
    std::array<std::array<uint8_t, RECORDED_HASH_BYTES>, 7> hashes{};  // slots 3-9: SHA-256 (first 16 bytes) as written; all zero: none
    Network network;
};

// The recorded hash of slot (3-9): false when none is recorded.
[[nodiscard]] bool RecordedHash(const Settings &settings, uint8_t slot, const uint8_t **hash);
void RecordHash(Settings *settings, uint8_t slot, const uint8_t *sha256);  // nullptr: forget it

// The unfinished mark (decision 62): this text in the slot's hash field while its bank is being changed. A bank that has it
// was not finished (the power went, or the flash failed): it must be written again or erased, and is never booted. It is
// no hash: RecordedHash says none. RecordHash clears it.
constexpr char UNFINISHED_MARK[RECORDED_HASH_BYTES + 1] = "OMOS-UNFINISHED!";
[[nodiscard]] bool IsUnfinished(const Settings &settings, uint8_t slot);
void MarkUnfinished(Settings *settings, uint8_t slot);

// Two more reserved texts in the hash field (decision 65, docs/bank_sizes.md section 6). Like the unfinished mark they are no hash, and
// RecordHash clears them.
//   no record: a settings reset left the slot out of the list. Its data is still in the flash; the space is free for new images.
//   found: the settings were missing or damaged, so nothing is known of what the slot holds. Listed and bootable; a plan that uses its
//   space names it. Naming it (Rename) makes it an ordinary bank without a hash. On an empty bank it means nothing.
constexpr char NO_RECORD_MARK[RECORDED_HASH_BYTES + 1] = "OMOS-NO-RECORD!!";
constexpr char FOUND_MARK[RECORDED_HASH_BYTES + 1] = "OMOS-FOUND-BANK!";
[[nodiscard]] bool HasNoRecord(const Settings &settings, uint8_t slot);
[[nodiscard]] bool IsFound(const Settings &settings, uint8_t slot);

// Every setting at its default, with a mark on the banks of the default layout. TSOP_ONLY: after a settings reset, only the console's own
// flash is left in the list. FOUND: the settings are missing.
enum class Banks : uint8_t { TSOP_ONLY, FOUND };
[[nodiscard]] Settings Defaults(const chip::Chip &chip, Banks banks);

// The name of slot (3-9), or "".
[[nodiscard]] const char *NameOf(const Settings &settings, uint8_t slot);
void SetName(Settings *settings, uint8_t slot, const char *name);
// The owner names a bank: SetName, and a found bank becomes an ordinary one (not with an empty name).
void Rename(Settings *settings, uint8_t slot, const char *name);

// The OMOS version a version 2 record names as its writer; a title sets it at its start.
inline const char *writer = "";

// The record's bytes (RECORD_SIZE; version 1 while the network's settings are the defaults), and back; Decode checks the magic, version, size, CRC and every field's range (the
// layout and the default bank against chip's banks).
void Encode(const Settings &settings, uint8_t *record);
[[nodiscard]] bool Decode(const uint8_t *record, const chip::Chip &chip, Settings *settings);
[[nodiscard]] uint32_t Crc32(const uint8_t *data, uint32_t length);

// An envelope (ENVELOPE_SIZE bytes) holding settings as generation, committed, with backup (nullptr: absent); and back:
// Decode's checks, then every envelope rule (header, lengths, CRCs, flags, FF padding, the commit byte). *flags gets the
// flags, *backup the backup's bytes when FLAG_EEPROM is set.
void EncodeEnvelope(const Settings &settings, uint32_t generation, uint8_t *slot, bool otherSlotOmos = true, const Backup *backup = nullptr);
[[nodiscard]] bool DecodeEnvelope(const uint8_t *slot, const chip::Chip &chip, Settings *settings, uint16_t *flags = nullptr,
                                  Backup *backup = nullptr);

// What a slot holds, for the consent rules (settings addendum v0.2, 5.1): erased, OMOS's (an envelope or record, good or
// not), or another firmware's data, which OMOS never overwrites without the owner's yes.
enum class Contents : uint8_t { ERASED, OMOS, FOREIGN };

// What Load found.
enum class Source : uint8_t {
    COPY_A,    // the newest good copy was slot A's
    COPY_B,
    DEFAULTS,  // neither copy is good: Defaults(Banks::FOUND)
};
// The EEPROM backup in a newer OMOS's copy.
enum class NewerBackup : uint8_t {
    NONE,      // its envelope is this version's and holds none
    READABLE,  // this version's envelope with a backup whose CRC matched: a reset keeps it (decision 48)
    UNKNOWN,   // the envelope cannot be read, or the backup is damaged: a reset loses it
};
struct Loaded {
    Settings settings;
    Source source;
    bool goodA, goodB;          // which copies were good
    bool sameGeneration;        // both good with the same generation (OMOS never writes that): A was taken
    Contents contentsA, contentsB;
    // A slot holding data that is neither erased nor OMOS's, and that no good copy declares OMOS's (FLAG_OTHER_SLOT_OMOS):
    // another firmware's, which a write may replace only with the owner's yes.
    bool foreignA, foreignB;
    // A slot holding a whole copy in a newer OMOS's format: its version, else 0. Its settings cannot be read, so the
    // settings above may be out of date; nothing is saved over it (NEWER_SETTINGS) and nothing auto-boots.
    uint16_t newerA = 0, newerB = 0;
    // What such a copy says in the fields every later format keeps (docs/settings_format.md, "A newer version"): the OMOS that wrote it
    // ("" when it does not say), its bank layout, and the slots with the unfinished mark (bit 0: slot 3).
    std::array<char, WRITER_LENGTH + 1> newerWriter{};
    bool newerLayoutKnown = false;
    uint8_t newerLayout = 0, newerUnfinished = 0;
    NewerBackup newerBackup = NewerBackup::NONE;
    Backup newerBackupImage{};    // when READABLE; never shown or logged
    bool newestIsA = false;       // the newer copy to go by is slot A's (both slots may hold one)
    [[nodiscard]] bool Newer() const { return newerA != 0 || newerB != 0; }
    // The EEPROM backup (envelope chips only).
    bool backup = false;          // the copy taken holds one (its CRC matched); backupImage has its bytes
    Backup backupImage{};         // never shown or logged
    bool backupConflict = false;  // both copies good with the same generation, their backups differ (or one has none)
    // The copy taken holds no backup, yet a slot that is not another firmware's still has bytes in its backup area: an
    // unfinished removal (design 3.3) or an interrupted store. Never taken back; RemoveBackup finishes the removal.
    bool backupResidual = false;
};
[[nodiscard]] chip::Result Load(chip::Chip &chip, Loaded *loaded);
// The settings to work with: Loaded::settings, but with a newer OMOS's copy on the chip only what that copy says for certain (its bank
// layout when known, its unfinished marks): an older copy's names, hashes and auto-boot bank may be out of date.
[[nodiscard]] Settings Usable(const Loaded &loaded);
// Writes settings as a new copy (sequence = the newest good copy's + 1) into the slot not holding that copy (A when neither
// is good): erase its sectors, program all but the commit byte, verify, commit, verify the whole copy. The other slot is
// never touched. A target slot holding another firmware's data is refused (FOREIGN_DATA) unless replaceForeign: the
// owner agreed to replace it. *written gets the slot used. The newest good copy's EEPROM backup, if any, goes into the new
// copy byte for byte; with conflicting backups (Loaded::backupConflict) nothing is written (BACKUP_CONFLICT): only
// RemoveBackup may end that. With a newer OMOS's copy in either slot nothing is written (NEWER_SETTINGS), here and in
// StoreBackup and RemoveBackup, unless replaceNewer: the owner agreed to reset the settings. Then the
// copy goes into the slot without the newest newer copy, with that copy's backup when it can be read; install::ResetSettings erases the other slot.
[[nodiscard]] chip::Result Save(chip::Chip &chip, const Settings &settings, uint32_t *written = nullptr, bool replaceForeign = false,
                                bool replaceNewer = false);

// Stores image as the EEPROM backup (design 3.1) in one ordinary save of the current settings, read back and checked.
// The caller has the owner's yes and has checked the image (two agreeing reads, eeprom::Validate().Usable()); a blank or
// all-zero image is refused here too (NOT_USABLE). The same backup already stored: nothing is written, *unchanged true.
// A different one stored: refused (BACKUP_DIFFERS) unless replace, the owner's second yes. Conflicting copies:
// BACKUP_CONFLICT. Not on chips without the envelope (UNSUPPORTED).
[[nodiscard]] chip::Result StoreBackup(chip::Chip &chip, const Backup &image, bool replace, bool *unchanged = nullptr, uint32_t *written = nullptr);

// Removes the EEPROM backup from the chip (design 3.3; settings addendum 5.3); the console's EEPROM is not touched.
//   1. when the newest good copy holds a backup (or the copies conflict): an ordinary save of its settings without one;
//   2. every other slot that is not erased and not another firmware's: erased, each sector read back FF;
//   3. checked: the newest copy without a backup, the other slots erased (or another firmware's), no residual.
// Run again after an interruption it finishes the removal from step 2 (step 1 is skipped: the newest copy has none). The
// old backup is never taken back. Nothing to remove: OK with nothing written.
struct Removal {
    bool nothingToRemove = false;
    bool saved = false;       // step 1 wrote a copy without the backup
    uint32_t written = 0;     // ... in this slot
    int erased = 0;           // slots step 2 erased
};
[[nodiscard]] chip::Result RemoveBackup(chip::Chip &chip, Removal *removal = nullptr);

}  // namespace omos::settings
