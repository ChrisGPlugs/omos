# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The OMOS bank manager: the title OXOS's FLASHBOOT kernel boots from the chip's manager bank (omos_pack.py --title).
XODK_WS ?= $(abspath ../../..)
# Built on XODK's v0.1.15 release (decision 69): console::memory_units (reading BIOS images from memory units) and SOURCE_DATE_EPOCH are in
# it. An XODK_SDK the shell sets for other titles is not used: it could name an older SDK without them. OMOS_XODK_SDK names another one.
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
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
XODK_SOURCES := main.cpp banks.cpp logo.cpp net.cpp screen.cpp $(OMOS_NETWORK_SOURCES) $(OMOS_SCREEN_SOURCES) $(OMOS_CONSOLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_LIBRARY_CONSOLE_SOURCES) $(OMOS_VERSION_SOURCE)
# Built for size (decision 75): the manager's flash bank is 512 KiB, and XODK's own libraries come prebuilt. A debug build keeps XODK's -O0.
ifneq ($(XODK_DEBUG),yes)
XODK_OPTIMIZE ?= -Oz
endif
include $(XODK_SDK)/xodk.mk
# XODK's build reads header dependencies only for objects under build/bin/objects, and the shared library's objects land
# beside it (build/bin/src): rebuild them whenever any OMOS header changes, or they keep an old class layout.
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
