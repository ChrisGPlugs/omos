<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# 512 KiB and 1 MiB banks from the console

**Status: approved (2026-12-24), all questions answered (section 10), and built on the branch `omos/bank-sizes` (decision 68, which
supersedes 58). Tested in xemu; the hardware test is still to come.** What changed: OMOS picks the bank itself and moves images when it has to (sections 2 to 5).

The aim: write and boot 512 KiB and 1 MiB BIOS images on Xenium-family chips from the console, without losing a bank by surprise and
without a power cut leaving a bank that looks good and is not.

**The design in short**

- The owner picks a file. Its size decides the place: OMOS finds it, and nobody has to know which slots overlap.
- If there is room but in the wrong place, OMOS moves **one** 256 KiB image. One move is always enough (section 3).
- The whole plan is shown in plain words and asked once, with NO selected first. OMOS asks which images to remove only when there is not
  enough room.
- A name, a hash and auto-boot belong to the image, and move with it.
- A power cut leaves the original or a verified copy of a moved image, never neither.
- The settings format does not change, so 0.1.0 still reads the settings.
- The 1 MB Aladdin keeps its one 256 KiB bank and refuses other sizes.

## 1. How the layout works today

### The user megabyte

Banks 3-9 are views of the same flash, 0x000000-0x0FFFFF. The layout byte says which views are shown.

| Layout | Banks shown | Sizes |
|---:|---|---|
| 0 | 3, 4, 5, 6 | 4 x 256 KiB |
| 1 | 7, 5, 6 | 512 + 256 + 256 |
| 2 | 3, 4, 8 | 256 + 256 + 512 |
| 3 | 7, 8 | 2 x 512 |
| 4 | 9 | 1 MiB |

Any other value is invalid, and a settings copy holding one is not read.

### Where it is stored

In the 512-byte settings record ([`settings_format.md`](settings_format.md)), inside the envelope on a Xenium:

| Offset | Field | Note |
|---:|---|---|
| 16 | layout | the table above |
| 17 | default (auto-boot) bank | must be shown by the layout, or 0 |
| 32 | names of slots 3-9 | all seven always have room, shown or not |
| 256 | recorded hashes of slots 3-9 | the first 16 bytes of the SHA-256; all zero: none |

So the record already holds everything the larger banks need.

### Who uses it

| Part | Use | Ready for larger banks? |
|---|---|---|
| Driver (`src/xenium`) | `SLOTS`, `ListBanks`, `IsLayoutValid`; `SelectBank` takes 1-10 | Yes. It reads and writes the user megabyte through bank 9's window whatever the layout |
| Settings (`src/settings`) | stores and checks the layout | Yes |
| Manager list, boot, copy, erase, verify | the size comes from the slot | Yes, for a layout that already exists. Nothing changes `current.layout` |
| Manager file browser | the file must be exactly the selected bank's size | **No**: this is the 256 KiB limit in practice |
| Manager writes (`DoWrite`, `DoCopy`, `DoErase`) | flash first, settings after | **No**: see "Two weaknesses" |
| Boot path (OXOS 2BL) | reads bank 2 only, never the settings | Not affected. No OXOS change is needed |
| Flash tool | writes only the manager and boot bank, and keeps the settings. A settings reset returns to layout 0 | Mostly: a reset must leave only TSOP (section 6) |
| Packer (`omos_pack.py --layout`) | writes any layout | Yes |
| Aladdin driver | accepts layout 0 only, one user bank | Stays as it is |

### Every place that assumes 256 KiB

- `BrowsePress` and `LoadPlace` in `apps/manager/main.cpp` compare a file with the selected bank's size only.
- `DefaultBootable` and `BuildRows` trust that any shown bank that is not empty is whole.
- `scans[]` in the manager is kept per slot. After a write to slot 7, what it knows about 3 and 4 is out of date.
- Tests: `boot_512` and `boot_1m` run on the `xemu` profile only and use layouts the packer wrote. `write_hdd` expects a 512 KiB file to
  be refused. The Xenium manager tests start from layout 2.
- Texts: the README ("Bank sizes in 0.1.0"), decision 58, `testing.md`, and the limitations list in `licensing/publish_plan.md`.

The driver, the settings code and the flash guard have no 256 KiB assumption.

### Two weaknesses found

Both are fixed in 0.1.1, before this milestone:

