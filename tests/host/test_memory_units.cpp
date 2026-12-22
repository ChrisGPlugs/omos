// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// PROTECTED (docs/testing.md): memory-unit short reads. In build 0.0.4 (docs/flash_builds.md) the manager wrote banks from
// files it had not fully read off a memory unit: when a unit's data stage came up short, XODK's transport took the buffer
// anyway, part of it never filled (fixed in XODK 1163b37: such a command fails and is sent again; memory_units::LastFailure
// says why). On hardware it showed as a file whose SHA-256 did not match.
//
// The manager reads memory units only through XODK (src/files/files.cpp: memory_units::ReadFile), so this test builds XODK's
// own transport and FATX reader (src/console/memory_units/memory_units.cpp and fatx_volume.cpp, from the XODK checkout
// XODK_SRC names, tests/host/Makefile) against a fake USB host (fake_xodk/): a memory unit that answers the bulk-only
// transport's command, data and status stages from an image in memory, holding a FATX volume laid out as the dashboard
// formats one, and that can be told to come up short. Its DMA memory starts filled with 0xA5, so a buffer taken unfilled
// shows in the file read. The reader must give the file's exact bytes or fail, never anything else.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <windows.h>

#include <xodk/console/memory_units.hpp>

#include "input/usb/usb_host.h"
#include "test.hpp"

namespace mu = xodk::console::memory_units;

// --- The fake memory unit

namespace {

constexpr uint32_t SECTOR = 512;
constexpr uint32_t CLUSTER = 16384;
constexpr uint32_t UNIT_BYTES = 8 * 1024 * 1024;  // an 8 MB memory unit
constexpr uint32_t FILE_BYTES = 0x40000;          // a 256 KiB BIOS image
constexpr uint8_t STALE = 0xA5;                   // what DMA memory holds before a transfer fills it

// How the unit answers READ(10) (READ CAPACITY and WRITE always answer properly).
enum class Fault {
    NONE,
    SHORT_HONEST,     // every other read's data stage ends 512 bytes early; the status reports the residue
    SHORT_SILENT,     // the same, but the status says all went well (residue 0, status 0): build 0.0.4's case
    RESIDUE_ONLY,     // all the data arrives, but the status reports a residue
    DATA_STAGE_FAILS, // every other read's data stage fails partway; the status says the command failed
    ALWAYS_SHORT,     // every read of the sectors from shortFrom on comes up short, silently
};

struct FakeUnit {
    std::vector<uint8_t> image = std::vector<uint8_t>(UNIT_BYTES, 0);
    Fault fault = Fault::NONE;
    uint32_t shortFrom = 0;  // ALWAYS_SHORT: the first sector that comes up short
    int reads = 0;           // READ(10) commands seen
    int faults = 0;          // data stages cut or failed, residues reported
    // The command in progress: its block, then its data, then its status.
    enum class Phase { COMMAND, DATA, STATUS } phase = Phase::COMMAND;
    uint8_t command[16] = {};
    uint32_t tag = 0, length = 0, residue = 0;
    uint8_t status = 0;
    bool dataIn = false;
};

FakeUnit unit;
UDEV_DRV_T *registeredDriver = nullptr;
DWORD clockMs = 0;

EP_INFO_T endpoints[2] = {{0x81, EP_ATTR_TT_BULK}, {0x02, EP_ATTR_TT_BULK}};
DESC_IF_T interfaceDescriptor = {0x08, 0x50, 2};
ALT_IFACE_T alternate = {&interfaceDescriptor, endpoints};
int QuitTransfer(void *, EP_INFO_T *) { return 0; }
HC_DRV_T hostController = {QuitTransfer};
UDEV_T device = {{0x045E, 0x0280}, 1, &hostController};
IFACE_T interface = {&device, &alternate, 0, nullptr};

uint32_t Be32(const uint8_t *p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3]; }
void Put32(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }  // little-endian, as the wrappers are
void Put16(uint8_t *p, uint16_t v) { std::memcpy(p, &v, 2); }

