// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The Xenium driver's acceptance tests (OMOS's Xenium specification v0.1, 4.4) against the simulated board in each profile
// (sim_xenium.hpp): detection and status, guarded bank selection and restore, reads, ID and CFI, sector protection, and
// the guards that keep a failed check from reaching the flash.

#include <cstring>
#include <memory>
#include <vector>

#include "../../src/chip/chip.hpp"
#include "../../src/xenium/xenium.hpp"
#include "helpers.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using xenium::Result;
using Profile = test::SimXenium::Profile;

namespace {

constexpr Profile PROFILES[] = {Profile::CLEAN, Profile::GENUINE_ICE, Profile::LEGACY_OX};

// Every byte different from its neighbours and from the same offset in other quarters.
void Fill(test::SimXenium &sim)
{
    for (uint32_t i = 0; i < xenium::FLASH_SIZE; i++)
        sim.flash[i] = static_cast<uint8_t>((i >> 18) * 37 + (i * 13) + (i >> 9));
}

// Every accepted bank write came straight after three bank register reads, inside one exclusive run, and the flash had
// not been touched between them.
bool BankWritesQualified(const test::SimXenium &sim)
{
    for (size_t i = 0; i < sim.events.size(); i++) {
        const auto &e = sim.events[i];
        if (e.kind != 'O' || e.address != xenium::PORT_BANK)
            continue;
        if (i < 3 || !e.exclusive)
            return false;
        for (size_t k = i - 3; k < i; k++) {
            if (sim.events[k].kind != 'I' || sim.events[k].address != xenium::PORT_BANK || !sim.events[k].exclusive)
                return false;
        }
    }
    return true;
}

// --- Detection and status

TEST(XeniumDetectsEachProfileAndItsFirstRead)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        xenium::Driver d(sim);
        CHECK(d.Detect());
        CHECK(d.FirstReadPattern() == (p == Profile::LEGACY_OX ? xenium::FirstRead::STALE : xenium::FirstRead::GOOD));
        chip::Status s = d.ReadStatus();
        CHECK(s.result == Result::OK && s.bank == 1 && !s.recoverySwitch);
        CHECK(d.SetLed(xenium::Led::BLUE) == Result::OK && sim.led == 4);
    }
}

TEST(XeniumSimulatorBitesUnprimedAccess)
{
    // The defect the driver works around: on the legacy profile a port read straight after a flash read at an address
    // ending in 0-D answers 0xFF, and a bank write there is lost. The clean and genuine profiles answer.
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        (void)sim.Read(0x10000);
        uint8_t first = sim.In(xenium::PORT_LED);
        CHECK(first == (p == Profile::LEGACY_OX ? 0xFF : 0x55));
        CHECK(sim.In(xenium::PORT_LED) == 0x55);
        (void)sim.Read(0x10002);
        sim.Out(xenium::PORT_BANK, 3);
        CHECK(sim.bank == (p == Profile::LEGACY_OX ? 1 : 3));
        (void)sim.Read(0x1000E);  // E-F: taken
        sim.Out(xenium::PORT_BANK, 4);
        CHECK(sim.bank == 4);
    }
}

TEST(XeniumStatusMatrix)
{
    for (Profile p : PROFILES) {
        {
            test::SimXenium sim(p);
            sim.idAllFF = true;  // no Xenium: every read 0xFF
            xenium::Driver d(sim);
            CHECK(!d.Detect());
            CHECK(d.ReadStatus().result == Result::NO_XENIUM);
            CHECK(d.SetLed(xenium::Led::RED) == Result::NO_XENIUM && sim.ioWrites.empty());
            uint8_t b;
            CHECK(d.Read(0, &b, 1) == Result::NO_XENIUM);
        }
        {
            test::SimXenium sim(p);
            sim.unstable = true;  // second and third reads differ
            xenium::Driver d(sim);
            CHECK(!d.Detect());
            CHECK(d.ReadStatus().result == Result::UNSTABLE);
            CHECK(d.SelectBank(3) == Result::UNSTABLE && sim.ioWrites.empty());
        }
        {
            test::SimXenium sim(p);
            sim.recoverySwitchOn = true;
            xenium::Driver d(sim);
            CHECK(d.Detect());
            chip::Status s = d.ReadStatus();
            CHECK(s.result == Result::RECOVERY_ACTIVE && s.recoverySwitch);
            uint8_t b;
            CHECK(d.Read(0, &b, 1) == Result::RECOVERY_ACTIVE);
            CHECK(d.SelectBank(3) == Result::RECOVERY_ACTIVE && sim.ioWrites.empty());
            CHECK(d.HandoffToTsop() == Result::RECOVERY_ACTIVE && sim.bank == 1);
        }
        for (uint8_t bad : {0, 11, 15}) {
            test::SimXenium sim(p);
            sim.SetBank(bad);
            xenium::Driver d(sim);
            CHECK(d.ReadStatus().result == Result::INVALID_BANK);
            uint8_t b;
            CHECK(d.Read(0, &b, 1) == Result::INVALID_BANK);
            CHECK(sim.ioWrites.empty() && sim.flashWrites == 0);  // never "fixed" by selecting a bank
        }
    }
}

