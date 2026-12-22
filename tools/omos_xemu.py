#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""Boot a 2 MiB OpenXenium image in Team Resurgent's xemu fork (-device modchip-xenium), with no hard disk, and save what it shows.

usage: omos_xemu.py IMAGE OUT_DIR [--shots 8,30] [--xemu PATH] [--serial] [--mem 64] [--map oxoskrnl.map]
       omos_xemu.py IMAGE OUT_DIR --serial --steps 'until:READY,shot:list,press:A,...' [--hold A] [--window]

The fork emulates the Xenium (flash banks on I/O 0xEF, LED on 0xEE) and prints every register access and bank switch on stdout (OUT_DIR/xemu.log). xemu
runs with SDL's offscreen driver (no window). At each time in --shots (seconds from power-on) the screen is read from guest memory as OXOS's
tools/fbshot.py does (the NV2A scan-out surface: right for screens the CPU draws: the boot splash, the kernel's error screens, a title's debug screen) and
saved as OUT_DIR/shot_<seconds>s.png, with EIP and the OXOS 2BL's flash-title record (physical 0x23A0) in OUT_DIR/state.json. --serial writes COM1
(a SERIAL=1 kernel's log, titles' printf) to OUT_DIR/serial.log. --map (the kernel's linker map) adds the kernel's fatal error code to each shot
(user_interface::FatalErrorCode: 0, or the error screen's code) and its last bug check (core::LastBugCheckCode: 0, or the panic's code). No MCPX boot ROM is used: OXOS needs none.

--steps runs a script instead of --shots, comma-separated, each step after the one before (tools/omos_pad.py's virtual pad, on controller port 1, presses
the buttons: A B X Y WHITE BLACK BACK START LT RT UP DOWN LEFT RIGHT):
  wait:S          wait S seconds
  until:TEXT[@S]  wait (at most S seconds, default 90) until serial.log has TEXT after the last text found; not found: exit status 3
  shot:NAME       save the screen as OUT_DIR/shot_NAME.png
  grab:NAME       with --window: save xemu's window (ffmpeg x11grab) as OUT_DIR/grab_NAME.png: the screen as shown, at any video mode
                  (shot: reads a 640 x 480 surface from guest memory, so a 720p frame comes out scrambled)
  press:B[:N]     press button B (N times);  down:B / up:B  hold it / let go
  mem:NAME:ADDRESS:SIZE  save guest physical memory as OUT_DIR/NAME.bin
  reset           a system reset (QMP system_reset: what xemu does for the SMC's reset and power cycle alike)
  sigstop         stop xemu's process (SIGSTOP): every thread waits, as when xemu freezes; tools/omos_freeze_test.py checks the diagnosis with it
--chip aladdin boots IMAGE (1 MiB) in the fork's modchip-aladdin device (the 1 MB Aladdin, OMOS docs/aladdin.md) instead of the Xenium; --chip-prop
KEY=VALUE sets one of its properties (wp=off, tbl=off, pad-bt=on, ...). --hold B holds button B from before power-on (until an up:B step). --usb-storage IMAGE plugs a raw memory unit image (tools/omos_media.py unit) into
front port 2 as a USB mass-storage device once QMP answers (as xemu plugs in its own memory units; xemu crashes when the device is on its command line). --window shows xemu's window (SDL on X11) instead of running offscreen.

--hdd IMAGE and --dvd ISO set xemu's own hard disk and DVD drive (hdd_path, dvd_path); a title on the DVD boots when the
flash's kernel runs none (the stock kernel from --tsop with --chip-prop boot-bank=0, for example).
Exit status 0 when xemu ran to the last shot or step, 3 when an until: step timed out, 5 when xemu died or froze.

When xemu stops answering (a QMP command times out) or an until: step times out, the run is diagnosed before xemu is stopped, and state.json's
"diagnosis" says what was still alive: whether QMP answers a probe within PROBE_TIMEOUT s, the guest's run state, whether EIP moves, whether the picture on
screen changes (frames), and xemu's CPU use. Its "verdict" is "xemu froze" only when QMP no longer answers: xemu itself stopped (OXOS CLAUDE.md). When QMP
still answers, the emulator works and whatever stopped is the guest: "guest hung" (EIP and picture still) or "guest running, no progress"; neither is a
freeze, so a test must count it as a failure, never run it again.
"""
import argparse, json, os, signal, socket, struct, subprocess, sys, time, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import omos_pad  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_XEMU = os.path.join(HERE, "..", "..", "xemu-xenium", "build", "qemu-system-i386")
QMP_TIMEOUT = 60  # seconds without an answer: xemu froze (as OXOS's tests; with a window xemu sometimes answers after 15 s)
PROBE_TIMEOUT = 15  # seconds the diagnosis waits for QMP to answer its probe


class Qmp:
    def __init__(self, path, deadline):
        while True:
            try:
                self.sock = socket.socket(socket.AF_UNIX)
                self.sock.settimeout(QMP_TIMEOUT)
                self.sock.connect(path)
                break
            except OSError:
                self.sock.close()
                if time.time() > deadline:
                    raise TimeoutError("xemu's QMP socket never opened")
                time.sleep(0.2)
        self.f = self.sock.makefile("rw")
        self.f.readline()
        self.cmd("qmp_capabilities")

    next_id = 0  # each command's id: an answer that comes late, after its command timed out, is told apart from the next one's

    def cmd(self, name, **args):
        Qmp.next_id += 1
        ident = Qmp.next_id
        message = {"execute": name, "id": ident}
        if args:
            message["arguments"] = args
        self.f.write(json.dumps(message) + "\n")
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise TimeoutError("xemu closed QMP")
            r = json.loads(line)
            if ("return" in r or "error" in r) and r.get("id", ident) == ident:
                return r

    def probe(self, seconds):
        """The guest's run state ("running", "paused", ...) if QMP answers query-status within seconds, else None."""
        self.sock.settimeout(seconds)
        try:
            return self.cmd("query-status").get("return", {}).get("status", "?")
        except (OSError, TimeoutError, ValueError):
            return None
        finally:
            self.sock.settimeout(QMP_TIMEOUT)

    def hmp(self, line):
        return self.cmd("human-monitor-command", **{"command-line": line}).get("return", "")

    def words(self, address, count):
        out = self.hmp(f"xp/{count}wx {address:#x}")
        return [int(w, 16) for row in out.splitlines() if ":" in row for w in row.split(":")[1].split()]


def png(path, data, w=640, h=480, pitch=640 * 4):
    raw = bytearray()
    for y in range(h):
        raw += b"\0"
        row = data[y * pitch:y * pitch + w * 4]
        for x in range(w):
            raw += bytes((row[4 * x + 2], row[4 * x + 1], row[4 * x]))

    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(bytes(raw), 6))
                + chunk(b"IEND", b""))


