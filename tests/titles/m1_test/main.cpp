// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

// OMOS test title: proves a title booted from Xenium flash can reach the chip. It reads the Xenium's ID register (0xEE
// reads 0x55 on a Xenium) and bank register (0xEF: bits 0-3 the active bank, bit 7 the recovery switch, 0 = on), shows
// them, then sets the LED through 0xEE (bits 0-2: red, green, blue). OpenXenium-style boards drop the first port access
// after most flash reads (OMOS's Xenium spec, 2.3), so each register is read three times and the second and third must agree.

#include <xodk.hpp>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

namespace {

constexpr uint16_t XENIUM_LED_ID = 0xEE, XENIUM_BANK = 0xEF;
constexpr uint8_t XENIUM_ID = 0x55;
constexpr uint8_t LED_BLUE = 0x04;

uint8_t ReadPort(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

void WritePort(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" ::"a"(value), "Nd"(port));
}

// The register's value when its second and third reads agree; 0xFF otherwise.
uint8_t ReadStable(uint16_t port) {
    (void)ReadPort(port);
    uint8_t second = ReadPort(port), third = ReadPort(port);
    return second == third ? second : 0xFF;
}

const char *BankName(unsigned bank) {
    static const char *const names[] = {"TSOP",          "boot bank",     "OS bank (512K)", "user 1 (256K)",
                                        "user 2 (256K)", "user 3 (256K)", "user 4 (256K)",  "user 1 (512K)",
                                        "user 2 (512K)", "user 1 (1M)",   "recovery"};
    return bank < sizeof(names) / sizeof(names[0]) ? names[bank] : "unknown";
}

} // namespace

int main() {
    using namespace xodk;
    if (!graphics::video::SetMode(640, 480, 32, graphics::video::DEFAULT_REFRESH_HZ))
        printf("OMOS: no video mode\n");
    uint8_t bankRegister = ReadStable(XENIUM_BANK);
    uint8_t id = ReadStable(XENIUM_LED_ID);  // straight before the LED write, which follows the good reads at once
    unsigned bank = bankRegister & 0x0F;
    bool recovery = !(bankRegister & 0x80);
    WritePort(XENIUM_LED_ID, LED_BLUE);

    debug::screen::SetTextScale(2);
    debug::screen::Print("\n  OMOS test title\n\n");
    debug::screen::SetTextScale(1);
    debug::screen::Print("    Booted from Xenium flash, no hard disk.\n\n");
    debug::screen::Print("    Xenium ID (0xEE):  0x%02X %s\n", id, id == XENIUM_ID ? "(Xenium)" : "(no Xenium)");
    debug::screen::Print("    Bank reg  (0xEF):  0x%02X\n", bankRegister);
    debug::screen::SetTextScale(2);
    debug::screen::Print("\n  bank %u: %s\n", bank, BankName(bank));
    debug::screen::SetTextScale(1);
    debug::screen::Print("\n    Recovery switch: %s\n", recovery ? "on" : "off");
    debug::screen::Print("    LED set to blue (0xEE <- 0x%02X)\n", LED_BLUE);

    printf("OMOS: xenium id 0x%02X bank register 0x%02X bank %u led 0x%02X\n", id, bankRegister, bank, LED_BLUE);
    printf("READY\n");
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
