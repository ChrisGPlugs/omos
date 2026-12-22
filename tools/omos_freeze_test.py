#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Checks omos_xemu.py's freeze diagnosis on real xemu runs, so that a hang of OMOS or its kernel can never pass as an xemu freeze.

usage: omos_freeze_test.py IMAGE OUT_DIR

  guest_hang   the guest stops making progress while xemu works (an until: step waits for text that never comes): the diagnosis must find QMP answering
               and give a guest verdict, never "xemu froze"
  xemu_freeze  xemu's process is stopped (SIGSTOP: every thread waits, as in a real freeze) and the next screenshot gets no answer: the diagnosis
               must find QMP silent and say "xemu froze"
IMAGE is any OpenXenium image that boots to its title with the serial kernel (omos_m2_test.py's images/a.bin). Prints RESULT: PASSED or FAILED.
"""
import json, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
CASES = {
    "guest_hang": ["until:READY@120", "until:THIS TEXT NEVER COMES@10"],
    "xemu_freeze": ["until:READY@120", "sigstop", "shot:frozen"],
}


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    image, out = sys.argv[1], os.path.abspath(sys.argv[2])
    failed = 0
    for case, steps in CASES.items():
        where = os.path.join(out, case)
        r = subprocess.run(["python3", "-I", os.path.join(HERE, "omos_xemu.py"), image, where, "--serial", "--steps", ",".join(steps)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, timeout=400)
        d = json.load(open(os.path.join(where, "state.json"))).get("diagnosis", {})
        if case == "guest_hang":
            ok = r.returncode == 3 and d.get("qmp_answers") is True and d.get("verdict") in ("guest hung", "guest running, no progress")
        else:
            ok = r.returncode == 5 and d.get("qmp_answers") is False and d.get("verdict") == "xemu froze"
        print(f"{case}: {'PASS' if ok else 'FAIL'}: exit {r.returncode}, diagnosis {json.dumps(d)}", flush=True)
        failed += not ok
    print(f"RESULT: {'PASSED' if not failed else 'FAILED'} ({failed} failure(s))")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
