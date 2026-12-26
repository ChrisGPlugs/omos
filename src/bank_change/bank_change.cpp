// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Changing a user bank safely (bank_change.hpp).

#include "bank_change.hpp"

#include <algorithm>

namespace omos::bank_change {

namespace {

constexpr uint32_t ERASE_STEP = 0x10000;  // erase in 64 KiB pieces (a Xenium's sector), so the progress keeps moving
constexpr uint32_t CHUNK = 0x4000;  // program and compare in 16 KiB pieces, reporting progress after each

}  // namespace

bool Mark(settings::Settings *settings, const std::vector<uint8_t> &slots)
{
    bool autoBoot = false;
    for (uint8_t slot : slots) {
        settings::SetName(settings, slot, "");
        settings::MarkUnfinished(settings, slot);
        autoBoot = autoBoot || settings->defaultSlot == slot;
    }
    if (autoBoot)
        settings->defaultSlot = 0;
    return autoBoot;
}

chip::Result Begin(chip::Chip &chip, settings::Settings *current, uint8_t slot, Consent consent, Begun *begun)
{
    return Begin(chip, current, std::vector<uint8_t>{slot}, consent, begun);
}

chip::Result Begin(chip::Chip &chip, settings::Settings *current, const std::vector<uint8_t> &slots, Consent consent, Begun *begun)
{
    *begun = Begun{};
    settings::Settings marked = *current;
    begun->autoBoot = Mark(&marked, slots);
    chip::Result saved = settings::Save(chip, marked, &begun->written, consent == Consent::REPLACE);
    begun->save = saved;
    settings::Loaded stored{};
    if (chip::Result r = settings::Load(chip, &stored); r != chip::Result::OK)
        return saved != chip::Result::OK ? saved : r;
    if (saved == chip::Result::OK) {
        begun->marked = true;
        *current = stored.settings;
        return chip::Result::OK;
    }
    if (saved == chip::Result::FOREIGN_DATA && consent != Consent::WITHOUT_MARK)
        return saved;
    bool mayGoOn = saved == chip::Result::FOREIGN_DATA || saved == chip::Result::BACKUP_CONFLICT || saved == chip::Result::NOT_QUALIFIED;
    bool autoBoots = std::find(slots.begin(), slots.end(), stored.settings.defaultSlot) != slots.end();
    return mayGoOn && !autoBoots ? chip::Result::OK : saved;
}

chip::Result EraseWithProgress(chip::Chip &chip, uint32_t offset, uint32_t size, const Progress &progress)
{
    for (uint32_t done = 0; done < size; done += ERASE_STEP) {
        if (progress)
            progress("ERASING", done, size);
        if (chip::Result r = chip.EraseRange(offset + done, std::min(ERASE_STEP, size - done)); r != chip::Result::OK)
            return r;
    }
    return chip::Result::OK;
}

chip::Result WriteImage(chip::Chip &chip, uint8_t slot, const std::vector<uint8_t> &image, const Progress &progress)
{
    const chip::Slot *bank = chip.FindSlot(slot);
    if (bank == nullptr || !chip.IsUserSlot(slot))
        return chip::Result::PROTECTED;
    if (image.size() != bank->size)
        return chip::Result::OUT_OF_RANGE;
    if (chip::Result r = EraseWithProgress(chip, bank->offset, bank->size, progress); r != chip::Result::OK)
        return r;
    for (uint32_t done = 0; done < bank->size; done += CHUNK) {
        if (chip::Result r = chip.Program(bank->offset + done, image.data() + done, CHUNK); r != chip::Result::OK)
            return r;
        if (progress)
            progress("WRITING", done + CHUNK, bank->size);
    }
    for (uint32_t done = 0; done < bank->size; done += CHUNK) {
        if (chip::Result r = chip.Verify(bank->offset + done, image.data() + done, CHUNK); r != chip::Result::OK)
            return r;
        if (progress)
            progress("CHECKING", done + CHUNK, bank->size);
    }
    return chip::Result::OK;
}

void RecordWritten(settings::Settings *current, uint8_t slot, const char *name, const uint8_t *sha256, const Begun &begun)
{
    settings::RecordHash(current, slot, sha256);
    settings::SetName(current, slot, name);
    if (begun.autoBoot)
        current->defaultSlot = slot;
}

void RecordErased(settings::Settings *current, uint8_t slot)
{
    settings::RecordHash(current, slot, nullptr);
    settings::SetName(current, slot, "");
    if (current->defaultSlot == slot)
        current->defaultSlot = 0;
}

}  // namespace omos::bank_change
