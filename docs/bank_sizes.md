<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# 512 KiB and 1 MiB banks from the console

**Status: proposal (phase 1, 2026-12-24). Nothing here is built.** It would replace decision 58's "256 KiB banks only".

The aim: write and boot 512 KiB and 1 MiB BIOS images on Xenium-family chips from the console, without losing a bank by surprise and
without a power cut leaving a bank that looks good and is not.

**The design in short**

- The size of the file picked decides the size of the bank. There is no separate layout screen in this milestone.
- A question that would erase a used bank names every bank lost, and NO is selected first.
- Two settings saves surround the flash work: the first marks the banks as unfinished, the last commits the new layout.
- The settings format does not change, so 0.1.0 still reads the settings.
- A 256 KiB image is never mirrored into a larger bank. The larger bank is split instead, after asking.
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
| Flash tool | writes only the manager and boot bank, and keeps the settings. A settings reset returns to layout 0 | Mostly: its reset text must mention the layout |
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

**1. An interrupted write can be auto-booted today, in 0.1.0 too.** `DoWrite` and `DoCopy` erase and program first and save the settings
afterwards. If the power goes while the auto-boot bank is being written, the settings still name it as the default. At the next start it
is not empty, so the countdown boots a half-written bank. It can be recovered: power off, then hold a button to stop the countdown. This
comes from reading the code; it has not been reproduced. Larger banks take longer to write, which makes it more likely.

**2. An older manager would overwrite newer settings.** A record with a higher version, or with reserved bytes set, counts as a bad copy.
The older good copy then wins, and the next save goes to the other slot, which is the newer one. That is harmless while the format never
changes, but 0.1.0 is already published and behaves this way.

## 2. Writing a file

START on a bank, then WRITE FROM A FILE, as now. The browser marks 256 KiB, 512 KiB and 1 MiB files as usable on a Xenium.

### Which bank it goes into

| File | Selected bank | Goes into |
|---|---|---|
| any | the same size | the selected bank, as now |
| 512 KiB | 256 KiB or 1 MiB | the owner picks 7 or 8 from a short list |
| 1 MiB | any other size | 9, the only choice |
| 256 KiB | 512 KiB or 1 MiB | the first 256 KiB of the selected bank, which is split |

The list for a 512 KiB file says what each choice costs. A free half is selected first. If both or neither are free, the half holding the
selected bank is:

```
WRITE "BIOS 512" INTO
  > SLOT 8   FREE
    SLOT 7   ERASES 3 "RED OXOS", 4 "BLUE OXOS"
```

A bank is **free** when it was read and every byte is FF. A bank without a name or a record is not free. A bank still being read is waited for.

Changing one half never touches the other, unless a 1 MiB bank is split. A split always gives 256 KiB banks in the part the new image
does not use:

| Before | File into | After |
|---|---|---|
| 0: 3, 4, 5, 6 | 7 | 1: 7, 5, 6 |
| 1: 7, 5, 6 | 8 | 3: 7, 8 |
| 3: 7, 8 | 3 (256 KiB) | 2: 3, 4, 8 |
| any | 9 | 4: 9 |
| 4: 9 | 7 | 1: 7, 5, 6 |
| 4: 9 | 3 (256 KiB) | 0: 3, 4, 5, 6 |

**A split erases the whole old bank**, including the parts the new image does not use. Otherwise pieces of the old image would be listed as
used banks, and one could be started.

### The question

If every bank involved is free, one plain question is asked, as now. If a used bank would be erased, the question lists each one and
**NO is selected first**, so pressing A again changes nothing:

```
WRITE "BIOS 1MB" (1 MB) INTO SLOT 9?
THIS ERASES 3 BANKS:
  SLOT 3   256 KB   RED OXOS
  SLOT 5   256 KB   (NO NAME)
  SLOT 6   256 KB   PURPLE OXOS   AUTO-BOOT
AUTO-BOOT WILL BE TURNED OFF.
  > NO, KEEP THEM
    YES, ERASE AND WRITE
```

