# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
#
# Host unit tests of the chip drivers (Xenium, 1 MB Aladdin), the settings format, the EEPROM library and the hard disk security library (no test framework, no dependency beyond a C++23 compiler).
#   make -C tests/host          build and run: prints RESULT: PASSED or FAILED
CXX      ?= clang++
LLVM_CXX := $(firstword $(wildcard /usr/lib/llvm-21/bin/clang++) $(CXX))
BUILD    ?= ../../build/host_tests
OMOS_SRC := ../../src
include ../../src/omos.mk
SOURCES  := test_main.cpp test_xenium.cpp test_settings.cpp test_settings_backup.cpp test_eeprom.cpp test_eeprom_service.cpp test_hdd.cpp test_report.cpp $(OMOS_PORTABLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_LIBRARY_SOURCES)
CXXFLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined

.PHONY: run
run: $(BUILD)/omos_host_tests
	$(BUILD)/omos_host_tests
	python3 -I check_settings_format.py $(BUILD)/omos_host_tests
	python3 -I check_manifest_regions.py $(BUILD)/omos_host_tests

$(BUILD)/omos_host_tests: $(SOURCES) sim_xenium.hpp sim_aladdin.hpp sha256.hpp sha1.hpp test.hpp $(OMOS_HEADERS)
	mkdir -p $(BUILD)
	$(LLVM_CXX) $(CXXFLAGS) $(SOURCES) -o $@