1. **An interrupted write could be auto-booted in 0.1.0.** The bank was written first and the settings saved after. 0.1.1 marks the bank not
   finished and turns auto-boot off before touching it (decision 62, `src/bank_change/`). This design builds on that.
2. **An older manager would overwrite newer settings.** 0.1.1 refuses, says so and offers a reset (decision 63). 0.1.0 is published and
   still does it.

## 2. Where a new BIOS goes

START, then **ADD A BIOS**, from any row. The browser takes 256 KiB, 512 KiB and 1 MiB files on a Xenium.

| File | Goes into |
|---|---|
| 256 KiB | a free bank. One whose neighbour is used comes first, so that whole pairs stay free for 512 KiB images |
| 512 KiB | bank 7 (the space of 3 and 4) or 8 (5 and 6), whichever is wholly free; 7 when both are |
| 1 MiB | bank 9, if all four are free |

A bank is **free** when it was read and every byte is FF, when it is marked not finished, or when it has **no record** (after a settings
reset, section 6). A bank in the list is not free, even without a name or a hash. One listed as **found, no
record** (section 6) may be used, but only by a plan whose confirmation names it. A free 512 KiB or 1 MiB bank counts as two or four free ones.
Banks still being read are waited for.

**Space that still holds unrecorded data is used last.** Of the possible plans OMOS takes the one that erases the least of it, then the one
with the fewest moves, then the order in the table.

There are three outcomes:

1. **There is room in the right place.** The plan has one line, the write.
2. **There is room, but not in the right place.** Only possible for a 512 KiB file. The plan has one move and the write.
3. **There is not enough room.** The owner picks what to remove, then sees the plan.

### Replacing one image, and COPY

- **REPLACE THIS BIOS**, in a used bank's tools, is ADD with that image already picked for removal. A file of the same size takes the same
  bank. A file of another size goes through the placement rules above, with the replaced image's space counted as free: the plan may
  include a move, or ask for more images to remove.
- **Auto-boot stays on through a replacement, whatever the size.** If it was on the replaced image, the plan says "AUTO-BOOT MOVES TO THE
  NEW IMAGE". It is off while the bank is being written, as in every change (decision 62), and the last save, after the verify, points it
  at the new image's bank. A power cut or an error before that save leaves it off, and the new bank NOT FINISHED.
- **COPY** picks its place by the same rules, a move included, and does not ask for a target. When there is no room it is refused: a copy
  never removes an image.

### The plan, shown once

The move and the write, with NO selected first:

```
ADD "BIOS 512" (512 KB)?
  1  MOVE "BLUE OXOS" FROM SLOT 4 TO SLOT 6     AUTO-BOOT MOVES WITH IT
  2  WRITE "BIOS 512" INTO SLOT 7
NOTHING IS LOST.
  > NO, CHANGE NOTHING
    YES, DO IT
```

With a removal, the lost images come first and are named:

```
ADD "BIOS 1MB" (1 MB)?
  1  REMOVE "RED OXOS" (SLOT 3), (NO NAME) (SLOT 5), "PURPLE OXOS" (SLOT 6)
  2  WRITE "BIOS 1MB" INTO SLOT 9
3 IMAGES ARE LOST. AUTO-BOOT WAS ON "PURPLE OXOS": IT IS TURNED OFF.
  > NO, CHANGE NOTHING
    YES, REMOVE THEM AND WRITE
```

When a plan uses space that still holds data without a record, for a write or for a move, the same question says so and names the space:

```
ADD "BIOS 512" (512 KB)?
  1  WRITE "BIOS 512" INTO SLOT 7
THIS SPACE HOLDS DATA OMOS HAS NO RECORD OF; IT WILL BE ERASED: SLOT 3, SLOT 4
  > NO, CHANGE NOTHING
    YES, ERASE IT AND WRITE
```

There is no second question. If a step fails, the work stops there and a notice says what was done and what was not.

### Not enough room

A list of the images, their sizes and which one auto-boots. A ticks an image, and START goes on once enough is ticked. OMOS shows how much
is still needed ("PICK 256 KB MORE"). When only one choice exists (a 1 MiB file needs everything gone) the list is skipped and the plan
names them all. Nothing is ticked in advance.

Removing a 512 KiB or 1 MiB image removes all of it, and leaves empty 256 KiB banks where the new image does not go. Leftover pieces would
otherwise be listed as used banks.

### Refusals

