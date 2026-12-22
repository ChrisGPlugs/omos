// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 OMOS contributors
//
// Host stand-in for XODK's "input/usb/front_port.h" (test_memory_units.cpp): every unit is in front port 1, on no hub.
#pragma once

#include "input/usb/usb_host.h"

namespace xodk::input::usb {

inline int GetFrontPort(UDEV_T *) { return 1; }
inline UDEV_T *GetFrontPortDevice(UDEV_T *device) { return device; }
inline UDEV_T *GetParentDevice(UDEV_T *) { return nullptr; }

}  // namespace xodk::input::usb
