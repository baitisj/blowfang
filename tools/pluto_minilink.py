#!/usr/bin/env python3
"""The Pluto as a radio of the K6 and UV-5R Mini's data link (c/k6/mod/minilink.h: 64-byte
packets, plain FSK at 2400 baud, 440.850), and as the KISS modem on TCP that Ragtime wants
(tools/bench_tnc.py's, with the Pluto where that tool has the Mini's Bluetooth module): the far
end of a Ragtime link through a Mini, with nobody's hands.

    python3 tools/pluto_bench.py tnc --kiss-port 8130 --cmd-port 8330 [--hz 440850000]
        [--gain -30] [--rx-gain 20] [--dev 3000] [--minutes 10] [--leave-after S] [--out F.json]

What a program writes to the KISS port (data frames of up to 40 bytes, as Ragtime cuts its own
at "frame bytes 40") goes out as link packets, up to five an over, each twice, behind 64 bytes
of preamble as the radios send them; pluto_bench.py's send keys it, so AG7EW in MCW comes
before and after every over, with the bench's PTT lock and owner check. What the Pluto hears
on the channel between its own overs is cut into bursts (tools/pluto_parrot.py's ear), each
burst's packets are read with the bench's own FSK demodulator (modem/fsk.py), and their data
goes to the program as KISS frames, once each. One direction at a time: the receiver stops
while an over goes out, and an over waits until the channel has been quiet for half a second.

The receive end needs the far radio's amplifier on: on its stub the Pluto does not see a Mini
at power step 0 (docs/uv5rmini-characteristics.md: from bias 88 up it does).

Standard bench rules: 70 cm only, gain <= -30 dB, ident on every send. SPDX-License-Identifier: MIT
"""
import asyncio
import collections
import os
import queue
import sys
import time

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, ROOT)

ML_MAGIC, ML_DATA, ML_ECHO, ML_MAX, ML_LEN = 0xAB, 1, 2, 40, 64      # c/k6/mod/minilink.h
ML_CALL = b"AG7EW"
ML_PRE_AIR = 64              # 0x55 bytes on the air before a packet's sync (the radios: 20 of the chip's, 44 in the FIFO)
ML_SYNC = bytes([0x07, 0x6B, 0x3E, 0x36])                           # ml_air
LEAD_S, TAIL_S = 0.15, 0.30  # 0x55 before the first packet and behind the last, as the bench's other FSK sends
BAUD = 2400
FS = 240_000                 # a burst's rate (pluto_bench IQ_FS_SAVE)
FS_TRACK = 48_000
OVER_PKTS = 5                # packets an over carries, as the Mini's (mod/link.h LINK_MANY_PKTS)
COPIES = 2
CLEAR_S = 0.5                # the channel quiet this long before an over
QUEUE_MAX = 240
AGAIN_S = 15.0               # the same packet number again within this: a copy, not a new packet


def _pn9():
    s, out = 0x1FF, bytearray()
    for _ in range(ML_LEN):
        out.append(s & 0xFF)
        for _ in range(8):
            s = (s >> 1) | (((s ^ (s >> 5)) & 1) << 8)
    return bytes(out)


PN9 = _pn9()


def crc16(data):
    c = 0xFFFF
    for b in bytes(data):
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021 if c & 0x8000 else c << 1) & 0xFFFF
    return c


def packet(kind, seq, data):
    """the 64 bytes for the air (ml_frame): magic, type, sequence, n, data, the call, a CRC, whitened"""
    data = bytes(data)[:ML_MAX]
    p = bytearray(ML_LEN)
    p[0], p[1], p[2], p[3] = ML_MAGIC, kind, seq & 0xFF, len(data)
    p[4:4 + len(data)] = data
    p[46:51] = ML_CALL
    p[62:64] = crc16(p[:62]).to_bytes(2, "big")
    return bytes(a ^ b for a, b in zip(p, PN9))


def open_packet(air):
    """64 bytes as a receiver has them -> (way, type, sequence, data), or None when it is not one of
    the link's. way as ml_open: 1 in air order, 2 each word's bytes swapped, 3 and 4 the same inverted"""
    air = bytes(air)
    if len(air) != ML_LEN:
        return None
    for way in range(4):
        p = bytes((air[i ^ 1 if way & 1 else i] ^ (0xFF if way & 2 else 0)) ^ PN9[i] for i in range(ML_LEN))
        if p[0] == ML_MAGIC and p[3] <= ML_MAX and crc16(p[:62]) == int.from_bytes(p[62:], "big"):
            return way + 1, p[1], p[2], p[4:4 + p[3]]
    return None


