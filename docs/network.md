<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- SPDX-FileCopyrightText: 2026 OMOS contributors -->
# Networking, and restart and power off (0.2 design)

**Status: proposed 2026-12-26, nothing built. Changed the same day by the owner: the server starts with OMOS when it is turned on in the
settings, and a browser may write banks without a press on the console. The open questions are in section 11.** PC-formatted USB sticks have their own design:
[`usb_sticks.md`](usb_sticks.md).

The aim: manage the banks from a browser as on the console, and set the console's clock.

**The design in short**

- The web server is **off until the owner turns it on in SETTINGS**. From then on it starts with OMOS, and runs while OMOS is on the screen.
- A browser can look, and can write, replace, erase and rename banks and set auto-boot, **without a press on the console**.
- It shows the same plan and asks the same questions as the console, with NO selected first.
- Every request that changes something carries an access code shown on the console. Without it nothing changes.
- The boot bank, the manager and the settings areas cannot be written over the network, and no request names a flash address.
- A connection that drops during an upload writes nothing. A power cut during the write is the same case as today's bank write.
- Without a hard disk, a cable or an answer from the network, the manager works as now and never waits.

## 1. Size

Measured 2026-12-26 with throwaway code outside the repository: a web server with a page, the requests of section 5, an upload with SHA-256 and
a time client; and FAT16, FAT32 and exFAT readers. Packed manager, in bytes:

| Manager | Packed | Free, Xenium | Free, Aladdin |
|---|---:|---:|---:|
| Now (decision 74) | 352,210 | 172,078 | 163,886 |
| + USB stick readers | 364,107 | 160,181 | 151,989 |
| + network | 448,255 | 76,033 | 67,841 |
| + both | 459,912 | 64,376 | 56,184 |
| now, OMOS's code with `-Oz` | 322,978 | 201,310 | 193,118 |
| + both, `-Oz` | 424,055 | 100,233 | 92,041 |

- The network costs 96 KB, nearly all of it XODK's network stack (lwIP), IPv6 included. OMOS's own part is small.
- The real screens and checks will add to this: my estimate is 20-30 KB more. That leaves roughly 25-35 KB on the Aladdin as it is built now,
  or 60-70 KB with `-Oz`.
- **`-Oz`** compiles OMOS's own code for size; XODK's libraries are prebuilt and stay as they are. In xemu, reading and hashing the banks at
  the start took the same time with both (0.18-0.24 s, three runs each). Not measured on a console.
- **Proposed:** use `-Oz`, keep one manager for both chips, and have the build stop when less than 32 KB is free.
- **In reserve**, if it is ever needed: XODK without IPv6 (an upstream option), LZMA packing (about 58 KB on an earlier build, needs a boot
  kernel change), or a separate network title on the hard disk (does not help a console without one).

## 2. Starting and stopping

- **SETTINGS gets NETWORK: OFF or ON**, OFF by default. Turning it on starts the server at once and at every later start of OMOS. A
  **NETWORK** tab shows the state, the address and the access code.
- The start runs on its own thread, after the list is on the screen: cable, address, clock, server. OMOS never waits for it. A cable plugged in
  later is noticed.
- **Auto-boot goes on as now.** With an auto-boot bank set, OMOS leaves after the countdown (5 s by default) and the server with it, often before
  the console has an address. A browser with the code can stop the countdown when it gets there in time; otherwise a button on the console, a
  longer countdown (up to 60 s) or no auto-boot bank keeps OMOS on. The page can only be reached while OMOS runs, not from a game or dashboard.
- Before a bank is booted or the console restarts, the server closes its connections, stops the network card and gives the DHCP address back.
- Limits: 4 connections, 8 KiB of request headers, one upload at a time, 10 s without data ends a request.

**Who may touch the chip:** only the manager's own thread, as now. The server hands it requests through one locked mailbox and reads a copy of
what the screen knows. It has no path to the chip driver.

**Console and browser together:** one change at a time. A browser's change starts only while the console shows a tab, with no menu, question or
job open; otherwise the browser is told the console is in use. While it runs the console shows it, with the browser's address, and takes no
other change.

## 3. Addresses

In this order:

1. A fixed address in OMOS's settings, when the owner set one there.
2. The hard disk's network settings (`xodk::network::LoadNetworkSettings`), as the dashboard uses them.
3. DHCP.

The disk is read on the network's thread. A disk that does not answer in 5 s is given up on and DHCP is used, as OMOS must work with a disk
that hangs (`disk_hung`).

**OMOS does not change the disk's network settings in 0.2.** `SaveNetworkSettings` could, but it writes a sector the dashboard owns, and
OMOS does not need it.

