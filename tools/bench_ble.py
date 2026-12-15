#!/usr/bin/env python3
"""bench_ble.py: hamlet's Bluetooth adapter as the central of one of our own BLE-KISS radios (the
UV-5R Mini's Bluetooth module, radios/uv5rmini/mod/ble.c), for the bench runner's ble.kiss step.

  bench_ble.py link OUT.json [--frames N] [--every S] [--text "PING %02d"] [--expect "E:PING %02d"]
                            [--after S] [--seconds S] [--scan S] [--first-scan S]
                            [--start-file FILE --start-pattern REGEX [--start-wait S]]
                            [--service kiss|nus]

--service nus (2026-12-15) makes it the ESP32-P4 PigAlarm instead: the central of a radio's
Nordic UART Service (PigAlarm's relay on the Mini, github.com/baitisj/pigalarm blowfang/nusimg.c
and mini/pignus.c, at its own address NUS_ADDR). Each frame is then a text line, written with
its newline in 20-byte pieces as the P4 writes it (MTU 23), and what comes back is cut into
lines at each newline; --expect is looked for in those lines ("TX OK q=%02d": the relay's word
that its over went out). The rest is the same session.

It waits for the radio's own word that it advertises (--start-pattern in --start-file, the
module's lines as the runner writes them; without them it scans at once), finds the radio by its
address, connects, turns notifications on, writes N KISS data frames S seconds apart ("PING 01",
"PING 02" ...), and writes down every notification until every expected answer has come or
--after seconds have passed behind the last frame. A link that drops is taken up again with a
new scan. At the end, and whatever happened, it disconnects and has BlueZ forget the radio (a
kept record makes the next connection fail).

It passes (exit 0) when every frame was written and every expected answer came back in a KISS
frame, "E:PING 01" ...: the data went radio to radio and back. OUT.json has what was sent, every
notification with its time, the KISS frames in them, how many links and drops it took, and
"pass" with "why".

Only our own radios: the addresses in OURS, which the radios' sources give them (nobody's
phone or lamp is ever named, scanned for or connected to). No address but those is written
anywhere: any other one in a message from BlueZ is masked before it is logged, the adapter's
own included, because a job's logs can go to a public branch.

It needs bleak (hamlet: the venv ~/blowfang-work/venvs/ble, which the runner uses for this
step) and BlueZ with bluetoothctl. `selftest` runs the whole session against a stand-in for
the radio, with no Bluetooth at all.
SPDX-License-Identifier: MIT"""
import argparse
import asyncio
import contextlib
import datetime
import json
import os
import re
import signal
import subprocess
import sys
import time

OURS = (                               # addresses of our making only (never a chip's own)
    "C2:46:4D:49:4E:01",                # BLOWFANG MINI over LE (radios/uv5rmini/mod/ble.c, system/bt.c)
    "C2:46:4D:49:4E:02",                # BLOWFANG MINI over classic (radios/uv5rmini/mod/hshost.c)
    "C2:46:4E:55:53:02",                # BLOWFANG NUS / PIG, the Mini over LE (pigalarm's nusimg.c, NUS_ADDR)
)
NUS_ADDR = OURS[2]
SERVICE = "00000001-ba2a-46c9-ae49-01b0961f68bb"   # the BLE-KISS service, its write and its notify characteristic
TX = "00000002-ba2a-46c9-ae49-01b0961f68bb"
RX = "00000003-ba2a-46c9-ae49-01b0961f68bb"
NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"  # Nordic UART Service: the central writes RX (0002),
NUS_TX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"       # the radio notifies on TX (0003); named here from
NUS_RX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"       # the central's side, as TX and RX above
NUS_PIECE = 20                         # bytes a write: ATT MTU 23, as the P4 writes (pigalarm main/ble_nus_client.c)
SERVICES = (
    "kiss",
    "nus",
)
FRAMES_MAX, EVERY_MIN, SECONDS_MAX = 20, 5.0, 900.0
TEXT_MAX = 40                          # a link packet's data (c/k6/mod/minilink.h)
FEND, FESC, TFEND, TFESC = 0xC0, 0xDB, 0xDC, 0xDD
RE_ADDR = re.compile(r"(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[:_-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])")


