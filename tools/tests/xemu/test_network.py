#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2026 OMOS contributors
"""The manager's network, end to end in xemu-resemu (docs/network.md): the web server's switch, the page and its requests, changes made from a
browser, and the clock. The boot bank is the one without a serial log (harness.py QUIET_FLASHBOOT), so each case is judged by what the
network answers, by the flash the chip saved, by guest memory and by screenshots.

usage: test_network.py [--tier standard|full] [--profiles ...] [--only web_off,...] [--out DIR] [--no-build] [--window] [--list]

Cases:
  web_off     PROTECTED: with the web server off (the default) nothing answers on port 80; turned on from SETTINGS it answers, turned off again it does not; the flash
              holds the setting in a version 2 record
  page        GET / is the page, /api/state has the banks with their hashes and no other fields than these (PROTECTED: no EEPROM, serial number,
              MAC address or key); unknown paths, methods and oversized heads are refused; four idle
              connections keep nobody out for longer than the ten seconds they are given
  origin      PROTECTED: a request that changes something without OMOS's header, or under another host name, is refused; the flash is unchanged
  replace     an image sent for a used bank: its plan first, nothing written before the yes; then the bank is the image, and the settings have its
              name and hash
  send_1m     a 1 MiB image sent to a Xenium with two used banks: the plan names both images that are lost; the bank is the image. The memory
              the console has left while it holds the image is read from the kernel's own count
  refuse      PROTECTED: a wrong size, a wrong SHA-256, an empty image, a yes to another plan's number and a yes after a cancel: refused, the
              flash unchanged
  cut         PROTECTED: the connection cut in the middle of an upload: the flash unchanged, and the next upload works
  settings    a name and the auto-boot bank set from a browser, and the bank erased: the flash as asked
  in_use      PROTECTED: with a menu open on the console every change is refused; closed, it is taken
  stay        a browser's STAY stops the auto-boot countdown; other requests during it are refused
  power_cut   PROTECTED: the power goes while an image sent from a browser is written over the auto-boot bank: at the next start that bank is
              marked not finished and does not boot, the other bank is whole, and nothing outside the bank and the settings changed
  boot        A on a bank with the web server on and a browser connected: the bank starts, and the DHCP address is given back first
  clock       the clock is set from the time server, whose three wrong answers before the right one are not taken; its name is looked up
  no_dhcp     PROTECTED: no DHCP server: the list is there at once and A starts a bank
Output: DIR/<profile>/<case>/ and DIR/summary.txt; exit status 0 when every case passed.
"""
import contextlib, hashlib, json, os, socket, struct, sys, threading, time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import harness as H  # noqa: E402
import omos_settings  # noqa: E402
from net_peer import Peer  # noqa: E402

CONSOLE = "10.0.2.15"  # the first address xemu's NAT gives
UP_LIMIT = 60          # seconds from power-on until the web server answers
NAMES = {3: "Red OXOS", 4: "Blue OXOS"}
SETTINGS_TAB = ["press:RT", "wait:0.6"]


class Failed(Exception):
    pass


def need(ok, why):
    if not ok:
        raise Failed(why)