def map_address(path, symbol):
    """The address of a variable in an OXOS kernel's lld-link map (the "Address" column of its symbol lines)."""
    for line in open(path):
        parts = line.split()
        if len(parts) >= 4 and parts[1] == symbol:
            return int(parts[2], 16)
    return None


def shot(q, out, seconds, fatal_at=None, bugcheck_at=None):
    start = q.words(0xFD600800, 1)[0] & 0x03FFFFFF  # NV2A PCRTC start address: the surface on screen
    dump = os.path.join(out, f"fb_{seconds}.bin")
    # The guest is paused while its picture is read: a dump taken while the GPU draws into it has frozen xemu (2026-12-12).
    q.cmd("stop")
    try:
        q.cmd("pmemsave", val=start, size=640 * 4 * 480, filename=dump)
    finally:
        q.cmd("cont")
    for _ in range(50):  # pmemsave writes the file before it answers; allow a slow disk
        if os.path.exists(dump) and os.path.getsize(dump) >= 640 * 4 * 480:
            break
        time.sleep(0.1)
    data = open(dump, "rb").read()
    os.remove(dump)
    name = f"shot_{seconds}s.png" if isinstance(seconds, int) else f"shot_{seconds}.png"
    png(os.path.join(out, name), data)
    regs = q.hmp("info registers")
    eip = next((t.split("=")[1] for t in regs.split() if t.startswith("EIP=")), "?")
    record = q.words(0x23A0, 4)
    result = {"seconds": seconds, "png": name, "surface": f"{start:#x}", "eip": eip, "flash_title_record": [f"{v:#010x}" for v in record]}
    if fatal_at:
        result["fatal_error_code"] = int(q.hmp(f"x/1wx {fatal_at:#x}").split(":")[1].split()[0], 16)
    if bugcheck_at:
        result["bug_check_code"] = int(q.hmp(f"x/1wx {bugcheck_at:#x}").split(":")[1].split()[0], 16)
    return result


class StepTimeout(Exception):
    pass


