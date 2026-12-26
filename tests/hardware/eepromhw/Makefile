# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The EEPROM library on the maintainer's console (docs/libraries_plan.md, phase 7). One step per build:
#   make STEP=backup    backs the EEPROM up to E:\OMOS\EEPROM (no EEPROM write)
#   make STEP=edit      writes the language (the chip must still equal the backup)
#   make STEP=restore   restores the backup (after a backup of the chip as it is)
# Each step's build goes to its own folder, and each run on the console is agreed beforehand.
XODK_WS ?= $(abspath ../../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)

STEP ?=
OMOS_HW_STEP_NUMBER := $(if $(filter backup,$(STEP)),1,$(if $(filter edit,$(STEP)),2,$(if $(filter restore,$(STEP)),3)))
ifeq ($(OMOS_HW_STEP_NUMBER),)
$(error choose the step: make STEP=backup, STEP=edit or STEP=restore)
endif
XODK_CXXFLAGS_EXTRA += -DOMOS_HW_STEP=$(OMOS_HW_STEP_NUMBER)
XODK_BUILD_DIR := build/$(STEP)

XODK_TITLE := OMOS EEPROM HW $(STEP)
XODK_TITLE_ID := XO-908
OMOS_SRC := ../../../src
include ../../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES)
include $(XODK_SDK)/xodk.mk
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
