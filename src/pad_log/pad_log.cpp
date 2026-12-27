// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors

#include "pad_log.hpp"

#include <cstdint>
#include <cstdio>

namespace omos::pad_log {

namespace {

namespace gamepad = xodk::input::gamepad;

uint32_t reported = 0;   // the buttons said to be down, not seen up since
uint32_t lastFrame = 0;  // held at the last frame
bool on = false;

const char *NameOf(gamepad::Button button)
{
    using enum gamepad::Button;
    switch (button) {
    case A: return "A";
    case B: return "B";
    case X: return "X";
    case Y: return "Y";
    case BLACK: return "BLACK";
    case WHITE: return "WHITE";
    case BACK: return "BACK";
    case START: return "START";
    case DPAD_UP: return "UP";
    case DPAD_DOWN: return "DOWN";
    case DPAD_LEFT: return "LEFT";
    case DPAD_RIGHT: return "RIGHT";
    case LEFT_TRIGGER: return "LT";
    case RIGHT_TRIGGER: return "RT";
    default: return nullptr;
    }
}

// The buttons said to be down and seen up now: a harness that presses one again waits for this, or the title would see one long press.
void Release(uint32_t buttons)
{
    for (int i = 0; i < gamepad::BUTTON_COUNT; i++) {
        auto button = static_cast<gamepad::Button>(i);
        if ((buttons & reported & gamepad::MakeButtonMask(button)) != 0 && NameOf(button) != nullptr)
            std::printf("PAD: %s up\n", NameOf(button));
    }
    reported &= ~buttons;
}

void Report(uint32_t buttons)
{
    for (int i = 0; i < gamepad::BUTTON_COUNT; i++) {
        auto button = static_cast<gamepad::Button>(i);
        uint32_t bit = gamepad::MakeButtonMask(button);
        if ((buttons & bit) != 0 && (reported & bit) == 0 && NameOf(button) != nullptr)
            std::printf("PAD: %s\n", NameOf(button));
    }
    reported |= buttons;
}

}  // namespace

void Taken(const gamepad::ButtonEvent &event)
{
    uint32_t bit = gamepad::MakeButtonMask(event.button);
    if (event.pressed)
        Report(bit);
    else
        Release(bit);
}

void Frame()
{
    if (!on)
        std::printf("PAD: on\n");
    on = true;
    uint32_t held = gamepad::GetHeldButtons();
    Release(~held);
    Report(held & lastFrame);
    lastFrame = held;
}

void Now()
{
    Report(gamepad::GetHeldButtons());
}

void Off()
{
    if (on)
        std::printf("PAD: off\n");
    on = false;
}

}  // namespace omos::pad_log