def free_port():
    with contextlib.closing(socket.socket()) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Browser:
    """Sends requests to the console through the forwarded port."""

    def __init__(self, port):
        self.port = port

    def connect(self, timeout=30):
        return socket.create_connection(("127.0.0.1", self.port), timeout=timeout)

    def raw(self, data, timeout=30):
        """(status, body) of the answer to data; (0, b"") when the connection ended without one."""
        got = b""
        try:
            with self.connect(timeout) as s:
                s.sendall(data)
                while piece := s.recv(65536):
                    got += piece
        except OSError:
            pass
        head, _, body = got.partition(b"\r\n\r\n")
        return (int(head.split()[1]), body) if head.startswith(b"HTTP/1.1 ") else (0, b"")

    def request(self, method, path, body=b"", host=CONSOLE, own="1", timeout=30):
        head = f"{method} {path} HTTP/1.1\r\nHost: {host}\r\n" + (f"X-OMOS: {own}\r\n" if own else "") + f"Content-Length: {len(body)}\r\n\r\n"
        return self.raw(head.encode() + body, timeout)

    def state(self, timeout=5):
        status, body = self.request("GET", "/api/state", own=None, timeout=timeout)
        return json.loads(body) if status == 200 else None

    def post(self, path, body=b"", expect=200, **options):
        status, answer = self.request("POST", path, body, **options)
        need(status == expect, f"POST {path[:60]}: {status} {answer[:120]!r}, not {expect}")
        return json.loads(answer) if status < 300 else answer.decode()

    def until(self, what, test, limit=60):
        """The first state test takes."""
        end, state = time.time() + limit, None
        while time.time() < end:
            state = self.state()
            if state is not None and test(state):
                return state
            time.sleep(0.3)
        raise Failed(f"{what}: not in {limit} s (last state {json.dumps(state)[:300]})")

    def ready(self):
        return self.until("the list, over the network", lambda s: not s["busy"] and all(b["hash"] or b["holds"] != "Reading" for b in s["banks"]), UP_LIMIT)

    def result(self, after):
        """The result of the change that followed result number after."""
        state = self.until("the change's result", lambda s: s["result"]["id"] > after and not s["work"], 120)
        need(state["result"]["good"], f"the change failed: {state['result']}")
        return state


def image(ctx, chip, web, default=0, timeout=5, time_server="10.0.2.2"):
    """The start image: slots 3 and 4 (the Aladdin: 3), with the web server on or, for web_off, off."""
    def make():
        path = os.path.join(ctx.out, "images", f"{chip}_{web}_{default}_{time_server}.bin")
        banks = {3: ctx.images.file(3), 4: ctx.images.file(4)} if chip == "xenium" else {3: ctx.images.file(3)}
        network = {"web": web, "time_server": time_server}  # a time server of the test's own: no case asks one on the internet

        def settings(data):
            hashes = {slot: hashlib.sha256(open(file, "rb").read()).digest() for slot, file in banks.items()}
            record = omos_settings.encode(1, 0, default, timeout, {slot: NAMES[slot] for slot in banks}, hashes, network=network, writer="0.2.0")
            omos_settings.place(data, record, omos_settings.sectors(len(data))[0])
        return H.pack_image(path, chip=chip, boot=H.QUIET_FLASHBOOT[chip], banks=banks, patch=settings)
    return ctx.once(("net", chip, web, default, time_server), make)


def newest(flash):
    """The newest settings record in flash, as its fields."""
    found = [omos_settings.read(flash, at) for at in omos_settings.sectors(len(flash))[:2]]
    return max([f for f in found if f], key=lambda f: f["sequence"])


def settings_area(flash):
    """Where OMOS's two settings slots are: the only place outside the banks that a change may touch."""
    return (0x7E000, 0x80000) if len(flash) == 0x100000 else (0x1F8000, 0x200000)


def bank(flash, chip, slot):
    at = 0x80000 if chip == "aladdin" else (slot - 3) * 0x40000
    return flash[at:at + 0x40000]