// --- Selection

TEST(XeniumSelectsEveryBankWithReadback)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        sim.trace = true;
        xenium::Driver d(sim);
        for (uint8_t target = 1; target <= 10; target++) {
            CHECK(d.SelectBank(target) == Result::OK && sim.bank == target);
        }
        size_t writes = sim.ioWrites.size();
        CHECK(d.SelectBank(10) == Result::OK && sim.ioWrites.size() == writes);  // same bank: no write
        CHECK(d.SelectBank(0) == Result::INVALID_BANK && d.SelectBank(11) == Result::INVALID_BANK);
        CHECK(sim.bankWritesOutsideExclusive == 0);
        CHECK(BankWritesQualified(sim));
        CHECK(!d.Faulted());
    }
}

TEST(XeniumLostBankWriteIsReportedAndStopsTheOperation)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        sim.dropOuts = 1;
        CHECK(d.SelectBank(3) == Result::BANK_MISMATCH && sim.bank == 1);
        CHECK(!d.Faulted());  // nothing was changed: the state is known
        // A read whose first bank change is lost: no data, nothing written, the bank stays.
        sim.dropBankWrites = {sim.bankWriteCount};
        std::vector<uint8_t> out(16);
        CHECK(d.Read(0x20, out.data(), 16) == Result::BANK_MISMATCH);
        CHECK(sim.bank == 1 && sim.flashWrites == 0 && !d.Faulted());
        // A wrong bank taken instead: caught by the readback.
        sim.forceBankOnOut = 5;
        CHECK(d.SelectBank(4) == Result::BANK_MISMATCH && sim.bank == 5);
    }
}

TEST(XeniumRestoresOnceMoreThenStops)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        std::vector<uint8_t> out(16);
        // The restore's write is lost once: the one emergency restore puts the bank back.
        int first = sim.bankWriteCount;
        sim.dropBankWrites = {first + 1};
        CHECK(d.Read(0x20, out.data(), 16) == Result::OK && sim.bank == 1 && !d.Faulted());
        CHECK(std::memcmp(out.data(), sim.flash.data() + 0x20, 16) == 0);
        // Lost twice: the driver stops, says so, and refuses everything after.
        first = sim.bankWriteCount;
        sim.dropBankWrites = {first + 1, first + 2};
        CHECK(d.Read(0x20, out.data(), 16) == Result::RESTORE_FAILED && d.Faulted());
        CHECK(sim.bank == 9);
        int ios = static_cast<int>(sim.ioWrites.size()), flashWrites = sim.flashWrites;
        uint8_t b;
        CHECK(d.Read(0, &b, 1) == Result::FAULTED);
        CHECK(d.SelectBank(1) == Result::FAULTED);
        CHECK(d.HandoffToTsop() == Result::FAULTED);  // never bank 0 after a failed cleanup
        CHECK(d.EraseSector(0) == Result::FAULTED);
        uint8_t zero = 0;
        CHECK(d.Program(0, &zero, 1) == Result::FAULTED);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::FAULTED);
        CHECK(static_cast<int>(sim.ioWrites.size()) == ios && sim.flashWrites == flashWrites && sim.bank == 9);
    }
}

// A board fault the register cannot show: the bank reads back right but its bytes are not the ones it had. Simulated by
// changing bank 1's fingerprint bytes while the driver reads through bank 9.
class ChangesBankOne : public test::SimXenium {
public:
    using SimXenium::SimXenium;
    uint8_t Read(uint32_t offset) override
    {
        if (armed && bank == 9) {
            flash[0x180000 + xenium::FINGERPRINT_OFFSET + 3] ^= 0xFF;
            armed = false;
        }
        return SimXenium::Read(offset);
    }
    bool armed = false;
};

