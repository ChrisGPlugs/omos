# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
#
# Host unit tests of the chip drivers (Xenium, 1 MB Aladdin), the settings format, the EEPROM library and the hard disk security library (no test framework, no dependency beyond a C++23 compiler).
#   make -C tests/host          build and run every test, every power-cut point (standard and full tiers): RESULT: PASSED or FAILED
#   make -C tests/host fast     the same with the power cuts sampled (test.hpp): the fast tier, under a minute
#   make -C tests/host run ARGS='Xenium'   only the tests whose names contain an argument
# Objects build in parallel (make -j is set below); each depends on every header, so a header change rebuilds them all.
CXX      ?= clang++
LLVM_CXX := $(firstword $(wildcard /usr/lib/llvm-21/bin/clang++) $(CXX))
BUILD    ?= ../../build/host_tests
OMOS_SRC := ../../src
include ../../src/omos.mk
SOURCES  := test_main.cpp test_xenium.cpp test_aladdin.cpp test_install.cpp test_settings.cpp test_settings_backup.cpp test_eeprom.cpp test_eeprom_service.cpp test_hdd.cpp test_report.cpp $(OMOS_PORTABLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_LIBRARY_SOURCES)
CXXFLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
MAKEFLAGS += -j$(shell nproc)
HEADERS  := $(wildcard *.hpp) $(OMOS_HEADERS)
# One object per source, named after its path so src/x/y.cpp and test_y.cpp cannot collide.
OBJECTS  := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(subst ../../,,$(SOURCES)))
ARGS     ?=

.PHONY: run fast checks
run: $(BUILD)/omos_host_tests
	$(BUILD)/omos_host_tests $(ARGS)
	$(MAKE) --no-print-directory checks

fast: $(BUILD)/omos_host_tests
	$(BUILD)/omos_host_tests --sampled $(ARGS)
	$(MAKE) --no-print-directory checks

checks: $(BUILD)/omos_host_tests
	python3 -I check_settings_format.py $(BUILD)/omos_host_tests
	python3 -I check_manifest_regions.py $(BUILD)/omos_host_tests
	python3 -I check_fatx_names.py

$(BUILD)/obj/%.o: %.cpp $(HEADERS)
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/obj/src/%.o: ../../src/%.cpp $(HEADERS)
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/omos_host_tests: $(OBJECTS)
	$(LLVM_CXX) $(CXXFLAGS) $(OBJECTS) -o $@