def console(steps, web=True, props=(), net="nat", needs_flash=True, **options):
    """Makes a case of fn(browser, go, info): fn talks to the console while steps run in xemu; go(name) lets a file: step go on. fn may return a
    judge(run, before) -> text for what the run left. The last step waits for fn to end."""
    def wrap(fn):
        def case(ctx, profile, where):
            chip = H.chip_of(profile)
            port = free_port()
            peer = options["peer"]() if "peer" in options else None
            link = f"udp:{port}:{peer.port}" if peer else f"nat:{port}"
            start = image(ctx, chip, web, **options.get("image", {}))
            box = {}
            script = [s.replace("BOOTED", str(3)) for s in steps] + ([] if options.get("own_end") else ["file:done@400"])
            thread = threading.Thread(target=lambda: box.update(run=H.boot(start, where, script, profile, props=props, net=link, serial=False,
                                                                           save_flash=needs_flash, window=ctx.window, timeout=600,
                                                                           kernel_map=H.QUIET_FLASHBOOT_DIR[chip])))
            if peer:
                peer.start()
            thread.start()
            go = lambda name: open(os.path.join(where, name), "w").close()
            while not os.path.exists(os.path.join(where, "xemu.pid")) and thread.is_alive():
                time.sleep(0.05)
            judge, why = None, ""
            try:
                judge = fn(Browser(port), go, {"chip": chip, "images": ctx.images, "peer": peer, "where": where, "thread": thread})
            except Failed as e:
                why = str(e)
            time.sleep(1.5)  # the chip's device saves its flash half a second after the last write: a late write must not be missed
            if os.path.isdir(where):
                for name in ("done", "next"):
                    go(name)
            thread.join()
            if peer:
                peer.stop()
            run = box.get("run")
            if why or run is None:
                return False, why or "no run"
            if run.rc != 0 or (H.CRASH.search(run.serial)):
                return False, f"the steps stopped (exit {run.rc}): {run.state.get('error')}"
            fatal = [s for s in run.state["shots"] if s.get("fatal_error") or s.get("bug_check")]
            if fatal and not options.get("own_end"):
                return False, f"a kernel error: {fatal}"
            try:
                return True, judge(run, open(start, "rb").read()) if callable(judge) else judge
            except Failed as e:
                return False, str(e)
        case.__name__ = fn.__name__
        return case
    return wrap


def unchanged(run, before):
    need(run.flash == before, f"the flash changed: {[(hex(a), hex(b)) for a, b in H.changed_ranges(before, run.flash)]}")
    return "the whole flash unchanged"


@console(["wait:25", "shot:off"] + SETTINGS_TAB + ["shot:settings", "press:X", "wait:0.5", "shot:menu", "press:A", "wait:1.5", "shot:saved", "press:A", "file:next@90",
          "press:RT:3", "wait:1", "shot:network", "press:X", "wait:0.5", "press:A", "wait:1"], web=False)
def web_off(browser, go, info):
    time.sleep(22)
    need(browser.state(3) is None, "something answered before the web server was turned on")
    browser.until("the web server, turned on", lambda s: True, 60)
    go("next")
    end = time.time() + 30
    while browser.state(3) is not None:
        need(time.time() < end, "it still answered 30 s after it was turned off")
        time.sleep(1)

    def judge(run, before):
        need(H.inside(H.changed_ranges(before, run.flash), [settings_area(before)]), "the flash changed outside the settings")
        fields = newest(run.flash)
        need(not (fields.get("network") or {}).get("web"), f"the last settings say it is on: {fields.get('network')}")
        return "silent while off, answered once turned on, silent once turned off; only settings written"
    return judge


@console([])
def page(browser, go, info):
    state = browser.ready()
    status, body = browser.request("GET", "/", own=None)
    need(status == 200 and b"<title>OMOS</title>" in body and body.rstrip().endswith(b"</html>") and b"http" not in body.replace(b"XMLHttp", b""), f"the page: {status}, {len(body)} bytes")
    need(set(state) == {"version", "chip", "busy", "foreign", "countdown", "starts", "banks", "work", "result"} and
         all(set(b) == {"slot", "size", "name", "holds", "hash", "auto"} for b in state["banks"]), f"the state has other fields: {state}")
    slots = {b["slot"]: b for b in state["banks"]}
    for slot in (3, 4) if info["chip"] == "xenium" else (3,):
        need(slots[slot]["name"] == NAMES[slot] and slots[slot]["hash"] and info["images"].sha(slot).startswith(slots[slot]["hash"].lower()), f"slot {slot}: {slots[slot]}")
    for wanted, data in ((404, b"GET /x HTTP/1.1\r\nHost: 10.0.2.15\r\n\r\n"), (405, b"PUT / HTTP/1.1\r\nHost: 10.0.2.15\r\nX-OMOS: 1\r\n\r\n"), (400, b"nonsense\r\n\r\n"),
                         (404, b"POST /api/boot HTTP/1.1\r\nHost: 10.0.2.15\r\nX-OMOS: 1\r\n\r\n"), (431, b"GET / HTTP/1.1\r\nA: " + b"x" * 9000)):
        got = browser.raw(data)[0]
        need(got == wanted, f"{data[:30]!r}: {got}, not {wanted}")
    idle = [browser.connect() for _ in range(4)]
    start = time.time()
    browser.until("an answer past four idle connections", lambda s: True, 40)
    for s in idle:
        s.close()
    return lambda run, before: unchanged(run, before) + f"; the page is {len(body)} bytes; answered {time.time() - start:.0f} s after four idle connections"


