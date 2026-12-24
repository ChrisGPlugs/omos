#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Runs the host tests in several processes side by side, each test in exactly one of them (omos_host_tests --share=K/N), and prints their
output one after another. Exit status 0 when every process passed.

usage: run_shares.py BINARY [--sampled] [NAME ...]     with a NAME: one process
"""
import subprocess
import sys

SHARES = 4


def main():
    binary, args = sys.argv[1], sys.argv[2:]
    shares = 1 if any(not a.startswith("--") for a in args) else SHARES
    running = [subprocess.Popen([binary, f"--share={k}/{shares}"] + args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) for k in range(shares)]
    failed = 0
    for process in running:
        output, _ = process.communicate()
        sys.stdout.write(output.decode("utf-8", "replace"))
        failed += process.returncode != 0
    print(f"{shares - failed} of {shares} processes passed\nRESULT: {'FAILED' if failed else 'PASSED'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