def utc():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%H:%M:%S.%f")[:-3]


def mask(text):
    """every Bluetooth address in text that is not one of our own radios', made unreadable"""
    def one(m):
        a = re.sub(r"[_-]", ":", m.group(0)).upper()
        return m.group(0) if a in OURS else "XX:XX:XX:XX:XX:XX"
    return RE_ADDR.sub(one, str(text))


def kiss(data, port=0):
    """one KISS data frame"""
    body = bytes(data).replace(bytes([FESC]), bytes([FESC, TFESC])).replace(bytes([FEND]), bytes([FESC, TFEND]))
    return bytes([FEND, port << 4]) + body + bytes([FEND])


class Deframer:
    """KISS frames out of the notifications' bytes, which may cut a frame anywhere"""

    def __init__(self):
        self.buf, self.open = bytearray(), False

    def feed(self, data):
        out = []
        for b in bytes(data):
            if b == FEND:
                if self.open and self.buf:
                    out.append(self._frame())
                self.buf, self.open = bytearray(), True
            elif self.open:
                self.buf.append(b)
        return out

    def _frame(self):
        raw, body, i = bytes(self.buf), bytearray(), 1
        while i < len(raw):
            if raw[i] == FESC and i + 1 < len(raw):
                body.append({TFEND: FEND, TFESC: FESC}.get(raw[i + 1], raw[i + 1]))
                i += 2
            else:
                body.append(raw[i])
                i += 1
        return raw[0], bytes(body)


class Liner:
    """text lines out of the notifications' bytes (Nordic UART), cut anywhere; as Deframer's frames,
    with no command byte (None)"""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data):
        out = []
        for b in bytes(data):
            if b == 0x0A:
                line = bytes(self.buf).rstrip(b"\r")
                if line:
                    out.append((None, line))
                self.buf = bytearray()
            elif len(self.buf) < 512:
                self.buf.append(b)
        return out


def nus_pieces(text):
    """a line as the P4 writes it: with its newline, in pieces of NUS_PIECE bytes"""
    data = bytes(text) + b"\n"
    return [data[i:i + NUS_PIECE] for i in range(0, len(data), NUS_PIECE)]


def text_of(data):
    return "".join(chr(b) if 32 <= b < 127 else "." for b in data)


def wait_for(path, pattern, seconds, cancelled=lambda: False, sleep=time.sleep, now=time.monotonic):
    """True once pattern shows in the file (the radio's lines as the runner writes them)"""
    pat, end = re.compile(pattern, re.M), now() + seconds
    while True:
        try:
            if pat.search(open(path, errors="replace").read()):
                return True
        except OSError:
            pass
        if now() >= end or cancelled():
            return False
        sleep(0.5)