### Where OMOS keeps its own

New fields need a newer settings format: today's OMOS refuses a record whose reserved bytes are not zero, and 0.1.1 and later then treat it as
"a newer OMOS's settings" (decision 63). Proposed, so that this is rarely met:

- **Record version 2** uses the reserved bytes 368-511: flags, the access code, address, mask, gateway, two DNS servers, and a time server name of up
  to 63 characters. The record stays 512 bytes, so it fits both chips. The envelope stays at version 1, so an EEPROM backup survives a reset by an
  older OMOS.
- **Version 2 is written only when one of these is not its default, so also when the network is turned on.** Otherwise OMOS keeps writing version 1, and going back to 0.1.x works as
  now. The manager says so when the first such setting is saved.
- 0.2 reads both versions.

## 4. The clock

- **Protocol:** one SNTP request (UDP port 123) to the server's name, looked up by DNS. Default `time.cloudflare.com`; changed in SETTINGS.
- **When:** each time the network starts, and with "SET THE CLOCK NOW". Two tries of 2 s. A failure shows a line and changes nothing.
- **An answer is used only when** it is a server's reply to our request (its originate time is the one we sent), says it is synchronised, and
  gives a date from 2026 to 2100.
- **Time zone:** NTP gives UTC and the console's kernel keeps UTC, so OMOS sets that with `NtSetSystemTime`, which also sets the clock chip.
  Dashboards and games add the EEPROM's time zone themselves. **OMOS never writes the time zone**; it reads it to show local time. When the
  dashboard has never set one, the screen shows UTC and says so.
- To confirm on a console: set by OMOS, the dashboard then shows the right local time, summer time included.
- NTP is not signed: someone on the local network could give a wrong time. The harm is a wrong clock.

## 5. What a browser can do

The page and its requests follow the design of OXOS's upload server (its spec 31; method credit, no code taken).

| Request | Code | What it does |
|---|---|---|
| `GET /` | no | the page |
| `GET /api/state` | no | OMOS version, chip, banks (slot, size, name, auto-boot, first 8 digits of the SHA-256), free sizes, what the console is asking or doing, and how far it is |
| `POST /api/upload` | yes | an image into the console's memory; optional name and SHA-256. Answers with the plan |
| `POST /api/apply` | yes | carries out the plan the browser was shown |
| `POST /api/rename`, `/api/autoboot`, `/api/erase` | yes | that change |
| `POST /api/stay` | yes | stops the auto-boot countdown |
| `GET /api/bank?slot=N` | yes | downloads a bank, as a backup (question 5) |

- **Not from a browser:** the boot bank, the manager, an EEPROM write or backup, a settings reset, and the network's own settings.
- **Never sent, in any answer or log:** the EEPROM or its backup, serial numbers, MAC addresses, hard disk keys.
- **The code** is 6 random digits, made when the network is turned on and kept in the settings, so a browser needs it once. The NETWORK tab shows
  it and can make a new one. It is sent as a request header, and the server checks the address it was called by, so another web site open in the
  browser cannot use it. After a wrong code the answer waits 1 s; after 5 wrong ones, changes are off until OMOS restarts or a new code is made.
- **What the code does not protect against:** the page is plain HTTP, so someone who can watch the local network can read the code, and could then
  erase or replace banks. They cannot reach the boot bank or the manager, so OMOS still starts. The README will say to use it on a home network
  only and never to forward its port to the internet.
- Names and file names are shown as text, never as HTML.

## 6. An upload, step by step

| Step | What happens | If the network drops | If the power goes |
|---|---|---|---|
| 1. Received | into memory; only 256 KiB, 512 KiB or 1 MiB is accepted (Aladdin: 256 KiB) | thrown away; nothing was written | nothing was written |
| 2. Checked | whole length, SHA-256 when given, not all erased bytes | same | same |
| 3. Planned | by today's bank rules ([`bank_sizes.md`](bank_sizes.md)), same code | the image is dropped after 2 minutes | same |
| 4. Asked | the page shows the plan and what is lost, NO first | same | same |
| 5. Written | today's write, with its marks and its verify | **the write goes on to its end**; the page finds the result when it is back | as today: the bank is marked unfinished and never boots |
| 6. Done | the result on both screens | shown on the console | the new bank is there |

- `apply` names the plan by a number that changes whenever the banks or settings change. A plan made for an older state is refused and made anew,
  so what is carried out is what was shown.
- Everything the console warns about is warned about in the page too: banks to remove, found banks, another firmware's data in the settings area.
- Progress is the per-sector progress of decision 72, on both screens.

## 7. Restart and power off