All of these are checked before anything is written:

- Another size: "THIS FILE IS 300 KB: A BANK TAKES 256 KB, 512 KB OR 1 MB".
- The 1 MB Aladdin: "THIS FILE IS 512 KB: THE 1 MB ALADDIN HAS ONE 256 KB BANK".
- The settings cannot be saved (section 4): a plan with a move, a removal or another layout is refused, with the reason.
- The whole file is read and hashed in memory first. A read error leaves the flash untouched.

NO is selected first for every loss: overwriting a 256 KiB bank, copying over one and erasing one as well.

### Mirroring a small image: refused

A 256 KiB image repeated two or four times would boot from a larger bank. It gains nothing: it uses up two to four banks for the same BIOS,
and the bank's hash no longer matches the file. Files that are already 512 KiB or 1 MiB are written as they are.

## 3. Moving an image

### One move is always enough

The chip has four quarters in two halves. A 512 KiB image needs a whole half. If two quarters are free but not together, each half has one
free and one used, so moving one image to the other half frees a pair. A 1 MiB image needs all four, so moving cannot help. Neither can it
for 256 KiB. A model of every arrangement and every sensible removal (26 arrangements, 33 removals) agrees: **0 or 1 moves, and enough
free space is always enough.** A 512 KiB image never has to move.

**Which image moves.** Two always qualify. OMOS prefers, in order: one it has a record of (see below), one that is not the auto-boot image,
then the one whose move frees bank 7.

**Unrecorded data is never moved, but a confirmed plan may erase it.** There are two kinds:

- *Space without a record* (after a reset) is free, so nothing has to move out of it. The plan says that its data will be erased.
- *A bank in the list without a recorded hash* (0.1.0 lists such banks) may be half of a 512 KiB image that other firmware left. Moving half of it
  would break it without anyone noticing. If neither image that could move has a hash, OMOS shows the removal list instead of a move, and
  says why: "SLOT 4 (NO NAME) MAY BE HALF OF A LARGER IMAGE, SO OMOS DOES NOT MOVE IT. PICK WHAT TO REMOVE." The plan then names it as lost.

### The steps

The example: a 512 KiB file; 3 is free, 4 holds BLUE, 5 holds GREEN, 6 is free. BLUE goes from 4 to 6, the new image into 7.

| Step | Bank 6 (new place) | Bank 4 (old place) | Settings say |
|---|---|---|---|
| 1. First save | free | BLUE | 6 not finished; BLUE is in 4 |
| 2. Copy 4 to 6, compare every byte | being written | BLUE | the same |
| 3. **The switch**, one save | BLUE, verified | BLUE, the old copy | BLUE is in 6, with its name, hash and auto-boot; 3 and 4 not finished |
| 4. Erase 3 and 4 | BLUE | being erased | the same |
| 5. Write the new image, compare | BLUE | being written | the same |
| 6. Last save | BLUE | part of bank 7 | 7 shown, with its name and hash |

- The switch is a single save, and a save is itself safe against a power cut. BLUE is therefore listed exactly once at every moment, and
  always at a place that holds all of it.
- The old copy is not erased on its own. Step 4 is the erase the write needs anyway, so a plan with a move costs three saves, not four.
- **Removed images go as late as possible.** They are marked in the save directly before their flash is erased. When a bank was free from
  the start the move goes there, so a power cut during the move loses none of them. Only when nothing was free is the first removed image
  the new place, and goes in step 1.
- The copy is compared with the original, and with its recorded hash. If the original does not match its own record it is damaged: the plan
  stops before the switch and says so.

### "Join these banks, keep their contents": future work

A larger image already in the flash that the settings do not know about appears as used 256 KiB banks. A later tool could join them with a
settings save only, using the same plan and question. Until then the image can be added again from its file.

There is no "change layout" screen: every layout comes from adding and removing images.

## 4. Safety when the power goes

### The order

0.1.1's order for one bank (decision 62) applies to the whole plan: a save that marks what is about to change, the flash work, a compare,
and a save that records the result. A plan with a move is two of these, with the middle save shared (section 3).

1. **Read and check** the file, the plan and the owner's yes.
2. **Mark.** Every bank shown now that is about to be erased or programmed loses its name and gets the "unfinished" mark, and auto-boot goes
   off if it pointed at one of them. If this save fails, stop: no bank has been touched. The layout shown is still the old one.