async def link(backend, o, log, now=time.monotonic, sleep=asyncio.sleep):
    """the session; backend finds, connects to and forgets the radio. -> the result's dict"""
    nus = getattr(o, "service", "kiss") == "nus"
    res = {"radio": o.addr, "service": "nus" if nus else "kiss", "sent": [], "notifications": [], "frames": [],
           "links": 0, "drops": 0, "errors": []}
    want = [(o.expect % i).encode() for i in range(1, o.frames + 1)] if o.expect else []
    de, i, t_stop, first, t_end = Liner() if nus else Deframer(), 1, None, True, now() + o.seconds

    def note(data):
        data = bytes(data)
        res["notifications"].append({"utc": utc(), "hex": data.hex(), "text": text_of(data)})
        log(f"notification {len(res['notifications'])}: {len(data)} B |{text_of(data)}|")
        for cmd, body in de.feed(data):
            res["frames"].append({"utc": utc(), "cmd": cmd, "hex": body.hex(), "text": text_of(body)})

    def answered():
        got = [bytes.fromhex(f["hex"]) for f in res["frames"]]
        return [w for w in want if any(w in g for g in got)]

    def more():
        if now() >= t_end:
            return False
        if i <= o.frames:
            return True
        return len(answered()) < len(want) and now() < t_stop

    backend.forget()
    try:
        while more():
            try:
                dev = await backend.find(max(1.0, min(o.first_scan if first else o.scan, t_end - now())))
            except asyncio.CancelledError:
                raise
            except Exception as e:      # the adapter is busy or off: said, and the next scan may do better
                res["errors"].append(mask(repr(e)))
                log(f"scan error: {mask(repr(e))}")
                await sleep(2.0)
                continue
            first = False
            if dev is None:
                log("the radio was not found in a scan")
                continue
            gone = asyncio.Event()
            try:
                async with backend.connect(dev, gone.set) as c:
                    res["links"] += 1
                    log(f"connected (link {res['links']})")
                    await c.start_notify(note)
                    due = now()
                    while more() and not gone.is_set():
                        if i <= o.frames and now() >= due:
                            body = (o.text % i).encode()
                            for piece in nus_pieces(body) if nus else [kiss(body)]:
                                await c.write(piece)
                            res["sent"].append({"utc": utc(), "text": text_of(body)})
                            log(f"sent |{text_of(body)}|")
                            i += 1
                            due = now() + o.every
                            if i > o.frames:
                                t_stop = now() + o.after
                        await sleep(0.25)
                    if gone.is_set():
                        res["drops"] += 1
                        log("the link dropped")
                    else:
                        with contextlib.suppress(Exception):
                            await c.stop_notify()
                        log("disconnecting")
            except asyncio.CancelledError:
                raise
            except Exception as e:      # BlueZ's errors come in many classes: all end this link, none the session
                res["errors"].append(mask(repr(e)))
                log(f"link error: {mask(repr(e))}")
                await sleep(1.0)
            backend.forget()
    finally:
        backend.forget()
    got = answered()
    res["answers"], res["want"] = len(got), len(want)
    if len(res["sent"]) < o.frames:
        res["pass"], res["why"] = False, f"{len(res['sent'])} of {o.frames} frames were written" + (
            ": the radio was never found" if not res["links"] else "")
    elif len(got) < len(want):
        res["pass"], res["why"] = False, f"{len(got)} of {len(want)} answers came back"
    else:
        res["pass"], res["why"] = True, (f"{len(got)} of {len(want)} answers came back" if want else
                                         f"{o.frames} frames written, no answer asked for") + (
            f", over {res['links']} links ({res['drops']} dropped)" if res["links"] != 1 else ", on one link")
    return res