def over_bytes(frames, seq, copies=COPIES):
    """an over's bytes on the air: 0x55 for LEAD_S, each packet copies times behind its preamble
    and the sync, 0x55 for TAIL_S"""
    pre = b"\x55" * ML_PRE_AIR + ML_SYNC
    lead, tail = (b"\x55" * -(-int(t * BAUD) // 8) for t in (LEAD_S, TAIL_S))
    return lead + b"".join(pre + packet(ML_DATA, seq + i, f) for i, f in enumerate(frames) for _ in range(copies)) + tail


def over_track(frames, seq, dev=3000.0, copies=COPIES):
    """an over's data as the transmitter's instantaneous frequency (Hz at FS_TRACK): for each
    frame a data packet, copies times, each behind 64 bytes of 0x55 and the sync; seq is the
    first packet's number"""
    from modem import fsk
    x = fsk.modulate(np.unpackbits(np.frombuffer(over_bytes(frames, seq, copies), np.uint8)), "D", BAUD, fs=FS_TRACK,
                     level=1.0)
    return np.clip(x, -1.0, 1.0) * dev


def decode_burst(iq, fs=FS):
    """a burst's IQ -> (the link's packets in it, each once: dicts with kind, seq, data, way;
    a line for the log)"""
    from modem import c6phy, fsk
    off, _on, disc = c6phy.capture_disc(np.asarray(iq, np.complex64), fs, bw_hz=12000.0)
    if disc is None:
        return [], "no signal"
    d = fsk.Demodulator("D", BAUD, fsk.FS, payload=ML_LEN)
    out, bad, again, last = [], 0, 0, None
    for _j, raw, _inv, _amp in d.demodulate(np.asarray(disc, float)):
        got = open_packet(raw)
        if got is None:
            bad += 1
            continue
        way, kind, seq, data = got
        if (kind, seq) == last:         # an over carries each packet twice
            again += 1
            continue
        last = (kind, seq)
        out.append({"kind": kind, "seq": seq, "data": data, "way": way})
    # the deviation where the signal is up: the power over 5 ms, against half of its level in the burst
    q = fs // FS_TRACK
    pw = np.abs(np.asarray(iq[:len(iq) // q * q])).reshape(-1, q).mean(axis=1) ** 2
    pw = np.convolve(pw, np.ones(240) / 240.0, mode="same")[:len(disc)]
    dv = np.abs(np.asarray(disc, float)[:len(pw)][pw > 0.5 * np.percentile(pw, 90)])
    p99 = float(np.percentile(dv, 99)) if len(dv) else 0.0
    return out, (f"burst {len(iq) / fs:.1f} s, carrier {off:+.0f} Hz, deviation p99 {p99:.0f} Hz: {len(out)} packet(s), "
                 f"{again} heard again, {bad} with a bad check")


def track_iq(track, fs=FS, offset_hz=0.0, level=0.3, noise=0.003, pad_s=1.3, seed=1):
    """for tests and rehearsals: a transmitter's frequency track (Hz at FS_TRACK) as a receiver's
    burst, IQ at fs, with noise alone before and after it"""
    rng = np.random.default_rng(seed)
    f = np.repeat(np.asarray(track, float), fs // FS_TRACK) + offset_hz
    sig = level * np.exp(2j * np.pi * np.cumsum(f) / fs)
    pad = np.zeros(int(pad_s * fs), complex)
    x = np.concatenate([pad, sig, pad])
    x = x + noise * (rng.standard_normal(len(x)) + 1j * rng.standard_normal(len(x)))
    return x.astype(np.complex64)


class PlutoRadio:
    """tools/bench_tnc.py's radio behind a Host, with the Pluto in the Mini's place. rig: what
    listens and sends (Rig below, or a test's stand-in): listen(floor) -> an ear with poll(),
    busy(), alive(), floor() and stop(); send(track, what), which returns when the over is out."""
    frame_max = ML_MAX
    cb = None                           # (as a stand-in radio's peer: nothing is notified here)

    def __init__(self, rig, log, dev=3000.0, sleep=asyncio.sleep, now=time.monotonic):
        self.rig, self.log, self.dev, self.sleep, self.now = rig, log, dev, sleep, now
        self.q, self.host, self.ptt, self.keyed, self.seq = collections.deque(), None, False, False, 0
        self.last = (None, None, 0.0)
        self.stats = {"overs": 0, "packets_sent": 0, "bursts": 0, "packets_heard": 0, "echoes": 0, "errors": []}

    def send(self, body):
        if len(self.q) >= QUEUE_MAX:
            return False
        self.q.append(bytes(body))
        return True

    async def _over(self, ear):
        frames = [self.q.popleft() for _ in range(min(OVER_PKTS, len(self.q)))]
        if not self.ptt:
            self.ptt = True
            self.host.ptt(True)
        floor = ear.floor()
        await asyncio.to_thread(ear.stop)                   # no receive while the over goes out
        self.keyed = True
        try:
            track = over_track(frames, self.seq + 1, self.dev)
            self.seq = (self.seq + len(frames)) & 0xFF
            await asyncio.to_thread(self.rig.send, track, f"link over, {len(frames)} packet(s)")
            self.stats["overs"] += 1
            self.stats["packets_sent"] += len(frames)
            self.log(f"pluto: an over of {len(frames)} packet(s), {len(self.q)} waiting")
        finally:
            self.keyed = False
        if not self.q:
            self.ptt = False
            self.host.ptt(False)
        return await asyncio.to_thread(self.rig.listen, floor)

    async def run(self, host):
        self.host = host
        ear = await asyncio.to_thread(self.rig.listen, None)
        quiet = self.now()
        try:
            while True:
                burst = ear.poll()
                if burst is not None:
                    self.stats["bursts"] += 1
                    pkts, line = await asyncio.to_thread(decode_burst, burst, self.rig.fs)
                    self.log("pluto: heard " + line)
                    for p in pkts:
                        # a packet's second copy in a burst of its own (the carrier fell between
                        # the two): still the one packet
                        again = (p["kind"], p["seq"]) == self.last[:2] and self.now() - self.last[2] < AGAIN_S
                        self.last = (p["kind"], p["seq"], self.now())
                        if again:
                            continue
                        if p["kind"] == ML_DATA:
                            self.stats["packets_heard"] += 1
                            host.heard(p["data"])
                        else:           # a K6's echo of somebody's data: nobody's frame
                            self.stats["echoes"] += 1
                    quiet = self.now()
                    continue
                if ear.busy():
                    quiet = self.now()
                elif self.q and self.now() - quiet >= CLEAR_S:
                    ear = await self._over(ear)
                    quiet = self.now()
                    continue
                if not ear.alive():
                    self.stats["errors"].append(str(ear.error() or "the receive stopped"))
                    self.log(f"pluto: the receive stopped ({ear.error()}): starting it again")
                    ear.stop()
                    await self.sleep(2.0)
                    ear = await asyncio.to_thread(self.rig.listen, None)
                await self.sleep(0.05)
        finally:
            ear.stop()
            if self.ptt and self.host:
                self.host.ptt(False)


class Rig:
    """the Pluto itself: pluto_parrot's ear on the channel, pluto_bench's send"""
    fs = FS

    def __init__(self, a, t_end):
        import pluto_bench as pb
        self.pb, self.a, self.t_end = pb, a, t_end
        pb.check_tx(a.hz, a.offset_hz, a.gain)

    def listen(self, floor):
        import pluto_parrot as pp
        rig = self

        class Ear:
            def __init__(self):
                self.rx = pp.Listener(rig.a, rig.a.rate, rig.a.rate // pp.FS, rig.t_end, floor=floor)

            def poll(self):
                try:
                    return self.rx.bursts.get_nowait()[0]
                except queue.Empty:
                    return None

            def busy(self):
                return self.rx.det.burst is not None

            def floor(self):
                return self.rx.det.floor

            def alive(self):
                return self.rx.alive()

            def error(self):
                return self.rx.err

            def stop(self):
                self.rx.stop()

        return Ear()

    def send(self, track, what):
        self.pb.send(track, self.a.hz, self.a.offset_hz, self.a.gain, self.a.rate, self.a.uri, not self.a.rf_off, what)


def run(a):
    """pluto_bench.py tnc: the modem until its minutes are up, --leave-after says so, or it is stopped"""
    import json
    import types
    import bench_tnc as bt

    def log(msg):
        print(bt.bb.utc(), msg, flush=True)

    o = types.SimpleNamespace(radio="pluto", kiss_port=a.kiss_port, cmd_port=a.cmd_port, bind="127.0.0.1",
                              seconds=a.minutes * 60.0, leave_after=a.leave_after)
    rig = Rig(a, time.time() + o.seconds + 30)
    radio = PlutoRadio(rig, log, dev=a.dev)
    out = {"radio": "pluto", "modems": []}
    print(f"link modem on {a.hz} Hz for {a.minutes:g} min: TX gain {a.gain:g} dB, +-{a.dev:g} Hz, RX gain {a.rx_gain} dB",
          flush=True)
    try:
        stopped = bt.run_cancellable(bt.serve_run(o, log, radios=[radio], result=out)) is None
    except OSError as e:
        raise SystemExit(f"the ports could not be opened ({e.strerror or e}): another modem may be on them")
    if a.out:
        with open(a.out, "w") as f:
            json.dump(out, f, indent=1)
    for m in out["modems"]:
        log(f"{m['to_radio']} frame(s) to the Pluto, {m['from_radio']} from it, {m['radio']['overs']} over(s), "
            f"{m['left_waiting']} left waiting")
    log("stopped" if stopped else "ended")
