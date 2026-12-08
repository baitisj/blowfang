#!/usr/bin/env python3
"""bench_tnc.py: one of our BLE-KISS radios (the UV-5R Mini's Bluetooth module,
radios/uv5rmini/mod/ble.c -D BLE_LINK) as a KISS modem on TCP, the way Ragtime wants its modem.

  bench_tnc.py serve [--radio ble|pair] [--kiss-port 8100] [--cmd-port 8300] [--bind 127.0.0.1]
                     [--seconds S] [--leave-after S] [--out FILE.json]
                     [--start-file F --start-pattern RE [--start-wait S]]
  bench_tnc.py plain OUT.json [--kiss-port 8100] [--cmd-port 8300] [--call AG7EW] [--frame 40]
                     [--send BYTES,BYTES...] [--expect N] [--seconds S] [--first-wait S]
                     [--after-heard N] [--first N]
  bench_tnc.py job [OUTDIR] [--id ID] [--who WHO] [--send BYTES,BYTES...] [--checkout DIR]
                   [--far k6|pluto] [--answer BYTES,BYTES...] [--pa STEP] [--batt FILE --ble FILE]
  bench_tnc.py rate tx|rx [OUTDIR] --baud B [--dev HZ] [--reg72 WORD] [--late MS] [--id ID] [--who WHO]
                   [--checkout DIR] [--batt FILE --mod FILE]
  bench_tnc.py rate gears [OUTDIR] [--dev HZ] [--id ID] [--who WHO] [--checkout DIR] [--batt FILE --mod FILE]
  bench_tnc.py selftest

Ragtime talks to a modem over two TCP connections: KISS frames on one port (8100) and the
modem's command lines on another (8300). A modem that answers WRONG to its `BCAST OPEN` (as
Mercury does) gets its "KISS without extensions": every frame of Ragtime's cut into KISS data
frames of the size set in Settings > Station ("frame bytes", 24 at least), all of a broadcast
written at once, nothing asked of the modem per broadcast. `serve` is that modem. Set Ragtime's
frame bytes to 40 (a link packet's data, c/k6/mod/minilink.h) and its host and ports to this
program's; it then needs no change at all.

  port 8100   KISS data frames (port 0) of up to 40 bytes go to the radio, which sends each as
              one packet on 440.850; what the radio hears comes back as KISS data frames. A
              longer frame is dropped and counted (the frame bytes setting is too high).
  port 8300   MYCALL, CHAT, LISTEN, BWnnnn and MODES are answered OK, everything else WRONG
              (DATA2G, BCAST, HAND, TIMEOUT, TXPOWER, CONNECT: this is not a data2g-host). The
              modem says `PTT ON` when the radio keys for what it was given and `PTT OFF` when
              all of it is out, which is when Ragtime counts a broadcast as sent.

The radio's list holds 16 frames and an over carries five packets; this program keeps the rest
and hands them on as the radio says there is room (the module's KISS command 6 frames, 'M':
mod/ble.c). A module that never says so (an older build) gets one frame every --over-s seconds.

--radio pair needs no radio: two modems in one process (the second on the ports + 10) whose
"air" is each other, with a radio's timing, so two Ragtimes on one computer can be tried against
this program before anything keys.

`plain` is a stand-in for Ragtime's side, for a bench job with nobody at a keyboard: it opens
the two ports with Ragtime's own opening lines, sends test frames cut the way Ragtime cuts them
(a frame number, index and count in two bytes, then the piece), puts together what it hears, and
writes down both. A test frame is 0xA0, the call, a number, filler and a CRC of its own, so the
far end's `plain` knows a whole, undamaged frame without being told what to expect. --send takes
the frames' sizes in bytes (20 to 255, with commas); it passes when the modem said PTT OFF behind
what it sent and --expect good frames were heard. --after-heard N makes it an answering end: it
sends only once N good frames have come in (numbered from --first, so the two ends' frames
differ). In a bench job `serve --leave-after 5` ends by itself five seconds after the last
program has left it with nothing waiting.

`job` writes the bench test of all this as ONE bench runner job (tools/bench_runner.py's
tnc.serve and tnc.plain steps), with no hands: it builds the Mini's two RAM modules (the battery
reading, and the Bluetooth module with the 440.850 link; $PI32V2_BIN and $JL_LIBA as for any
module build), puts them and JOB.json in OUTDIR (default ~/blowfang-work/runs/mini-tnc-COMMIT)
and says the one command that runs it. The job: the Mini's report line and battery; a K6's link
module over the K6's cable, listening only (ML_ECHO_ON=0), in the background; `serve` on the
bench's own ports, armed for the Mini's module; `plain`, which hands it a frame of 30 bytes and
one of 255 at once; the Bluetooth module onto the Mini (four minutes of upload), which sends
the eight pieces in two overs; then the job passes only when `plain` saw PTT ON and PTT OFF and
the K6's log has every piece's bytes. The Mini transmits on 440.850 only, amplifier off, AG7EW
in MCW on every over; the K6 only listens. Nothing is flashed.

`job --far pluto` writes the two-way test instead, with the Pluto as the far end
(tools/pluto_minilink.py: the same kind of modem on ports 8130 and 8330, the Pluto as its radio)
and no K6: a second `plain` on the Pluto's modem waits for the Mini's frames and answers with
its own (--answer), and the job passes only when each `plain` has heard the other's frames
whole. The Pluto on its stub does not see the Mini with its amplifier off, so this job's
Bluetooth module is built with the Mini's power step at --pa (104: the amplifier just on, about
9 dB under the radio's own low power); the Pluto sends at the bench's -30 dB, AG7EW in MCW
before and after each over.

`rate` writes a job of the rate trials (4800 baud and more in a 25 kHz channel), with the Mini's
link module on its cable (radios/uv5rmini/mod/linkrx.c, no Bluetooth) and the Pluto's modem at
the same rate (pluto_bench.py tnc --baud) as far end and instrument. `rate tx`: the Mini sends
its deviation sweep, ten overs with REG_70's gain from 16 to 127 at power step 104, and the
Pluto's lines and rate-pluto.json say of each burst the deviation, the rate found in the data,
the width holding 99 % of its power and what could be read. `rate rx`: the Pluto sends overs
of its own (tnc --beacon) one after the other at --dev while the Mini listens with ten settings of its
receiver in turn, 22 s each (the lines `try N 58=.. 2b=..` and `try end N sync= rx= bad=`).
--baud up to 6347, where the chip's rate register ends; --reg72 gives the register's word
itself. --late MS (rx): the Mini says a packet's line and draws its screen MS behind the over,
not between its packets (at 4800 baud every second packet was lost to that: the next one's
words overflowed the chip's eight). `rate gears`: the module changes its rate while it runs
(mod/link.h -D LINK_GEARS, link_gear): eight overs of one packet at power step 104, at 2400,
4800, 6347 and 1200 baud and round again (`link tx D q=.. gear=4800`), and the Pluto's modem
with --baud auto --echo reads each at whichever rate it came and answers it at that rate, which
the Mini, now listening at it, says as `link rx D q=.. n=0d`. Nothing passes or fails: the
lines are the result.

Only our own radios, and no Bluetooth address but theirs in any line (tools/bench_ble.py, whose
Bluetooth side this uses). What a frame carries is never written to a log, only its size:
Ragtime's messages are the operator's.
SPDX-License-Identifier: MIT"""
import argparse
import asyncio
import collections
import contextlib
import json
import os
import re
import signal
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import bench_ble as bb  # noqa: E402

KISS_PORT, CMD_PORT = 8100, 8300
FRAME_MAX = 40                         # a link packet's data (c/k6/mod/minilink.h ML_MAX)
LIST = 16                              # the frames the radio's list holds (mod/ble.c TXQ_N - 1)
OVER_PKTS = 5                          # packets an over carries (mod/link.h LINK_MANY_PKTS)
QUEUE_MAX = 240                        # frames kept here for the radio: sixteen of Ragtime's largest
LEAVE_S = 25.0                         # a stopping modem gives its radio's link this long to end by itself
CHUNK = 20                             # bytes a write to the radio carries (ATT's default MTU less 3)
PLAIN_MIN, PLAIN_PARTS = 24, 15        # Ragtime's smallest frame bytes, and the pieces a frame may have
PLAIN_FIRST = 0xA0                     # a Ragtime frame's first byte (0xA0 | its protocol's version, 0)
OK_LINE = re.compile(r"^(MYCALL|CHAT|LISTEN|BW\d+|MODES)\b")
SECONDS_MAX = 4 * 3600.0
# the bench job (`job`): the bench's own ports, never Ragtime's 8100 and 8300 (bench_runner.py
# TNC_KISS_PORTS, TNC_CMD_PORTS), and the K6's and the Mini's times as in mini_link_job.py
JOB_PORTS = (8120, 8320)
JOB_HZ = 440850000
JOB_K6_SECONDS, JOB_K6_QUIET_S, JOB_K6_LOAD_S = 540, 90, 30
JOB_UPLOAD_S = 300                     # the Bluetooth module's upload at 9600 baud, generously (measured: about 210)
JOB_SEND = "30,255"
JOB_FAR_PORTS = (8130, 8330)           # the two-way job: the Pluto's modem (tools/pluto_minilink.py)
JOB_FAR_GAIN = -30                     # ... its TX gain, dB: the bench's most (-73 dBm at the Mini)
JOB_FAR_FIRST = 51                     # ... its stand-in's test frames are numbered from here
JOB_FAR_PA = 104                       # ... the Mini's power step: the amplifier just on (docs/uv5rmini-characteristics.md)