class Bluez:
    """the real thing: bleak on BlueZ"""

    def __init__(self, addr, service="kiss"):
        self.addr = addr
        self.tx, self.rx = (NUS_TX, NUS_RX) if service == "nus" else (TX, RX)

    def forget(self):
        with contextlib.suppress(OSError, subprocess.SubprocessError):
            r = subprocess.run(["bluetoothctl", "--timeout", "5", "devices"], capture_output=True, text=True, timeout=15)
            if self.addr in r.stdout.upper():
                subprocess.run(["bluetoothctl", "--timeout", "5", "remove", self.addr], capture_output=True,
                               text=True, timeout=15)

    async def find(self, timeout):
        from bleak import BleakScanner
        return await BleakScanner.find_device_by_address(self.addr, timeout=timeout)

    @contextlib.asynccontextmanager
    async def connect(self, dev, on_gone):
        from bleak import BleakClient
        tx, rx = self.tx, self.rx

        class Link:
            def __init__(self, c):
                self.c = c

            async def start_notify(self, cb):
                await self.c.start_notify(rx, lambda _h, d: cb(d))

            async def stop_notify(self):
                await self.c.stop_notify(rx)

            async def write(self, data):
                await self.c.write_gatt_char(tx, data, response=False)

        async with BleakClient(dev, timeout=20, disconnected_callback=lambda _c: on_gone()) as c:
            yield Link(c)


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    ln = sub.add_parser("link")
    ln.add_argument("out")
    ln.add_argument("--addr", help=f"one of OURS (default {OURS[0]}; with --service nus {NUS_ADDR})")
    ln.add_argument("--frames", type=int, default=4)
    ln.add_argument("--every", type=float, default=15.0, help="seconds between frames (an over on 70 cm takes about 5)")
    ln.add_argument("--text", default="PING %02d")
    ln.add_argument("--expect", default="E:PING %02d", help="what must come back for frame n ('' asks for nothing)")
    ln.add_argument("--after", type=float, default=30.0, help="how long to wait for answers behind the last frame")
    ln.add_argument("--seconds", type=float, default=300.0, help="the whole session at most, from the first scan")
    ln.add_argument("--scan", type=float, default=30.0)
    ln.add_argument("--first-scan", type=float, default=60.0)
    ln.add_argument("--start-file")
    ln.add_argument("--start-pattern")
    ln.add_argument("--start-wait", type=float, default=600.0)
    ln.add_argument("--service", choices=SERVICES, default="kiss",
                    help="kiss: the BLE-KISS service (mod/ble.c); nus: the Nordic UART Service, lines (PigAlarm)")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "link":
        if o.addr is None:
            o.addr = NUS_ADDR if o.service == "nus" else OURS[0]
        if o.addr.upper() not in OURS:
            ap.error(f"--addr: one of our own radios ({', '.join(OURS)})")
        o.addr = o.addr.upper()
        if not 1 <= o.frames <= FRAMES_MAX or o.every < EVERY_MIN or not 0 < o.seconds <= SECONDS_MAX:
            ap.error(f"--frames 1..{FRAMES_MAX}, --every {EVERY_MIN:g} s or more, --seconds up to {SECONDS_MAX:g}")
        if bool(o.start_file) != bool(o.start_pattern):
            ap.error("--start-file and --start-pattern go together")
        for t in (o.text, o.expect):
            try:
                full = t % FRAMES_MAX if t else ""
            except (TypeError, ValueError):
                full = None
            if full is None or (t and full == t) or len(full) > TEXT_MAX or not all(32 <= ord(c) < 127 for c in full):
                ap.error(f"'{t}': plain text of {TEXT_MAX} characters at most with one %d place for the frame's number")
        if not o.text:
            ap.error("--text: what to write")
    return o


def log(msg):
    print(utc(), mask(msg), flush=True)