TEST(XeniumRestoreChecksTheFingerprint)
{
    for (Profile p : PROFILES) {
        ChangesBankOne sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        std::vector<uint8_t> out(16);
        CHECK(d.Read(0x20, out.data(), 16) == Result::OK);
        sim.armed = true;
        CHECK(d.Read(0x20, out.data(), 16) == Result::RESTORE_FAILED && d.Faulted());
    }
}

// --- Reads

TEST(XeniumReadsTheWholeFlashInEveryProfile)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        CHECK(d.SelectBank(7) == Result::OK);
        std::vector<uint8_t> out(xenium::FLASH_SIZE);
        CHECK(d.Read(0, out.data(), xenium::FLASH_SIZE) == Result::OK);
        CHECK(std::memcmp(out.data(), sim.flash.data(), xenium::FLASH_SIZE) == 0);
        CHECK(sim.bank == 7);
        // Across each window boundary.
        for (uint32_t a : {0xFFFF0u, 0x17FFF0u, 0x1BFFF0u, 0x1FFFE0u}) {
            CHECK(d.Read(a, out.data(), 0x20) == Result::OK && std::memcmp(out.data(), sim.flash.data() + a, 0x20) == 0);
        }
        CHECK(d.Read(0x1FFFF0, out.data(), 0x20) == Result::OUT_OF_RANGE);
        CHECK(d.Read(0x200000, out.data(), 1) == Result::OUT_OF_RANGE);
        CHECK(d.Read(0x10, out.data(), 0xFFFFFFF8u) == Result::OUT_OF_RANGE);  // wraps
        CHECK(d.Read(0xFFFFFFFFu, out.data(), 2) == Result::OUT_OF_RANGE);
        CHECK(sim.flashWrites == 0);
    }
}

TEST(XeniumBankWindowsShowTheirQuarters)
{
    // Spec 2.1's quarter table: each bank's window repeats its bytes through the megabyte.
    test::SimXenium sim(Profile::LEGACY_OX);
    Fill(sim);
    xenium::Driver d(sim);
    for (const chip::Slot &slot : xenium::SLOTS) {
        CHECK(d.SelectBank(slot.id) == Result::OK);
        for (uint32_t q = 0; q < 4; q++) {
            uint32_t offset = q * 0x40000 + 0x1235;
            CHECK(sim.Read(offset) == sim.flash[slot.offset + offset % slot.size]);
        }
    }
}

// --- ID and CFI

void CheckKnownMap(const chip::Geometry &g)
{
    CHECK(g.known && g.cfi && g.topBoot && g.size == 0x200000 && g.sectorCount == 35);
    CHECK(g.sectors[0].start == 0 && g.sectors[0].size == 0x10000);  // 0x004000 lies in physical sector 0
    CHECK(g.sectors[30].start == 0x1E0000 && g.sectors[30].size == 0x10000);
    CHECK(g.sectors[31].start == 0x1F0000 && g.sectors[31].size == 0x8000);
    CHECK(g.sectors[32].start == 0x1F8000 && g.sectors[32].size == 0x2000);
    CHECK(g.sectors[33].start == 0x1FA000 && g.sectors[33].size == 0x2000);
    CHECK(g.sectors[34].start == 0x1FC000 && g.sectors[34].size == 0x4000);
}

TEST(XeniumTakesTheKnownMapWhateverTheBootFlag)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::OK);
        CHECK(g.manufacturer == 0x01 && g.device == 0xC4);
        CHECK(sim.cfi[0x4F] == (p == Profile::GENUINE_ICE ? 0x00 : 0x03));
        CheckKnownMap(g);
        CHECK(sim.bank == 1 && sim.flashWrites > 0 && sim.operations.empty());
        // Back to the data: an ordinary read gives the array.
        CHECK(sim.Read(0x1234) == sim.flash[0x180000 + 0x1234]);
    }
}

TEST(XeniumAcceptsTheDescriptorsInEitherOrder)
{
    test::SimXenium sim(Profile::GENUINE_ICE);
    // Largest first: 31 x 64K, 32K, 2 x 8K, 16K.
    const uint8_t reversed[16] = {0x1E, 0, 0, 1, 0, 0, 0x80, 0, 1, 0, 0x20, 0, 0, 0, 0x40, 0};
    std::memcpy(sim.cfi.data() + 0x2D, reversed, sizeof(reversed));
    xenium::Driver d(sim);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    CheckKnownMap(g);
}