@console([])
def origin(browser, go, info):
    browser.ready()
    for path in ("/api/erase?slot=3", "/api/rename?slot=3&name=x", "/api/autoboot?slot=3", "/api/stay", "/api/apply?plan=1", "/api/cancel", "/api/pick?plan=1"):
        browser.post(path, expect=403, own=None)
        browser.post(path, expect=403, host="example.org")
    browser.post("/api/upload?replace=3", open(info["images"].file(4), "rb").read()[:0x40000], expect=403, own=None)
    need(browser.request("GET", "/api/state", host="example.org", own=None)[0] == 403, "the state was given under another host name")
    need(browser.request("OPTIONS", "/api/erase?slot=3", own=None)[0] == 403, "a browser asking for another site got a yes")
    return unchanged


def send(browser, info, name="From%20a%20PC", source=8, slot=3):
    """Sends a 256 KiB image for slot; (its bytes, the answer)."""
    data = bytes(H.pattern(0x40000, source))
    return data, browser.post(f"/api/upload?name={name}&replace={slot}&sha256={hashlib.sha256(data).hexdigest()}", data)


@console(["file:next@200", "shot:list"])
def replace(browser, go, info):
    state = browser.ready()
    data, plan = send(browser, info)
    need(plan["ready"] and plan["lines"] and plan["yes"], f"the plan: {plan}")
    time.sleep(1)
    need(browser.state()["banks"][0]["name"] == NAMES[3] and browser.state()["result"]["id"] == state["result"]["id"], "it was carried out before the yes")
    browser.post(f"/api/apply?plan={plan['plan']}", expect=202)
    after = browser.result(state["result"]["id"])
    browser.until("the new bank's hash", lambda s: s["banks"][0]["hash"], 30)
    go("next")

    def judge(run, before):
        need(bank(run.flash, info["chip"], 3) == data, "slot 3 is not the image that was sent")
        if info["chip"] == "xenium":
            need(bank(run.flash, info["chip"], 4) == bank(before, info["chip"], 4), "slot 4 changed")
        fields = newest(run.flash)
        need(fields["names"][3] == "From a PC" and fields["hashes"][3] == hashlib.sha256(data).digest()[:16], f"the settings: {fields['names'][3]}")
        return f"{after['result']['title']}; {len(plan['lines'])} plan lines shown first; slot 3, its name and its hash are the image's"
    return judge


def free_pages(chip):
    """The kernel's count of free 4 KiB pages, in physical memory (its linker map)."""
    return H.map_address(os.path.join(H.QUIET_FLASHBOOT_DIR[chip], "oxoskrnl.map"), "?AvailablePages@memory@xk@@3KA") & 0x0FFFFFFF