// One bulk transfer, finished at once.
void Bulk(UTR_T *t)
{
    t->xfer_len = 0;
    t->status = USBH_OK;
    bool in = (t->ep->bEndpointAddress & 0x80) != 0;
    if (!in && unit.phase == FakeUnit::Phase::COMMAND) {  // the 31-byte command block
        std::memcpy(&unit.tag, t->buff + 4, 4);
        std::memcpy(&unit.length, t->buff + 8, 4);
        unit.dataIn = (t->buff[12] & 0x80) != 0;
        std::memcpy(unit.command, t->buff + 15, 16);
        unit.residue = 0;
        unit.status = 0;
        unit.phase = unit.length > 0 ? FakeUnit::Phase::DATA : FakeUnit::Phase::STATUS;
        t->xfer_len = t->data_len;
    } else if (unit.phase == FakeUnit::Phase::DATA) {
        uint8_t op = unit.command[0];
        uint32_t lba = Be32(unit.command + 2);
        uint32_t give = t->data_len;
        if (op == 0x25) {  // READ CAPACITY(10): the last sector and the sector size, big-endian
            uint8_t answer[8];
            uint32_t last = UNIT_BYTES / SECTOR - 1;
            for (int i = 0; i < 4; i++) {
                answer[i] = static_cast<uint8_t>(last >> (24 - 8 * i));
                answer[4 + i] = static_cast<uint8_t>(SECTOR >> (24 - 8 * i));
            }
            std::memcpy(t->buff, answer, std::min<uint32_t>(8, give));
        } else if (op == 0x28) {  // READ(10)
            bool odd = (unit.reads++ % 2) == 0;  // the first read of each pair is the faulty one
            bool cut = false, fail = false;
            switch (unit.fault) {
            case Fault::NONE: break;
            case Fault::SHORT_HONEST: cut = odd; if (cut) unit.residue = SECTOR; break;
            case Fault::SHORT_SILENT: cut = odd; break;
            case Fault::RESIDUE_ONLY: if (odd) unit.residue = SECTOR; break;
            case Fault::DATA_STAGE_FAILS: fail = odd; if (fail) { unit.status = 1; unit.residue = give / 2; } break;
            case Fault::ALWAYS_SHORT: cut = lba + give / SECTOR > unit.shortFrom; break;
            }
            if (cut || fail || unit.residue != 0)
                unit.faults++;
            if (cut)
                give -= SECTOR;
            if (fail)
                give /= 2;
            std::memcpy(t->buff, unit.image.data() + static_cast<size_t>(lba) * SECTOR, give);
            if (fail)
                t->status = USBH_ERR_TRANSFER;
        } else if (op == 0x2A) {  // WRITE(10)
            std::memcpy(unit.image.data() + static_cast<size_t>(lba) * SECTOR, t->buff, give);
        }
        t->xfer_len = give;
        unit.phase = FakeUnit::Phase::STATUS;
    } else if (in && unit.phase == FakeUnit::Phase::STATUS) {  // the 13-byte status
        Put32(t->buff, 0x53425355);
        Put32(t->buff + 4, unit.tag);
        Put32(t->buff + 8, unit.residue);
        t->buff[12] = unit.status;
        t->xfer_len = 13;
        unit.phase = FakeUnit::Phase::COMMAND;
    } else {
        t->status = USBH_ERR_STALL;  // out of step: what a real unit would stall
    }
    t->bIsTransferDone = 1;
}

// --- A FATX volume on the unit, as the dashboard formats one (harness.py media unit, tools/tests/xemu/): a 4 KiB superblock that
// counts clusters in 4 KiB sectors, a 16-bit cluster table rounded up to 4 KiB, 16 KiB clusters from 1, the top folder in
// cluster 1. \OMOS (cluster 2) holds BIOS.BIN (clusters 3 to 18).

