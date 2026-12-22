#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""A virtual game pad for driving xemu in tests: a Linux uinput device that SDL takes for an Xbox 360 pad (USB 045e:028e),
bound to xemu's controller port 1 by the xemu.toml lines binding_toml() gives.

Written from the Linux input API (linux/uinput.h, linux/input-event-codes.h) and SDL's joystick GUID layout (bus, CRC-16
of the name, vendor, product and version as little-endian 16-bit words, each followed by a zero word).
"""
import fcntl
import os
import struct
import time

EV_SYN, EV_KEY, EV_ABS, SYN_REPORT = 0x00, 0x01, 0x03, 0
# Buttons: Linux key codes of a game pad (BTN_SOUTH ...).
KEYS = {"A": 0x130, "B": 0x131, "X": 0x133, "Y": 0x134, "WHITE": 0x136, "BLACK": 0x137, "BACK": 0x13A, "START": 0x13B}
# Axes: (code, minimum, maximum). The triggers and the d-pad (a hat) are axes on this pad.
AXES = {"LX": (0x00, -32768, 32767), "LY": (0x01, -32768, 32767), "LT": (0x02, 0, 255), "RX": (0x03, -32768, 32767),
        "RY": (0x04, -32768, 32767), "RT": (0x05, 0, 255), "HAT0X": (0x10, -1, 1), "HAT0Y": (0x11, -1, 1)}
# Buttons that are axes: name -> (axis, value pressed).
AXIS_BUTTONS = {"LT": ("LT", 255), "RT": ("RT", 255), "UP": ("HAT0Y", -1), "DOWN": ("HAT0Y", 1), "LEFT": ("HAT0X", -1), "RIGHT": ("HAT0X", 1)}
BUTTONS = sorted(set(KEYS) | set(AXIS_BUTTONS))

UI_SET_EVBIT, UI_SET_KEYBIT, UI_SET_ABSBIT = 0x40045564, 0x40045565, 0x40045567
UI_DEV_CREATE, UI_DEV_DESTROY = 0x5501, 0x5502
BUS_USB, VENDOR, PRODUCT, VERSION = 0x03, 0x045E, 0x028E, 0x0114
NAME = f"OMOS test pad {os.getpid()}"  # its own name per process, so its own SDL GUID: another test's xemu never binds it


def sdl_guid(name=NAME):
    crc = 0
    for byte in name.encode():
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return struct.pack("<8H", BUS_USB, crc, VENDOR, 0, PRODUCT, 0, VERSION, 0).hex()


def binding_toml():
    """xemu.toml lines putting this pad on port 1, nothing else anywhere, and no automatic binding (a real pad stays out)."""
    return ("\n[input]\nauto_bind = false\n\n[input.bindings]\nport1_driver = 'usb-xbox-gamepad'\n"
            f"port1 = '{sdl_guid()}'\nport2 = ''\nport3 = ''\nport4 = ''\n")


class Pad:
    def __init__(self):
        self.fd = os.open("/dev/uinput", os.O_WRONLY | os.O_NONBLOCK)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_KEY)
        fcntl.ioctl(self.fd, UI_SET_EVBIT, EV_ABS)
        for code in KEYS.values():
            fcntl.ioctl(self.fd, UI_SET_KEYBIT, code)
        low, high = [0] * 64, [0] * 64
        for code, lo, hi in AXES.values():
            fcntl.ioctl(self.fd, UI_SET_ABSBIT, code)
            low[code], high[code] = lo, hi
        # struct uinput_user_dev: name[80], input_id (bus, vendor, product, version), ff_effects_max, absmax, absmin, absfuzz, absflat.
        dev = struct.pack("80sHHHHi", NAME.encode(), BUS_USB, VENDOR, PRODUCT, VERSION, 0)
        dev += struct.pack("64i", *high) + struct.pack("64i", *low) + bytes(4 * 64 * 2)
        os.write(self.fd, dev)
        fcntl.ioctl(self.fd, UI_DEV_CREATE)
        time.sleep(0.5)

    def _send(self, kind, code, value):
        os.write(self.fd, struct.pack("llHHi", 0, 0, kind, code, value))

    def set(self, button, down):
        if button in KEYS:
            self._send(EV_KEY, KEYS[button], 1 if down else 0)
        else:
            axis, value = AXIS_BUTTONS[button]
            self._send(EV_ABS, AXES[axis][0], value if down else 0)
        self._send(EV_SYN, SYN_REPORT, 0)

    def press(self, button, seconds=0.15):
        self.set(button, True)
        time.sleep(seconds)
        self.set(button, False)
        time.sleep(0.15)

    def close(self):
        try:
            fcntl.ioctl(self.fd, UI_DEV_DESTROY)
        finally:
            os.close(self.fd)