def frame(cmd, data):
    """one KISS frame with this command byte"""
    return bytes([bb.FEND, cmd]) + bb.kiss(data)[2:]


def crc16(data):
    c = 0xFFFF
    for b in bytes(data):
        c ^= b << 8
        for _ in range(8):
            c = (c << 1) ^ 0x1021 if c & 0x8000 else c << 1
    return c & 0xFFFF


class Host:
    """Ragtime's side: KISS on one TCP port, a modem's command lines on another"""

    def __init__(self, radio, log, kiss_port=KISS_PORT, cmd_port=CMD_PORT, bind="127.0.0.1", name="modem"):
        self.radio, self.log, self.kiss_port, self.cmd_port, self.bind, self.name = radio, log, kiss_port, cmd_port, bind, name
        self.kiss_clients, self.cmd_clients, self.servers = set(), set(), []
        self.stats = {"to_radio": 0, "from_radio": 0, "too_long": 0, "refused": 0, "not_data": 0, "commands": 0,
                      "wrong": 0, "ptt_on": 0, "ptt_off": 0}
        self.call = None

    async def start(self):
        ks = await asyncio.start_server(self._kiss, self.bind, self.kiss_port)
        cs = await asyncio.start_server(self._cmd, self.bind, self.cmd_port)
        self.servers = [ks, cs]
        self.kiss_port, self.cmd_port = (s.sockets[0].getsockname()[1] for s in self.servers)
        self.log(f"{self.name}: KISS on {self.bind}:{self.kiss_port}, commands on {self.bind}:{self.cmd_port}")

    async def stop(self):
        for s in self.servers:
            s.close()
        for w in list(self.kiss_clients | self.cmd_clients):
            w.close()
        for s in self.servers:
            with contextlib.suppress(Exception):
                await s.wait_closed()

    async def _kiss(self, r, w):
        de = bb.Deframer()
        self.kiss_clients.add(w)
        self.log(f"{self.name}: a program on the KISS port")
        try:
            while data := await r.read(4096):
                for cmd, body in de.feed(data):
                    if cmd != 0:                    # not data on port 0: no TNC parameters here
                        self.stats["not_data"] += 1
                    elif len(body) > self.radio.frame_max:
                        self.stats["too_long"] += 1
                        self.log(f"{self.name}: a frame of {len(body)} bytes dropped: {self.radio.frame_max} at most "
                                 f"(Ragtime: Settings > Station, frame bytes {self.radio.frame_max})")
                    elif not self.radio.send(body):
                        self.stats["refused"] += 1
                        self.log(f"{self.name}: a frame dropped, {QUEUE_MAX} already wait for the radio")
                    else:
                        self.stats["to_radio"] += 1
        except (ConnectionError, OSError):
            pass
        finally:
            self.kiss_clients.discard(w)
            w.close()
            self.log(f"{self.name}: the KISS port's program left")

    async def _cmd(self, r, w):
        buf = b""
        self.cmd_clients.add(w)
        try:
            while data := await r.read(4096):
                buf += data
                while m := re.search(rb"[\r\n]", buf):
                    text, buf = buf[:m.start()].decode("latin-1").strip(), buf[m.end():]
                    if text:
                        w.write(self.answer(text))
                        await w.drain()
        except (ConnectionError, OSError):
            pass
        finally:
            self.cmd_clients.discard(w)
            w.close()

    def answer(self, text):
        up = text.upper()
        self.stats["commands"] += 1
        if up.startswith("MYCALL ") and len(up.split()) > 1:
            self.call = up.split()[1][:12]
        if OK_LINE.match(up):
            self.log(f"{self.name}: {up.split()[0]} answered OK")
            return b"MODE 1 FSK2400\rOK\r" if up == "MODES" else b"OK\r"
        self.stats["wrong"] += 1
        self.log(f"{self.name}: {up.split()[0]} answered WRONG")
        return b"WRONG\r"

    def heard(self, body):
        self.stats["from_radio"] += 1
        for w in list(self.kiss_clients):
            with contextlib.suppress(Exception):
                w.write(frame(0, body))

    def ptt(self, on):
        self.stats["ptt_on" if on else "ptt_off"] += 1
        for w in list(self.cmd_clients):
            with contextlib.suppress(Exception):
                w.write(b"PTT ON\r" if on else b"PTT OFF\r")


class BleRadio:
    """A BLE-KISS radio behind a Host: frames wait here and are written to the radio as its list
    has room. backend: tools/bench_ble.py's (Bluez, or a stand-in)."""
    frame_max = FRAME_MAX

    def __init__(self, backend, log, over_s=6.0, scan=30.0, ask_s=3.0, now=time.monotonic, sleep=asyncio.sleep, gate=None):
        self.backend, self.log, self.over_s, self.scan, self.ask_s, self.now, self.sleep = backend, log, over_s, scan, ask_s, now, sleep
        self.gate = gate                    # (file, pattern, seconds): no scan before the radio's own word
        self.leaving = self.linked = False
        self.q, self.host = collections.deque(), None
        self.stats = {"links": 0, "drops": 0, "errors": [], "written": 0, "overs": 0, "overs_failed": 0, "heard": 0,
                      "says_its_state": None}
        self._down()

    def send(self, body):
        if len(self.q) >= QUEUE_MAX:
            return False
        self.q.append(bytes(body))
        return True

    def _down(self):
        """no link: nothing is known of the radio's list, and nothing is on the air for the host"""
        self.modern, self.seq, self.taken, self.given, self.keyed, self.overs = None, None, 0, 0, False, None
        if getattr(self, "ptt", False) and self.host:
            self.host.ptt(False)
        self.ptt = False

    def _note(self, de, data):
        for cmd, body in de.feed(bytes(data)):
            if cmd == 0:
                self.stats["heard"] += 1
                self.log(f"radio: heard a frame of {len(body)} bytes")
                self.host.heard(body)
            elif cmd & 0x0F == 6 and len(body) >= 6 and body[:1] == b"M":
                self._state(body)

    def _state(self, m):
        """the radio's word on its link: 'M', keyed, free places, last packet's number, overs, how the last ended"""
        if self.seq is not None:
            self.taken += (m[3] - self.seq) & 0xFF
        if self.overs is not None and m[4] != self.overs:
            self.stats["overs"] += (m[4] - self.overs) & 0xFF
            if m[5]:
                self.stats["overs_failed"] += 1
            self.log(f"radio: an over ended ({'sent' if not m[5] else 'not sent, reason %d' % m[5]}), "
                     f"{self.given - self.taken} frame(s) still on its list, {len(self.q)} here")
        self.modern, self.seq, self.overs, self.keyed = True, m[3], m[4], bool(m[1])
        if self.keyed and not self.ptt:
            self.ptt = True
            self.host.ptt(True)
        self._all_out()

    def _all_out(self):
        if self.ptt and not self.keyed and not self.q and self.given == self.taken:
            self.ptt = False
            self.host.ptt(False)

    async def _write(self, c, f):
        for i in range(0, len(f), CHUNK):
            await c.write(f[i:i + CHUNK])

    def leave(self):
        """end the link the way the central of a finished session does: notifications off and a
        disconnect from within the connection, so the radio's controller gets the link's end
        said to it. (A cancelled task's disconnect left the radio to its supervision timer:
        `ble why 08` 5 s later, job mini-tnc-trial-ba4c638-a 2026-12-07.)"""
        self.leaving = True

    async def _pump(self, c, gone):
        asked, due, off = self.now(), 0.0, None
        await self._write(c, frame(6, b"M"))
        while not gone.is_set() and not self.leaving:
            now = self.now()
            if self.modern is None and now - asked >= self.ask_s:
                self.modern = False
                self.log(f"radio: it does not say how its list stands (an older module): one frame every {self.over_s:g} s")
            if self.modern:
                while self.q and self.given - self.taken < LIST:
                    await self._write(c, frame(0, self.q.popleft()))
                    self.given += 1
                    self.stats["written"] += 1
            elif self.modern is False:
                if self.q and now >= due:
                    await self._write(c, frame(0, self.q.popleft()))
                    self.stats["written"] += 1
                    due = off = now + self.over_s
                    if not self.ptt:
                        self.ptt = True
                        self.host.ptt(True)
                elif self.ptt and not self.q and now >= off:
                    self.ptt = False
                    self.host.ptt(False)
            self.stats["says_its_state"] = self.modern
            await self.sleep(0.05)

    async def _gate(self):
        """the radio's module says in its own lines when it advertises: until then (or until the
        wait is over, and then never) nothing is scanned for. What a program hands over waits."""
        path, pattern, seconds = self.gate
        self.log(f"radio: waiting for /{pattern}/ in {os.path.basename(path)}")
        pat, end = re.compile(pattern, re.M), self.now() + seconds
        while self.now() < end:
            with contextlib.suppress(OSError):
                if pat.search(open(path, errors="replace").read()):
                    return
            await self.sleep(0.5)
        self.log(f"radio: no /{pattern}/ from the radio in {seconds:g} s: nothing is scanned for")
        self.stats["errors"].append("the radio's module never said it was up")
        while True:
            await self.sleep(3600)

    async def run(self, host):
        self.host = host
        if self.gate:
            await self._gate()
        self.backend.forget()
        try:
            while not self.leaving:
                try:
                    dev = await self.backend.find(self.scan)
                except asyncio.CancelledError:
                    raise
                except Exception as e:      # the adapter is busy or off: said, and the next scan may do better
                    self.stats["errors"].append(bb.mask(repr(e)))
                    self.log(f"radio: scan error: {bb.mask(repr(e))}")
                    await self.sleep(2.0)
                    continue
                if dev is None:
                    self.log("radio: not found in a scan")
                    continue
                gone = asyncio.Event()
                try:
                    async with self.backend.connect(dev, gone.set) as c:
                        self.stats["links"] += 1
                        self.linked = True
                        self.log(f"radio: connected (link {self.stats['links']}), {len(self.q)} frame(s) waiting")
                        de = bb.Deframer()
                        await c.start_notify(lambda d: self._note(de, d))
                        await self._pump(c, gone)
                        if self.leaving and not gone.is_set():
                            with contextlib.suppress(Exception):
                                await c.stop_notify()
                            self.log("radio: disconnecting")
                        else:
                            self.stats["drops"] += 1
                            self.log("radio: the link dropped")
                except asyncio.CancelledError:
                    raise
                except Exception as e:      # BlueZ's errors come in many classes: all end this link
                    self.stats["errors"].append(bb.mask(repr(e)))
                    self.log(f"radio: link error: {bb.mask(repr(e))}")
                    await self.sleep(1.0)
                self.linked = False
                self._down()
                self.backend.forget()
        finally:
            self.linked = False
            self._down()
            self.backend.forget()