TEST(XeniumRefusesContradictoryOrMissingGeometry)
{
    struct Case {
        const char *what;
        uint32_t field;
        uint8_t value;
        Result want;
    } cases[] = {
        {"size 1 MiB", 0x27, 20, Result::BAD_GEOMETRY},
        {"three regions", 0x2C, 3, Result::BAD_GEOMETRY},
        {"two 16K blocks", 0x2D, 1, Result::BAD_GEOMETRY},
        {"bottom-boot flag", 0x4F, 2, Result::BAD_GEOMETRY},
        {"other command set", 0x13, 1, Result::BAD_GEOMETRY},
        {"no QRY", 0x10, 0, Result::NO_CFI},
    };
    for (Profile p : PROFILES) {
        for (const Case &c : cases) {
            test::SimXenium sim(p);
            Fill(sim);
            sim.cfi[c.field] = c.value;
            xenium::Driver d(sim);
            chip::Geometry g;
            Result r = d.QueryChip(&g);
            if (r != c.want)
                std::printf("  %s: %s\n", c.what, chip::ResultName(r));
            CHECK(r == c.want);
            CHECK(g.known && !g.cfi);  // the ID is known; its map is reported, not trusted for writes
            // No write reaches the flash with such a geometry.
            CHECK(d.EraseSector(0) == c.want);
            uint8_t zero = 0;
            CHECK(d.Program(0, &zero, 1) == c.want);
            CHECK(sim.operations.empty() && !d.Faulted() && sim.bank == 1);
        }
    }
}

TEST(XeniumRefusesAnUnknownOrUnconfirmedId)
{
    {
        test::SimXenium sim;
        sim.id = {0x01, 0x49};  // the bottom-boot variant: not qualified
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::UNKNOWN_FLASH && !g.known && g.device == 0x49);
        CHECK(d.EraseSector(0x10000) == Result::UNKNOWN_FLASH && sim.operations.empty());
    }
    {
        // Banks 1 and 10 both hold bytes that read as the ID: an autoselect could not be told from the data.
        test::SimXenium sim;
        for (uint32_t base : {0x180000u, 0x1C0000u}) {
            sim.flash[base] = 0x01;
            sim.flash[base + 2] = 0xC4;
        }
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::UNKNOWN_FLASH);
    }
    {
        // Only bank 1 does: the query moves to bank 10.
        test::SimXenium sim;
        sim.flash[0x180000] = 0x01;
        sim.flash[0x180002] = 0xC4;
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::OK && sim.bank == 1);
    }
}

TEST(XeniumStopsWhenTheFlashDoesNotReturnToItsData)
{
    test::SimXenium sim(Profile::GENUINE_ICE);
    Fill(sim);
    sim.ignoreReset = true;
    xenium::Driver d(sim);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::MODE_UNCERTAIN && d.Faulted());
    CHECK(sim.bank == 1);  // no bank change while the flash's mode is unknown
    uint8_t b;
    CHECK(d.Read(0, &b, 1) == Result::FAULTED);
}

// --- Protection

TEST(XeniumReportsTheMeasuredProtection)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        auto before = sim.flash;
        xenium::Driver d(sim);
        CHECK(d.SelectBank(4) == Result::OK);
        for (uint32_t sector : xenium::MEASURED_SECTORS) {
            uint8_t status = 0xFF;
            CHECK(d.QueryProtection(sector, &status) == Result::OK);
            bool recovery = sector == 0x1C0000 || sector == 0x1D0000;
            CHECK(status == (p == Profile::GENUINE_ICE && recovery ? 1 : 0));
        }
        CHECK(sim.bank == 4 && sim.operations.empty() && sim.flash == before);
        uint8_t status;
        CHECK(d.QueryProtection(0x1F8001, &status) == Result::OUT_OF_RANGE);  // not a sector start
    }
}

TEST(XeniumTreatsOddProtectionAsUnknown)
{
    test::SimXenium sim(Profile::LEGACY_OX);
    Fill(sim);
    sim.protection[0x10000] = 0x02;  // neither 00 nor 01
    sim.protection[0x20000] = 0x01;
    xenium::Driver d(sim);
    uint8_t status = 0;
    CHECK(d.QueryProtection(0x10000, &status) == Result::UNKNOWN_PROTECTION);
    // Writes need a known 00 first, then the guard and policy (spec 2.7: status 00 is not a permission by itself).
    CHECK(d.EraseSector(0x10000) == Result::UNKNOWN_PROTECTION);
    CHECK(d.EraseSector(0x20000) == Result::PROTECTED_BY_CHIP);
    uint8_t zero = 0;
    CHECK(d.Program(0x2FFFF, &zero, 1) == Result::PROTECTED_BY_CHIP);
    CHECK(sim.operations.empty());
    // The ID gone from autoselect: no status is believed.
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    sim.id = {0xFF, 0xFF};
    CHECK(d.QueryProtection(0x180000, &status) == Result::UNKNOWN_PROTECTION);
    CHECK(!d.Faulted() && sim.bank == 1);
}

