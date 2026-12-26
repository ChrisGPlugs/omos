#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Checks of the test harness itself, on real xemu runs (full tier). The suites run a case again when xemu itself froze (harness.py's
diagnosis: QMP silent) and never when the guest hung, so the diagnosis must tell the two apart; and the boot checks rely on the stock OXOS
kernel behaving as OXOS documents. (From omos_freeze_test.py and omos_m1_test.py's baseline, 2026-12-22; docs/testing.md.)

usage: test_harness.py [--tier full] [--only guest_hang,...] [--out DIR] [--no-build] [--list]

Cases (xemu profile):
  guest_hang   the guest stops making progress while xemu works (an until: step waits for text that never comes): the diagnosis must find
               QMP answering and give a guest verdict, never "xemu froze"
  xemu_freeze  xemu's process is stopped (SIGSTOP: every thread waits, as in a real freeze) and the next screenshot gets no answer: the
               diagnosis must find QMP silent and say "xemu froze"
  presses      60 presses, each pair right after a screenshot: the title takes every one, once (src/pad_log)
  lost_press   a press while the guest is paused: the run fails as LOST PRESS, naming the button
  start_image  a run that saves settings to the flash leaves its start image as it was: cases share start images
  baseline     the stock serial OXOS in the boot bank (no FLASHBOOT), no title: the splash, then OXOS's own No HDD error (9), and no Xenium
               bank write (the FLASHBOOT hand-over is OMOS's kernel's, test_boot.py)
Output: DIR/xemu/<case>/ and DIR/summary.txt; exit status 0 when every case passed.
"""
import os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
from test_boot import image  # noqa: E402
from test_settings import RENAME  # noqa: E402

PRESSES = 60
STEPS = {"guest_hang": ["until:READY@120", "until:THIS TEXT NEVER COMES@10"], "xemu_freeze": ["until:READY@120", "sigstop", "shot:frozen"]}


def diagnosis_case(case):
    def fn(ctx, profile, where):
        run = H.boot(image(ctx, "xenium", "a"), where, STEPS[case], profile, timeout=400)
        d = run.state.get("diagnosis", {})
        if case == "guest_hang":
            ok = run.rc == 3 and d.get("qmp_answers") is True and d.get("verdict") in ("guest hung", "guest running, no progress")
        else:
            ok = run.rc == 5 and d.get("qmp_answers") is False and d.get("verdict") == "xemu froze"
        return ok, f"exit {run.rc}, diagnosis: {H.diagnosis_text(run.state)}"
    return fn


def start_image(ctx, profile, where):
    start = image(ctx, "xenium", "a")
    before = open(start, "rb").read()
    run = H.boot(start, where, H.LIST_START + RENAME, profile, timeout=300)
    saves = run.serial.count("settings saved (")
    same = open(start, "rb").read() == before
    return run.rc == 0 and saves == 2 and same, f"exit {run.rc}, {saves} saves, start image {'unchanged' if same else 'CHANGED'}"


def baseline(ctx, profile, where):
    run = H.boot(image(ctx, "xenium", "stock"), where, H.ERROR_STEPS, profile, kernel_map=os.path.dirname(H.STOCK_SERIAL), timeout=300)
    if run.rc or "error" in run.state:
        return False, f"xemu: {run.state.get('error', run.rc)}"
    last = run.state["shots"][-1]
    if last.get("bug_check_code"):
        return False, f"bug check {last['bug_check_code']:#x}"
    code = last.get("fatal_error_code")
    banks = [v for r, v in H.xenium_writes(run.xemu) if r == "EF"]
    return code == 9 and not banks, f"fatal error {code} (OXOS's No HDD error expected: 9), bank writes {banks}"


def presses(ctx, profile, where):
    """Many presses, each right after a screenshot (which holds xemu up): the title takes every one, once."""
    steps = H.LIST_START + [s for i in range(PRESSES // 2) for s in (f"shot:p{i}", "press:DOWN", "press:UP")]
    run = H.boot(image(ctx, "xenium", "a"), where, steps, profile, timeout=400)
    made = run.state.get("presses", [])
    taken = [line for line in run.serial.splitlines() if line in ("PAD: DOWN", "PAD: UP")]
    late = sorted((p[2] for p in made if len(p) > 2 and p[2]), reverse=True)[:3]
    return run.rc == 0 and len(made) == PRESSES and len(taken) == PRESSES, f"exit {run.rc}, {len(made)} presses, {len(taken)} taken, slowest {late} s"


def lost_press(ctx, profile, where):
    """A press the title cannot take (the guest is paused) is reported as one, and fails the run."""
    run = H.boot(image(ctx, "xenium", "a"), where, H.LIST_START + ["pause", "press:DOWN"], profile, timeout=300)
    error = run.state.get("error", "")
    return run.rc == 3 and error.startswith("LOST PRESS: DOWN"), f"exit {run.rc}: {error}"


CASES = [H.Case("guest_hang", diagnosis_case("guest_hang"), full=("xemu",), retry=False),
         H.Case("xemu_freeze", diagnosis_case("xemu_freeze"), full=("xemu",), retry=False),
         H.Case("presses", presses, full=("xemu",)),
         H.Case("lost_press", lost_press, full=("xemu",), retry=False),
         H.Case("start_image", start_image, full=("xemu",)),
         H.Case("baseline", baseline, full=("xemu",))]

if __name__ == "__main__":
    sys.exit(H.suite_main("harness", __doc__, CASES, ["manager", "flashboot", "stock", "images"]))