def send_1m(ctx, profile, where):
    count = f"{free_pages(H.chip_of(profile)):#x}:4"

    @console(["file:listed@200", f"mem:free_before:{count}", "file:held@200", f"mem:free_held:{count}", "shot:held", "file:next@300", "shot:list"])
    def talk(browser, go, info):
        state = browser.ready()
        go("listed")
        time.sleep(2)
        data = bytes(H.pattern(0x100000, 9))
        plan = browser.post(f"/api/upload?name=One%20megabyte&sha256={hashlib.sha256(data).hexdigest()}", data)
        need(plan["ready"] and all(f'"{NAMES[slot]}" (SLOT {slot})' in plan["lines"][0] for slot in (3, 4)), f"the plan does not name both lost images: {plan}")
        go("held")
        time.sleep(3)
        browser.post(f"/api/apply?plan={plan['plan']}", expect=202)
        after = browser.result(state["result"]["id"])
        go("next")

        def judge(run, before):
            need(run.flash[:0x100000] == data, "the 1 MiB bank is not the image that was sent")
            need(H.inside(H.changed_ranges(before, run.flash), [(0, 0x100000), settings_area(before)]), "the flash changed outside the banks and the settings")
            left = [struct.unpack("<I", open(os.path.join(info["where"], f"{name}.bin"), "rb").read(4))[0] * 4 for name in ("free_before", "free_held")]
            need(left[1] >= 8 * 1024, f"only {left[1]} KiB of memory left while the image was held")
            return f"{after['result']['title']}; the bank is the image; free memory {left[0]} KiB before, {left[1]} KiB with the image held"
        return judge
    return talk(ctx, profile, where)


@console([])
def refuse(browser, go, info):
    browser.ready()
    data = bytes(H.pattern(0x40000, 8))
    browser.post("/api/upload?replace=3", data[:1000], expect=413)
    browser.post("/api/upload?replace=3&sha256=" + "0" * 64, data, expect=400)
    browser.post("/api/upload?replace=3", b"\xFF" * 0x40000, expect=400)
    browser.post("/api/upload?replace=2", data, expect=400)
    browser.post("/api/erase?slot=1", expect=400)
    browser.post("/api/rename?slot=2&name=x", expect=400)
    browser.post("/api/apply?plan=1", expect=409)
    _, first = send(browser, info)
    _, second = send(browser, info)
    browser.post(f"/api/apply?plan={first['plan']}", expect=409)
    browser.post("/api/cancel")
    browser.post(f"/api/apply?plan={second['plan']}", expect=409)
    time.sleep(1)
    return unchanged


@console([])
def cut(browser, go, info):
    state = browser.ready()
    data = bytes(H.pattern(0x40000, 8))
    head = f"POST /api/upload?replace=3 HTTP/1.1\r\nHost: {CONSOLE}\r\nX-OMOS: 1\r\nContent-Length: {len(data)}\r\n\r\n".encode()
    with browser.connect() as s:
        s.sendall(head + data[:0x20000])
        time.sleep(1)
    time.sleep(2)
    need(browser.state()["result"]["id"] == state["result"]["id"], "something was carried out")
    end = time.time() + 20
    while True:  # the cut one is noticed, or given up after ten seconds
        status, answer = browser.request("POST", "/api/upload?replace=3", data)
        if status == 200:
            break
        need(status == 409 and time.time() < end, f"the next upload: {status} {answer[:80]!r}")
        time.sleep(1)
    browser.post("/api/cancel")
    return unchanged


@console([])
def settings(browser, go, info):
    state = browser.ready()
    browser.post("/api/rename?slot=3&name=Living%20%22room%22%20%3Cb%3E")
    browser.post("/api/autoboot?slot=3")
    now = browser.ready()
    need(now["banks"][0]["name"] == 'Living "room" <b>' and now["banks"][0]["auto"], f"the state: {now['banks'][0]}")
    slot = 4 if info["chip"] == "xenium" else 3
    plan = browser.post(f"/api/erase?slot={slot}")
    browser.post(f"/api/apply?plan={plan['plan']}", expect=202)
    done = browser.result(state["result"]["id"])
    browser.until("the erased bank listed as empty", lambda s: [b["holds"] for b in s["banks"] if b["slot"] == slot] == ["Empty"], 30)

    def judge(run, before):
        fields = newest(run.flash)
        need(bank(run.flash, info["chip"], slot) == b"\xFF" * 0x40000, f"slot {slot} is not erased: {done['result']}")
        if slot == 4:
            need(fields["names"][3] == 'Living "room" <b>' and fields["default"] == 3, f"the settings: {fields['names'][3]}, auto-boot {fields['default']}")
        else:
            need(fields["default"] == 0, "auto-boot still names the erased bank")
        return f"named, auto-boot set, slot {slot} erased; the settings agree"
    return judge


