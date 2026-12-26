# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The hard disk security library's xemu test (docs/libraries_plan.md, phase 5): Operations A and B end to end against
# xemu-resemu's ATA security model, one step per power-on (tools/tests/xemu/test_hdd_security.py runs the boots). It LOCKS AND UNLOCKS
# THE DRIVE, so it runs only on xemu's drive ("QEMU HARDDISK"): on a console it sends nothing and fails. Built on the same
# XODK as the manager (OMOS_XODK_SDK).
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
XODK_TITLE := OMOS HDD Security Test
XODK_TITLE_ID := XO-907
# One folder deeper than build/, so the shared sources' objects (XODK names them after ../../../src) stay inside build/.
XODK_BUILD_DIR := build/xemu
OMOS_SRC := ../../../src
include ../../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES)
include $(XODK_SDK)/xodk.mk
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
