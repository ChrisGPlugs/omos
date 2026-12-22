// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Finding the chip fitted (chip.hpp): the Xenium first (0xEE reads 0x55), then the 1 MB Aladdin (0xF70F reads 0x11).
// An Aladdin's CPLD answers every I/O read, so 0xEE reads 0xFF there and the Xenium check fails cleanly
// (docs/aladdin.md, "Detection").

#include <cstdio>

#include "../aladdin/aladdin.hpp"
#include "../xenium/xenium.hpp"
#include "chip.hpp"

namespace omos::chip {

std::unique_ptr<Chip> DetectChip(Bus &bus, char *found, unsigned foundSize)
{
    auto xenium = std::make_unique<xenium::Driver>(bus);
    if (xenium->Detect())
        return xenium;
    auto aladdin = std::make_unique<aladdin::Driver>(bus);
    if (aladdin->Detect())
        return aladdin;
    if (found != nullptr && foundSize > 0) {
        uint8_t aladdinId = bus.In(aladdin::PORT_CONTROL);
        std::snprintf(found, foundSize, "0xEE READS 0x%02X, 0xF70F READS 0x%02X%s", bus.In(xenium::PORT_LED), aladdinId,
                      aladdinId == aladdin::ID_2MB ? " (A 2 MB ALADDIN: NOT SUPPORTED YET)" : "");
    }
    return nullptr;
}

namespace {

constexpr uint8_t SST = 0xBF, SST49LF080A = 0x5B, SST49LF160C = 0x4C;  // JEDEC IDs (SST's datasheets, "Product Identification")

std::string Hex2(uint8_t a, uint8_t b)
{
    char text[8];
    std::snprintf(text, sizeof(text), "%02X %02X", a, b);
    return text;
}

const char *Maker(uint8_t manufacturer)
{
    switch (manufacturer) {
    case 0x01: return "AMD/SPANSION";
    case 0x04: return "FUJITSU";
    case 0x20: return "ST";
    case 0xC2: return "MACRONIX";
    case 0xBF: return "SST";
    default: return "FLASH";
    }
}

}  // namespace

Identity Identify(Bus &bus)
{
    Identity id;
    auto xenium = std::make_unique<xenium::Driver>(bus);
    if (xenium->Detect()) {
        id.name = "XENIUM";
        // Spec v0.1 4.2: the ports' first-read pattern, the flash's ID and map, and its protection statuses. None of them
        // tells genuine from OpenXenium for certain; the flash ID never does (both carry an 01 C4 part).
        xenium::FirstRead first = xenium->FirstReadPattern();
        chip::Status status = xenium->ReadStatus();
        char line[96];
        std::snprintf(line, sizeof(line), "PORTS: FIRST READ AFTER FLASH %s; BANK REGISTER 0x%02X (%s)", xenium::FirstReadName(first), status.raw,
                      ResultName(status.result));
        id.report = line;
        Geometry g;
        Result r = xenium->QueryChip(&g);
        id.flash = std::string(Maker(g.manufacturer)) + " (" + Hex2(g.manufacturer, g.device) + ")";
        id.report += "\nFLASH ID " + Hex2(g.manufacturer, g.device) + ": " + ResultName(r) +
                     (g.known ? (g.cfi ? "; KNOWN MAP, CFI AGREES" : "; KNOWN MAP, CFI MISSING OR CONTRADICTORY") : "; NO KNOWN MAP");
        // The measured sectors' protection (spec 2.7): 1C0000 and 1D0000 report protected on the genuine ICE only.
        bool genuinePattern = r == Result::OK;
        if (r == Result::OK) {
            id.report += "\nPROTECTION:";
            for (uint32_t sector : xenium::MEASURED_SECTORS) {
                uint8_t st = 0xFF;
                Result pr = xenium->QueryProtection(sector, &st);
                std::snprintf(line, sizeof(line), " %06lX=%s", static_cast<unsigned long>(sector), pr != Result::OK ? "?" : st ? "01" : "00");
                id.report += line;
                bool recovery = sector == 0x1C0000 || sector == 0x1D0000;
                genuinePattern = genuinePattern && pr == Result::OK && st == (recovery ? 1 : 0);
            }
        }
        if (first == xenium::FirstRead::STALE)
            id.variant = "OPENXENIUM-STYLE: FIRST PORT READ AFTER FLASH REFUSED";
        else if (first == xenium::FirstRead::GOOD && genuinePattern)
            id.variant = "PROBABLY A GENUINE XENIUM";
        else
            id.variant = "XENIUM-COMPATIBLE, BUILD UNKNOWN";
        id.report += "\nCAPABILITIES: READ, ID, CFI, PROTECTION REPORT; PROGRAM/ERASE AND RECOVERY INSTALL NOT VALIDATED ON HARDWARE";
        if (r != Result::OK) {
            id.refusal = "A XENIUM, BUT ITS FLASH DID NOT ANSWER AS THE KNOWN 2 MB PART (" + std::string(ResultName(r)) + ", ID " +
                         Hex2(g.manufacturer, g.device) + ")";
            return id;
        }
        id.flash += ", 2 MB TOP BOOT";
        id.chip = std::move(xenium);
        return id;
    }
    uint8_t cpld = bus.In(aladdin::PORT_CONTROL);
    if (cpld == aladdin::ID_1MB) {
        auto aladdin = std::make_unique<aladdin::Driver>(bus);
        id.name = "ALADDIN";
        Geometry g;
        Result r = aladdin->QueryChip(&g);
        id.flash = Hex2(g.manufacturer, g.device);
        if (g.manufacturer == SST && g.device == SST49LF160C) {
            id.name = "ALADDIN 2 MB";
            id.flash = "SST49LF160C (" + id.flash + ")";
            id.refusal = "A 2 MB ALADDIN (SST49LF160C FLASH): NOT SUPPORTED YET";
            return id;
        }
        if (r != Result::OK || g.manufacturer != SST || g.device != SST49LF080A) {
            id.refusal = "AN ALADDIN, BUT ITS FLASH IS NOT THE 1 MB SST49LF080A (ID " + id.flash + ", " + ResultName(r) + ")";
            return id;
        }
        id.name = "ALADDIN 1 MB";
        id.flash = "SST49LF080A (" + id.flash + ")";
        id.chip = std::move(aladdin);
        return id;
    }
    char ports[64];
    std::snprintf(ports, sizeof(ports), "0xEE READS 0x%02X, 0xF70F READS 0x%02X", bus.In(xenium::PORT_LED), cpld);
    if (cpld == aladdin::ID_2MB) {
        id.name = "ALADDIN 2 MB";
        id.refusal = std::string("A 2 MB ALADDIN: NOT SUPPORTED YET (") + ports + ")";
        return id;
    }
    id.refusal = std::string("NO XENIUM OR ALADDIN FOUND: ") + ports;
    return id;
}

}  // namespace omos::chip