@console(["file:open@120", "press:START", "wait:1", "shot:menu", "file:close@60", "press:B"])
def in_use(browser, go, info):
    browser.ready()
    go("open")
    browser.until("the console in use", lambda s: "in use" in s["busy"], 20)
    for path in ("/api/erase?slot=3", "/api/rename?slot=3&name=x", "/api/autoboot?slot=3"):
        need("in use" in browser.post(path, expect=409), "another reason than the console being in use")
    browser.post("/api/upload?replace=3", bytes(H.pattern(0x40000, 8)), expect=409)
    go("close")
    browser.ready()
    plan = browser.post("/api/erase?slot=3")
    browser.post("/api/cancel")
    need(plan["ready"], "no plan once the menu was closed")
    return unchanged


@console([], image={"default": 3, "timeout": 40})
def stay(browser, go, info):
    state = browser.until("the countdown", lambda s: s["countdown"] >= 0, 45)
    need(state["starts"] == "slot 3: " + NAMES[3], f"it starts {state['starts']!r}")
    browser.post("/api/erase?slot=3", expect=409)
    browser.post("/api/stay")
    browser.ready()
    time.sleep(3)
    need(browser.state()["countdown"] == -1, "the countdown goes on")
    return lambda run, before: unchanged(run, before) + f"; stopped with {state['countdown']} s left"


def power_cut(ctx, profile, where):
    """The write's middle, by the chip's cut-after-writes: about a quarter million cycles are the image's own, the save before it a few hundred."""
    chip, bank_at = H.chip_of(profile), 0x80000 if H.chip_of(profile) == "aladdin" else 0
    with_auto = {"default": 3, "timeout": 40}

    @console(["exits:200"], props=("cut-after-writes=90000",), image=with_auto, own_end=True)
    def write(browser, go, info):
        browser.until("the countdown", lambda s: s["countdown"] >= 0, 45)
        browser.post("/api/stay")
        browser.ready()
        _, plan = send(browser, info)
        browser.post(f"/api/apply?plan={plan['plan']}", expect=202)
        time.sleep(1)
        return lambda run, before: (run, before)
    ok, got = write(ctx, profile, os.path.join(where, "cut"))
    if not ok:
        return False, got
    run, before = got
    changes = H.changed_ranges(before, run.flash)
    allowed = [(bank_at, bank_at + 0x40000), settings_area(before)]
    if chip == "aladdin":
        allowed = [(settings_area(before)[0], bank_at + 0x40000)]  # the settings end where the bank begins
    half = bank(run.flash, chip, 3) not in (bank(before, chip, 3), bytes(H.pattern(0x40000, 8)), b"\xFF" * 0x40000)
    if not half or not H.inside(changes, allowed):
        return False, f"half-written: {half}; changed {[(hex(a), hex(b)) for a, b in changes]}"
    start = os.path.join(where, "after_cut.bin")
    open(start, "wb").write(run.flash)
    folder = os.path.join(where, "next_start")
    port, box = free_port(), {}
    thread = threading.Thread(target=lambda: box.update(run=H.boot(start, folder, ["file:done@120", "shot:list"], profile, net=f"nat:{port}", serial=False,
                                                                   save_flash=True, window=ctx.window, kernel_map=H.QUIET_FLASHBOOT_DIR[chip])))
    thread.start()
    try:
        time.sleep(12)
        state = Browser(port).ready()
        time.sleep(3)
        row = state["banks"][0]
        need("Not finished" in row["holds"] and not row["auto"] and state["countdown"] == -1, f"slot 3 at the next start: {row}")
        why = ""
    except Failed as e:
        why = str(e)
    open(os.path.join(folder, "done"), "w").close()
    thread.join()
    os.remove(start)
    if why or box["run"].rc != 0:
        return False, why or f"the next start stopped: {box['run'].state.get('error')}"
    return True, "slot 3 half-written at the cut; marked not finished at the next start, auto-boot off, nothing else changed"