// --- Writes and guards

TEST(XeniumWritesAUserBankOnEveryProfile)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        sim.trace = true;
        auto before = sim.flash;
        xenium::Driver d(sim);
        CHECK(d.SelectBank(1) == Result::OK);
        std::vector<uint8_t> image(0x40000);
        for (size_t i = 0; i < image.size(); i++)
            image[i] = static_cast<uint8_t>(i * 3 + 1);
        CHECK(d.Program(0x40000, image.data(), 16) == Result::NOT_ERASED && sim.operations.empty());  // refused whole
        CHECK(d.EraseRange(0x40000, 0x40000) == Result::OK);
        CHECK(d.Program(0x40000, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
        CHECK(d.Verify(0x40000, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
        for (uint32_t a = 0; a < xenium::FLASH_SIZE; a++) {
            if ((a < 0x40000 || a >= 0x80000) && sim.flash[a] != before[a]) {
                CHECK(!"a byte outside the bank changed");
                break;
            }
        }
        CHECK(sim.bank == 1 && !d.Faulted());
        CHECK(sim.bankWritesOutsideExclusive == 0 && BankWritesQualified(sim));
    }
}

TEST(XeniumKeepsTheRecoveryAreaAndUnqualifiedSettings)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        auto before = sim.flash;
        xenium::Driver d(sim);
        const uint8_t zeros[16] = {};
        // On in every build (decision 50); a build with OMOS_SETTINGS_WRITES=0 refuses them.
        CHECK(d.SettingsWrites());
        d.SetSettingsWrites(false);
        for (uint32_t s : {0x1F8000u, 0x1FA000u, 0x1FC000u}) {  // the three settings sectors (slots A and B)
            CHECK(d.EraseSector(s) == Result::NOT_QUALIFIED);
            CHECK(d.Program(s, zeros, sizeof(zeros)) == Result::NOT_QUALIFIED);
        }
        for (chip::WriteScope scope : {chip::WriteScope::BANKS, chip::WriteScope::INSTALL, chip::WriteScope::SETTINGS}) {
            d.SetWriteScope(scope);
            for (bool settings : {false, true}) {
                d.SetSettingsWrites(settings);
                for (uint32_t a : {0x1C0000u, 0x1D0000u, 0x1E0000u, 0x1F0000u}) {  // recovery and the sectors below the slots
                    CHECK(d.EraseSector(a) == Result::PROTECTED);
                    CHECK(d.Program(a + 0x10, zeros, sizeof(zeros)) == Result::PROTECTED);
                }
            }
        }
        d.SetWriteScope(chip::WriteScope::BANKS);
        d.SetSettingsWrites(false);
        CHECK(d.EraseRange(0x40000, 0x10000 + 0x100) == Result::OUT_OF_RANGE);  // not whole sectors
        CHECK(d.EraseRange(0x40100, 0x10000) == Result::OUT_OF_RANGE);
        CHECK(sim.operations.empty() && sim.flash == before);
    }
}

TEST(XeniumWritesNothingAfterAFailedCheck)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::OK);
        int writes = sim.flashWrites;
        const uint8_t zeros[16] = {};
        sim.recoverySwitchOn = true;
        CHECK(d.EraseSector(0x40000) == Result::RECOVERY_ACTIVE);
        CHECK(d.Program(0x40000, zeros, 16) == Result::RECOVERY_ACTIVE);
        sim.recoverySwitchOn = false;
        sim.unstable = true;
        CHECK(d.EraseSector(0x40000) == Result::UNSTABLE);
        sim.unstable = false;
        sim.SetBank(12);
        CHECK(d.EraseSector(0x40000) == Result::INVALID_BANK);
        CHECK(sim.flashWrites == writes && sim.operations.empty());
        sim.SetBank(1);
        // The bank change to the window is lost: the erase never starts.
        sim.dropBankWrites = {sim.bankWriteCount};
        CHECK(d.Program(0x40000, zeros, 16) != Result::OK);
        CHECK(sim.operations.empty());
    }
}