class PairRadio:
    """No radio: this modem's frames are heard by its peer's host, an over at a time with a
    radio's timing (half a second of a clear channel and of lead, 1.2 s a packet, the call sign)."""
    frame_max = FRAME_MAX

    def __init__(self, log, fixed_s=3.7, pkt_s=1.2, sleep=asyncio.sleep):
        self.log, self.fixed_s, self.pkt_s, self.sleep = log, fixed_s, pkt_s, sleep
        self.q, self.peer, self.host, self.keyed, self.ptt = collections.deque(), None, None, False, False
        self.stats = {"overs": 0, "packets": 0}

    def send(self, body):
        if len(self.q) >= QUEUE_MAX:
            return False
        self.q.append(bytes(body))
        return True

    async def run(self, host):
        self.host = host
        while True:
            if not self.q or self.peer.keyed:      # one direction at a time, as on the channel
                await self.sleep(0.05)
                continue
            self.keyed = True
            if not self.ptt:
                self.ptt = True
                host.ptt(True)
            sent = 0
            await self.sleep(self.fixed_s - 2.7)   # the clear channel and the lead
            while self.q and sent < OVER_PKTS:
                body = self.q.popleft()
                await self.sleep(self.pkt_s)
                if self.peer.host:
                    self.peer.host.heard(body)
                sent += 1
            await self.sleep(2.7)                  # AG7EW in Morse
            self.keyed = False
            self.stats["overs"] += 1
            self.stats["packets"] += sent
            self.log(f"{host.name}: an over of {sent} packet(s), {len(self.q)} waiting")
            if not self.q:
                self.ptt = False
                host.ptt(False)


class StandInMini:
    """The Mini's module as tools/bench_ble.py's backend sees it, for tests: a list of LIST frames,
    overs of OVER_PKTS, its state in command 6 frames, notifications of 20 bytes. What it sends,
    its peer (another StandInMini) hears. old: a module that never says its state, with a list of 3."""

    def __init__(self, old=False, fixed_s=0.06, pkt_s=0.02, drop_after=None, fail_over=None):
        self.old, self.fixed_s, self.pkt_s, self.drop_after, self.fail_over = old, fixed_s, pkt_s, drop_after, fail_over
        self.list, self.peer, self.cb, self.seq, self.overs, self.keyed = collections.deque(), None, None, 0, 0, False
        self.forgot = self.finds = self.writes = self.lost = self.peak = 0
        self.de, self.sizes, self.task, self.on_gone, self.over_pkts = bb.Deframer(), [], None, None, []
        self.ends = []                      # how each link ended, as the central did it

    def forget(self):
        self.forgot += 1

    async def find(self, timeout):
        self.finds += 1
        await asyncio.sleep(0)
        return "radio"

    def notify(self, f):
        if self.cb:
            for i in range(0, len(f), CHUNK):
                self.cb(f[i:i + CHUNK])

    def state(self, r=0):
        if not self.old:
            self.notify(frame(6, bytes([ord("M"), self.keyed, (3 if self.old else LIST) - len(self.list),
                                        self.seq & 0xFF, self.overs & 0xFF, r])))

    async def radio(self):
        """the module's loop: an over for what waits, more taken while it is keyed"""
        while True:
            if not self.list or (self.peer and self.peer.keyed):
                await asyncio.sleep(0.005)
                continue
            fail = self.fail_over is not None and self.overs == self.fail_over
            first, n = self.list.popleft(), 1
            self.seq += 1
            await asyncio.sleep(self.fixed_s / 3)      # the channel clear, then keyed
            if fail:                                   # the channel stayed busy: the frame is lost
                self.overs += 1
                self.over_pkts.append(0)
                self.state(2)
                continue
            self.keyed = True
            self.state()
            body = first
            while True:
                await asyncio.sleep(self.pkt_s)
                if self.peer and self.peer.cb:
                    self.peer.notify(frame(0, body))
                if not self.list or n >= OVER_PKTS:
                    break
                body, n = self.list.popleft(), n + 1
                self.seq += 1
            await asyncio.sleep(self.fixed_s * 2 / 3)  # the call sign
            self.keyed = False
            self.overs += 1
            self.over_pkts.append(n)
            self.state()

    @contextlib.asynccontextmanager
    async def connect(self, dev, on_gone):
        outer = self

        class Link:
            async def start_notify(self, cb):
                outer.cb = cb

            async def stop_notify(self):
                outer.cb = None
                outer.ends.append("notifications off")

            async def write(self, data):
                outer.writes += 1
                outer.sizes.append(len(data))
                if outer.drop_after is not None and outer.writes > outer.drop_after:
                    outer.drop_after, outer.cb = None, None
                    on_gone()
                    return
                for cmd, body in outer.de.feed(data):
                    if cmd & 0x0F == 6 and body[:1] == b"M":
                        outer.state()
                    elif cmd == 0 and len(outer.list) < (3 if outer.old else LIST) and len(body) <= FRAME_MAX:
                        outer.list.append(body)
                        outer.peak = max(outer.peak, len(outer.list))
                    elif cmd == 0:
                        outer.lost += 1

        self.de = bb.Deframer()
        self.task = self.task or asyncio.ensure_future(self.radio())
        try:
            yield Link()
        except BaseException as e:
            self.ends.append("cancelled" if isinstance(e, asyncio.CancelledError) else "error")
            raise
        else:
            self.ends.append("disconnect")
        finally:
            self.cb = None


