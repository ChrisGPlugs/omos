// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Says on the debug output which button presses reached the title ("PAD: A"), so that a test can hold a button until its press was taken and
// can tell a press that was lost on the way from one that had no effect (tools/tests/xemu/harness.py, decision 71). It only looks at the pads
// (gamepad::GetHeldButtons takes no event) and changes nothing the title does.

#pragma once

#include <xodk/input/gamepad.hpp>

namespace omos::pad_log {

// For every event the title takes itself.
void Taken(const xodk::input::gamepad::ButtonEvent &event);
// Once a frame: a button held over two frames was read by whatever loop runs between them (XODK's own dialogs, whose events the title never sees).
void Frame();
// After a dialog of XODK's returned: the button that closed it, still held, before the title goes on to something long.
void Now();
// Before the title leaves (another title does not report its presses).
void Off();

}  // namespace omos::pad_log