// Addendum v0.2, 4.4-4.6: a failure the chip reports (DQ5, confirmed) is ended with F0 and the driver stays usable; a write
// that never finishes, or stale data that only looks done, holds the driver where it is.
TEST(XeniumEndsAReportedFailureAndStaysUsable)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        Fill(sim);
        sim.failSector = 0x50000;
        xenium::Driver d(sim);
        std::vector<uint8_t> before = sim.flash;
        CHECK(d.EraseSector(0x50000) == Result::FLASH_ERROR);
        CHECK(!d.Faulted() && sim.bank == 1 && sim.resets > 0 && sim.flash == before);
        uint8_t zero = 0;
        CHECK(d.Program(0x50000, &zero, 1) == Result::FLASH_ERROR && !d.Faulted() && sim.bank == 1);
        CHECK(d.EraseSector(0x60000) == Result::OK);
    }
}

TEST(XeniumHoldsWhenAnEraseDoesNotFinish)
{
    test::SimXenium sim(Profile::LEGACY_OX);
    Fill(sim);
    sim.busySector = 0x50000;
    xenium::Driver d(sim);
    chip::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    CHECK(d.EraseSector(0x50000) == Result::TIMEOUT);
    uint8_t bankDuring = sim.bank;
    CHECK(d.Faulted() && sim.resetsWhileBusy == 0 && bankDuring != 1);  // no F0, the bank left as it was
    int writes = sim.flashWrites;
    size_t ports = sim.ioWrites.size();
    CHECK(d.EraseSector(0x60000) == Result::FAULTED && d.ReadStatus().result == Result::OK);
    uint8_t byte = 0;
    CHECK(d.Read(0, &byte, 1) == Result::FAULTED && d.SelectBank(1) == Result::FAULTED);
    CHECK(sim.flashWrites == writes && sim.ioWrites.size() == ports && sim.bank == bankDuring);
}

TEST(XeniumDoesNotTakeStaleDataForAProgram)
{
    test::SimXenium sim(Profile::GENUINE_ICE);
    Fill(sim);
    sim.flash[0x41000] = 0x63;  // 63 -> 62 keeps bit 7: DQ7 alone would call it done
    sim.ignoredProgram = 0x41000;
    xenium::Driver d(sim);
    uint8_t value = 0x62;
    CHECK(d.Program(0x41000, &value, 1) == Result::TIMEOUT && d.Faulted() && sim.flash[0x41000] == 0x63);
}

TEST(XeniumNeverTakesAStuckEraseAsDone)
{
    test::SimXenium sim(Profile::LEGACY_OX);
    Fill(sim);
    sim.stuckSector = 0x50000;
    xenium::Driver d(sim);
    std::vector<uint8_t> before = sim.flash;
    CHECK(d.EraseSector(0x50000) != Result::OK && sim.flash == before);
}

TEST(XeniumUsesTheLowUnlockAddresses)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        sim.commandMask = 0xFFFFFFFF;  // only 0x0AAA and 0x0555 exactly
        xenium::Driver d(sim);
        chip::Geometry g;
        CHECK(d.QueryChip(&g) == Result::OK);
        CHECK(d.EraseSector(0x40000) == Result::OK);
        uint8_t value = 0x5A;
        CHECK(d.Program(0x40000, &value, 1) == Result::OK && sim.flash[0x40000] == 0x5A);
    }
}

TEST(XeniumHandsOffToTheConsolesFlash)
{
    for (Profile p : PROFILES) {
        test::SimXenium sim(p);
        sim.trace = true;
        xenium::Driver d(sim);
        CHECK(d.HandoffToTsop() == Result::OK && sim.bank == 0);
        CHECK(BankWritesQualified(sim));
    }
}

// --- Identify's report

TEST(XeniumIdentifyReportsWhatItSaw)
{
    test::SimXenium genuine(Profile::GENUINE_ICE), legacy(Profile::LEGACY_OX), clean(Profile::CLEAN);
    chip::Identity g = chip::Identify(genuine), l = chip::Identify(legacy), c = chip::Identify(clean);
    CHECK(g.chip != nullptr && g.variant == "PROBABLY A GENUINE XENIUM");
    CHECK(l.chip != nullptr && l.variant.find("OPENXENIUM-STYLE") == 0);
    CHECK(c.chip != nullptr && c.variant == "XENIUM-COMPATIBLE, BUILD UNKNOWN");
    CHECK(g.report.find("1C0000=01") != std::string::npos && g.report.find("1F8000=00") != std::string::npos);
    CHECK(l.report.find("1C0000=00") != std::string::npos && l.report.find("STALE") != std::string::npos);
    CHECK(g.flash.find("01 C4") != std::string::npos && genuine.operations.empty() && legacy.operations.empty());
    // A detected Xenium whose geometry contradicts its ID is refused.
    test::SimXenium bad(Profile::GENUINE_ICE);
    bad.cfi[0x4F] = 2;
    chip::Identity b = chip::Identify(bad);
    CHECK(b.chip == nullptr && b.refusal.find("CONTRADICTORY") != std::string::npos);
}

}  // namespace

