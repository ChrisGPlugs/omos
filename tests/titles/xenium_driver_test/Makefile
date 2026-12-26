# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The Xenium driver's guest test: runs the driver through the real ports and flash window (OMOS's Xenium spec v0.1, 4.4) and prints
# RESULT. tools/tests/xemu/test_xenium_driver.py packs it as the flash title and boots it on each xemu-resemu profile.
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
XODK_TITLE := OMOS Driver Test
XODK_TITLE_ID := XO-905
XODK_BUILD_DIR ?= build/driver_test
OMOS_SRC := ../../../src
include ../../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES)
include $(XODK_SDK)/xodk.mk
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