START = 1893456000  # 2030-01-01 00:00 UTC: no PC's clock says this by itself
CLOCK_MEM = "mem:clock:{:#x}:12"


def system_time(chip):
    """The kernel's clock in physical memory (its linker map: KeSystemTime)."""
    return H.map_address(os.path.join(H.QUIET_FLASHBOOT_DIR[chip], "oxoskrnl.map"), "_KeSystemTime") & 0x0FFFFFFF


def network_case(steps, judge, **options):
    """A case on the peer's own network, judged by what the peer saw: needs its chip's kernel address, so its steps are made per profile."""
    def case(ctx, profile, where):
        made = [s.replace("KESYSTEMTIME", f"mem:clock:{system_time(H.chip_of(profile)):#x}:12") for s in steps]
        return console(made, own_end=True, **options)(judge)(ctx, profile, where)
    return case


def clock_judge(browser, go, info):
    peer = info["peer"]

    def judge(run, before):
        low, high = struct.unpack("<Ii", open(os.path.join(info["where"], "clock.bin"), "rb").read(8))
        at = ((high << 32) | low) / 1e7 - 11644473600
        need("time" in peer.events, f"the time server was not asked: {peer.events}")
        need("clock.test" in peer.names, f"names looked up: {peer.names}")
        need(0 <= at - START < 120, f"the clock is {at - START:.0f} s from the server's")
        return f"the console's clock is {at - START:.0f} s after the server's answer (three wrong answers not taken); events {peer.events[:4]}"
    info["thread"].join()
    return judge


def boot_judge(browser, go, info):
    info["thread"].join()

    def judge(run, before):
        splash = open(os.path.join(info["where"], "splash.bin"), "rb").read()
        need(info["images"].splash(3)[20:] in splash, "slot 3's splash is not in memory: the bank did not start")
        events = info["peer"].events
        if info["peer"].dhcp:
            need("release" in events, f"the DHCP address was not given back: {events}")
        return f"slot 3 started; the peer saw {events}"
    return judge


BOOTED = ["press:A", "wait:12"] + H.BOOTED_STEPS[2:]
clock = network_case(["wait:25", "KESYSTEMTIME", "press:LT:2", "wait:1", "shot:network"], clock_judge,
                     peer=lambda: Peer(START, bad_first=True), image={"time_server": "clock.test"})
boot = network_case(["wait:25", "shot:list"] + BOOTED, boot_judge, peer=lambda: Peer(START), image={"time_server": "clock.test"})
no_dhcp = network_case(["wait:12", "shot:list"] + BOOTED, boot_judge, peer=lambda: Peer(START, dhcp=False), image={"time_server": "clock.test"})

X, A, XEMU = H.XENIUMS, ("aladdin1mb",), ("xemu",)
CASES = [
    H.Case("web_off", web_off, standard=XEMU + A, full=H.ALL),
    H.Case("page", page, standard=XEMU, full=XEMU + A),
    H.Case("origin", origin, standard=XEMU, full=XEMU + A),
    H.Case("replace", replace, standard=XEMU + A, full=H.ALL),
    H.Case("send_1m", send_1m, standard=XEMU, full=X),
    H.Case("refuse", refuse, standard=XEMU, full=XEMU + A),
    H.Case("cut", cut, standard=XEMU, full=XEMU + A),
    H.Case("settings", settings, standard=XEMU + A, full=H.ALL),
    H.Case("in_use", in_use, standard=XEMU, full=XEMU + A),
    H.Case("stay", stay, standard=XEMU, full=XEMU + A),
    H.Case("power_cut", power_cut, standard=XEMU + A, full=H.ALL),
    H.Case("boot", boot, standard=XEMU + A, full=H.ALL),
    H.Case("clock", clock, standard=XEMU, full=XEMU + A),
    H.Case("no_dhcp", no_dhcp, standard=XEMU, full=XEMU + A),
]

if __name__ == "__main__":
    sys.exit(H.suite_main("network", __doc__, CASES, ["manager", "flashboot_quiet", "stock", "images"]))
