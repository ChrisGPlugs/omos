# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The hard disk security library on the maintainer's console (a drive the maintainer called expendable) (docs/libraries_plan.md, phase 7). One step per build:
#   make STEP=a        Operation A: removes the password of a drive secured with this console's key
#   make STEP=b        Operation B: Team Assembly master password (see src/hdd_security/hdd_security.cpp) and the derived user password, HIGH (after a power cycle)
#   make STEP=verify   after a cold boot: the kernel unlocked the drive
# Each step's build goes to its own folder, and each run on the console is agreed beforehand.
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)

STEP ?=
OMOS_HW_STEP_NUMBER := $(if $(filter a,$(STEP)),1,$(if $(filter b,$(STEP)),2,$(if $(filter verify,$(STEP)),3)))
ifeq ($(OMOS_HW_STEP_NUMBER),)
$(error choose the step: make STEP=a, STEP=b or STEP=verify)
endif
XODK_CXXFLAGS_EXTRA += -DOMOS_HW_STEP=$(OMOS_HW_STEP_NUMBER)
XODK_BUILD_DIR := build/$(STEP)

XODK_TITLE := OMOS HDD HW $(STEP)
XODK_TITLE_ID := XO-909
OMOS_SRC := ../../../src
include ../../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES)
include $(XODK_SDK)/xodk.mk
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