3. **Erase**, **program**, **verify** every byte.
4. **Commit.** The new layout, name and hash, and no marks.

### What the user sees after a power cut

In the example of section 3:

| The power goes during | BLUE | The new image | GREEN (not involved) |
|---|---|---|---|
| 1. the first save | in 4, as before | not there | as before |
| 2. the copy | in 4, as before, auto-boot included; 6 NOT FINISHED | not there | as before |
| 3. the switch | in 4 with 6 NOT FINISHED, or in 6 with 3 and 4 NOT FINISHED | not there | as before |
| 4. or 5. erase or write | in 6, whole | 3 and 4 NOT FINISHED | as before |
| 6. the last save | in 6, whole | 3 and 4 NOT FINISHED, or bank 7 done | as before |

A plan that was cut off is not continued at the next start. Adding the same file again makes a new plan from what is there; banks marked not
finished count as free, so nothing more has to be removed. After step 3 it needs no move any more.

**One cost, stated plainly:** a removed image, or an old copy, may still be whole when it already says NOT FINISHED. The other order would
risk booting a broken bank, which is worse.

### What NOT FINISHED does

- The bank shows "NOT FINISHED: WRITE IT AGAIN OR ERASE IT" in place of its hash.
- A refuses to boot it, auto-boot refuses it, Y refuses to make it the default, and it cannot be copied.
- Writing into it, or erasing it, clears the mark. It counts as free space.

A flash error during the work, rather than a power cut, ends the same way: the mark stays, the old layout stays, and the notice says why.

### When settings cannot be saved

- **Another firmware's data is in the settings slots:** the existing question comes first, before any bank is touched. If the answer is no,
  a plan with a move, a removal or a new layout is refused. Any other change works as in 0.1.1: without the mark, and never on the auto-boot bank.
- **Two conflicting EEPROM backups:** a save is refused until the owner settles it on the EEPROM tab, so a layout change is refused as well.
- **A build with settings saving off:** layout changes are refused.

A stored EEPROM backup is carried through both saves byte for byte, as in every save.

## 5. Settings follow the image

The record keeps a name, a hash and an unfinished mark for each slot, and one auto-boot slot. A move copies the slot's fields to the new
slot, clears them at the old one and, if auto-boot pointed at the old slot, points it at the new one. All of that is in the switch, one
save.

| Setting | What happens |
|---|---|
| Name, recorded hash | move with the image, unchanged. VERIFY gives the same answer before and after |
| Auto-boot on a moved image | moves with it, and the plan says so. It keeps working through every step |
| Auto-boot on a replaced image (REPLACE THIS BIOS) | goes to the new image, of any size, in the last save. The plan says so |
| Auto-boot on any other removed image | **turned off**, and the plan says so |
| Auto-boot on any other image | kept |
| The new image | gets the file's name and its hash after the verify. It becomes the auto-boot image only when it replaces that one |
| Fields of slots no longer shown | cleared, so an old name cannot come back later |
| Timeout, EEPROM backup | not per image; kept |

The slot number an image boots from changes with a move, and the list then shows it there. A BIOS does not know its bank: the chip shows
each bank at the same address.

**No settings-format change is needed.** Everything that belongs to an image is already stored per slot, and one save can change several
slots at once. An image identity of its own (a number that slots point at) would need a new format and would gain nothing.

## 6. The settings format does not change

The unfinished mark is a reserved value in the bank's existing 16-byte hash field: the ASCII text `OMOS-UNFINISHED!`. A real SHA-256 would
match it by chance once in 2^128.

- No new field, no new version, and no settings reset on upgrade. Moves need nothing more either (section 5).
- **0.1.0 reads these settings correctly**, larger layouts included. It does not know the mark: it shows the bank as used and recorded,
  VERIFY says it differs from its record, and A would boot it. It does not auto-boot it, because the default was cleared.
- A new field or a version bump was rejected because of weakness 2: 0.1.0 would ignore the newer copy and then overwrite it.

0.1.1 already has the mark and refuses to save over a newer format (decisions 62 and 63), so the format can change one day.

### A settings reset

The records say which banks exist, so after a reset the list shows no bank except TSOP (decision 65).

- **Nothing is erased.** The data stays in the flash until a plan uses its space, and that plan says so first.
- **How it is stored:** a second reserved value in the hash field, `OMOS-NO-RECORD!!`. A reset saves layout 0 with that mark on slots 3 to 6. The
  list leaves such slots out. A write clears the mark.