def cpu_seconds(pid):
    """xemu's CPU time so far (all its threads), from /proc, or None."""
    try:
        fields = open(f"/proc/{pid}/stat").read().rsplit(")", 1)[1].split()
        return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
    except (OSError, IndexError, ValueError):
        return None


def diagnose(q, p, seconds=3.0):
    """What still works once a run stopped responding: QMP, the guest CPU, the picture, xemu's own CPU use (see the docstring)."""
    d = {"xemu_running": p.poll() is None}
    before, began = cpu_seconds(p.pid), time.time()
    d["qmp_answers"] = False
    status = q.probe(PROBE_TIMEOUT) if q else None
    if status is not None:
        d["qmp_answers"], d["guest_status"] = True, status
        eips, frames = set(), set()
        for _ in range(4):
            try:
                regs = q.hmp("info registers")
                eips.add(next((t.split("=")[1] for t in regs.split() if t.startswith("EIP=")), "?"))
                start = q.words(0xFD600800, 1)[0] & 0x03FFFFFF
                # The picture's top quarter, by its address and a sample of its words: a flip or a redraw changes it.
                frames.add((start, tuple(q.words(start, 64)), tuple(q.words(start + 640 * 4 * 120, 64))))
            except (OSError, TimeoutError, ValueError, IndexError):
                break
            time.sleep(seconds / 4)
        d["eip_moves"], d["frames_change"] = len(eips) > 1, len(frames) > 1
        d["eips"] = sorted(eips)
    else:
        time.sleep(seconds)
    after = cpu_seconds(p.pid)
    if before is not None and after is not None:
        d["xemu_cpu_percent"] = round(100 * (after - before) / max(time.time() - began, 0.1), 1)  # one host core is 100
    if not d["xemu_running"]:
        d["verdict"] = "xemu died"
    elif not d["qmp_answers"]:
        d["verdict"] = "xemu froze"
    elif d.get("eip_moves") or d.get("frames_change"):
        d["verdict"] = "guest running, no progress"
    else:
        d["verdict"] = "guest hung"
    return d


def grab_window(pid, path):
    """Saves the X11 window of xemu process pid (the one titled "xemu ...") as a PNG with ffmpeg; False when none is found."""
    tree = subprocess.run(["xwininfo", "-root", "-tree"], capture_output=True, text=True, timeout=30).stdout
    for line in tree.splitlines():
        words = line.split()
        if len(words) < 2 or not words[0].startswith("0x") or '"xemu' not in line:
            continue
        owner = subprocess.run(["xprop", "-id", words[0], "_NET_WM_PID"], capture_output=True, text=True, timeout=30).stdout
        if owner.strip().endswith(f"= {pid}"):
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-window_id", words[0], "-i", os.environ.get("DISPLAY", ":0"),
                            "-frames:v", "1", path], timeout=60, check=False)
            return os.path.exists(path)
    return False


def run_steps(q, p, out, steps, pad, fatal_at, bugcheck_at, state, t0):
    serial_path = os.path.join(out, "serial.log")
    cursor = 0  # serial.log is searched from here: after the text the last until: step found
    for step in steps:
        kind, _, arg = step.partition(":")
        if p.poll() is not None:
            raise RuntimeError(f"xemu exited ({p.returncode}) before step {step}")
        if kind == "wait":
            time.sleep(float(arg))
        elif kind == "until":
            text, _, limit = arg.partition("@")
            deadline = time.time() + float(limit or 90)
            while True:
                log = open(serial_path, "rb").read().decode("latin-1") if os.path.exists(serial_path) else ""
                found = log.find(text, cursor)
                if found >= 0:
                    cursor = found + len(text)
                    state.setdefault("found", []).append({"text": text, "seconds": round(time.time() - t0, 2)})  # since xemu started
                    break
                if time.time() > deadline:
                    raise StepTimeout(f"until:{text}: not in serial.log after {float(limit or 90):.0f} s")
                if p.poll() is not None:
                    raise RuntimeError(f"xemu exited ({p.returncode}) during {step}")
                time.sleep(0.25)
        elif kind == "shot":
            result = shot(q, out, arg, fatal_at, bugcheck_at)
            state["shots"].append(result)
        elif kind == "grab":
            if not grab_window(p.pid, os.path.join(out, f"grab_{arg}.png")):
                print(f"grab:{arg}: xemu's window not found (needs --window and an X display)")
        elif kind == "press":
            button, _, count = arg.partition(":")
            for _ in range(int(count or 1)):
                pad.press(button.upper())
        elif kind == "mem":
            name, address, size = arg.split(":")
            dump = os.path.join(out, f"{name}.bin")
            q.cmd("pmemsave", val=int(address, 0), size=int(size, 0), filename=dump)
            for _ in range(50):
                if os.path.exists(dump) and os.path.getsize(dump) >= int(size, 0):
                    break
                time.sleep(0.1)
        elif kind == "reset":
            q.cmd("system_reset")
        elif kind == "sigstop":
            p.send_signal(signal.SIGSTOP)
        elif kind in ("down", "up"):
            pad.set(arg.upper(), kind == "down")
        else:
            raise ValueError(f"unknown step {step}")
        state["steps_done"] = state.get("steps_done", 0) + 1


