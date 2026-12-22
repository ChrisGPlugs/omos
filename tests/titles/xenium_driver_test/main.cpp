// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// The Xenium driver's guest test (OMOS's Xenium spec v0.1, 4.4), through the console's real ports and flash window. It
// runs as OMOS's flash title (bank 2, which the FLASHBOOT 2BL loaded; bank 1 is selected again when it starts) and
// prints one line per check, "XDT: <check>: PASS|FAIL <detail>", then "RESULT: PASSED" or "RESULT: FAILED". What depends
// on the board model (the first-read pattern, the protection map) is printed for tools/tests/xemu/test_xenium_driver.py to judge.
// The only sector it writes is 0x0C0000 (slot 6), which the suite leaves erased, and it puts that sector back erased.

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <thread>
#include <vector>
#include <xodk.hpp>

#include "../../../src/chip/chip.hpp"
#include "../../../src/console/console.hpp"
#include "../../../src/xenium/xenium.hpp"

namespace {

using namespace omos;
using chip::Result;

int failures = 0;  // checks that failed so far

void Check(const char *name, bool ok, const char *format = "", ...) __attribute__((format(printf, 3, 4)));
void Check(const char *name, bool ok, const char *format, ...)
{
    char detail[200];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(detail, sizeof(detail), format, arguments);
    va_end(arguments);
    std::printf("XDT: %s: %s %s\n", name, ok ? "PASS" : "FAIL", detail);
    if (!ok)
        failures++;
}

constexpr uint32_t WRITE_SECTOR = 0x0C0000, WRITE_SIZE = 0x10000;  // slot 6's first 64 KiB sector

void Run(xenium::Driver &x)
{
    // Detection and status.
    bool found = x.Detect();
    Check("detect", found, "first read after flash: %s", xenium::FirstReadName(x.FirstReadPattern()));
    if (!found)
        return;
    chip::Status status = x.ReadStatus();
    Check("status", status.result == Result::OK && status.bank == xenium::SLOT_BOOT, "register 0x%02X bank %u: %s", status.raw, status.bank,
          chip::ResultName(status.result));

    // Every bank, read back; the ones the driver never selects are refused before any port write.
    bool every = true;
    for (uint8_t bank = 1; bank <= xenium::SLOT_RECOVERY; bank++) {
        Result r = x.SelectBank(bank);
        chip::Status now = x.ReadStatus();
        if (r != Result::OK || now.bank != bank) {
            every = false;
            std::printf("XDT:   bank %u: %s, register 0x%02X\n", bank, chip::ResultName(r), now.raw);
        }
    }
    Check("select_banks", every, "banks 1-10 selected and read back");
    Result r0 = x.SelectBank(0), r11 = x.SelectBank(11), r15 = x.SelectBank(15);
    Check("refuse_banks", r0 == Result::INVALID_BANK && r11 == Result::INVALID_BANK && r15 == Result::INVALID_BANK, "0: %s, 11: %s, 15: %s",
          chip::ResultName(r0), chip::ResultName(r11), chip::ResultName(r15));
    Result back = x.SelectBank(xenium::SLOT_BOOT);
    Check("back_to_boot", back == Result::OK && x.ReadStatus().bank == xenium::SLOT_BOOT, "%s", chip::ResultName(back));

    // The whole flash, twice, through the bank windows: the same bytes, and the bank is put back.
    std::vector<uint8_t> first(xenium::FLASH_SIZE), second(xenium::FLASH_SIZE);
    Result ra = x.Read(0, first.data(), xenium::FLASH_SIZE), rb = x.Read(0, second.data(), xenium::FLASH_SIZE);
    Check("read_flash", ra == Result::OK && rb == Result::OK && first == second && x.ReadStatus().bank == xenium::SLOT_BOOT, "%s, %s, %s",
          chip::ResultName(ra), chip::ResultName(rb), first == second ? "the same" : "DIFFERENT");
    uint32_t sum = 0;
    for (size_t i = 0; i < first.size(); i++)
        sum = sum * 31 + first[i];
    std::printf("XDT: flash checksum %08lx\n", static_cast<unsigned long>(sum));

    // ID, CFI, the known map.
    chip::Geometry g;
    Result q = x.QueryChip(&g);
    Check("query_chip", q == Result::OK && g.known && g.cfi && g.sectorCount == 35 && g.topBoot, "%02X %02X, %d sectors, %s", g.manufacturer, g.device,
          g.sectorCount, chip::ResultName(q));
    if (q != Result::OK)
        return;

    // Protection, every sector: printed as "XDT: protection <start> <00|01>".
    bool readable = true;
    for (int i = 0; i < g.sectorCount; i++) {
        uint8_t value = 0xFF;
        Result p = x.QueryProtection(g.sectors[static_cast<size_t>(i)].start, &value);
        if (p != Result::OK)
            readable = false;
        std::printf("XDT: protection %06lx %s\n", static_cast<unsigned long>(g.sectors[static_cast<size_t>(i)].start),
                    p == Result::OK ? (value ? "01" : "00") : chip::ResultName(p));
    }
    Check("protection", readable, "every sector answered 00 or 01");

    // A user bank sector: erase, program a pattern, verify, erase again.
    std::vector<uint8_t> pattern(WRITE_SIZE);
    for (uint32_t i = 0; i < WRITE_SIZE; i++)
        pattern[i] = static_cast<uint8_t>((i * 151 + 0x3C) ^ (i >> 8));
    Result e1 = x.EraseSector(WRITE_SECTOR);
    Result p1 = e1 == Result::OK ? x.Program(WRITE_SECTOR, pattern.data(), WRITE_SIZE) : e1;
    Result v1 = p1 == Result::OK ? x.Verify(WRITE_SECTOR, pattern.data(), WRITE_SIZE) : p1;
    Result e2 = x.EraseSector(WRITE_SECTOR);
    bool erased = false;
    Result ie = x.IsErased(WRITE_SECTOR, WRITE_SIZE, &erased);
    Check("user_bank_write", v1 == Result::OK && e2 == Result::OK && ie == Result::OK && erased, "erase %s, program %s, verify %s, erase %s, erased %s",
          chip::ResultName(e1), chip::ResultName(p1), chip::ResultName(v1), chip::ResultName(e2), erased ? "yes" : "NO");

    // The policy: the recovery area and OMOS's own banks are never written in the manager's scope, and with settings writes
    // switched off (as OMOS_SETTINGS_WRITES=0 builds them) the settings slots are refused as NOT QUALIFIED. The title turns
    // them off for this check, so it never erases the slots. Each is refused before anything reaches the flash.
    uint8_t zero = 0;
    bool settingsWrites = x.SettingsWrites();
    x.SetSettingsWrites(false);
    Result rec = x.EraseSector(0x1C0000), recp = x.Program(0x1E0000, &zero, 1), boot = x.EraseSector(0x180000), mgr = x.Program(0x100000, &zero, 1);
    Result setA = x.EraseSector(xenium::SETTINGS_SLOT_A), setB = x.EraseSector(xenium::SETTINGS_SLOT_B);
    x.SetSettingsWrites(settingsWrites);
    Result set = setA != Result::NOT_QUALIFIED ? setA : setB;
    Check("policy", rec != Result::OK && recp != Result::OK && boot != Result::OK && mgr != Result::OK &&
                        setA == Result::NOT_QUALIFIED && setB == Result::NOT_QUALIFIED,
          "recovery erase %s, program %s; boot erase %s; manager program %s; settings erase %s", chip::ResultName(rec), chip::ResultName(recp),
          chip::ResultName(boot), chip::ResultName(mgr), chip::ResultName(set));
    std::vector<uint8_t> after(xenium::FLASH_SIZE);
    Result rc = x.Read(0, after.data(), xenium::FLASH_SIZE);
    bool kept = rc == Result::OK;
    for (uint32_t i = 0; kept && i < xenium::FLASH_SIZE; i++)
        kept = after[i] == ((i >= WRITE_SECTOR && i < WRITE_SECTOR + WRITE_SIZE) ? 0xFF : first[i]);
    Check("flash_kept", kept, "every byte as before (the test sector erased): %s", chip::ResultName(rc));

    // The LED, then the end state.
    Result led = x.SetLed(chip::Led::GREEN);
    chip::Status end = x.ReadStatus();
    Check("end_state", led == Result::OK && !x.Faulted() && end.result == Result::OK && end.bank == xenium::SLOT_BOOT, "LED %s, bank %u, %s",
          chip::ResultName(led), end.bank, x.Faulted() ? "FAULTED" : "not faulted");
}

}  // namespace

int main()
{
    std::printf("XDT: OMOS Xenium driver test\n");
    console::ConsoleBus bus;
    if (!bus.Open()) {
        Check("flash_window", false, "the kernel did not map the flash window");
    } else {
        xenium::Driver x(bus);
        Run(x);
    }
    std::printf("RESULT: %s (%d failure(s))\n", failures == 0 ? "PASSED" : "FAILED", failures);
    std::printf("READY\n");
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