- **BACK** on the tabs, which does nothing today, opens a small menu: RESTART OMOS, POWER OFF, and POWER CYCLE. The first entry is CANCEL.
- Restart and power cycle work as they do now when a bank is booted. Power off asks the kernel (`HalInitiateShutdown`), which tells the SMC.
- OMOS saves each setting at once, so nothing can be unsaved. While a write runs the menu does not open. With an upload waiting for its
  answer it says that the upload will be lost. With the driver stopped after a failed write, POWER OFF stays available, as that is what the notice asks for.

**The hard disk timeout is left out of 0.2.** The 5 s limit is in the boot kernel (`disk_detect_limits.h`), fixed when it is built, and the
manager itself has none. Changing it means a boot kernel change and its hardware tests.

## 8. Test plan

**A limit to plan round:** in xemu the serial kernel takes the network card's interrupt line, and network titles stall. The network cases
therefore run on the kernel without a serial log. They are judged by the server's answers, the flash afterwards and the screen. Presses cannot be
confirmed by `PAD:` lines there; instead the test waits for `/api/state` to show the press's effect, and fails the run when it does not. This is
the first thing to try in phase C.

| Level | What |
|---|---|
| Host | request parsing (split, long, wrong, hostile), the code and its lock-out, JSON and name escaping, NTP answers (short, late, wrong year, not ours), record versions 1 and 2 both ways, the mailbox |
| xemu, `test_network`, a forwarded port, three Xenium profiles and the Aladdin | off by default; on, and still on after a restart; page and state; upload, plan, apply, compare the flash; NO; no answer; a stale plan; the console busy; rename, auto-boot, erase; the countdown stopped and not stopped; restart and power off |
| Refusals | wrong code and lock-out, wrong size, wrong SHA-256, 512 KiB on the Aladdin, second upload, headers too long, unknown paths |
| No help | no disk, a hung disk, no DHCP answer, no cable |
| Time | against a local test server; the clock read back after a restart |

**PROTECTED cases** (never weakened without the owner's word):

1. With the network off nothing listens. Without the right code no request, however formed, changes the flash: the whole flash is compared.
2. The boot bank, the manager and the settings areas are unchanged by every network case, but for the settings an accepted change saves.
3. The network drops at several points of an upload: the flash is unchanged and the server takes the next one. It drops during a write: the write
   finishes and verifies.
4. A power cut during a network-started write: the bank does not auto-boot, and the other banks and settings are whole.
5. No answer or log holds the EEPROM, a serial number, a MAC address or a key.
6. An older settings record is read; a version 2 record is recognised by 0.1.2 and kept.

Tiers: the host tests in fast; the first upload, the refusals and cases 1-3 in standard; everything in full.

## 9. Hardware checklist

On the OpenXenium, a genuine Xenium and the Aladdin:

1. Turn the network on. Start OMOS with and without a hard disk, and with the cable out: the list is as quick as before and everything else works.
2. Send a GPL image from a browser. Check the plan in the page, answer NO, send it again, answer YES. VERIFY it and boot it.
3. Pull the cable halfway through an upload: nothing was written, and the next upload works.
4. Turn the console off during a network-started write: OMOS starts, the bank is marked unfinished, the others verify.
5. Set the clock. Start a dashboard: the local time is right.
6. Restart, power off and power cycle from the menu.
7. Set a fixed address and another time server. Check both after switching off at the wall.

Times to note: from power-on to the address shown, and the upload of 1 MiB.

## 10. Memory

An upload takes up to 1 MiB, plus what a bank change already uses, and each connection has a 64 KB window. Free memory has not been measured
yet: phase C logs it with the network running and an upload waiting, on a 64 MB console.

## 11. Open questions

1. **`-Oz`** for OMOS's own code? *Recommended: yes.*
2. **One manager for both chips,** with everything in it, and a build that stops below 32 KB free? *Recommended: yes.*
3. **Settings version 2 only when a network setting is changed,** so that going back to 0.1.x normally works? *Recommended: yes.*
4. **Leave the hard disk's network settings read-only** in 0.2? *Recommended: yes.*
5. **Downloading a bank** as a backup, with the code? It sends a BIOS over the local network unencrypted. *Recommended: yes, user banks only;
   never the boot bank, the manager, the settings or the console's own flash.*
6. **The access code,** typed once in each browser? Without it anyone on the network could erase banks. *Recommended: yes.*
7. **Set the clock each time the network starts,** which is now each start of OMOS with the network on? *Recommended: yes.*
8. **BACK for the restart and power menu?** *Recommended: yes.*
9. **Boot a bank or restart the console from the browser** too, with the code? *Recommended: yes; it is what the console can do.*