// --- The driver's API on the default profile: the guard's exact bounds, erase/program/verify results, reads across the
// bank windows (moved from test_main.cpp, 2026-12-22)

using omos::test::AnyOperationIn;

TEST(DetectsTheXeniumAndReadsItsStatus)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    CHECK(d.Detect());
    xenium::Status s = d.ReadStatus();
    CHECK(s.bank == 1 && !s.recoverySwitch);
    sim.recoverySwitchOn = true;
    CHECK(d.ReadStatus().recoverySwitch);
    d.SetLed(xenium::Led::BLUE);
    CHECK(sim.led == 4);
}

TEST(TakesTheSectorLayoutFromCfiTopBootReversed)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    xenium::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    CHECK(g.manufacturer == 0x01 && g.device == 0xC4);
    CHECK(g.size == 0x200000 && g.topBoot);
    CHECK(g.sectorCount == 35);
    CHECK(g.sectors[0].start == 0 && g.sectors[0].size == 0x10000);
    CHECK(g.sectors[30].start == 0x1E0000 && g.sectors[30].size == 0x10000);
    CHECK(g.sectors[31].start == 0x1F0000 && g.sectors[31].size == 0x8000);
    CHECK(g.sectors[32].start == 0x1F8000 && g.sectors[32].size == 0x2000);
    CHECK(g.sectors[33].start == 0x1FA000 && g.sectors[33].size == 0x2000);
    CHECK(g.sectors[34].start == 0x1FC000 && g.sectors[34].size == 0x4000);
    CHECK(sim.bank == 1);  // put back
}

TEST(GuardAllowsOnlyUserFlashAndTheSettingsSectors)
{
    CHECK(xenium::IsWriteAllowed(0, 0x100000));
    CHECK(xenium::IsWriteAllowed(0xFFFFF, 1));
    CHECK(!xenium::IsWriteAllowed(0xFFFFF, 2));
    CHECK(!xenium::IsWriteAllowed(0x100000, 1));
    CHECK(!xenium::IsWriteAllowed(0x180000, 0x40000));
    CHECK(!xenium::IsWriteAllowed(0x1C0000, 1));
    CHECK(!xenium::IsWriteAllowed(0x1F0000, 0x8000));
    CHECK(xenium::IsWriteAllowed(0x1F8000, 0x2000));
    CHECK(xenium::IsWriteAllowed(0x1FA000, 0x2000));
    CHECK(xenium::IsWriteAllowed(0x1FA000 + 0x1FFF, 1));
    CHECK(xenium::IsWriteAllowed(0x1F8000, 0x4000));   // slot A: both its sectors (the driver still erases them one by one)
    CHECK(xenium::IsWriteAllowed(0x1FC000, 0x4000));   // slot B
    CHECK(!xenium::IsWriteAllowed(0x1F7FFF, 2));
    CHECK(!xenium::IsWriteAllowed(0x1FBFFF, 2));       // across slots A and B
    CHECK(!xenium::IsWriteAllowed(0x1F8000, 0x8000));  // both slots at once
    CHECK(xenium::IsWriteAllowed(0x1FFFFF, 1));
    CHECK(!xenium::IsWriteAllowed(0x200000, 1));
    CHECK(!xenium::IsWriteAllowed(0, 0));
    CHECK(!xenium::IsWriteAllowed(0x10, 0xFFFFFFFF));  // wraps
    // Every byte of the protected part, alone, outside the settings sectors.
    int allowed = 0;
    for (uint32_t a = xenium::PROTECTED_START; a < xenium::PROTECTED_END; a++)
        allowed += xenium::IsWriteAllowed(a, 1) ? 1 : 0;
    CHECK(allowed == 2 * static_cast<int>(xenium::SETTINGS_SLOT_SIZE));
}

