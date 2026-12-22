// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Small helpers several host test files share.
#pragma once

#include <cstdint>

#include "../../src/aladdin/aladdin.hpp"
#include "../../src/xenium/xenium.hpp"
#include "sim_xenium.hpp"

namespace omos::test {

// Settings writes on the Xenium are off in release builds (spec 4.3); the tests of the settings format turn them on.
inline void AllowSettings(xenium::Driver &d) { d.SetSettingsWrites(true); }
inline void AllowSettings(aladdin::Driver &) {}

// True when the simulated Xenium saw an erase or program that touches [start, end).
inline bool AnyOperationIn(const SimXenium &sim, uint32_t start, uint32_t end)
{
    for (const auto &op : sim.operations) {
        uint32_t s = op.address, e = op.address + 1;
        if (op.kind == 'E') {
            uint32_t size;
            SimXenium::SectorOf(op.address, &s, &size);
            e = s + size;
        }
        if (s < end && e > start)
            return true;
    }
    return false;
}

}  // namespace omos::test
