# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
# The OMOS diagnostic: an XBE that reports what the modchip's ports, flash ID, CFI table and sector protection say, and
# which board OMOS takes it for. Read only. Started from any dashboard; nothing installed needed.
# out/flash/omos_diag_vX.Y.Z.xbe is its default.xbe.
XODK_WS ?= $(abspath ../../..)
OMOS_XODK_SDK ?= $(XODK_WS)/sdk/xodk_v0.1.15_linux_x86_64/xodk
override XODK_SDK := $(OMOS_XODK_SDK)
# OMOS's version (../../VERSION), as the manager takes it.
OMOS_VERSION := $(strip $(file < $(abspath ../../VERSION)))
OMOS_VERSION_SOURCE := build/generated/version.cpp
OMOS_VERSION_TEXT := // Generated from ../../VERSION by the Makefile.\nnamespace omos { extern const char VERSION[] = "$(OMOS_VERSION)"; }\n
$(shell mkdir -p build/generated; printf '$(OMOS_VERSION_TEXT)' > $(OMOS_VERSION_SOURCE).new; \
        cmp -s $(OMOS_VERSION_SOURCE).new $(OMOS_VERSION_SOURCE) && rm $(OMOS_VERSION_SOURCE).new || mv $(OMOS_VERSION_SOURCE).new $(OMOS_VERSION_SOURCE))
XODK_TITLE := OMOS Diagnostic
XODK_TITLE_ID := XO-904
OMOS_SRC := ../../src
include ../../src/omos.mk
XODK_SOURCES := main.cpp $(OMOS_CONSOLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_TOOL_SOURCES) $(OMOS_SCREEN_SOURCES) $(OMOS_VERSION_SOURCE)
include $(XODK_SDK)/xodk.mk
# XODK's build reads header dependencies only for objects under build/bin/objects, and the shared library's objects land
# beside it (build/bin/src): rebuild them whenever any OMOS header changes, or they keep an old class layout.
$(call xodk_objects,$(filter $(OMOS_SRC)/%,$(XODK_SOURCES))): $(OMOS_HEADERS)
