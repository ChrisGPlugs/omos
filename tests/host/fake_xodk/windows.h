// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host stand-in for <windows.h> (test_memory_units.cpp): the tick count and Sleep the memory-unit transport waits with. The
// fake host finishes every transfer at once, so Sleep only advances the clock.
#pragma once

#include <cstdint>

using DWORD = uint32_t;
DWORD GetTickCount();
void Sleep(DWORD milliseconds);
