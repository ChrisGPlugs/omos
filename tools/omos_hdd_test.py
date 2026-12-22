#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The hard disk security library end to end in xemu-xenium (docs/libraries_plan.md, phase 5; decision L8).

usage: omos_hdd_test.py [--out DIR] [--xemu PATH] [--timeout S] [--no-build]

Builds hddtest/ and boots it on OXOS's serial kernel in xemu-xenium, whose IDE drive models ATA security (the ide-hd
property security-state, a file that outlives each run as a drive keeps its passwords). Each boot is a power-on: xemu is
started, the title runs one step, xemu is stopped. The disk, the EEPROM (so the console's hard disk key) and the security
state are kept from one boot to the next:
  1 lock    Operation B locks the drive (the state file then holds security enabled, a user password and the master
            password, L2);
  2 unlock  the drive comes up locked, the kernel unlocks it at boot with the password it derives, the title verifies
            Operation B and runs Operation A (the state file then holds security disabled, no user password);
  3 final   the drive comes up not secured.
Then a boot of a fresh disk locked with a password this console does not derive: the kernel's unlock is refused and it
stops at fatal error 6 (so a title that runs is evidence that the kernel unlocked the drive, L7).

The BIOS boots from the Xenium device's bank 0 (the console's own flash, tsop-path), as xemu-xenium loads no BIOS
without a modchip device (xemu.toml still names it as flashrom_path: without one, xemu's front end never starts the
machine). xemu is stopped by its PID. Output: DIR/<boot>/ (serial.log, xemu.log, state.txt after the boot, with the master
password written as <master>). The drive state, disk and EEPROM live in a temporary folder outside DIR, removed at the end.
The master password is read from the library's source (src/hdd_security/hdd_security.cpp, MasterPassword()) at run time,
never spelled out here.
Exit status 0 and RESULT: PASSED when every boot did what it should.
"""
import argparse, os, re, shutil, signal, subprocess, sys, tempfile, time

HERE = os.path.dirname(os.path.abspath(__file__))
OMOS = os.path.dirname(HERE)
WS = os.path.dirname(OMOS)
DEFAULT_XEMU = os.path.join(WS, "xemu-xenium", "build", "qemu-system-i386")
BIOS = os.path.join(WS, "OXOS", "build", "kernel", "trace_basic", "bios.bin")
DISK = os.path.join(WS, "OXOS", "third_party", "xemu_dashboard", "xemu_dashboard.qcow2")
TITLE = os.path.join(OMOS, "tests", "titles", "hddtest")
ISO = os.path.join(TITLE, "build", "xemu", "OMOS_HDD_Security_Test", "OMOS_HDD_Security_Test.iso")
CRASHES = ("*** bug check", "*** unhandled exception", "*** fatal error")
LIBRARY = os.path.join(OMOS, "src", "hdd_security", "hdd_security.cpp")


def library_master():
    """The master password as the library defines it (MasterPassword()'s MASTER array of character literals)."""
    m = re.search(r"\bMASTER\[\]\s*=\s*\{([^}]*)\}", open(LIBRARY).read())
    if not m:
        sys.exit(f"the master password array was not found in {LIBRARY}")
    return bytes(ord(c) for c in re.findall(r"'(.)'", m.group(1)))


MASTER_HEX = library_master().ljust(32, b"\0").hex()


def masked(text):
    """text with the master password, plain or as the state file's hex, written as <master>."""
    master = library_master()
    for form in (MASTER_HEX, MASTER_HEX.upper(), master.hex(), master.hex().upper(), master.decode()):
        text = text.replace(form, "<master>")
    return text


def boot(name, out, work, xemu, timeout, until):
    """One power-on: xemu runs until serial.log holds one of until's markers or a crash line, or the time is up.
    Returns (marker found or None, serial text, xemu log text)."""
    where = os.path.join(out, name)
    os.makedirs(where, exist_ok=True)
    serial = os.path.join(where, "serial.log")
    with open(os.path.join(work, "xemu.toml"), "w") as f:
        f.write("[general]\nshow_welcome = false\nskip_boot_anim = true\n\n[sys]\nmem_limit = '64'\n\n[sys.files]\nbootrom_path = ''\n"
                f"flashrom_path = '{work}/bios.bin'\n"
                f"eeprom_path = '{work}/eeprom.bin'\nhdd_path = '{work}/hdd.qcow2'\ndvd_path = '{ISO}'\n")
    cmd = ["stdbuf", "-o0", "-e0", xemu, "-config_path", os.path.join(work, "xemu.toml"),
           "-device", f"modchip-xenium,rom-path={work}/xenium.bin,tsop-path={work}/bios.bin,boot-bank=0",
           "-global", f"ide-hd.security-state={work}/security.txt",
           "-device", "lpc47m157", "-serial", f"file:{serial}"]
    env = dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy")
    log = open(os.path.join(where, "xemu.log"), "w")
    p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=work)
    found = None
    deadline = time.time() + timeout
    text = ""
    while time.time() < deadline and p.poll() is None:
        time.sleep(0.5)
        text = open(serial, errors="replace").read() if os.path.exists(serial) else ""
        found = next((m for m in until + CRASHES if m in text), None)
        if found:
            time.sleep(1)  # the lines after the marker
            break
    if p.poll() is None:
        p.send_signal(signal.SIGTERM)
        try:
            p.wait(10)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait(10)
    log.close()
    text = open(serial, errors="replace").read() if os.path.exists(serial) else ""
    if found is None and p.returncode not in (None, 0, -signal.SIGTERM):
        found = None
    state = os.path.join(work, "security.txt")
    if os.path.exists(state):
        with open(os.path.join(where, "state.txt"), "w") as f:
            f.write(masked(open(state).read()))
    logs = {}
    for name_ in ("serial.log", "xemu.log"):  # the logs in DIR never hold the master password either
        path = os.path.join(where, name_)
        logs[name_] = masked(open(path, errors="replace").read()) if os.path.exists(path) else ""
        if os.path.exists(path):
            with open(path, "w") as f:
                f.write(logs[name_])
    return found, logs["serial.log"], logs["xemu.log"]


