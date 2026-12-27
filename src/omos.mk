# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
#
# OMOS's shared library: the chip drivers with their hard guards (src/chip, src/xenium, src/aladdin), the settings
# format (src/settings), the install the flash tool runs (src/install), and the console side (src/console: port I/O,
# the LPC flash window, restarting; src/files: the hard disk and memory units). Every OMOS title includes this file and
# adds $(OMOS_CONSOLE_SOURCES) to XODK_SOURCES; the host tests take $(OMOS_PORTABLE_SOURCES), which need nothing of the
# console. Paths are relative to the includer (XODK's build names objects after them): OMOS_SRC is this folder from
# there: ../src for a title one folder down (the default), ../../src for apps/<name>/, ../../../src for
# tests/titles/<name>/.
OMOS_SRC ?= ../src
# Reproducible builds: XODK stamps SOURCE_DATE_EPOCH, when it is set, instead of the clock (in each XBE's headers and certificate, its PE
# header and debug directory, and the disc image's volume descriptor), so two builds of the same tree are byte-identical
# (tools/tests/xemu/test_reproducible.py). It defaults to the last commit's time; a build may set its own.
# Evaluated here, once (:=), while MAKEFILE_LIST still ends with this file; exported only when it has a value (clang refuses an empty one).
ifeq ($(origin SOURCE_DATE_EPOCH),undefined)
SOURCE_DATE_EPOCH := $(shell git -C $(dir $(lastword $(MAKEFILE_LIST))) log -1 --format=%ct 2>/dev/null)
endif
ifneq ($(SOURCE_DATE_EPOCH),)
export SOURCE_DATE_EPOCH
endif
OMOS_PORTABLE_SOURCES := $(OMOS_SRC)/chip/chip.cpp $(OMOS_SRC)/chip/detect.cpp $(OMOS_SRC)/xenium/xenium.cpp $(OMOS_SRC)/aladdin/aladdin.cpp \
                         $(OMOS_SRC)/settings/settings.cpp $(OMOS_SRC)/bank_change/bank_change.cpp $(OMOS_SRC)/bankplan/bankplan.cpp $(OMOS_SRC)/bankplan/plan_text.cpp \
                         $(OMOS_SRC)/pc_volumes/pc_volumes.cpp
# The network's portable parts (the manager and the host tests): the time request and its answer, and HTTP.
OMOS_NETWORK_SOURCES := $(OMOS_SRC)/network/sntp.cpp $(OMOS_SRC)/network/http.cpp
OMOS_CONSOLE_SOURCES := $(OMOS_PORTABLE_SOURCES) $(OMOS_SRC)/console/console.cpp $(OMOS_SRC)/files/files.cpp
# The install (the flash tool and the host tests) and the settings reset, all the manager uses of it: the manager never installs OMOS.
OMOS_INSTALL_SOURCES := $(OMOS_SRC)/install/install.cpp
# What the XODK UI tools share (the diagnostic; the flash tool keeps its own copy for now): their log, dialogs and questions.
OMOS_TOOL_SOURCES := $(OMOS_SRC)/tool/tool.cpp
# The screens' shared parts (XODK's widgets): the console's facts for the information panel, and the tools' screen (an information
# panel, tabs and hints, as the manager's), and the report of the presses taken, for the tests.
OMOS_SCREEN_SOURCES := $(OMOS_SRC)/facts/facts.cpp $(OMOS_SRC)/layout/layout.cpp $(OMOS_SRC)/pad_log/pad_log.cpp
# The EEPROM and hard disk security libraries (docs/libraries_plan.md): their portable parts, which the host tests take, and
# with their console adapters, what a title adds to $(OMOS_CONSOLE_SOURCES).
OMOS_LIBRARY_SOURCES := $(OMOS_SRC)/secure/secure.cpp $(OMOS_SRC)/eeprom/eeprom.cpp $(OMOS_SRC)/eeprom/service.cpp \
                        $(OMOS_SRC)/hdd_security/hdd_security.cpp $(OMOS_SRC)/hdd_security/operations.cpp $(OMOS_SRC)/report/report.cpp
OMOS_LIBRARY_CONSOLE_SOURCES := $(OMOS_LIBRARY_SOURCES) $(OMOS_SRC)/eeprom/console/adapter.cpp $(OMOS_SRC)/hdd_security/console/adapter.cpp
OMOS_HEADERS := $(wildcard $(OMOS_SRC)/*/*.hpp $(OMOS_SRC)/*/*/*.hpp)
# The Xenium driver writes its settings slots in every build (decision 50: OMOS is not at release stage, so every build
# is a test build). OMOS_SETTINGS_WRITES=0 builds a manager and flash tool that refuse them (NOT QUALIFIED) and offer no
# EEPROM backup action, into their own folder, build/settings_writes_off/, so its objects never mix with the usual build's.
OMOS_SETTINGS_WRITES ?= 1
ifeq ($(OMOS_SETTINGS_WRITES),0)
XODK_CXXFLAGS_EXTRA += -DOMOS_XENIUM_SETTINGS_WRITES=0
XODK_BUILD_DIR ?= build/settings_writes_off
endif