At most four banks can be listed, so the names always fit. Names too long for the line are shortened. For consistency the same NO-first
question is used wherever a used bank would be lost: a 256 KiB write, a copy and an erase too.

### Refusals

All of these are checked before anything is written:

- Another size: "THIS FILE IS 300 KB: A BANK TAKES 256 KB, 512 KB OR 1 MB".
- The 1 MB Aladdin: "THIS FILE IS 512 KB: THE 1 MB ALADDIN HAS ONE 256 KB BANK".
- The settings cannot be saved (see section 4): a write that changes the layout is refused, with the reason.
- The whole file is read and hashed in memory first. A read error leaves the flash untouched.

### Mirroring a small image: refused

A 256 KiB image repeated two or four times would boot from a larger bank, because the chip repeats a small bank through its window in the
same way. It gains nothing: it uses up two to four banks for the same BIOS, and the bank's hash no longer matches the file. **Recommendation:
refuse it and offer the split.** Files that are already 512 KiB or 1 MiB are written as they are, whether or not they repeat inside.

## 3. A "change layout" screen: not in this milestone

Every layout can be reached by writing files, and a larger bank can be split again by writing a 256 KiB file, so no one gets stuck.

One case is not covered: **a larger image already in the flash that the settings do not know about**, left by other firmware or after a
settings reset. It appears as two or four used 256 KiB banks. Nothing is lost, but it cannot be booted as one bank. A later "join these
banks, keep their contents" tool would solve it, with a settings save only. Until then the image can be written again from its file.

## 4. Safety when the power goes

### The order

Committing the layout last is not enough on its own. While the banks are being erased, the *old* settings would still describe them as good
banks (weakness 1). So a first save comes before the flash work:

1. **Read and check** the file, the plan and the owner's yes.
2. **Mark (first save).** Old layout. The banks to be erased lose their names, get the "unfinished" mark, and auto-boot goes off if it
   pointed at one of them. If this save fails, stop: no bank has been touched.
3. **Erase** the banks: the old and new banks' whole area.
4. **Program** the image.
5. **Verify** every byte against the file.
6. **Commit (last save).** New layout, the new bank's name and hash, no marks.

Every save is the usual one: it goes to the slot not holding the newest copy and is itself safe against a power cut. Two saves also mean
that both copies are replaced, so if the newest copy were damaged later, the one behind it does not bring back the old layout as if its
banks were good: it says "unfinished".

### What the user sees after a power cut

| The power goes during | Settings in use at the next start | Banks |
|---|---|---|
| the first save | the old ones, or the marked ones | nothing lost: the old images are still there. If marked, they are shown as unfinished although they are whole |
| erase, program or verify | old layout, marked | the banks involved are shown as **NOT FINISHED** |
| the last save | old layout, marked; or the new layout | NOT FINISHED although the image is complete; or done |
| after it | the new layout | done |

In no case does the layout present a half-written bank as a good one. Banks outside the operation are never affected.

**One cost, stated plainly:** if the power goes between the first save and the first erase, whole images are shown as unfinished and their
names are gone. The other order would risk booting a broken bank, which is worse. The safe way out is the same in every case: write again.

### What NOT FINISHED does

- The bank shows "NOT FINISHED: WRITE IT AGAIN OR ERASE IT" in place of its hash.
- A refuses to boot it, auto-boot refuses it, Y refuses to make it the default, and it cannot be copied.
- Writing into it, or erasing it, clears the mark. It does not count as a used bank in the question.

The same protection covers 256 KiB writes, copies and erases, which fixes weakness 1. It costs one extra settings save for each operation.

A flash error during the work, rather than a power cut, ends the same way: the mark stays, the old layout stays, and the notice says why.

### When settings cannot be saved

- **Another firmware's data is in the settings slots:** the existing question comes first, before any bank is touched. If the answer is no,
  a write that changes the layout is refused. A write, copy or erase that keeps the layout works as it does today, without the mark.