std::vector<uint8_t> Payload()
{
    std::vector<uint8_t> data(FILE_BYTES);
    for (size_t i = 0; i < data.size(); i++)
        data[i] = static_cast<uint8_t>((i * 131 + (i >> 9) * 7) ^ (i >> 13));
    return data;
}

void PutEntry(uint8_t *at, const char *name, uint8_t attributes, uint32_t first, uint32_t size)
{
    std::memset(at, 0xFF, 64);
    at[0] = static_cast<uint8_t>(std::strlen(name));
    at[1] = attributes;
    std::memcpy(at + 2, name, std::strlen(name));
    Put32(at + 44, first);
    Put32(at + 48, size);
    uint32_t stamp = ((2026u - 2000) << 9 | 12 << 5 | 22) << 16 | 12 << 11;
    Put32(at + 52, stamp);
    Put32(at + 56, stamp);
    Put32(at + 60, stamp);
}

void Format()
{
    std::vector<uint8_t> &img = unit.image;
    std::fill(img.begin(), img.end(), 0);
    std::memset(img.data(), 0xFF, 4096);
    std::memcpy(img.data(), "FATX", 4);
    Put32(img.data() + 4, 0x4F4D4F53);
    Put32(img.data() + 8, CLUSTER / 4096);
    Put32(img.data() + 12, 1);
    uint8_t *table = img.data() + 4096;
    const uint32_t data = 4096 + 4096;  // 513 16-bit entries fit one 4 KiB page
    Put16(table + 0, 0xFFF8);
    Put16(table + 2, 0xFFFF);  // the top folder
    Put16(table + 4, 0xFFFF);  // \OMOS
    uint32_t clusters = FILE_BYTES / CLUSTER;
    for (uint32_t i = 0; i < clusters; i++)
        Put16(table + 2 * (3 + i), static_cast<uint16_t>(i + 1 < clusters ? 3 + i + 1 : 0xFFFF));
    auto clusterAt = [&](uint32_t c) { return img.data() + data + (c - 1) * CLUSTER; };
    std::memset(clusterAt(1), 0xFF, CLUSTER);
    PutEntry(clusterAt(1), "OMOS", 0x10, 2, 0);
    std::memset(clusterAt(2), 0xFF, CLUSTER);
    PutEntry(clusterAt(2), "BIOS.BIN", 0, 3, FILE_BYTES);
    std::vector<uint8_t> payload = Payload();
    std::memcpy(clusterAt(3), payload.data(), payload.size());
}

// A fresh unit plugged in: formatted, faults set, the driver's probe run. Returns its id.
uint32_t Plug(Fault fault, uint32_t shortFrom = 0)
{
    static bool started = false;
    if (!started) {
        mu::Start();
        started = true;
    }
    if (interface.context != nullptr)
        registeredDriver->disconnect(&interface);
    unit = FakeUnit{};
    Format();
    unit.fault = fault;
    unit.shortFrom = shortFrom;
    CHECK(registeredDriver != nullptr && registeredDriver->probe(&interface) == USBH_OK);
    std::vector<mu::MemoryUnit> units = mu::ListMemoryUnits();
    CHECK(units.size() == 1);
    return units.empty() ? 0 : units[0].id;
}

}  // namespace

// --- The fake host's side of fake_xodk/input/usb/usb_host.h and fake_xodk/windows.h