class Plain:
    """Ragtime's side as its "KISS without extensions": its opening lines on the command port,
    frames cut into KISS data frames of `size` bytes (two bytes of header, then the piece) and
    all written at once, and what is heard put together again in any order."""

    def __init__(self, host, kiss_port, cmd_port, call="AG7EW", size=FRAME_MAX, log=lambda s: None):
        self.host, self.kiss_port, self.cmd_port, self.call, self.size, self.log = host, kiss_port, cmd_port, call, size, log
        self.number, self.parts, self.frames, self.reports, self.answers = 0, {}, [], [], []
        self.pieces_heard = 0

    async def open(self, tries=5):
        for i in range(tries):              # (Ragtime tries again too: after 2 s, 4, 8, 15, then every 30)
            try:
                self.kr, self.kw = await asyncio.open_connection(self.host, self.kiss_port)
                self.cr, self.cw = await asyncio.open_connection(self.host, self.cmd_port)
                break
            except OSError:
                if i == tries - 1:
                    raise
                await asyncio.sleep(2.0)
        self.lines = asyncio.Queue()
        self.tasks = [asyncio.ensure_future(self._cmd()), asyncio.ensure_future(self._kiss())]
        for line in (f"MYCALL {self.call}", "CHAT ON", "LISTEN ON", "BW2300", "DATA2G ON",
                     f"BCAST OPEN D2G FROM {self.call}", "MODES"):
            self.cw.write(line.encode() + b"\r")
            ans = await asyncio.wait_for(self._answer(), 10)
            self.answers.append((line.split()[0], ans))
        return self.answers

    async def _answer(self):
        while True:
            line = await self.lines.get()
            if line == "OK" or line.split()[:1] == ["WRONG"]:
                return line.split()[0]

    async def _cmd(self):
        buf = b""
        while data := await self.cr.read(4096):
            buf += data
            while m := re.search(rb"[\r\n]", buf):
                text, buf = buf[:m.start()].decode("latin-1").strip(), buf[m.end():]
                if text.startswith(("PTT ", "BUSY ")):
                    self.reports.append((time.monotonic(), text))
                elif text:
                    self.lines.put_nowait(text)

    async def _kiss(self):
        de = bb.Deframer()
        while data := await self.kr.read(4096):
            for cmd, body in de.feed(data):
                if cmd == 0 and len(body) > 2:
                    self._piece(body)

    def _piece(self, body):
        number, index, count = body[0], body[1] >> 4, body[1] & 15
        self.pieces_heard += 1
        if not count or index >= count:
            return
        got = self.parts.setdefault(number, {})
        if index in got:                    # heard twice before the frame is whole: the frame starts again
            got.clear()
        got[index] = body[2:]
        if len(got) == count:
            whole = b"".join(got[i] for i in range(count))
            del self.parts[number]
            if whole[0] == PLAIN_FIRST:
                self.frames.append((time.monotonic(), whole))

    def cut(self, data):
        piece = self.size - 2
        count = -(-len(data) // piece)
        if not 1 <= count <= PLAIN_PARTS:
            raise ValueError(f"a frame of {len(data)} bytes is {count} pieces of {piece}: {PLAIN_PARTS} at most")
        self.number = (self.number + 1) & 0xFF
        return [bytes([self.number, i << 4 | count]) + data[i * piece:(i + 1) * piece] for i in range(count)]

    async def send(self, data):
        pieces = self.cut(data)
        self.kw.write(b"".join(frame(0, p) for p in pieces))
        await self.kw.drain()
        return len(pieces)

    async def close(self):
        for t in self.tasks:
            t.cancel()
        for w in (self.cw, self.kw):
            w.close()


def test_frame(call, n, size):
    """a test frame: 0xA0, "CALL nn ", filler, CRC-16/CCITT-FALSE of all before it (high byte first)"""
    head = bytes([PLAIN_FIRST]) + f"{call} {n:02d} ".encode()
    body = head + bytes((n * 7 + i * 13) & 0xFF for i in range(size - len(head) - 2))
    return body + crc16(body).to_bytes(2, "big")


def good_frame(f):
    return len(f) >= 4 and crc16(f[:-2]) == int.from_bytes(f[-2:], "big")


def says(f):
    """a test frame's own first words, for the result ("AG7EW 02")"""
    m = re.match(rb"\xa0([A-Z0-9]{3,8} \d\d) ", f)
    return m.group(1).decode() if m else None


async def plain_run(o, log):
    """the stand-in's session -> the result's dict"""
    p = Plain(o.host, o.kiss_port, o.cmd_port, o.call, o.frame, log)
    res = {"call": o.call, "frame_bytes": o.frame, "sent": [], "heard": [], "reports": [], "errors": []}
    t0 = time.monotonic()
    try:
        res["opening"] = await p.open(tries=1 + int(o.connect_s // 2))
    except (OSError, asyncio.TimeoutError) as e:
        res.update({"pass": False, "why": f"the modem's ports did not answer Ragtime's opening lines: {e!r}"})
        return res
    log("opened: " + " ".join(f"{c}={a}" for c, a in res["opening"]))
    try:
        if o.send and o.after_heard:                # an answering end: its frames go out behind the other's
            while time.monotonic() - t0 < o.seconds and sum(1 for _, f in p.frames if good_frame(f)) < o.after_heard:
                await asyncio.sleep(0.2)
            if sum(1 for _, f in p.frames if good_frame(f)) < o.after_heard:
                o = argparse.Namespace(**{**vars(o), "send": []})
                res["errors"].append(f"nothing sent: {o.after_heard} whole frame(s) were to be heard first")
            else:
                log(f"heard {o.after_heard} whole frame(s): sending")
        if o.send and o.first_wait:
            await asyncio.sleep(o.first_wait)
        for i, size in enumerate(o.send, o.first):
            f = test_frame(o.call, i, size)
            n = await p.send(f)
            res["sent"].append({"utc": bb.utc(), "bytes": size, "pieces": n, "says": says(f)})
            log(f"sent a frame of {size} bytes in {n} piece(s)")
            if i - o.first + 1 < len(o.send):
                await asyncio.sleep(o.every)
        while time.monotonic() - t0 < o.seconds:
            good = [f for _, f in p.frames if good_frame(f)]
            ons = sum(1 for _, r in p.reports if r == "PTT ON")
            offs = sum(1 for _, r in p.reports if r == "PTT OFF")
            if len(good) >= o.expect and (not o.send or (ons and offs >= ons)):
                break
            await asyncio.sleep(0.2)
    finally:
        res["heard"] = [{"s": round(t - t0, 1), "bytes": len(f), "good": good_frame(f), "says": says(f)} for t, f in p.frames]
        res["reports"] = [{"s": round(t - t0, 1), "line": r} for t, r in p.reports]
        res["pieces_heard"], res["pieces_left_over"] = p.pieces_heard, sum(len(v) for v in p.parts.values())
        await p.close()
    good = sum(1 for h in res["heard"] if h["good"])
    wrong = [c for c, a in res["opening"] if (a == "WRONG") != (c in ("DATA2G", "BCAST"))]
    sent_ok = not o.send or any(r["line"] == "PTT OFF" for r in res["reports"])
    if wrong:
        res["pass"], res["why"] = False, f"the modem's answers to {wrong} are not a plain KISS modem's"
    elif res["errors"]:
        res["pass"], res["why"] = False, res["errors"][0] + f" ({good} heard, {res['pieces_heard']} pieces)"
    elif good < o.expect:
        res["pass"], res["why"] = False, f"{good} of {o.expect} whole frames heard ({res['pieces_heard']} pieces)"
    elif not sent_ok:
        res["pass"], res["why"] = False, "the modem never said PTT OFF behind what was sent"
    else:
        res["pass"], res["why"] = True, (f"{len(res['sent'])} frame(s) sent, {good} whole frame(s) heard"
                                         + (f" of {o.expect} wanted" if o.expect else ""))
    return res


async def serve_run(o, log, backend=None, ready=None, result=None, radios=None):
    """the modem(s) until --seconds are up, --leave-after says so or the task is cancelled -> the
    result's dict (in result too, which a cancelled run still fills). radios: one radio of another
    kind behind the one modem (tools/pluto_minilink.py's)"""
    if radios is not None:
        hosts = [Host(radios[0], log, o.kiss_port, o.cmd_port, o.bind)]
    elif o.radio == "pair":
        radios = [PairRadio(log), PairRadio(log)]
        radios[0].peer, radios[1].peer = radios[1], radios[0]
        hosts = [Host(radios[0], log, o.kiss_port, o.cmd_port, o.bind, "modem A"),
                 Host(radios[1], log, o.kiss_port + 10 if o.kiss_port else 0, o.cmd_port + 10 if o.cmd_port else 0,
                      o.bind, "modem B")]
    else:
        gate = (o.start_file, o.start_pattern, o.start_wait) if o.start_file else None
        radios = [BleRadio(backend or bb.Bluez(o.addr), log, over_s=o.over_s, gate=gate)]
        hosts = [Host(radios[0], log, o.kiss_port, o.cmd_port, o.bind)]
    for h in hosts:
        await h.start()
    tasks = [asyncio.ensure_future(r.run(h)) for r, h in zip(radios, hosts)]
    if ready:
        ready(hosts, radios)
    try:
        t_end = time.monotonic() + o.seconds if o.seconds else None
        came, t_left = False, None
        while t_end is None or time.monotonic() < t_end:
            await asyncio.sleep(0.2)
            for t in tasks:
                if t.done():
                    t.result()
            # --leave-after: a program came, every one has left, and nothing waits or is on the air
            here = any(h.kiss_clients or h.cmd_clients for h in hosts)
            came = came or here
            busy = here or any(r.q or r.ptt for r in radios)
            t_left = None if busy or not came else t_left or time.monotonic()
            if o.leave_after and t_left and time.monotonic() - t_left >= o.leave_after:
                log(f"every program has left and nothing waits: stopping ({o.leave_after:g} s)")
                break
    finally:
        # a radio with a link of its own ends it itself (leave), and only then is its task stopped
        leavers = [t for r, t in zip(radios, tasks) if getattr(r, "linked", False) and not t.done()]
        with contextlib.suppress(asyncio.CancelledError):
            for r in radios:
                if hasattr(r, "leave"):
                    r.leave()
            if leavers:
                await asyncio.wait(leavers, timeout=LEAVE_S)
        for t in tasks:
            t.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        for h in hosts:
            await h.stop()
        res = {"radio": o.radio, "modems": [{"name": h.name, "kiss_port": h.kiss_port, "cmd_port": h.cmd_port,
                                            "call": h.call, **h.stats, "radio": r.stats, "left_waiting": len(r.q)}
                                           for h, r in zip(hosts, radios)]}
        if result is not None:
            result.update(res)
    return res


def job_work():
    return os.path.realpath(os.path.expanduser(os.environ.get("BLOWFANG_WORK", "~/blowfang-work")))


def job_pieces(sizes, call="AG7EW", size=FRAME_MAX):
    """the KISS frames `plain --send sizes` writes, in order"""
    p = Plain("", 0, 0, call, size)
    return [x for i, n in enumerate(sizes, 1) for x in p.cut(test_frame(call, i, n))]


def job_times(sizes):
    """-> (the Bluetooth module's run, s; `serve`'s and `plain`'s time, s): a scan and a connection,
    the overs (five packets each, 1.3 s a packet and 4 s more an over), and half a minute over"""
    packets = len(job_pieces(sizes))
    run_s = 75 + 4 * -(-packets // OVER_PKTS) + int(packets * 1.3) + 1
    if JOB_UPLOAD_S + run_s + 30 > JOB_K6_SECONDS:
        raise ValueError(f"{packets} packets need {run_s} s: with the Mini's upload more than the K6 module's"
                         f" {JOB_K6_SECONDS} s of listening")
    return run_s, JOB_UPLOAD_S + run_s


def job_ble_args(run_s, pa=0):
    """pa: the image's power step for the module's overs (0: the amplifier off, as a K6 beside it
    hears it; the Pluto on its stub needs the amplifier on)"""
    return ["--level", "3",
            "-D", "BLE_LINK",
            "-D", f"BLE_SECONDS={run_s}",
            *(["-D", f"BLE_LINK_PA={pa}"] if pa else []),
            "--jl-lib", "btctrler.a",
            "--jl-lib", "cpu.a:p33.c.o"]


def job_far_times(sizes, answer):
    """the two-way job -> (the Bluetooth module's run, s; the programs' time, s): the one-way
    job's, and the Pluto's answer behind it (its ident before and after every over)"""
    run_s = job_times(sizes)[0] + 20 + 12 * -(-len(job_pieces(answer)) // OVER_PKTS)
    return run_s, JOB_UPLOAD_S + run_s


def job_far_dict(jid, who, checkout, batt, ble, sizes, answer, wk=None):
    """the two-way job, the Pluto as the far end: test frames from Ragtime's stand-in through the
    Mini to the Pluto's modem and a second stand-in there, which answers with its own once it has
    heard them all; ble is built with job_ble_args(job_far_times(sizes, answer)[0], JOB_FAR_PA)"""
    def sha(path):
        import hashlib
        return hashlib.sha256(open(path, "rb").read()).hexdigest()

    run_s, session = job_far_times(sizes, answer)
    rd = os.path.join(wk or job_work(), "runs", "queue", jid)
    ports = ["--kiss-port", str(JOB_PORTS[0]), "--cmd-port", str(JOB_PORTS[1])]
    far = ["--kiss-port", str(JOB_FAR_PORTS[0]), "--cmd-port", str(JOB_FAR_PORTS[1])]
    batt_step = {"do": "mini.system", "ask": "mod", "module": batt, "sha256": sha(batt), "seconds": 10}
    return {
        "id": jid,
        "who": who,
        "freq_mhz": JOB_HZ / 1e6,
        "minutes": 20,
        "checkout": checkout,
        "take_serial": True,
        "steps": [
            {"do": "mini.system", "ask": "id"},
            dict(batt_step),
            {"do": "pluto", "args": ["tnc", *far,
                                     "--gain", str(JOB_FAR_GAIN),
                                     "--minutes", str(-(-(session + 90) // 60)),
                                     "--leave-after", "20",
                                     "--out", "tnc-far.json"],
             "background": True},
            {"do": "tnc.plain", "args": ["plain", os.path.join(rd, "plain-far.json"), *far,
                                         "--send", ",".join(str(n) for n in answer),
                                         "--first", str(JOB_FAR_FIRST),
                                         "--after-heard", str(len(sizes)),
                                         "--expect", str(len(sizes)),
                                         "--every", "0",
                                         "--connect-s", "60",
                                         "--seconds", str(session)],
             "background": True},
            {"do": "tnc.serve", "args": ["serve", *ports,
                                         "--seconds", str(session + 30),
                                         "--leave-after", "5",
                                         "--out", "tnc.json",
                                         "--start-file", "mini-system.out",
                                         "--start-pattern", f"ble link on {JOB_HZ}",
                                         "--start-wait", str(JOB_UPLOAD_S + 30)],
             "background": True},
            {"do": "tnc.plain", "args": ["plain", os.path.join(rd, "plain.json"), *ports,
                                         "--send", ",".join(str(n) for n in sizes),
                                         "--expect", str(len(answer)),
                                         "--every", "0",
                                         "--seconds", str(session)],
             "background": True},
            {"do": "mini.system", "ask": "mod", "module": ble, "sha256": sha(ble), "seconds": run_s + 30,
             "timeout": run_s + 60 + JOB_UPLOAD_S},
            {"do": "wait", "pattern": '"pass": true', "file": "plain-far.json", "seconds": 30},
            {"do": "wait", "pattern": '"pass": true', "file": "plain.json", "seconds": 30},
            dict(batt_step),
            {"do": "mini.system", "ask": "id"},
        ],
    }


def job_dict(jid, who, checkout, batt, ble, sizes, wk=None):
    """the job; batt and ble are the built modules' paths (ble built with job_ble_args(job_times(sizes)[0]))"""
    def sha(path):
        import hashlib
        return hashlib.sha256(open(path, "rb").read()).hexdigest()

    run_s, session = job_times(sizes)
    rd = os.path.join(wk or job_work(), "runs", "queue", jid)
    ports = ["--kiss-port", str(JOB_PORTS[0]), "--cmd-port", str(JOB_PORTS[1])]
    batt_step = {"do": "mini.system", "ask": "mod", "module": batt, "sha256": sha(batt), "seconds": 10}
    # the K6 says a packet's data in hex, 20 bytes a line: the first line of every piece, in any order
    heard = "(?s)" + "".join(f"(?=.*ml d {x[:20].hex()})" for x in job_pieces(sizes))
    return {
        "id": jid,
        "who": who,
        "freq_mhz": JOB_HZ / 1e6,
        "minutes": 20,
        "checkout": checkout,
        "take_serial": True,
        "steps": [
            {"do": "mini.system", "ask": "id"},
            dict(batt_step),
            {"do": "mod.run", "radio": "k6",
             "args": ["minilink", f"ML_SECONDS={JOB_K6_SECONDS}", f"ML_QUIET_S={JOB_K6_QUIET_S}", "ML_ECHO_ON=0"],
             "seconds": JOB_K6_SECONDS + JOB_K6_LOAD_S, "background": True},
            {"do": "wait", "pattern": f"ml start hz={JOB_HZ}", "file": "k6mod.log", "seconds": JOB_K6_LOAD_S + 30},
            {"do": "tnc.serve", "args": ["serve", *ports,
                                         "--seconds", str(session + 30),
                                         "--leave-after", "5",
                                         "--out", "tnc.json",
                                         "--start-file", "mini-system.out",
                                         "--start-pattern", f"ble link on {JOB_HZ}",
                                         "--start-wait", str(JOB_UPLOAD_S + 30)],
             "background": True},
            {"do": "tnc.plain", "args": ["plain", os.path.join(rd, "plain.json"), *ports,
                                         "--send", ",".join(str(n) for n in sizes),
                                         "--every", "0",
                                         "--seconds", str(session)],
             "background": True},
            {"do": "mini.system", "ask": "mod", "module": ble, "sha256": sha(ble), "seconds": run_s + 30,
             "timeout": run_s + 60 + JOB_UPLOAD_S},
            {"do": "wait", "pattern": '"pass": true', "file": "plain.json", "seconds": 30},
            {"do": "wait", "pattern": heard, "file": "k6mod.log", "seconds": 10},
            {"do": "wait", "pattern": "ml end", "file": "k6mod.log", "seconds": JOB_K6_SECONDS},
            dict(batt_step),
            {"do": "mini.system", "ask": "id"},
        ],
    }


# ---- the rate trials (Jeff, 2026-12-08: 4800 and then 9600 baud in a 25 kHz channel) ----
# One job a direction and a rate, the Pluto's modem (pluto_bench.py tnc --baud) as the far end and
# the measuring instrument, the Mini's link module on its cable (radios/uv5rmini/mod/linkrx.c):
#   tx  the Mini sends its deviation sweep (ten overs, REG_70's gain from 16 to 127) at the rate;
#       the Pluto says of each burst the deviation, the rate found in it, the width that holds
#       99 % of its power, and the packets it could read
#   rx  the Pluto sends overs of its own (tnc --beacon) at the rate and --dev; the Mini listens with
#       ten settings of its receiver in turn (linkrx -D LINK_TRY_RX) and says what each heard
RATE_UPLOAD_S = 40                     # a 5 KB module's upload on the cable, generously
RATE_TX_S = 230                        # linkrx's run for the sweep: ten overs 20 s apart
RATE_TRY_S, RATE_TRIES = 22, 10        # linkrx -D LINK_TRY: seconds a setting, settings (mod/linkrx.c TRY_N)
RATE_ID_S = 8.5                        # the Pluto's ident before and after an over, and its turn-round
RATE_BAUDS = (1200, 6347)              # REG_72 is the rate x 10.32444 in 16 bits
RATE_GEAR_PINGS = 8                    # `rate gears`: the link's four rates twice round
RATE_GEAR_PING_S = 20                  # from an over's end to the next: the Pluto's answer with its idents fits
RATE_GEARS_S = RATE_GEAR_PINGS * (RATE_GEAR_PING_S + 5) + 15


def rate_mod_args(kind, baud, reg72=None, late=0):
    """linkrx.c's build for a rate trial. late (ms, rx): the lines and the screen behind the over
    (-D LINK_LATE), not between its packets"""
    if kind == "gears":
        return ["--level", "4",
                "-D", "LINK_GEARS=1",
                "-D", "LINK_GEAR_PING=1",
                "-D", f"LINK_PING={RATE_GEAR_PINGS}",
                "-D", f"LINK_PA={JOB_FAR_PA}",
                "-D", f"LINK_PING_S={RATE_GEAR_PING_S}",
                "-D", "LINK_LATE=300",
                "-D", f"LINK_SECONDS={RATE_GEARS_S}"]
    rate = ([] if baud == 2400 and reg72 is None else ["-D", f"LINK_BAUD={baud}"]) \
        + ([] if reg72 is None else ["-D", f"LINK_REG72=0x{reg72:04X}"])
    if kind == "tx":
        return ["--level", "4",
                *rate,
                "-D", "LINK_PING=12",
                "-D", "LINK_DEV_SWEEP=1",
                "-D", f"LINK_PA={JOB_FAR_PA}",
                "-D", "LINK_PING_S=20",
                "-D", f"LINK_SECONDS={RATE_TX_S}"]
    return ["--level", "2",
            *rate,
            "-D", f"LINK_TRY={RATE_TRY_S}",
            "-D", "LINK_TRY_RX=1",
            *(["-D", f"LINK_LATE={late}"] if late else []),
            "-D", f"LINK_SECONDS={rate_rx_s()}"]


def rate_rx_s():
    return RATE_TRY_S * RATE_TRIES + 15


def rate_rx_overs(baud):
    """the Pluto's overs (pluto_bench.py tnc --beacon) that keep it sending through the module's
    upload and all of the Mini's settings: an over is five packets twice and the ident"""
    over_s = 0.45 + 10 * 133 * 8 / baud + RATE_ID_S
    return int(-(-(RATE_UPLOAD_S + rate_rx_s()) // over_s)) + 1


def rate_job_dict(kind, jid, who, checkout, batt, mod, baud, dev=3000):
    """a rate trial's job; mod is linkrx built with rate_mod_args(kind, baud)"""
    def sha(path):
        import hashlib
        return hashlib.sha256(open(path, "rb").read()).hexdigest()

    far = ["--kiss-port", str(JOB_FAR_PORTS[0]), "--cmd-port", str(JOB_FAR_PORTS[1])]
    batt_step = {"do": "mini.system", "ask": "mod", "module": batt, "sha256": sha(batt), "seconds": 10}
    run_s = {"tx": RATE_TX_S, "gears": RATE_GEARS_S}.get(kind) or rate_rx_s()
    session = RATE_UPLOAD_S + run_s
    pluto = {"do": "pluto", "args": ["tnc", *far,
                                     "--gain", str(JOB_FAR_GAIN),
                                     "--baud", "auto" if kind == "gears" else str(baud),
                                     *(["--echo"] if kind == "gears" else []),
                                     "--dev", str(dev),
                                     "--minutes", str(-(-(session + 45) // 60)),
                                     *(["--beacon", str(rate_rx_overs(baud))] if kind == "rx" else []),
                                     "--out", "rate-pluto.json"],
             "background": True}
    return {
        "id": jid,
        "who": who,
        "freq_mhz": JOB_HZ / 1e6,
        "minutes": 15,
        "checkout": checkout,
        "take_serial": True,
        "steps": [
            {"do": "mini.system", "ask": "id"},
            dict(batt_step),
            pluto,
            {"do": "mini.system", "ask": "mod", "module": mod, "sha256": sha(mod), "seconds": run_s + 30,
             "timeout": run_s + 60 + RATE_UPLOAD_S},
            dict(batt_step),
            {"do": "mini.system", "ask": "id"},
        ],
    }


def rate_write(o):
    import hashlib
    import subprocess
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    try:
        commit = subprocess.run(["git", "-C", repo, "rev-parse", "--short=7", "HEAD"], capture_output=True, text=True,
                                timeout=30, check=True).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        commit = "nogit"
    name = "mini-rate-gears" if o.kind == "gears" else \
        f"mini-rate-{o.kind}{o.baud}" + (f"-d{o.dev}" if o.kind == "rx" else "") + ("-late" if o.late else "")
    out = os.path.realpath(os.path.expanduser(o.out or os.path.join(job_work(), "runs", f"{name}-{commit}")))
    if not (out + os.sep).startswith(job_work() + os.sep):
        sys.exit(f"{out}: the job's files go under {job_work()} (the runner takes modules from there)")
    os.makedirs(out, exist_ok=True)
    if o.batt:
        batt, mod = (os.path.realpath(os.path.expanduser(p)) for p in (o.batt, o.mod))
    else:
        mods = os.path.join(repo, "radios", "uv5rmini")
        batt = os.path.join(out, "batt.m5u")
        mod = os.path.join(out, "linkrx-gears.m5u" if o.kind == "gears" else f"linkrx-{o.kind}{o.baud}.m5u")
        for path, src, args in ((batt, "batt.c", []), (mod, "linkrx.c", rate_mod_args(o.kind, o.baud, o.reg72, o.late))):
            subprocess.run([sys.executable, os.path.join(mods, "tools", "mini_mod.py"), "build",
                            os.path.join(mods, "mod", src), *args, "-o", path], check=True)
    jid = o.id or f"{name}-{commit}"
    co = os.path.realpath(os.path.expanduser(o.checkout or repo))
    j = rate_job_dict(o.kind, jid, o.who, co, batt, mod, o.baud, o.dev)
    path = os.path.join(out, "JOB.json")
    with open(path, "w") as f:
        json.dump(j, f, indent=1)
    for name, m in (("batt  ", batt), ("linkrx", mod)):
        print(f"{name}  {os.path.getsize(m)} B {hashlib.sha256(open(m, 'rb').read()).hexdigest()}")
    print(f"job {jid}: " + (f"the Mini's deviation sweep at {o.baud} baud, the Pluto measuring" if o.kind == "tx" else
                            f"the Mini's {RATE_GEAR_PINGS} overs, each at the next of the link's four rates, the Pluto "
                            "following and answering each at its rate" if o.kind == "gears" else
                            f"the Pluto sending at {o.baud} baud, +-{o.dev} Hz; the Mini through its receiver's "
                            f"{RATE_TRIES} settings, {RATE_TRY_S} s each"))
    print(f"run it:  {os.path.join(job_work(), 'bin', 'bench_runner.py')} submit {path}")
    return 0


def job_write(o):
    import hashlib
    import subprocess
    repo = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    far = o.far == "pluto"
    try:
        run_s, session = job_far_times(o.send, o.answer) if far else job_times(o.send)
    except ValueError as e:
        sys.exit(str(e))
    name = "mini-tnc2" if far else "mini-tnc"
    try:
        commit = subprocess.run(["git", "-C", repo, "rev-parse", "--short=7", "HEAD"], capture_output=True, text=True,
                                timeout=30, check=True).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        commit = "nogit"
    out = os.path.realpath(os.path.expanduser(o.out or os.path.join(job_work(), "runs", f"{name}-{commit}")))
    if not (out + os.sep).startswith(job_work() + os.sep):
        sys.exit(f"{out}: the job's files go under {job_work()} (the runner takes modules from there)")
    os.makedirs(out, exist_ok=True)
    if o.batt:
        batt, ble = (os.path.realpath(os.path.expanduser(p)) for p in (o.batt, o.ble))
    else:
        mods = os.path.join(repo, "radios", "uv5rmini")
        batt, ble = os.path.join(out, "batt.m5u"), os.path.join(out, f"blelink-{run_s}.m5u")
        for path, src, args in ((batt, "batt.c", []), (ble, "ble.c", job_ble_args(run_s, o.pa if far else 0))):
            subprocess.run([sys.executable, os.path.join(mods, "tools", "mini_mod.py"), "build",
                            os.path.join(mods, "mod", src), *args, "-o", path], check=True)
    jid = o.id or f"{name}-{commit}"
    co = os.path.realpath(os.path.expanduser(o.checkout or repo))
    j = job_far_dict(jid, o.who, co, batt, ble, o.send, o.answer) if far else job_dict(jid, o.who, co, batt, ble, o.send)
    path = os.path.join(out, "JOB.json")
    with open(path, "w") as f:
        json.dump(j, f, indent=1)
    for name, m in (("batt   ", batt), ("blelink", ble)):
        print(f"{name}  {os.path.getsize(m)} B {hashlib.sha256(open(m, 'rb').read()).hexdigest()}")
    print(f"job {jid}: frames of {o.send} bytes in {len(job_pieces(o.send))} packets, BLE_SECONDS={run_s}, "
          f"about {(JOB_UPLOAD_S + run_s) // 60 + 2} minutes in all"
          + (f"; the Pluto answers with {o.answer} bytes, the Mini's power step {o.pa}" if far else ""))
    print(f"run it:  {os.path.join(job_work(), 'bin', 'bench_runner.py')} submit {path}")
    return 0


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sv = sub.add_parser("serve")
    sv.add_argument("--radio", choices=("ble", "pair"), default="ble")
    sv.add_argument("--addr", default=bb.OURS[0])
    sv.add_argument("--bind", default="127.0.0.1", help="the address the two ports listen on (this computer only "
                    "by default; a program on another device needs this computer's address on that network)")
    sv.add_argument("--over-s", type=float, default=6.0, help="for a module that does not say its state: a frame every S")
    sv.add_argument("--seconds", type=float, default=0.0, help="stop after S (0: until stopped)")
    sv.add_argument("--leave-after", type=float, default=0.0, help="stop S after the last program has left with "
                    "nothing waiting for the radio (0: stay)")
    sv.add_argument("--out", help="the counts as JSON, when it stops")
    sv.add_argument("--start-file", help="with --start-pattern: the ports open at once and what a program hands over "
                    "waits, but the radio is scanned for only once its module has said this line in this file")
    sv.add_argument("--start-pattern")
    sv.add_argument("--start-wait", type=float, default=600.0)
    pl = sub.add_parser("plain")
    pl.add_argument("out")
    pl.add_argument("--host", default="127.0.0.1")
    pl.add_argument("--call", default="AG7EW")
    pl.add_argument("--frame", type=int, default=FRAME_MAX, help="Ragtime's frame bytes: a KISS frame's size")
    pl.add_argument("--send", default="", help="test frames to send: their sizes in bytes, with commas (30,255)")
    pl.add_argument("--every", type=float, default=1.0, help="seconds between two frames sent")
    pl.add_argument("--first-wait", type=float, default=0.0, help="seconds before the first frame is sent")
    pl.add_argument("--expect", type=int, default=0, help="whole test frames that must be heard")
    pl.add_argument("--after-heard", type=int, default=0, help="send only once this many whole test frames "
                    "have been heard (an answering end; 0: send at once)")
    pl.add_argument("--first", type=int, default=1, help="the first test frame's number (1 to 80)")
    pl.add_argument("--seconds", type=float, default=120.0, help="the whole session at most")
    pl.add_argument("--connect-s", type=float, default=10.0, help="how long to keep trying the modem's ports")
    jb = sub.add_parser("job")
    jb.add_argument("out", nargs="?")
    jb.add_argument("--id")
    jb.add_argument("--who", default="mini")
    jb.add_argument("--send", default=JOB_SEND, help="the test frames' sizes in bytes, with commas")
    jb.add_argument("--far", choices=("k6", "pluto"), default="k6", help="k6: one way, a K6 listening (its log is "
                    "the proof); pluto: both ways, the Pluto as the far end's modem with a stand-in of its own")
    jb.add_argument("--answer", default=JOB_SEND, help="--far pluto: the sizes of the frames that come back")
    jb.add_argument("--pa", type=int, default=JOB_FAR_PA, help="--far pluto: the Mini's power step for its overs "
                    "(the Pluto on its stub does not see step 0)")
    jb.add_argument("--checkout", help="the job's checkout (default: this one)")
    jb.add_argument("--batt", help="a built battery module, with --ble: nothing is built")
    jb.add_argument("--ble", help="a built Bluetooth link module (BLE_SECONDS as this tool would build it)")
    rt = sub.add_parser("rate")
    rt.add_argument("kind", choices=("tx", "rx", "gears"),
                    help="tx: the Mini sends its deviation sweep, the Pluto measures; "
                    "rx: the Pluto sends, the Mini goes through its receiver's settings; "
                    "gears: the Mini changes its rate from over to over, the Pluto follows and answers")
    rt.add_argument("out", nargs="?")
    rt.add_argument("--baud", type=int, help="tx and rx: the rate")
    rt.add_argument("--reg72", type=lambda x: int(x, 0), help="REG_72 itself, when it is not the rate x 10.32444")
    rt.add_argument("--dev", type=int, default=3000, help="rx: the Pluto's deviation, Hz")
    rt.add_argument("--late", type=int, default=0, help="rx: the Mini says its lines and draws its screen this "
                    "many ms behind an over, not between its packets (linkrx.c -D LINK_LATE)")
    rt.add_argument("--id")
    rt.add_argument("--who", default="mini")
    rt.add_argument("--checkout", help="the job's checkout (default: this one)")
    rt.add_argument("--batt", help="a built battery module, with --mod: nothing is built")
    rt.add_argument("--mod", help="a built link module (linkrx.c as this tool would build it)")
    for p in (sv, pl):
        p.add_argument("--kiss-port", type=int, default=KISS_PORT)
        p.add_argument("--cmd-port", type=int, default=CMD_PORT)
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "serve":
        if o.addr.upper() not in bb.OURS:
            ap.error(f"--addr: one of our own radios ({', '.join(bb.OURS)})")
        o.addr = o.addr.upper()
        if bool(o.start_file) != bool(o.start_pattern):
            ap.error("--start-file and --start-pattern go together")
        if not 0 <= o.seconds <= SECONDS_MAX or not 4.0 <= o.over_s <= 60.0 or o.leave_after < 0:
            ap.error(f"--seconds up to {SECONDS_MAX:g}, --over-s 4 to 60, --leave-after not negative")
    if o.cmd == "rate":
        if (o.kind == "gears") != (o.baud is None) or (o.kind == "gears" and (o.reg72 is not None or o.late)):
            ap.error("--baud with tx and rx; gears takes neither it nor --reg72 or --late")
        if o.kind == "gears":
            o.baud = 2400
        if not RATE_BAUDS[0] <= o.baud <= RATE_BAUDS[1] or not 500 <= o.dev <= 6000 \
                or (o.reg72 is not None and not 0 < o.reg72 <= 0xFFFF) or bool(o.batt) != bool(o.mod) \
                or not (o.late == 0 or (o.kind == "rx" and 50 <= o.late <= 2000)):
            ap.error(f"--baud {RATE_BAUDS[0]}..{RATE_BAUDS[1]} (the chip's rate register ends there), --dev 500..6000, "
                     "--reg72 a 16-bit word; --late 50..2000 with rx; --batt and --mod go together")
    if o.cmd == "job":
        if not re.fullmatch(r"\d+(,\d+)*", o.send) or bool(o.batt) != bool(o.ble):
            ap.error("--send: sizes in bytes with commas (30,255); --batt and --ble go together")
        o.send = [int(x) for x in o.send.split(",")]
        if not re.fullmatch(r"\d+(,\d+)*", o.answer) or not 1 <= o.pa <= 180:
            ap.error("--answer: sizes in bytes with commas; --pa 1 to 180 (the image's most)")
        o.answer = [int(x) for x in o.answer.split(",")]
        if any(len(v) > 4 or any(not 20 <= n <= 255 for n in v) for v in (o.send, o.answer)):
            ap.error("--send, --answer: up to 4 frames of 20 to 255 bytes")
    if o.cmd == "plain":
        if not PLAIN_MIN <= o.frame <= 1024 or not re.fullmatch(r"[A-Z0-9]{3,8}", o.call):
            ap.error(f"--frame {PLAIN_MIN}..1024, --call a call sign")
        if not re.fullmatch(r"(\d+(,\d+)*)?", o.send):
            ap.error("--send: sizes in bytes with commas (30,255)")
        o.send = [int(x) for x in o.send.split(",") if x]
        if any(not 20 <= s <= 255 or -(-s // (o.frame - 2)) > PLAIN_PARTS for s in o.send) or len(o.send) > 20:
            ap.error(f"--send: up to 20 sizes of 20 to 255 bytes, each {PLAIN_PARTS} pieces at most at this --frame")
        if not 0 < o.seconds <= SECONDS_MAX or o.every < 0 or o.first_wait < 0 or o.expect < 0:
            ap.error(f"--seconds up to {SECONDS_MAX:g}; --every, --first-wait and --expect not negative")
        if not 0 <= o.after_heard <= 20 or not 1 <= o.first <= 80:
            ap.error("--after-heard 0 to 20, --first 1 to 80")
    return o


def log(msg):
    print(bb.utc(), bb.mask(msg), flush=True)


def run_cancellable(coro):
    """the coroutine's result, or None when SIGTERM or ctrl-C stopped it (it ends through its finally)"""
    async def run():
        task = asyncio.ensure_future(coro)
        loop = asyncio.get_running_loop()
        for s in (signal.SIGTERM, signal.SIGINT):
            with contextlib.suppress(NotImplementedError, RuntimeError):
                loop.add_signal_handler(s, task.cancel)
        return await task

    try:
        return asyncio.run(run())
    except asyncio.CancelledError:
        return None


def main(argv=None):
    o = options(argv)
    if o.cmd == "selftest":
        return selftest()
    if o.cmd == "job":
        return job_write(o)
    if o.cmd == "rate":
        return rate_write(o)
    if o.cmd == "plain":
        res = run_cancellable(plain_run(o, log))
        if res is None:
            log("stopped")
            return 2
        json.dump(res, open(o.out, "w"), indent=1)
        log(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
        return 0 if res["pass"] else 1
    out = {"radio": o.radio, "modems": []}
    try:
        stopped = run_cancellable(serve_run(o, log, result=out)) is None
    except OSError as e:                # a port already has a listener: most likely Ragtime's own modem
        log(f"FAIL: the ports could not be opened ({e.strerror or e}): another modem may be on them; "
            "give --kiss-port and --cmd-port")
        return 1
    if o.out:
        json.dump(out, open(o.out, "w"), indent=1)
    for m in out["modems"]:
        log(f"{m['name']}: {m['to_radio']} frame(s) to the radio, {m['from_radio']} from it, {m['too_long']} too long, "
            f"{m['left_waiting']} left waiting")
    log("stopped: disconnected and forgotten" if stopped and o.radio == "ble" else "ended")
    return 0


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    said = []

    async def session(mini_a, mini_b, a_sends=(), b_sends=(), seconds=6.0, size=FRAME_MAX, over_s=6.0, late=0.0):
        """two modems on stand-in radios that hear each other, a stand-in for Ragtime on each"""
        mini_a.peer, mini_b.peer = mini_b, mini_a
        radios = [BleRadio(m, said.append, over_s=over_s, scan=0.1, ask_s=0.15) for m in (mini_a, mini_b)]
        hosts = [Host(r, said.append, 0, 0, name=n) for r, n in zip(radios, ("modem A", "modem B"))]
        for h in hosts:
            await h.start()
        tasks = [asyncio.ensure_future(r.run(h)) for r, h in zip(radios, hosts)]
        plains = [Plain("127.0.0.1", h.kiss_port, h.cmd_port, call, size) for h, call in zip(hosts, ("AG7EW", "N0CALL"))]
        opened = [await p.open() for p in plains]
        await asyncio.sleep(late)
        for p, sends in zip(plains, (a_sends, b_sends)):
            for i, s in enumerate(sends, 1):
                await p.send(test_frame(p.call, i, s))
        want = (len(b_sends), len(a_sends))
        t_end = time.monotonic() + seconds
        while time.monotonic() < t_end:
            idle = all(not r.ptt and not r.q for r in radios) and all(not m.list and not m.keyed for m in (mini_a, mini_b))
            if all(len(p.frames) >= w for p, w in zip(plains, want)) and idle:
                break
            await asyncio.sleep(0.02)
        await asyncio.sleep(0.05)
        for t in tasks:
            t.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        for m in (mini_a, mini_b):
            if m.task:
                m.task.cancel()
        for p in plains:
            await p.close()
        for h in hosts:
            await h.stop()
        return plains, hosts, radios, opened

    check("KISS: a frame with a command byte, its escapes",
          frame(6, b"M") == bytes.fromhex("c0064dc0") and frame(0, b"A\xc0") == bytes.fromhex("c00041dbdcc0"))
    f = test_frame("AG7EW", 3, 255)
    check("a test frame: Ragtime's first byte, its size, its own check; one flipped bit is seen",
          f[0] == 0xA0 and len(f) == 255 and good_frame(f) and says(f) == "AG7EW 03"
          and not good_frame(f[:100] + bytes([f[100] ^ 4]) + f[101:]))
    p = Plain("", 0, 0, size=40)
    pieces = p.cut(f)
    check("Ragtime's cut: 255 bytes at 40 a frame are 7 pieces of 38, the last shorter, numbered index and count",
          [len(x) for x in pieces] == [40] * 6 + [29] and [x[1] for x in pieces] == [i << 4 | 7 for i in range(7)]
          and len({x[0] for x in pieces}) == 1 and b"".join(x[2:] for x in pieces) == f)
    for x in reversed(pieces):
        p._piece(x)
    check("pieces heard in any order make the frame; a piece heard twice starts it again",
          [fr for _, fr in p.frames] == [f] and not p.parts)
    try:
        Plain("", 0, 0, size=24).cut(bytes(255) + b"x" * 100)
        over = False
    except ValueError:
        over = True
    check("more than 15 pieces: refused", over)

    a, b = StandInMini(), StandInMini()
    plains, hosts, radios, opened = asyncio.run(session(a, b, a_sends=(30, 255), b_sends=()))
    got = [fr for _, fr in plains[1].frames]
    check("Ragtime's opening lines: OK to MYCALL, CHAT, LISTEN, BW2300 and MODES, WRONG to DATA2G and BCAST",
          opened[0] == [("MYCALL", "OK"), ("CHAT", "OK"), ("LISTEN", "OK"), ("BW2300", "OK"), ("DATA2G", "WRONG"),
                        ("BCAST", "WRONG"), ("MODES", "OK")] and hosts[0].call == "AG7EW" and hosts[1].call == "N0CALL")
    check("a frame of 30 bytes and one of 255, written at once: both whole at the far end, 8 packets in two overs",
          got == [test_frame("AG7EW", 1, 30), test_frame("AG7EW", 2, 255)] and a.over_pkts == [5, 3]
          and hosts[0].stats["to_radio"] == 8 and hosts[1].stats["from_radio"] == 8)
    check("the modem says PTT ON once and PTT OFF once, when all of it is out, and nothing at the far end",
          [r for _, r in plains[0].reports] == ["PTT ON", "PTT OFF"] and not plains[1].reports)
    check("writes to the radio are 20 bytes at most, and it was forgotten at the end",
          max(a.sizes) <= CHUNK and a.forgot >= 2 and radios[0].stats["says_its_state"] is True)

    a, b = StandInMini(), StandInMini()
    plains, hosts, radios, _ = asyncio.run(session(a, b, a_sends=(255, 255, 255, 255), b_sends=(40,), seconds=10.0))
    check("28 pieces at once: the radio's list of 16 is never overfilled, nothing is lost, all four frames whole",
          a.peak <= LIST and a.lost == 0 and [len(fr) for _, fr in plains[1].frames] == [255] * 4
          and all(good_frame(fr) for _, fr in plains[1].frames) and sum(a.over_pkts) == 28)
    check("and the other way in the same session: one frame back, each side one PTT ON and one PTT OFF",
          [fr for _, fr in plains[0].frames] == [test_frame("N0CALL", 1, 40)]
          and [[r for _, r in p.reports] for p in plains] == [["PTT ON", "PTT OFF"]] * 2)

    a, b = StandInMini(old=True, fixed_s=0.03), StandInMini()
    plains, hosts, radios, _ = asyncio.run(session(a, b, a_sends=(100,), over_s=0.2, seconds=5.0))
    check("a module that never says its state: a frame every over, none lost, PTT OFF an over behind the last",
          radios[0].stats["says_its_state"] is False and a.lost == 0 and a.peak <= 1
          and [fr for _, fr in plains[1].frames] == [test_frame("AG7EW", 1, 100)]
          and [r for _, r in plains[0].reports] == ["PTT ON", "PTT OFF"])

    a, b = StandInMini(drop_after=4), StandInMini()
    plains, hosts, radios, _ = asyncio.run(session(a, b, a_sends=(38, 38, 38), seconds=1.5))
    check("the Bluetooth link lost in the middle: taken up again, what still waited goes out, PTT OFF said",
          radios[0].stats["links"] == 2 and radios[0].stats["drops"] == 1 and len(plains[1].frames) >= 2
          and [r for _, r in plains[0].reports][-1:] == ["PTT OFF"] and not radios[0].q)

    a, b = StandInMini(fail_over=0), StandInMini()
    plains, hosts, radios, _ = asyncio.run(session(a, b, a_sends=(38, 38), seconds=1.5))
    check("an over the channel never let begin: counted, its frame lost, the next frame still goes out",
          radios[0].stats["overs_failed"] == 1 and len(plains[1].frames) == 1 and not radios[0].ptt)

    async def too_long():
        r = BleRadio(StandInMini(), said.append, scan=0.1, ask_s=0.15)
        h = Host(r, said.append, 0, 0)
        await h.start()
        pl = Plain("127.0.0.1", h.kiss_port, h.cmd_port, size=126)
        await pl.open()
        await pl.send(test_frame("AG7EW", 1, 200))
        pl.cw.write(b"CONNECT AG7EW N0CALL\rTXPOWER 5\r")
        await asyncio.sleep(0.1)
        await pl.close()
        await h.stop()
        return h.stats, len(r.q)

    stats, waiting = asyncio.run(too_long())
    check("Ragtime left at its usual 126 bytes a frame: every piece dropped and counted, with the setting to change",
          stats["too_long"] == 2 and stats["to_radio"] == 0 and waiting == 0
          and any("frame bytes 40" in s for s in said))
    check("CONNECT and TXPOWER: WRONG", stats["wrong"] == 4)
    check("no frame's contents in any line", not any("AG7EW 0" in s or "N0CALL 0" in s for s in said))

    async def pair():
        o = options(["serve", "--radio", "pair", "--kiss-port", "0", "--cmd-port", "0", "--seconds", "30",
                     "--leave-after", "0.3"])
        box = {}
        task = asyncio.ensure_future(serve_run(o, said.append, ready=lambda hosts, radios: box.update(h=hosts, r=radios)))
        while "h" not in box:
            await asyncio.sleep(0.01)
        for r in box["r"]:
            r.fixed_s, r.pkt_s = 2.76, 0.01
            r.sleep = lambda s: asyncio.sleep(s / 50)
        pls = [Plain("127.0.0.1", h.kiss_port, h.cmd_port, c) for h, c in zip(box["h"], ("AG7EW", "N0CALL"))]
        for pl in pls:
            await pl.open()
        await pls[0].send(test_frame("AG7EW", 1, 255))
        await pls[1].send(test_frame("N0CALL", 1, 60))
        for _ in range(300):
            if pls[0].frames and pls[1].frames and all(len(pl.reports) == 2 for pl in pls):
                break
            await asyncio.sleep(0.02)
        early = task.done()
        for pl in pls:
            await pl.close()
        res = await asyncio.wait_for(task, 5)      # --leave-after: it ends by itself once both have left
        return pls, res, early

    pls, res, early = asyncio.run(pair())
    check("--radio pair: two modems with no radio, a frame each way, one direction at a time",
          [fr for _, fr in pls[1].frames] == [test_frame("AG7EW", 1, 255)]
          and [fr for _, fr in pls[0].frames] == [test_frame("N0CALL", 1, 60)]
          and all([r for _, r in pl.reports] == ["PTT ON", "PTT OFF"] for pl in pls))
    check("--leave-after: it stays while a program is there, stops when the last has left, and says its counts",
          not early and [m["to_radio"] for m in res["modems"]] == [7, 2] and [m["from_radio"] for m in res["modems"]] == [2, 7]
          and res["modems"][0]["call"] == "AG7EW")
    for bad_args in (["serve", "--addr", "AA:BB:CC:DD:EE:FF"], ["plain", "o.json", "--frame", "20"],
                     ["plain", "o.json", "--send", "300"], ["plain", "o.json", "--send", "30 255"],
                     ["plain", "o.json", "--frame", "24", "--send", "30,400"]):
        try:
            with contextlib.redirect_stderr(open(os.devnull, "w")):
                options(bad_args)
            check(f"refused: {bad_args}", False)
        except SystemExit:
            pass
    check("options: only our radios, Ragtime's smallest frame, a test frame's sizes", True)
    print("PASS" if not bad else f"FAIL ({len(bad)})")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