- **Two conflicting EEPROM backups:** a save is refused until the owner settles it on the EEPROM tab, so a layout change is refused as well.
- **A build with settings saving off:** layout changes are refused.

A stored EEPROM backup is carried through both saves byte for byte, as in every save.

## 5. Names, auto-boot and hashes

| Setting | On a layout change |
|---|---|
| The new bank's name | the file's name, as now |
| The new bank's hash | recorded after the verify |
| Names and hashes of banks no longer shown | cleared, so an old name cannot come back later |
| Banks not involved | nothing changes |
| Auto-boot on a bank not involved | kept |
| Auto-boot on a bank that is erased | **turned off**, and the question says so |
| Auto-boot on a bank rewritten at the same size | off while it is written, back on after the verify (today's behaviour, made safe) |
| Timeout, EEPROM backup | kept |

Auto-boot is not moved from bank 3 to bank 9. The new image has not been started yet, and choosing it is one press of Y.

## 6. The settings format does not change

The unfinished mark is a reserved value in the bank's existing 16-byte hash field: the ASCII text `OMOS-UNFINISHED!`. A real SHA-256 would
match it by chance once in 2^128.

- No new field, no new version, and no settings reset on upgrade.
- **0.1.0 reads these settings correctly**, larger layouts included. It does not know the mark: it shows the bank as used and recorded,
  VERIFY says it differs from its record, and A would boot it. It does not auto-boot it, because the default was cleared.
- A new field or a version bump was rejected because of weakness 2: 0.1.0 would ignore the newer copy and then overwrite it.

**Recommended with it:** teach the settings code to recognise a newer version and refuse to save over it, so the format can change one day.
This cannot help 0.1.0, which is already published.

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
| New `src/bankplan/` | Portable code: from the layout, the selected slot and the file's size, work out the target, the new layout, the banks lost and the area to erase; then run the six steps. No screen and no XODK, so the host tests can cut the power in it |
| `src/settings/` | the unfinished mark (set, test); recognising a newer version, if approved |
| `apps/manager/` | the browser's sizes, the 7-or-8 list, the NO-first question, NOT FINISHED, dropping `scans[]` for overlapping slots |
| `apps/flash_tool/` | one text: a settings reset also loses the bank layout |
| `tools/omos_settings.py` | the mark, for the tests |
| Driver, OXOS, xemu | no change expected |

The marks are shared code, so the Aladdin's writes and erases get the same protection. Its bank sizes do not change.

## 9. Tests

"X3" means the three Xenium profiles: `xemu`, `genuine-ice` and `openxenium-legacy`.

### Host (fast tier)

| Case | Checks |
|---|---|
| Plans | every layout, selected slot and file size: the target, new layout, banks lost and area erased; every layout can be reached from every other |
| Range | no plan's area leaves 0x000000-0x0FFFFF or covers a bank not named in the question |
| Mark | set, read, cleared; the C++ and Python code agree; records with it stay valid |
| **Power cut in a layout change (PROTECTED)** | on the simulated chip, lost and torn, joining and splitting: after every cut, each bank shown is whole, empty or marked, and auto-boot never points at a marked bank |
| **Power cut over the auto-boot bank (PROTECTED)** | weakness 1, for a write and a copy at the same size |
| Refusals | foreign data, conflicting backups, saving off: no flash write at all |
| EEPROM backup | the same bytes after a layout change |

Cutting at every write is not practical here: 1 MiB is about four million write cycles. The plan is every cycle of both saves, every erase
command, and a sample of the programming: the first and last 32 writes and a coprime stride between, as the fast tier samples today.

### xemu

| Suite | Case | Standard | Full |
|---|---|---|---|
| boot | `boot_512`, `boot_1m`: from a bank **written on the console** | X3 | X3 |
| manager | `list` for all five layouts (packer-made, a quick listing) | xemu | X3 |
| manager | `copy_verify` for 7 to 8 | xemu | X3 |
| media | `write_512` into a free half; `write_1m` over used banks, answering no and then yes | xemu | X3 |
| media | `split`: a 256 KiB file into a 1 MiB bank; the other three banks are empty | genuine-ice | X3 |
| media | `write_hdd`: refuses a 300 KiB file instead of a 512 KiB one; on the Aladdin still the 512 KiB one | as now | as now |
| settings | `layout_default`: auto-boot off when its bank is absorbed, kept when it is not | openxenium-legacy | X3 |
| settings | `unfinished`: a marked bank is not booted, auto-booted or copied, and a new write clears it | genuine-ice | X3 |
| flash_tool | `settings` keeps layouts 1 to 4 on an update | xemu | X3 |
| power_cut | **`layout_join`, `layout_split` (PROTECTED)**: cuts in the first save, the erase, the program and the last save | genuine-ice, 4 cuts each | genuine-ice about 12 each; openxenium-legacy 4 each |

The write cases can boot what they wrote, so `boot_512` and `boot_1m` may end up as the last step of `write_512` and `write_1m`. The names
would be kept.

**Time:** today's cuts take about 26 s each, so the new ones would add about 4 minutes to the standard tier and 14 to the full tier. The
other cases are not measured yet. One xemu at a time, as the rule says.

**Test images.** Today's 512 KiB image is the same 256 KiB image twice, so it cannot show a mistake that mixes up its halves. It needs a
different lower half. The 1 MiB image is OXOS's own, but three of its four quarters are the same. Its hash check still covers every byte.

### Hardware checklist (OpenXenium and genuine Xenium-ICE, by hand)

With GPL images only. Read a full backup of the flash first.

1. Write a 512 KiB image into a free half. The other half's banks are unchanged (VERIFY). Boot it, then power off and on.
2. Write a 1 MiB image over used banks. Answer NO once: nothing changed. Then YES: the list names the right banks. Boot it.
3. Set the 1 MiB bank as auto-boot, power off at the wall, and check that it starts.
4. Write a 256 KiB image into the 1 MiB bank. The other three banks are empty, and auto-boot is off.
5. Pull the power while a 1 MiB image is being written. The manager starts and the banks say NOT FINISHED. Write it again and boot it.
6. Note how long the 512 KiB and 1 MiB writes take, for the README.
7. Genuine only: the diagnostic's protection report is the same before and after.

Step 5 is the first power cut on real hardware for this code. It is worth doing on a chip that can be reflashed externally.

## 10. Questions for ChrisGPlugs

Each has a recommendation, so "yes to all" is enough to start phase 2.

1. **NO selected first for every loss.** Use the new question for 256 KiB overwrites, copies and erases as well as larger banks?
   *Recommended: yes.* It adds one press to things that take one today.
2. **Auto-boot.** Turn it off when its bank is absorbed, rather than move it to the new bank? *Recommended: off.*
3. **The interrupted-write weakness in 0.1.0.** Fix it here for 256 KiB banks and the Aladdin as well? *Recommended: yes*, and mention it in
   the release notes. Do you also want a separate 0.1.x fix sooner?
4. **512 KiB files.** Show the 7-or-8 list each time the selected bank is another size? The alternative is to take a free half
   automatically and only name it in the question. *Recommended: the list.*
5. **"Join these banks, keep their contents".** Leave it for a later milestone? *Recommended: later.* If you know users who come from other
   firmware with 1 MiB images already in the flash, it may be worth doing now.
6. **Refusing to save over newer settings.** Include it now, although nothing needs it yet? *Recommended: yes*, it is small.
7. **Hardware images.** OXOS makes a real 1 MiB image but no 512 KiB one. Which 512 KiB GPL BIOS should the checklist use? The fallback is
   a 512 KiB file made from OXOS with a different lower half, which tests the bank but is not a real 512 KiB BIOS.