def set_hd_flags(path):
    """Turns on 480p, 720p and widescreen in an EEPROM xemu made (a synthetic one, never a console's): the user section's video flags at 0x94, then
    the section's checksum at 0x60 (the complement of the 32-bit sum of the section's words, carries added back). Without the file, xemu makes one
    this run: run again for the flags."""
    if not os.path.exists(path):
        print("--hd: no EEPROM in OUT_DIR yet; xemu makes one now: run again for the HD flags")
        return
    data = bytearray(open(path, "rb").read())
    flags = struct.unpack_from("<I", data, 0x94)[0] | 0x00010000 | 0x00020000 | 0x00080000
    struct.pack_into("<I", data, 0x94, flags)
    struct.pack_into("<I", data, 0x60, 0)
    total = 0
    for i in range(0x60, 0xC0, 4):
        total += struct.unpack_from("<I", data, i)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", data, 0x60, ~total & 0xFFFFFFFF)
    open(path, "wb").write(data)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("image")
    ap.add_argument("out")
    ap.add_argument("--shots", default="8,30", help="seconds from power-on, comma-separated")
    ap.add_argument("--xemu", default=DEFAULT_XEMU)
    ap.add_argument("--serial", action="store_true")
    ap.add_argument("--mem", default="64", choices=["64", "128"])
    ap.add_argument("--map", help="the kernel's linker map (oxoskrnl.map), to read its fatal error code")
    ap.add_argument("--steps", help="a script of steps instead of --shots (see above)")
    ap.add_argument("--hold", help="a button held from before power-on")
    ap.add_argument("--window", action="store_true", help="show xemu's window")
    ap.add_argument("--tsop", help="the console's own flash image (256 KiB-1 MiB), which Xenium bank 0 boots")
    ap.add_argument("--xemu-arg", action="append", default=[], help="an argument added to xemu's command line (repeat), e.g. a -drive")
    ap.add_argument("--hdd", help="a hard disk image (xemu's hdd_path): xemu's own drive, so a -drive for it is not needed")
    ap.add_argument("--dvd", help="an ISO in the DVD drive (xemu's dvd_path), which the kernel boots when the flash runs no title")
    ap.add_argument("--usb-storage", help="a raw memory unit image plugged into front port 2")
    ap.add_argument("--chip", default="xenium", choices=["xenium", "aladdin"], help="the modchip device IMAGE is flashed to")
    ap.add_argument("--hd", action="store_true", help="the HDTV AV pack and, in an EEPROM already in OUT_DIR, 480p, 720p and widescreen on")
    ap.add_argument("--chip-prop", action="append", default=[], help="KEY=VALUE, a property of the chip's device (repeat)")
    a = ap.parse_args()
    image, out = os.path.abspath(a.image), os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    sock = f"/tmp/omos-qmp-{os.getpid()}.sock"  # Unix socket paths are limited to 107 characters
    with open(os.path.join(out, "xemu.toml"), "w") as f:
        f.write("[general]\nshow_welcome = false\nskip_boot_anim = true\n\n[display.window]\nvsync = false\n\n"
                f"[sys]\nmem_limit = '{a.mem}'\n" + ("avpack = 'hdtv'\n" if a.hd else "") + f"\n[sys.files]\nbootrom_path = ''\nflashrom_path = '{image}'\n"
                f"eeprom_path = '{os.path.join(out, 'eeprom.bin')}'\nhdd_path = '{os.path.abspath(a.hdd) if a.hdd else ''}'\n"
                f"dvd_path = '{os.path.abspath(a.dvd) if a.dvd else ''}'\n"
                + (omos_pad.binding_toml() if a.steps or a.hold else ""))
    if a.hd:
        set_hd_flags(os.path.join(out, "eeprom.bin"))
    pad = omos_pad.Pad() if a.steps or a.hold else None  # before xemu starts, so xemu binds it to port 1
    if pad and a.hold:
        pad.set(a.hold.upper(), True)
    # OMOS_XENIUM_PROFILE (xemu-xenium's profile= of modchip-xenium: genuine-ice, openxenium-legacy) runs any suite on that
    # board model; those profiles refuse the old genuine=on, which their own protection map replaces, so it is dropped.
    props = list(a.chip_prop)
    profile = os.environ.get("OMOS_XENIUM_PROFILE", "")
    if a.chip == "xenium" and profile:
        props = [prop for prop in props if not prop.startswith("genuine=")] + [f"profile={profile}"]
    state_profile = profile if a.chip == "xenium" else ""
    cmd = ["stdbuf", "-o0", "-e0", os.path.abspath(a.xemu), "-config_path", os.path.join(out, "xemu.toml"),
           "-qmp", f"unix:{sock},server,nowait", "-device", f"modchip-{a.chip},rom-path={image}" + (f",tsop-path={os.path.abspath(a.tsop)}" if a.tsop else "")
           + "".join("," + prop for prop in props)]
    cmd += a.xemu_arg
    if a.serial:
        cmd += ["-device", "lpc47m157", "-serial", f"file:{os.path.join(out, 'serial.log')}"]  # the SuperIO carries COM1
    # x11: SDL's Wayland window shows nothing here; background events: the pad still reaches xemu when its window has no focus.
    env = dict(os.environ, SDL_VIDEODRIVER="x11" if a.window else "offscreen", SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS="1")
    shots = sorted(int(s) for s in a.shots.split(","))
    fatal_at = map_address(a.map, "?FatalErrorCode@user_interface@xk@@3KC") if a.map else None
    bugcheck_at = map_address(a.map, "?LastBugCheckCode@core@xk@@3KC") if a.map else None
    log = open(os.path.join(out, "xemu.log"), "w")
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=out)
    open(os.path.join(out, "xemu.pid"), "w").write(str(p.pid))
    state, status = {"image": image, "shots": [], "xenium_profile": state_profile}, 0
    q = None
    try:
        q = Qmp(sock, t0 + 30)
        if a.usb_storage:
            # Front port 2 is port 4 of the hub xemu keeps on the controller's root port 1.
            answers = [q.hmp(f"drive_add 0 if=none,id=memory_unit,format=raw,file={os.path.abspath(a.usb_storage)}"),
                       q.hmp("device_add usb-storage,drive=memory_unit,port=1.4")]
            state["usb_storage"] = [answer.strip() for answer in answers]
            if any("rror" in answer for answer in answers):
                raise RuntimeError(f"the memory unit was not plugged in: {answers}")
        if a.steps:
            shots = []
            run_steps(q, p, out, a.steps.split(","), pad, fatal_at, bugcheck_at, state, t0)
        for s in shots:
            wait = t0 + s - time.time()
            if wait > 0:
                if p.poll() is not None:
                    raise RuntimeError(f"xemu exited ({p.returncode})")
                time.sleep(wait)
            if p.poll() is not None:
                raise RuntimeError(f"xemu exited ({p.returncode})")
            state["shots"].append(shot(q, out, s, fatal_at, bugcheck_at))
    except StepTimeout as e:
        state["error"] = str(e)
        status = 3
        state["diagnosis"] = diagnose(q, p)
        if state["diagnosis"]["qmp_answers"]:
            try:
                state["shots"].append(shot(q, out, "timeout", fatal_at, bugcheck_at))
            except (OSError, TimeoutError, ValueError):
                pass
    except (OSError, TimeoutError, RuntimeError, ValueError) as e:
        state["error"] = str(e)
        status = 5
        if q is not None:
            state["diagnosis"] = diagnose(q, p)
    finally:
        if pad:
            pad.close()
        if p.poll() is None:
            p.send_signal(signal.SIGCONT)  # after a sigstop step: a stopped process never handles SIGTERM
            p.send_signal(signal.SIGTERM)
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
                p.wait(10)
        log.close()
        if os.path.exists(sock):
            os.remove(sock)
    with open(os.path.join(out, "state.json"), "w") as f:
        json.dump(state, f, indent=1)
    print(json.dumps(state, indent=1))
    return status


if __name__ == "__main__":
    sys.exit(main())
