// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// The console's facts for the manager's information panel: memory, the AV pack, the video standard, the game region,
// the temperatures and the hard disk's free space. Read only; nothing personal (no serial, no key).
#pragma once

#include <cstdint>
#include <string>

namespace omos::facts {

struct Console {
    int memoryMb = 0;           // 0 when the kernel did not say
    std::string avPack;         // "COMPONENT", "UNKNOWN"
    std::string video;          // "NTSC-M"
    std::string region;         // "NORTH AMERICA"
    bool hasTemperatures = false;
    int cpuTemperature = 0, boardTemperature = 0;  // degrees C
    // A drive's space, for its bar: known when the drive is mapped.
    struct Drive {
        char letter = 0;
        bool known = false;
        uint64_t freeBytes = 0, totalBytes = 0;
    };
    Drive drives[2] = {{'C'}, {'E'}};
};

// Reads everything; the drives' space only with drives (ReadDrives). The manager starts before anything has touched the
// hard disk, which may hang (omos_m2_test's disk_hung): it reads the drives later, on the owner's action.
[[nodiscard]] Console Read(bool drives = true);

// Maps the hard disk's drives (as the file browser does) and reads their space.
void ReadDrives(Console *console);

// Reads the temperatures again (the panel refreshes them every few seconds).
void ReadTemperatures(Console *console);

}  // namespace omos::facts
