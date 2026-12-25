#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Runs the host tests side by side, one process a test (omos_host_tests --share=K/N with N the number of tests), at most one process a
core, and prints their output one after another. Exit status 0 when every process passed.

usage: run_shares.py BINARY [--sampled] [NAME ...]     with a NAME: one process
"""
import concurrent.futures
import os
import subprocess
import sys
import time

LIMIT = 1200  # seconds a test may take


def run(command):
    start = time.monotonic()
    try:
        done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=LIMIT)
        return done.returncode, done.stdout.decode("utf-8", "replace"), time.monotonic() - start
    except subprocess.TimeoutExpired as late:
        return 1, (late.stdout or b"").decode("utf-8", "replace") + f"stopped after {LIMIT} s: {' '.join(command)}\n", LIMIT


def main():
    binary, args = sys.argv[1], sys.argv[2:]
    names = subprocess.run([binary, "--list"], capture_output=True, text=True, check=True, timeout=30).stdout.split()
    shares = 1 if any(not a.startswith("--") for a in args) else len(names)
    workers = max(1, min(8, (os.cpu_count() or 2) // 2))
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        results = list(pool.map(run, [[binary, f"--share={k}/{shares}"] + args for k in range(shares)]))
    for _, output, _ in results:
        # One line a test; everything it printed when it failed, or when names were given.
        sys.stdout.write(output if shares == 1 or "RESULT: PASSED" not in output else "".join(
            line + "\n" for line in output.splitlines() if line.startswith(("PASS", "  "))))
    if shares > 1:
        slowest = sorted(zip((r[2] for r in results), names), reverse=True)[:3]
        print("slowest: " + ", ".join(f"{name} {seconds:.0f} s" for seconds, name in slowest))
    failed = sum(code != 0 for code, _, _ in results)
    print(f"{shares - failed} of {shares} {'test' if shares > 1 else 'processe'}s passed\nRESULT: {'FAILED' if failed else 'PASSED'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
