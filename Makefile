# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
#
# OMOS's test tiers (docs/testing.md). Each writes out/tests/<tier>_<time>/summary.txt.
#   make test-fast       every commit: host tests (power cuts sampled) and host checks, under a minute
#   make test-standard   every merge to dev: every power cut, then each xemu suite on its standard profiles, about 46 minutes
#   make test-full       before each release: every case on every profile, harness checks, boot time, reproducible builds, about 1 h 50 min
#   make test-hardware   prints the hardware checklist (docs/testing.md): hardware tests are run by hand, never by a script
# The titles build in their own folders (apps/<name>, make there); this file only runs tests.
.PHONY: test-fast test-standard test-full test-hardware
test-fast:
	python3 -I tools/tests/run_tier.py fast

test-standard:
	python3 -I tools/tests/run_tier.py standard

test-full:
	python3 -I tools/tests/run_tier.py full

test-hardware:
	@sed -n '/^## Hardware checklist/,/^## /p' docs/testing.md | sed '$$d'
