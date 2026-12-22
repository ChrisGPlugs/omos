// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "facts.hpp"

#include <optional>
#include <xodk.hpp>

extern "C" {
// The kernel's memory statistics (nine 32-bit words; Length must be the structure's size).
struct OmosMemoryStatistics {
    unsigned long length;
    unsigned long totalPhysicalPages;
    unsigned long rest[7];
};
__declspec(dllimport) long __stdcall MmQueryStatistics(OmosMemoryStatistics *statistics);
__declspec(dllimport) long __stdcall HalReadSMBusValue(unsigned char Address, unsigned char Command, unsigned char ReadWord, unsigned long *Value);
}

namespace omos::facts {

namespace {

namespace settings = xodk::console::settings;
namespace storage = xodk::console::storage;

constexpr unsigned char SMC_ADDRESS = 0x20;  // the system management controller on the SMBus
constexpr unsigned char SMC_AV_PACK = 0x04;  // its AV pack register: the cable plugged in, in the low 3 bits

std::string ReadAvPack()
{
    static const char *const PACKS[8] = {"SCART", "COMPONENT", "VGA", "RF", "S-VIDEO", "UNKNOWN", "COMPOSITE", "NONE"};
    unsigned long value = 0;
    if (HalReadSMBusValue(SMC_ADDRESS, SMC_AV_PACK, 0, &value) < 0)
        return "UNKNOWN";
    return PACKS[value & 7];
}

}  // namespace

void ReadTemperatures(Console *console)
{
    std::optional<xodk::console::system::Temperatures> temperatures = xodk::console::system::GetTemperatures();
    console->hasTemperatures = temperatures.has_value();
    if (temperatures) {
        console->cpuTemperature = static_cast<int>(temperatures->cpu);
        console->boardTemperature = static_cast<int>(temperatures->board);
    }
}

void ReadDrives(Console *console)
{
    static_cast<void>(storage::MountHardDiskDrives());
    for (Console::Drive &drive : console->drives) {
        char path[4] = {drive.letter, ':', '\\', 0};
        if (std::optional<storage::DriveSpace> space = storage::GetDriveSpace(path)) {
            drive.known = true;
            drive.freeBytes = space->freeBytes;
            drive.totalBytes = space->totalBytes;
        }
    }
}

Console Read(bool drives)
{
    Console console;
    OmosMemoryStatistics statistics{};
    statistics.length = sizeof(statistics);
    if (MmQueryStatistics(&statistics) >= 0)
        console.memoryMb = static_cast<int>((static_cast<uint64_t>(statistics.totalPhysicalPages) * 4096 + (1u << 20) - 1) >> 20);
    console.avPack = ReadAvPack();
    console.video = xodk::ui::UpperCase(settings::DescribeTvStandard(settings::GetTvStandard()));
    console.region = xodk::ui::UpperCase(settings::DescribeGameRegion(settings::GetGameRegion()));
    ReadTemperatures(&console);
    if (drives)
        ReadDrives(&console);
    return console;
}

}  // namespace omos::facts
