// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The host tests' runner (test.hpp): runs every TEST the other files register, or those whose names contain one of the
// arguments, and prints RESULT: PASSED or FAILED. --sampled runs the power-cut tests at a sample of their cut points (the
// fast tier); --share=K/N runs every Nth test, from the Kth (run_shares.py runs a process a test, side by side); --list prints the tests' names. --decode and --regions serve the Python cross-checks.
//   omos_host_tests [--sampled] [--share=K/N] [NAME ...]    omos_host_tests --list
//   omos_host_tests --decode FILE             omos_host_tests --regions

#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/settings/settings.hpp"
#include "../../src/xenium/xenium.hpp"
#include "sim_aladdin.hpp"
#include "sim_xenium.hpp"
#include "test.hpp"

using namespace omos;
using test::checks;
using test::failures;
using test::Tests;

// --decode FILE: the record in FILE as the manager reads it (tests/host/Makefile's cross-check with tools/omos_settings.py).
// A record (RECORD_SIZE bytes) or a Xenium envelope (ENVELOPE_SIZE bytes): its fields, as check_settings_format.py expects.
int DecodeFile(const char *path)
{
    std::vector<uint8_t> data(settings::ENVELOPE_SIZE + 1);
    FILE *f = std::fopen(path, "rb");
    if (!f)
        return 2;
    size_t n = std::fread(data.data(), 1, data.size(), f);
    std::fclose(f);
    if (n != settings::RECORD_SIZE && n != settings::ENVELOPE_SIZE)
        return 2;
    settings::Settings s;
    test::SimXenium sim;
    xenium::Driver chip(sim);
    uint16_t flags = 0;
    bool envelope = n == settings::ENVELOPE_SIZE;
    if (!(envelope ? settings::DecodeEnvelope(data.data(), chip, &s, &flags) : settings::Decode(data.data(), chip, &s))) {
        std::printf("invalid\n");
        return 1;
    }
    std::printf("sequence=%u layout=%u default=%u timeout=%u", s.sequence, s.layout, s.defaultSlot, s.timeoutSeconds);
    if (envelope)
        std::printf(" flags=%u", flags);
    for (uint8_t slot = 3; slot <= 9; slot++) {
        const uint8_t *h = nullptr;
        std::printf(" name%u=%s", slot, settings::NameOf(s, slot));
        if (settings::RecordedHash(s, slot, &h))
            std::printf(" hash%u=%02x%02x", slot, h[0], h[15]);
    }
    const settings::Network &net = s.network;
    if (net != settings::Network{})
        std::printf(" web=%d fixed=%d address=%u.%u.%u.%u dns2=%u.%u.%u.%u time=%s", net.webServer, net.fixedAddress, net.address[0], net.address[1], net.address[2],
                    net.address[3], net.dns2[0], net.dns2[1], net.dns2[2], net.dns2[3], net.timeServer.data());
    std::printf("\n");
    return 0;
}

// Prints each chip's owned regions and settings sectors, one per line, for check_manifest_regions.py.
int PrintRegions()
{
    test::SimXenium xeniumSim;
    test::SimAladdin aladdinSim;
    xenium::Driver xeniumChip(xeniumSim);
    aladdin::Driver aladdinChip(aladdinSim);
    for (auto [name, chip] : {std::pair<const char *, chip::Chip *>{"xenium", &xeniumChip}, {"aladdin1mb", &aladdinChip}}) {
        for (const chip::Region &r : chip->OwnedRegions())
            std::printf("%s owned %s %#x %#x\n", name, r.name, r.offset, r.size);
        for (uint32_t sector : chip->SettingsSlots())
            std::printf("%s settings %#x %#x\n", name, sector, chip->SettingsSlotSize());
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && std::strcmp(argv[1], "--decode") == 0)
        return DecodeFile(argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "--regions") == 0)
        return PrintRegions();
    return test::RunTests(argc, argv);
}
