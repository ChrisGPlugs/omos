# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The OMOS bank manager: the title OXOS's FLASHBOOT kernel boots from the chip's manager bank (omos_pack.py --title).
XODK_WS ?= $(abspath ../../..)
# Needs an XODK with console::memory_units (reading BIOS images from memory units): the ChrisGPlugs/xodk branch
# reproducible-builds (feature/memory-units-0.1.14, XODK v0.1.14 with them, plus SOURCE_DATE_EPOCH) until an XODK release has it, built into OMOS_XODK_SDK. An XODK_SDK the shell sets for other
# titles is not used: it would link an SDK without memory units, or keep a manager linked against an older one.
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_memory_units/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
# OMOS's version (../../VERSION, one number per flash build) goes into build/generated/version.cpp, which is rewritten
# only when the number changes, so a new number rebuilds that file alone.
OMOS_VERSION := $(strip $(file < $(abspath ../../VERSION)))
OMOS_VERSION_SOURCE := build/generated/version.cpp
OMOS_VERSION_TEXT := // Generated from ../../VERSION by the Makefile.\nnamespace omos { extern const char VERSION[] = "$(OMOS_VERSION)"; }\n
$(shell mkdir -p build/generated; printf '$(OMOS_VERSION_TEXT)' > $(OMOS_VERSION_SOURCE).new; \
        cmp -s $(OMOS_VERSION_SOURCE).new $(OMOS_VERSION_SOURCE) && rm $(OMOS_VERSION_SOURCE).new || mv $(OMOS_VERSION_SOURCE).new $(OMOS_VERSION_SOURCE))
XODK_TITLE := OMOS
XODK_TITLE_ID := XO-902
OMOS_SRC := ../../src
include ../../src/omos.mk
XODK_SOURCES := main.cpp banks.cpp screen.cpp $(OMOS_SCREEN_SOURCES) $(OMOS_CONSOLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES) $(OMOS_VERSION_SOURCE)
include $(XODK_SDK)/xodk.mk
# XODK's build reads header dependencies only for objects under build/bin/objects, and the shared library's objects land
# beside it (build/bin/src): rebuild them whenever any OMOS header changes, or they keep an old class layout.
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
