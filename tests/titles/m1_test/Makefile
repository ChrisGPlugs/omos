# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# OMOS milestone 1 test title: shows the Xenium's active bank and sets its LED.
XODK_WS ?= $(abspath ../../../..)
# Built against the same XODK as the manager (apps/manager/Makefile): one SDK for every OMOS title.
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_memory_units/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
XODK_TITLE := OMOS Test
XODK_TITLE_ID := XO-901
XODK_SOURCES := main.cpp
include $(XODK_SDK)/xodk.mk