def main_link(o, backend=None):
    if o.start_file:
        log(f"waiting for /{o.start_pattern}/ in {os.path.basename(o.start_file)}")
        if not wait_for(o.start_file, o.start_pattern, o.start_wait):
            res = {"radio": o.addr, "sent": [], "notifications": [], "frames": [], "links": 0, "drops": 0, "errors": [],
                   "pass": False, "why": f"no /{o.start_pattern}/ from the radio in {o.start_wait:g} s: nothing was scanned for"}
            json.dump(res, open(o.out, "w"), indent=1)
            log(f"FAIL: {res['why']}")
            return 1
    backend = backend or Bluez(o.addr, o.service)

    async def run():
        task = asyncio.ensure_future(link(backend, o, log))
        loop = asyncio.get_running_loop()
        for s in (signal.SIGTERM, signal.SIGINT):
            with contextlib.suppress(NotImplementedError, RuntimeError):
                loop.add_signal_handler(s, task.cancel)
        return await task

    try:
        res = asyncio.run(run())
    except asyncio.CancelledError:
        backend.forget()
        log("stopped: disconnected and forgotten")
        return 2
    json.dump(res, open(o.out, "w"), indent=1)
    log(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
    return 0 if res["pass"] else 1


class StandIn:
    """a radio that echoes what it is written as "E:..." in a KISS frame, cut in two notifications;
    drops says after which writes the link is lost (the answer to that write is lost with it)"""

    def __init__(self, never=False, drops=(), mute=(), late=0, nus=False):
        self.never, self.drops, self.mute, self.late = never, set(drops), set(mute), late
        self.forgot, self.writes, self.finds, self.clock = 0, 0, 0, None
        self.nus, self.pieces, self.line, self.q = nus, [], bytearray(), 0

    def forget(self):
        self.forgot += 1

    async def find(self, timeout):
        self.finds += 1
        await asyncio.sleep(0)
        if not (self.never or self.finds <= self.late):
            return "radio"
        if self.clock:                   # a scan that finds nothing takes its whole time
            self.clock.t += timeout
        return None

    @contextlib.asynccontextmanager
    async def connect(self, dev, on_gone):
        outer = self

        class Link:
            async def start_notify(self, cb):
                self.cb = cb

            async def stop_notify(self):
                pass

            async def write(self, data):
                if outer.nus:            # PigAlarm's relay: a line in pieces; "TX q=.." and "TX OK q=.." back
                    outer.pieces.append(bytes(data))
                    outer.line += data
                    if not outer.line.endswith(b"\n"):
                        return
                    line, outer.line = bytes(outer.line[:-1]), bytearray()
                outer.writes += 1
                if outer.writes in outer.drops:
                    on_gone()
                    return
                if outer.writes in outer.mute:
                    return
                if outer.nus:
                    outer.q += 1
                    f = b"TX q=%02x PIG %s\nTX OK q=%02x\n" % (outer.q, line, outer.q)
                    self.cb(f[:7])
                    self.cb(f[7:30])
                    self.cb(f[30:])
                    return
                (_cmd, body), = Deframer().feed(data)
                f = kiss(b"E:" + body)
                self.cb(f[:5])
                self.cb(f[5:])

        yield Link()


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    class Clock:                         # the session's own time: a sleep is a step of it, so the test takes no time
        def __init__(self):
            self.t = 0.0

        def now(self):
            return self.t

        async def sleep(self, s):
            self.t += s
            await asyncio.sleep(0)

    def run(radio, *args):
        o, c, said = options(["link", "/dev/null", *args]), Clock(), []
        radio.clock = c
        return asyncio.run(link(radio, o, said.append, now=c.now, sleep=c.sleep)), said, c.t

    check("KISS: a frame, its escapes, and frames cut anywhere across notifications",
          kiss(b"A\xc0B\xdbC") == bytes.fromhex("c00041dbdc42dbdd43c0")
          and Deframer().feed(kiss(b"A\xc0B\xdbC")) == [(0, b"A\xc0B\xdbC")]
          and (lambda d: d.feed(b"\xc0\x00PI") + d.feed(b"NG\xc0\xc0\x00x") + d.feed(b"\xc0"))(Deframer())
          == [(0, b"PING"), (0, b"x")])
    check("addresses: ours stay, every other one is masked, in BlueZ's spellings too",
          mask(f"dev {OURS[0]} from AA:BB:CC:DD:EE:FF /org/bluez/hci0/dev_11_22_33_44_55_66 "
               f"dev_{OURS[0].replace(':', '_')}")
          == f"dev {OURS[0]} from XX:XX:XX:XX:XX:XX /org/bluez/hci0/dev_XX:XX:XX:XX:XX:XX dev_{OURS[0].replace(':', '_')}")
    r, said, t = run(StandIn())
    check("four frames, four answers, one link: pass, and it ends as soon as the last answer is in",
          r["pass"] and r["answers"] == r["want"] == 4 and r["links"] == 1 and r["drops"] == 0 and len(r["sent"]) == 4
          and [f["text"] for f in r["frames"]] == [f"E:PING {i:02d}" for i in (1, 2, 3, 4)] and 45 <= t < 50)
    radio = StandIn(drops={2})
    r, said, t = run(radio)
    check("a link lost at the second frame: taken up again, three answers of four, fail, and the radio forgotten each time",
          not r["pass"] and r["answers"] == 3 and r["links"] == 2 and r["drops"] == 1 and len(r["sent"]) == 4
          and "3 of 4 answers" in r["why"] and radio.forgot == 4)
    r, said, t = run(StandIn(never=True), "--seconds", "100")
    check("a radio that is never found: fail within its time, nothing written",
          not r["pass"] and not r["sent"] and r["links"] == 0 and "never found" in r["why"])
    r, said, t = run(StandIn(mute={4}), "--after", "20")
    check("an answer that never comes: fail after the wait behind the last frame",
          not r["pass"] and r["answers"] == 3 and 65 <= t < 70)
    r, said, t = run(StandIn(late=2), "--frames", "2", "--expect", "")
    check("found at the third scan, two frames and no answer asked for: pass",
          r["pass"] and len(r["sent"]) == 2 and r["want"] == 0)
    check("NUS lines: cut anywhere, CR dropped, empty lines skipped; a line in 20-byte pieces with its newline",
          (lambda d: d.feed(b"TX q=01 PI") + d.feed(b"G\r\n\nTX OK") + d.feed(b" q=01\n"))(Liner())
          == [(None, b"TX q=01 PIG"), (None, b"TX OK q=01")]
          and nus_pieces(b"ALERT TEMP=1.20 THRESH=2.00") == [b"ALERT TEMP=1.20 THRE", b"SH=2.00\n"])
    radio = StandIn(nus=True)
    r, said, t = run(radio, "--service", "nus", "--frames", "3", "--text", "ALERT TEMP=1.%02d THRESH=2.00",
                     "--expect", "TX OK q=%02d")
    check("as the P4 (--service nus): three ALERT lines in 20-byte pieces, three TX OK back, the NUS address: pass",
          r["pass"] and r["service"] == "nus" and r["radio"] == NUS_ADDR and r["answers"] == r["want"] == 3
          and radio.pieces[:2] == [b"ALERT TEMP=1.01 THRE", b"SH=2.00\n"]
          and [f["text"] for f in r["frames"]][:2] == ["TX q=01 PIG ALERT TEMP=1.01 THRESH=2.00", "TX OK q=01"])
    r, said, t = run(StandIn(nus=True, mute={2}), "--service", "nus", "--frames", "2", "--text", "TEST N=%02d",
                     "--expect", "TX OK q=%02d", "--after", "20")
    check("as the P4: a line the relay never answers fails it", not r["pass"] and r["answers"] == 1)
    check("the BLE-KISS session's own default address is unchanged", options(["link", "o.json"]).addr == OURS[0])
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        f, out = os.path.join(d, "mini-system.out"), os.path.join(d, "ble.json")
        open(f, "w").write("ble up\nble adv 1\n")
        check("the radio's word comes first: seen in its file, or the session never scans",
              wait_for(f, r"^ble adv", 1) and not wait_for(f, r"^ble link on", 0)
              and main_link(options(["link", out, "--start-file", f, "--start-pattern", "ble link on",
                                     "--start-wait", "0"]), StandIn()) == 1
              and "nothing was scanned for" in json.load(open(out))["why"])
        check("the whole command against the stand-in: exit 0 and the result's file",
              main_link(options(["link", out, "--frames", "1", "--every", "5", "--start-file", f,
                                 "--start-pattern", "ble adv"]), StandIn()) == 0 and json.load(open(out))["pass"])
    for a in (["--addr", "AA:BB:CC:DD:EE:FF"], ["--frames", "21"], ["--every", "1"], ["--seconds", "901"],
              ["--text", "PING"], ["--start-file", "x"], ["--service", "uart"]):
        try:
            with contextlib.redirect_stderr(open(os.devnull, "w")):
                options(["link", "o.json", *a])
            ok = False
        except SystemExit:
            ok = True
        check(f"refused: {' '.join(a)}", ok)
    print("FAILED" if bad else "PASS")
    return 1 if bad else 0


if __name__ == "__main__":
    opts_ = options()
    sys.exit(selftest() if opts_.cmd == "selftest" else main_link(opts_))