- **0.1.0 and 0.1.1 on such a chip** show the four banks as used, without names. Nothing is lost by going back.
- **A stored EEPROM backup is kept** whenever OMOS can read it (decision 48).
- **An unrecorded bank can come back** only by adding its file again. "Join these banks" (section 3) could later offer this too.

What each kind of settings gives:

| Settings on the chip | The list |
|---|---|
| 0.1.0's or 0.1.1's, named or not | every bank of their layout, with names, hashes and auto-boot. An upgrade never looks like a reset |
| after a reset | TSOP only |
| none, or both copies damaged | the four 256 KiB banks as **found, no record**: see below |
| a newer OMOS's, kept | the banks of its layout, read only (decision 63) |

**Found, no record.** Nobody chose to reset here: the banks may have been flashed without settings, or a fault may have cost the settings.

- The list shows each used one with FOUND, NO RECORD in place of its name. It boots, like any bank.
- It is never treated as free silently. A plan may use its space, after empty space, and then names it: "SLOT 4 (FOUND, NO RECORD) WILL BE ERASED".
- It is never moved: it may be a piece of a larger image.
- The first save must not turn it into something else, so that save gives each used bank a third reserved value, `OMOS-FOUND-BANK!`. Giving
  the bank a name makes it an ordinary recorded bank without a hash.

The warning before a reset, with NO first:

```
RESET THE SETTINGS?
LOST: BANK NAMES, AUTO-BOOT AND ALL OTHER SETTINGS.
EVERY BANK EXCEPT TSOP LEAVES THE LIST. ITS SPACE WILL BE REUSED FOR NEW IMAGES; NOTHING IS ERASED UNTIL THEN.
THE EEPROM BACKUP STORED IN THE SETTINGS IS KEPT.
  > NO, KEEP THEM
    YES, RESET THE SETTINGS
```

The last line appears only when a backup is stored. When the settings are a newer OMOS's in a format this one cannot parse, it reads instead:
"AN EEPROM BACKUP IN THEM CANNOT BE READ BY THIS OMOS AND IS LOST: SAVE THE EEPROM TO THE HARD DISK FIRST". Saving it to a memory unit is a
separate small task (decision 66); the text names the memory unit once that exists.

## 7. The genuine Xenium's protected area

The protected range is 0x1C0000-0x1DFFFF. The design writes only two areas:

- the user megabyte, 0x000000-0x0FFFFF: bank 9, the largest, ends at 0x0FFFFF;
- the two settings slots, 0x1F8000-0x1FFFFF, which every save already uses.

Nothing in it needs a change to the flash guard, which refuses everything else, nor to `OwnedRegions`. The driver also reads each sector's
own protection status before erasing or programming it. **Confirmed from the code: the design does not touch the protected range.** A new
host test should check it for every layout change.

What is known from hardware (`research/specs/FINDINGS.md`, section 3): the mapping of banks 7, 8 and 9 was measured on all three test
boards. **Booting a BIOS from them is not recorded on any board**, so the hardware checklist has to cover that.

## 8. How it would be built

| Area | Change |
|---|---|
| New `src/bankplan/` | Portable code, in two parts. The planner: from the layout, what each bank holds, the file's size and the images to remove, work out the steps, or how much room is missing. The runner: carry the steps out with `src/bank_change/`. No screen and no XODK, so the host tests can cut the power in it |
| `src/bank_change/` | several banks in one mark; the switch |
| `src/settings/`, `src/install/` | the no-record mark; the reset |
| `apps/manager/` | ADD A BIOS, the browser's sizes, the removal list, the plan question, NO first everywhere, dropping `scans[]` for overlapping slots |
| `apps/flash_tool/` | a settings reset leaves only TSOP: the marks and the warning of section 6 |
| Driver, settings format, OXOS, xemu | no change expected |

The Aladdin's bank sizes do not change. It has one bank, so there is nothing to move there.

## 9. Tests

"Xen3" means the three Xenium profiles: `xemu`, `genuine-ice` and `openxenium-legacy`.

### Host (fast tier)