TEST(GuardHoldsAgainstEveryProtectedEraseAndProgram)
{
    test::SimXenium sim;
    for (uint32_t i = xenium::PROTECTED_START; i < xenium::PROTECTED_END; i++)
        sim.flash[i] = static_cast<uint8_t>(i * 7);
    auto before = sim.flash;
    xenium::Driver d(sim);
    xenium::Geometry g;
    CHECK(d.QueryChip(&g) == Result::OK);
    int refused = 0;
    for (int i = 0; i < g.sectorCount; i++) {
        const auto &s = g.sectors[static_cast<size_t>(i)];
        if (s.start < xenium::PROTECTED_START || s.start >= xenium::SETTINGS_SLOT_A)  // the settings slots: 0x1F8000 up
            continue;
        CHECK(d.EraseSector(s.start) == Result::PROTECTED);
        CHECK(d.EraseSector(s.start + s.size - 1) == Result::PROTECTED);
        CHECK(d.EraseRange(s.start, s.size) == Result::PROTECTED);
        refused++;
    }
    CHECK(refused == 16);  // 15 sectors of 64 KiB (0x100000-0x1EFFFF) and the 32 KiB one at 0x1F0000
    uint8_t zeros[64] = {};
    for (uint32_t a = xenium::PROTECTED_START; a < xenium::PROTECTED_END; a += 0x1000) {
        if (a >= xenium::SETTINGS_SLOT_A)
            continue;
        CHECK(d.Program(a, zeros, sizeof(zeros)) == Result::PROTECTED);
    }
    // A range that starts in user flash and runs into the manager: refused before anything is erased.
    CHECK(d.EraseRange(0xF0000, 0x20000) == Result::PROTECTED);
    CHECK(d.Program(0xFFFE0, zeros, sizeof(zeros)) == Result::PROTECTED);  // its last 32 bytes are the manager's
    CHECK(sim.operations.empty());
    CHECK(std::memcmp(before.data(), sim.flash.data(), sim.flash.size()) == 0);
    CHECK(!AnyOperationIn(sim, xenium::PROTECTED_START, xenium::PROTECTED_END));
    CHECK(sim.bank == 1);
}

TEST(ErasesProgramsAndVerifiesAUserBank)
{
    test::SimXenium sim;
    xenium::Driver d(sim);
    std::vector<uint8_t> image(0x40000);
    for (size_t i = 0; i < image.size(); i++)
        image[i] = static_cast<uint8_t>(i ^ (i >> 8));
    const xenium::Slot *slot4 = xenium::FindSlot(4);
    std::memset(sim.flash.data() + slot4->offset, 0x00, slot4->size);  // used: must be erased first
    CHECK(d.Program(slot4->offset, image.data(), 16) == Result::NOT_ERASED);
    CHECK(d.EraseRange(slot4->offset, slot4->size) == Result::OK);
    bool erased = false;
    CHECK(d.IsErased(slot4->offset, slot4->size, &erased) == Result::OK && erased);
    CHECK(d.Program(slot4->offset, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
    CHECK(d.Verify(slot4->offset, image.data(), static_cast<uint32_t>(image.size())) == Result::OK);
    image[1234] ^= 1;
    uint32_t at = 0;
    CHECK(d.Verify(slot4->offset, image.data(), static_cast<uint32_t>(image.size()), &at) == Result::MISMATCH);
    CHECK(at == slot4->offset + 1234);
    CHECK(d.EraseRange(slot4->offset + 0x100, 0x10000) == Result::OUT_OF_RANGE);  // not whole sectors
    CHECK(!AnyOperationIn(sim, 0, slot4->offset) && !AnyOperationIn(sim, slot4->offset + slot4->size, xenium::FLASH_SIZE));
    CHECK(sim.bank == 1);
}

TEST(ReadsAcrossBankWindows)
{
    test::SimXenium sim;
    for (uint32_t i = 0; i < xenium::FLASH_SIZE; i++)
        sim.flash[i] = static_cast<uint8_t>((i * 31) >> 3);
    xenium::Driver d(sim);
    std::vector<uint8_t> out(0x20);
    for (uint32_t a : {0xFFFF0u, 0x17FFF0u, 0x1BFFF0u, 0x1FFFE0u}) {
        CHECK(d.Read(a, out.data(), 0x20) == Result::OK);
        CHECK(std::memcmp(out.data(), sim.flash.data() + a, 0x20) == 0);
    }
    CHECK(d.Read(0x1FFFF0, out.data(), 0x20) == Result::OUT_OF_RANGE);
    CHECK(d.SelectBank(7) == Result::OK);
    CHECK(d.Read(0, out.data(), 4) == Result::OK && sim.bank == 7);
}