UTR_T *alloc_utr(UDEV_T *) { return new UTR_T{}; }
void free_utr(UTR_T *transfer) { delete transfer; }
int usbh_bulk_xfer(UTR_T *transfer) { Bulk(transfer); return USBH_OK; }
int usbh_quit_utr(UTR_T *) { return USBH_OK; }
int usbh_ctrl_xfer(UDEV_T *, uint8_t, uint8_t, uint16_t, uint16_t, uint16_t, uint8_t *, uint32_t *transferred, uint32_t)
{
    *transferred = 0;
    unit.phase = FakeUnit::Phase::COMMAND;  // the bulk-only reset
    return USBH_OK;
}
int usbh_clear_halt(UDEV_T *, uint16_t) { return USBH_OK; }
EP_INFO_T *usbh_iface_find_ep(IFACE_T *, uint8_t, uint8_t directionAndType)
{
    return (directionAndType & EP_ADDR_DIR_IN) ? &endpoints[0] : &endpoints[1];
}
void *usbh_alloc_mem(int size)
{
    void *memory = ::operator new(static_cast<size_t>(size));
    std::memset(memory, STALE, static_cast<size_t>(size));
    return memory;
}
void usbh_free_mem(void *memory, int) { ::operator delete(memory); }
int usbh_register_driver(UDEV_DRV_T *driver) { registeredDriver = driver; return USBH_OK; }
DWORD GetTickCount() { return clockMs; }
void Sleep(DWORD milliseconds) { clockMs += milliseconds; }

// --- The tests

TEST(MemoryUnitReadsTheFileWholeFromAWellBehavedUnit)
{
    uint32_t id = Plug(Fault::NONE);
    std::vector<uint8_t> contents;
    CHECK(mu::ReadFile(id, "\\OMOS\\BIOS.BIN", 0x100000, &contents) == mu::ReadFileResult::SUCCESS);
    CHECK(contents == Payload());
    CHECK(unit.reads >= static_cast<int>(FILE_BYTES / CLUSTER) && unit.faults == 0);
}

TEST(MemoryUnitShortReadsAreSentAgainAndTheFileComesWhole)
{
    for (Fault fault : {Fault::SHORT_HONEST, Fault::SHORT_SILENT, Fault::RESIDUE_ONLY, Fault::DATA_STAGE_FAILS}) {
        uint32_t id = Plug(fault);
        std::vector<uint8_t> contents;
        mu::ReadFileResult r = mu::ReadFile(id, "\\OMOS\\BIOS.BIN", 0x100000, &contents);
        if (r != mu::ReadFileResult::SUCCESS || contents != Payload())
            std::printf("  fault %d: result %u, %zu bytes, %s\n", static_cast<int>(fault), static_cast<unsigned>(r), contents.size(),
                        contents == Payload() ? "equal" : "NOT the file");
        CHECK(r == mu::ReadFileResult::SUCCESS);
        CHECK(contents == Payload());
        CHECK(unit.faults > 0);  // the fault happened, and was got over
    }
}

TEST(MemoryUnitThatAlwaysComesUpShortFailsTheReadWithAReason)
{
    // The file's last cluster (sectors from 32 sectors before the end of the file) always comes up short, silently.
    uint32_t lastClusterSector = (8192 + (3 - 1) * CLUSTER + FILE_BYTES - CLUSTER) / SECTOR;
    uint32_t id = Plug(Fault::ALWAYS_SHORT, lastClusterSector);
    std::vector<uint8_t> contents(16, 0x11);
    mu::ReadFileResult r = mu::ReadFile(id, "\\OMOS\\BIOS.BIN", 0x100000, &contents);
    CHECK(r != mu::ReadFileResult::SUCCESS);
    CHECK(contents.empty());  // nothing half-read is handed on
    std::string why = mu::LastFailure();
    if (why.find("data") == std::string::npos)
        std::printf("  LastFailure: \"%s\"\n", why.c_str());
    CHECK(why.find("data") != std::string::npos);
}

TEST(MemoryUnitShortSectorReadLeavesTheCallersBufferAlone)
{
    uint32_t id = Plug(Fault::ALWAYS_SHORT, 0);
    std::vector<uint8_t> buffer(32 * SECTOR, 0x3C);
    CHECK(mu::ReadSectors(id, 64, 32, buffer.data()) == mu::AccessResult::DEVICE_ERROR);
    bool untouched = true;
    for (uint8_t b : buffer)
        untouched = untouched && b == 0x3C;
    CHECK(untouched);
    CHECK(unit.reads == 3);  // sent three times, then given up
}

int main(int argc, char **argv)
{
    return omos::test::RunTests(argc, argv);
}