| Case | Checks |
|---|---|
| Plans | every arrangement (free, used, no record, not finished, 512 KiB, 1 MiB), file size and set of removals: the place, the moves, the images lost; at most one move; unrecorded data is erased only when nothing else fits, never moved, and always named in the plan |
| **Reset (PROTECTED)** | only TSOP is left, and every byte outside the settings slots is the same; a power cut in it leaves the old settings or the reset |
| **Upgrade (PROTECTED)** | 0.1.0's and 0.1.1's records keep every bank, name, hash and auto-boot, unnamed banks too; they are never read as a reset |
| **Found, no record (PROTECTED)** | blank and damaged settings list every used bank; the mark survives saves; no plan uses such a bank without naming it, or moves it |
| **EEPROM backup through a reset (PROTECTED)** | kept byte for byte when readable, at every power cut |
| Range | no plan leaves 0x000000-0x0FFFFF or touches a bank its text does not name |
| Auto-boot on a replacement | the same and another size: off in every save before the last, then on the new image's bank; a power cut at any point leaves it off or on a whole, verified image |
| Settings follow the image | after a move: the name, hash and auto-boot at the new slot and nowhere else; everything else unchanged |
| Mark | set, read, cleared; the C++ and Python code agree; records with it stay valid |
| **Power cut in a move (PROTECTED)** | on the simulated chip, lost and torn, in **each of the six steps**, with auto-boot on the moved image, on another one and off: after every cut the moved image is listed exactly once, whole, with its own name and hash; auto-boot points at a whole image or is off; adding the file again finishes the job |
| **Power cut in a layout change (PROTECTED)** | joining and splitting: after every cut, each bank shown is whole, empty or marked |
| **Power cut with removals (PROTECTED)** | with a bank free at the start, a cut in steps 1 or 2 loses no image marked for removal |
| Refusals | foreign data, conflicting backups, saving off: no flash write at all |
| EEPROM backup | the same bytes after a layout change |

Cutting at every write is not practical here: 1 MiB is about four million write cycles. The plan is every cycle of both saves, every erase
command, and a sample of the programming: the first and last 32 writes and a coprime stride between, as the fast tier samples today.

### xemu

| Suite | Case | Standard | Full |
|---|---|---|---|
| boot | `boot_512`, `boot_1m`: from a bank **written on the console** | Xen3 | Xen3 |
| manager | `list` for all five layouts (packer-made, a quick listing) | xemu | Xen3 |
| manager | `copy_verify` for 7 to 8 | xemu | Xen3 |
| media | `add_free`: 256 KiB files fill the free banks in the right order; a 512 KiB file goes into the free pair | xemu | Xen3 |
| media | `add_move`: a 512 KiB file with 3 and 6 free: the plan's text, NO first (nothing changes), then YES; the moved image is the auto-boot one and still auto-boots | genuine-ice | Xen3 |
| media | `add_remove`: a 1 MiB file over used banks; a 512 KiB file with one image picked | xemu | Xen3 |
| media | `replace`, on the auto-boot image: the same size keeps the bank, another size is placed by the rules; both times the plan says auto-boot moves to the new image, and it boots by itself afterwards | xemu | Xen3 |
| manager | `copy_place`: COPY finds its own bank; with no room it is refused and nothing is written | xemu | Xen3 |
| media | `split`: a 256 KiB file with a 1 MiB image removed; the other three banks are empty | genuine-ice | Xen3 |
| media | `move_unknown`: neither image that could move has a hash: the removal list comes up and names them; NO writes nothing | xemu | Xen3 |
| media | **`reuse_unrecorded` (PROTECTED)**: after a reset, adding a file over old data says it will be erased; NO writes nothing, YES erases and writes only that space | genuine-ice | Xen3 |
| settings | **`reset_only_tsop` (PROTECTED)**: the list shows only TSOP and no bank byte changed, also after a power-off | genuine-ice | Xen3 |
| settings | **`found_banks` (PROTECTED)**: settings erased or damaged: the banks are listed as found and boot; a plan over one names it, NO writes nothing | xemu | Xen3 |
| settings | **`newer_keep`, `newer_backup`, `upgrade_010` (PROTECTED)**: from 0.1.1, unchanged | as now | as now |
| media | `write_hdd`: refuses a 300 KiB file instead of a 512 KiB one; on the Aladdin still the 512 KiB one | as now | as now |
| settings | `layout_default`: auto-boot off when its image is removed, moved when it is moved | openxenium-legacy | Xen3 |
| flash_tool | `settings` keeps layouts 1 to 4 on an update | xemu | Xen3 |
| bank_power_cut | **`move` (PROTECTED)**: one cut in each of the six steps of `add_move`; the image boots by itself afterwards from wherever it is | genuine-ice, 6 cuts | Xen3, 12 cuts each |
| bank_power_cut | **`layout_join`, `layout_split` (PROTECTED)**: cuts in the first save, the erase, the program and the last save | genuine-ice, 4 cuts each | Xen3, 4 each |