def state(work):
    path = os.path.join(work, "security.txt")
    if not os.path.exists(path):
        return {}
    return dict(line.split("=", 1) for line in open(path).read().splitlines()[1:] if "=" in line)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default=os.path.join(WS, "logs", "omos_hdd_test-" + time.strftime("%Y%m%d-%H%M%S")))
    ap.add_argument("--xemu", default=DEFAULT_XEMU)
    ap.add_argument("--timeout", type=int, default=150)
    ap.add_argument("--no-build", action="store_true")
    a = ap.parse_args()
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    if not a.no_build:
        with open(os.path.join(out, "build.log"), "w") as log:
            if subprocess.run(["make", "-C", TITLE, "iso"], stdout=log, stderr=subprocess.STDOUT, timeout=900).returncode != 0:
                print(f"build failed: {out}/build.log\nRESULT: FAILED")
                return 2

    checks = []

    def check(ok, what):
        checks.append(ok)
        print(("PASS " if ok else "FAIL ") + what, flush=True)
        return ok

    def prepare(work):
        os.makedirs(work, exist_ok=True)
        shutil.copy(BIOS, os.path.join(work, "bios.bin"))
        shutil.copy(DISK, os.path.join(work, "hdd.qcow2"))
        with open(os.path.join(work, "xenium.bin"), "wb") as f:
            f.write(b"\xff" * (2 * 1024 * 1024))  # an erased Xenium flash: bank 0 hands the bus to the console's own flash

    scratch = tempfile.mkdtemp(prefix="omos_hdd_")  # the drive state holds the master password: kept out of DIR
    work = os.path.join(scratch, "work")
    prepare(work)
    done = ("RESULT: PASSED", "RESULT: FAILED")

    # 1: lock
    found, serial, xlog = boot("1-lock", out, work, a.xemu, a.timeout, done)
    check(found == "RESULT: PASSED" and "NEXT power cycle" in serial, f"boot 1 (lock): {found}")
    check(os.path.exists(os.path.join(work, "eeprom.bin")), "the EEPROM is kept for the next boots (the same hard disk key)")
    s = state(work)
    check(s.get("enabled") == "1" and s.get("maximum") == "0" and s.get("user", "-") != "-" and s.get("master") == MASTER_HEX,
          "the drive holds security enabled, HIGH, a user password and the master password")
    check("SET PASSWORD master: done" in xlog and "SET PASSWORD user, high: done" in xlog, "xemu saw SET PASSWORD master, then user")

    # 2: unlock (the kernel's boot unlock, then Operation A)
    found, serial, xlog = boot("2-unlock", out, work, a.xemu, a.timeout, done)
    check(found == "RESULT: PASSED" and "NEXT power cycle" in serial, f"boot 2 (unlock): {found}")
    check("power-on, security enabled, high, locked" in xlog, "the drive came up locked")
    unlock, disable = xlog.find("UNLOCK user: done"), xlog.find("DISABLE PASSWORD user: done")
    check(0 <= unlock < disable and "aborted" not in xlog, "the kernel unlocked it at boot, then Operation A disabled it; nothing aborted")
    s = state(work)
    check(s.get("enabled") == "0" and s.get("user") == "-" and s.get("master") == MASTER_HEX, "the drive holds security disabled, no user password")

    # 3: final
    found, serial, xlog = boot("3-final", out, work, a.xemu, a.timeout, done)
    check(found == "RESULT: PASSED" and "NEXT done" in serial, f"boot 3 (final): {found}")
    check("power-on, security disabled" in xlog, "the drive came up not secured")

    # 4: a drive locked by a password this console does not derive
    foreign = os.path.join(scratch, "work-foreign")
    prepare(foreign)
    shutil.copy(os.path.join(work, "eeprom.bin"), os.path.join(foreign, "eeprom.bin"))
    with open(os.path.join(foreign, "security.txt"), "w") as f:
        f.write(f"xemu-ata-security 1\nenabled=1\nmaximum=0\nuser={bytes(range(1, 33)).hex()}\nmaster={MASTER_HEX}\n")
    found, serial, xlog = boot("4-foreign-lock", out, foreign, a.xemu, a.timeout, done)
    check(found == "*** fatal error" and "*** fatal error 6" in serial, f"boot 4 (another console's lock): {found}, the kernel stops at fatal error 6")
    check("UNLOCK aborted: wrong password (1)" in xlog and "wrong password (2)" not in xlog, "the kernel tried once, and was refused")

    shutil.rmtree(scratch, ignore_errors=True)
    passed = all(checks)
    print(f"{sum(checks)}/{len(checks)} checks, logs: {out}")
    print("RESULT: PASSED" if passed else "RESULT: FAILED")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
