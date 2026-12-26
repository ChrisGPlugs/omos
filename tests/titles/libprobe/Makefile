# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The library probe (docs/libraries_plan.md, phase 1): a read-only title that checks, on the kernel it runs on, each kernel
# service the EEPROM and hard disk security libraries will use. It reads the EEPROM (through the kernel and over SMBus), checks
# its sections, tests XcHMAC against RFC 2202, reads the refurb record and sends ATA IDENTIFY DEVICE through the IDE
# pass-through. It writes nothing and never shows a key. Built on the same XODK as the manager (OMOS_XODK_SDK).
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
XODK_TITLE := OMOS Library Probe
XODK_TITLE_ID := XO-905
XODK_SOURCES := main.cpp
include $(XODK_SDK)/xodk.mk