**As built:** the layout cases are one suite, `test_bank_sizes.py`, since they share their start images and judges. `copy_verify` for 7 to 8
is its `copy_512`, `add_remove` has a second case `add_pick`, `reset_only_tsop` is part of `test_settings` newer_reset, and `layout_default` is
part of `add_move` and `split`. The host tests cut a move at every write cycle after all (six minutes for the whole run), the other plans at
every fifth.

The add cases can boot what they wrote, so `boot_512` and `boot_1m` may end up as the last step of `add_free` and `add_remove`. The names
would be kept.

**Time:** a cut of a bank write needs two runs of xemu. 0.1.1's `bank_power_cut` gives the measured cost per cut; the estimate for this table
follows from it before phase 2 starts. One xemu at a time, as the rule says.

**Test images.** Today's 512 KiB image is the same 256 KiB image twice, so it cannot show a mistake that mixes up its halves. It gets
a lower half with its own marker, for the hardware test as well. The 1 MiB image is OXOS's own, but three of its four quarters are the same. Its hash check still covers every byte.

### Hardware checklist (OpenXenium and genuine Xenium-ICE, by hand)

With GPL images only. Read a full backup of the flash first.

1. Add a 512 KiB image with a pair of banks free. The other banks are unchanged (VERIFY). Boot it, then power off and on.
   **Then read the whole bank back and compare it with the file.** The image is OXOS's 256 KiB BIOS with a different, marked lower half, so
   only the read-back proves that the lower half is there. *It is not a native 512 KiB BIOS*: it starts from its upper half alone.
2. Fill the banks so that 3 and 6 are free, with auto-boot on the image in 4. Add the 512 KiB image: the plan says the image moves to 6. NO:
   nothing changed. YES: it moved, verifies, and auto-boots after a power-off at the wall.
3. Add a 1 MiB image over used banks. Answer NO once: nothing changed. Then YES: the plan names the right images. Boot it.
4. Set the 1 MiB bank as auto-boot, power off at the wall, and check that it starts.
5. Add a 256 KiB image and remove the 1 MiB one. The other three banks are empty, and auto-boot is off.
6. Pull the power while an image is being moved, then again while a 1 MiB image is being written. The manager starts, the moved image is there
   and boots, and unfinished banks say NOT FINISHED. Add the file again and boot it.
7. Note how long a move and the 512 KiB and 1 MiB writes take, for the README.
8. Genuine only: the diagnostic's protection report is the same before and after.

Step 6 is worth doing on a chip that can be reflashed externally.

## 10. The owner's answers (2026-12-24)

| Question | Answer |
|---|---|
| NO first for every loss | yes, for 256 KiB overwrites, copies and erases too |
| Auto-boot when its image is lost | turned off, unless the image is being replaced (below) |
| The interrupted write in 0.1.0 | its own release first: 0.1.1 |
| The 7-or-8 list | dropped. OMOS picks the place and moves images |
| Join banks and keep their contents | future work, on the same mechanism |
| Refusing to save over newer settings | yes, in 0.1.1 |
| The 512 KiB test image | OXOS with a different, marked lower half; boot it and read the whole bank back |
| Replacing one particular image | yes: REPLACE THIS BIOS. Another size goes through the normal placement rules. Auto-boot moves to the new image, whatever its size |
| Data without a record | never moved, but a confirmed plan may erase it, and says so (changed the same day) |
| Newer settings | Keep (first) or Reset, asked twice. Keep changes nothing (in 0.1.1) |
| A settings reset | leaves only TSOP, erases nothing, and warns about everything that is lost |
| Settings missing or damaged | the banks are listed as "found, no record": they boot, and a plan that uses their space names them |
| A stored EEPROM backup in a reset | kept whenever OMOS can read it; the warning says it is lost only when it cannot |
| EEPROM backup to a memory unit | a separate small task (decision 66) |
| Upgrade from 0.1.0 | its settings are records: every bank stays |
| COPY | picks its place by the same rules, and is refused when there is no room |
