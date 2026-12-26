# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The EEPROM library's xemu test (docs/libraries_plan.md, phase 3): reads the EEPROM, backs it up to E:\OMOSTEST\EEPROM,
# writes an edit of user settings, restores an edited image, then restores the backup, checking the chip after each. It
# WRITES the EEPROM, so it runs only in xemu (each run of tools/xodk-run.sh gets a new eeprom.bin): on any other drive than
# xemu's it writes nothing and fails. Built on the same XODK as the manager (OMOS_XODK_SDK).
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
XODK_TITLE := OMOS EEPROM Test
XODK_TITLE_ID := XO-906
# One folder deeper than build/, so the shared sources' objects (XODK names them after ../../../src) stay inside build/.
XODK_BUILD_DIR := build/xemu
OMOS_SRC := ../../../src
include ../../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES)
include $(XODK_SDK)/xodk.mk
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
