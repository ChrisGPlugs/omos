# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
#
# Host unit tests of the chip drivers (Xenium, 1 MB Aladdin), the settings format, the EEPROM library and the hard disk security library (no test framework, no dependency beyond a C++23 compiler).
#   make -C tests/host          build and run every test, every power-cut point (standard and full tiers): RESULT: PASSED or FAILED
#   make -C tests/host fast     the same with the power cuts sampled (test.hpp): the fast tier, under a minute
#   make -C tests/host run ARGS='Xenium'   only the tests whose names contain an argument
#   The memory-unit test (test_memory_units.cpp) builds XODK's memory-unit transport and FATX reader from the XODK checkout
#   XODK_SRC names (default: the workspace's, beside omos/), at the tag OMOS builds with, v0.1.15 (README.md).
# Objects build in parallel (make -j is set below); each depends on every header, so a header change rebuilds them all.
CXX      ?= clang++
LLVM_CXX := $(firstword $(wildcard /usr/lib/llvm-21/bin/clang++) $(CXX))
BUILD    ?= ../../build/host_tests
OMOS_SRC := ../../src
include ../../src/omos.mk
SOURCES  := test_main.cpp test_xenium.cpp test_aladdin.cpp test_install.cpp test_settings.cpp test_bank_change.cpp test_records.cpp test_bankplan.cpp test_settings_backup.cpp test_eeprom.cpp test_eeprom_service.cpp test_hdd.cpp test_report.cpp test_network.cpp $(OMOS_NETWORK_SOURCES) $(OMOS_PORTABLE_SOURCES) $(OMOS_INSTALL_SOURCES) $(OMOS_LIBRARY_SOURCES)
CXXFLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined
MAKEFLAGS += -j$(shell nproc)
HEADERS  := $(wildcard *.hpp) $(OMOS_HEADERS)
# One object per source, named after its path so src/x/y.cpp and test_y.cpp cannot collide.
OBJECTS  := $(patsubst %.cpp,$(BUILD)/obj/%.o,$(subst ../../,,$(SOURCES)))
ARGS     ?=
XODK_SRC ?= $(abspath ../../../xodk)
XODK_MU  := $(XODK_SRC)/src/console/memory_units
MU_FLAGS := -std=c++23 -O1 -g -Wall -Wextra -fsanitize=address,undefined -Ifake_xodk -I$(XODK_SRC)/src -I$(BUILD)/xodk_include
MU_OBJECTS := $(BUILD)/obj/mu/test_memory_units.o $(BUILD)/obj/mu/memory_units.o $(BUILD)/obj/mu/fatx_volume.o

# Random damages of a PC-formatted stick (check_pc_volumes.py), all images together; the fast tier runs fewer.
PC_DAMAGES ?= 100000
PC_FIELDS_EVERY ?= 1

.PHONY: run fast checks
run: $(BUILD)/omos_host_tests $(BUILD)/omos_mu_tests
	python3 -I run_shares.py $(BUILD)/omos_host_tests $(ARGS)
	$(MAKE) --no-print-directory checks

fast: $(BUILD)/omos_host_tests $(BUILD)/omos_mu_tests
	python3 -I run_shares.py $(BUILD)/omos_host_tests --sampled $(ARGS)
	$(MAKE) --no-print-directory checks PC_DAMAGES=5000 PC_FIELDS_EVERY=13

checks: $(BUILD)/omos_host_tests $(BUILD)/omos_mu_tests $(BUILD)/omos_pc_volumes
	timeout 60 $(BUILD)/omos_mu_tests
	python3 -I check_pc_volumes.py $(BUILD)/omos_pc_volumes --damages $(PC_DAMAGES) --fields-every $(PC_FIELDS_EVERY)
	python3 -I check_settings_format.py $(BUILD)/omos_host_tests
	python3 -I check_manifest_regions.py $(BUILD)/omos_host_tests
	python3 -I check_logo_shapes.py
	python3 -I check_fatx_names.py

$(BUILD)/obj/%.o: %.cpp $(HEADERS)
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/obj/src/%.o: ../../src/%.cpp $(HEADERS)
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/omos_host_tests: $(OBJECTS)
	$(LLVM_CXX) $(CXXFLAGS) $(OBJECTS) -o $@

# The PC file system readers alone, on stick images from the usual tools (check_pc_volumes.py). Optimised: it runs them many times.
$(BUILD)/omos_pc_volumes: pc_volumes_tool.cpp ../../src/pc_volumes/pc_volumes.cpp $(BUILD)/obj/src/settings/settings.o $(BUILD)/obj/src/chip/chip.o $(HEADERS)
	$(LLVM_CXX) $(CXXFLAGS) $(filter %.cpp %.o,$^) -o $@

# XODK's public headers where the SDK puts them (<xodk/console/memory_units.hpp>, <xodk/console/storage.hpp>).
$(BUILD)/xodk_include.stamp:
	@test -f $(XODK_MU)/memory_units.cpp || { echo "tests/host: no XODK checkout at XODK_SRC=$(XODK_SRC); clone kooscode/xodk at the tag v0.1.15 there, or pass XODK_SRC=..."; exit 1; }
	@mkdir -p $(BUILD)/xodk_include/xodk/console
	ln -sf $(XODK_MU)/memory_units.hpp $(XODK_SRC)/src/console/storage/storage.hpp $(BUILD)/xodk_include/xodk/console/
	touch $@

$(BUILD)/obj/mu/test_memory_units.o: test_memory_units.cpp test.hpp $(wildcard fake_xodk/*.h fake_xodk/*/*.h fake_xodk/*/*/*.h) $(BUILD)/xodk_include.stamp
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(MU_FLAGS) -Werror -c $< -o $@

$(BUILD)/obj/mu/%.o: $(BUILD)/xodk_include.stamp
	@mkdir -p $(dir $@)
	$(LLVM_CXX) $(MU_FLAGS) -Wno-missing-field-initializers -c $(XODK_MU)/$*.cpp -o $@

$(BUILD)/omos_mu_tests: $(MU_OBJECTS)
	$(LLVM_CXX) $(MU_FLAGS) $(MU_OBJECTS) -o $@
