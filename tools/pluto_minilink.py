#!/usr/bin/env python3
"""The Pluto as a radio of the K6 and UV-5R Mini's data link (c/k6/mod/minilink.h: 64-byte
packets, plain FSK at 2400 baud, 440.850), and as the KISS modem on TCP that Ragtime wants
(tools/bench_tnc.py's, with the Pluto where that tool has the Mini's Bluetooth module): the far
end of a Ragtime link through a Mini, with nobody's hands.

    python3 tools/pluto_bench.py tnc --kiss-port 8130 --cmd-port 8330 [--hz 440850000]
        [--gain -30] [--rx-gain 20] [--dev 3000] [--baud 2400|auto] [--gears 1200,2400,4800,6347]
        [--echo] [--minutes 10] [--leave-after S]
        [--beacon OVERS [--beacon-after S]] [--out F.json]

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

--baud runs the modem at another rate than the link's 2400, both ways, for the bench's rate
trials (a radio module built with the same rate: radios/uv5rmini/mod/link.h -D LINK_BAUD). Each
burst's line then also says what the Pluto measured of it: the rate it found in the data, the
width that holds 99 % of its power, and for a packet whose check failed how many of the bits
every link packet has in common were wrong. At every rate a burst's line gives the data's own
deviation where packets were found (the burst's p99 takes in a radio's Morse ident), and --out
keeps what was measured of each burst. --baud auto tries every burst at each of --gears and
sends at the rate packets were last heard at (2400 until then): the far end of a radio that
changes its rate between overs. --echo answers every burst that brought new data with one
packet of the modem's own ("AG7EW ECHO qq", the first packet's number), at the rate it sends
at: with --baud auto a radio's proof that each of its rates works both ways. --beacon N sends N full
overs of the modem's own making ("AG7EW RATE nnn" in each packet), one behind the other from
--beacon-after seconds on, with no program on its ports: a signal for a receiver under test.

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
ML_WIDE, ML_WIDE_MAX = 3, 58    # a packet with its data in bytes 4..61 and no call sign (the Mini's fast link)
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
BAUDS = (1200, 9600)         # --baud's range (the BK chips' own modem ends at 6347: REG_72 has 16 bits)
GEARS = (1200, 2400, 4800, 6347)    # --baud auto: the rates a burst is tried at (--gears)
BURST_LOG_MAX = 400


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
    """the 64 bytes for the air (ml_frame): magic, type, sequence, n, data, the call (not in a
    ML_WIDE packet), a CRC, whitened"""
    data = bytes(data)[:ML_WIDE_MAX if kind == ML_WIDE else ML_MAX]
    p = bytearray(ML_LEN)
    p[0], p[1], p[2], p[3] = ML_MAGIC, kind, seq & 0xFF, len(data)
    p[4:4 + len(data)] = data
    if kind != ML_WIDE:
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
        if (p[0] == ML_MAGIC and p[3] <= (ML_WIDE_MAX if p[1] == ML_WIDE else ML_MAX)
                and crc16(p[:62]) == int.from_bytes(p[62:], "big")):
            return way + 1, p[1], p[2], p[4:4 + p[3]]
    return None


def over_bytes(frames, seq, copies=COPIES, baud=BAUD, pre_next=None):
    """an over's bytes on the air: 0x55 for LEAD_S, each packet copies times behind its preamble
    and the sync, 0x55 for TAIL_S. pre_next: the preamble of every copy after the over's first is
    the chip's own 20 bytes and pre_next more (the Mini's mod/link.h LINK_PRE_NEXT); None: all
    get ML_PRE_AIR"""
    sent = [packet(ML_WIDE if len(f) > ML_MAX else ML_DATA, seq + i, f) for i, f in enumerate(frames) for _ in range(copies)]
    nxt = ML_PRE_AIR if pre_next is None else 20 + pre_next
    lead, tail = (b"\x55" * -(-int(t * baud) // 8) for t in (LEAD_S, TAIL_S))
    return lead + b"".join(b"\x55" * (ML_PRE_AIR if j == 0 else nxt) + ML_SYNC + p for j, p in enumerate(sent)) + tail


def over_track(frames, seq, dev=3000.0, copies=COPIES, baud=BAUD, pre_next=None, gap_ms=0.0):
    """an over's data as the transmitter's instantaneous frequency (Hz at FS_TRACK): for each
    frame a data packet, copies times, each behind 64 bytes of 0x55 and the sync; seq is the
    first packet's number. gap_ms: the bare carrier (no deviation) between one copy and the next's
    preamble, as a radio's modem leaves it while it loads the next (the Mini's ~150 ms)"""
    from modem import fsk

    def mod(b):
        return np.clip(fsk.modulate(np.unpackbits(np.frombuffer(b, np.uint8)), "D", baud, fs=FS_TRACK, level=1.0),
                       -1.0, 1.0) * dev
    if gap_ms <= 0:
        return mod(over_bytes(frames, seq, copies, baud, pre_next))
    sent = [packet(ML_WIDE if len(f) > ML_MAX else ML_DATA, seq + i, f) for i, f in enumerate(frames) for _ in range(copies)]
    nxt = ML_PRE_AIR if pre_next is None else 20 + pre_next
    lead, tail = (b"\x55" * -(-int(t * baud) // 8) for t in (LEAD_S, TAIL_S))
    gap = np.zeros(int(FS_TRACK * gap_ms / 1000.0))
    parts = []
    for j, p in enumerate(sent):
        if j:
            parts.append(gap)
        parts.append(mod((lead if j == 0 else b"") + b"\x55" * (ML_PRE_AIR if j == 0 else nxt) + ML_SYNC + p
                         + (tail if j == len(sent) - 1 else b"\x55\x55")))   # (the modulator's filter: a packet's last bits whole)
    return np.concatenate(parts)


KNOWN = (0,) + tuple(range(44, 62))     # a packet's bytes that every link packet has alike: the magic, two
#                                         zeros, the call, eleven zeros (ml_frame)


def known_errors(air):
    """for a packet whose check failed: how many of the len(KNOWN) * 8 bits that every link packet
    has alike are wrong, in the best of open_packet's four ways. Noise gives about 4 in 10 of them"""
    air = bytes(air)
    want = bytes(ML_LEN - 2)
    want = bytes([ML_MAGIC]) + want[1:46] + ML_CALL + want[51:]
    best = None
    for way in range(4):
        p = bytes((air[i ^ 1 if way & 1 else i] ^ (0xFF if way & 2 else 0)) ^ PN9[i] for i in KNOWN)
        n = sum(bin(a ^ want[i]).count("1") for a, i in zip(p, KNOWN))
        best = n if best is None else min(best, n)
    return best


def symbol_rate(disc, fs=FS_TRACK, lo=1700.0, hi=12000.0):
    """the rate of a stretch of data on a discriminator (Hz at fs): its zero crossings as a train of
    pulses have their spectrum's line at the symbol rate. None for a stretch too short to say"""
    x = np.asarray(disc, float)
    if len(x) < fs // 50:
        return None
    e = np.abs(np.diff(np.sign(x - np.median(x))))
    e = (e - e.mean()) * np.hanning(len(e))
    n = 1 << int(np.ceil(np.log2(len(e))) + 2)
    spec = np.abs(np.fft.rfft(e, n))
    f = np.fft.rfftfreq(n, 1.0 / fs)
    m = (f >= lo) & (f <= hi)
    # a train of short pulses has its harmonics as strong as its own line: the lowest of the
    # lines that come near the strongest, at its top
    fm, sm = f[m], spec[m]
    k = int(np.flatnonzero(sm >= 0.6 * sm.max())[0])
    while k + 1 < len(sm) and sm[k + 1] > sm[k]:
        k += 1
    return float(fm[k])


def width99(iq, fs=FS, span_hz=40000.0, on=True):
    """the width (Hz) about the signal that holds 99 % of a burst's power: its spectrum where it is
    up (on: the IQ is a whole burst with noise alone around it), the noise's level (the spectrum
    far from the carrier) taken off first"""
    from scipy import signal
    iq = np.asarray(iq, np.complex64)
    p = np.abs(iq) ** 2
    seg = iq[p > np.percentile(p, 99) * 0.01] if on else iq
    if len(seg) < 8192:
        return None
    f, psd = signal.welch(seg, fs, nperseg=4096, return_onesided=False)
    f, psd = np.fft.fftshift(f), np.fft.fftshift(psd)
    psd = np.maximum(psd - np.median(psd[np.abs(f) > 0.4 * fs]), 0.0)
    m = np.abs(f) <= span_hz
    c = np.cumsum(psd[m])
    if c[-1] <= 0:
        return None
    lo, hi = np.searchsorted(c, [0.005 * c[-1], 0.995 * c[-1]])
    return float(f[m][min(hi, len(c) - 1)] - f[m][lo])


def decode_burst(iq, fs=FS, baud=BAUD, detail=None, gears=None):
    """a burst's IQ -> (the link's packets in it, each once: dicts with kind, seq, data, way;
    a line for the log). detail: a dict that gets what was measured of the burst. gears: rates
    to try the burst at (--baud auto): the packets of every one of them count, and the burst's
    rate (detail's "gear") is the one most good packets came at; with none good, the gear the
    burst's measured rate is within 3 % of, else baud"""
    from modem import c6phy, fsk
    off, _on, disc = c6phy.capture_disc(np.asarray(iq, np.complex64), fs, bw_hz=12000.0)
    if disc is None:
        return [], "no signal"
    y = np.asarray(disc, float)
    per = {}
    for b in (tuple(gears) if gears else (baud,)):
        d = fsk.Demodulator("D", b, fsk.FS, payload=ML_LEN)
        per[b] = [(j, raw, open_packet(raw)) for j, raw, _inv, _amp in d.demodulate(y)]
    out, again, last = [], 0, None
    lo = min(1700.0, 0.7 * min(per))    # (symbol_rate's lowest: under the slowest rate tried)
    for _j, _b, (way, kind, seq, data) in sorted(((j, b, got) for b in per for j, _raw, got in per[b] if got),
                                                 key=lambda h: h[:2]):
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
    if gears:
        best = max(per, key=lambda b: sum(1 for h in per[b] if h[2]))
        if any(h[2] for h in per[best]):
            baud = best
        else:
            up = np.flatnonzero(pw > 0.5 * np.percentile(pw, 90))
            r = symbol_rate(y[up[0]:up[0] + int(0.6 * (up[-1] - up[0]))], lo=lo) if len(up) > 1 else None
            near = min(per, key=lambda b: abs(b - r)) if r else None
            if near and abs(near - r) < 0.03 * near:
                baud = near
    found = [j for j, _raw, _got in per.get(baud, [])]
    wrong = [known_errors(raw) for _j, raw, got in per.get(baud, []) if got is None]
    bad, sps = len(wrong), fsk.FS / baud
    line = (f"burst {len(iq) / fs:.1f} s, carrier {off:+.0f} Hz, deviation p99 {p99:.0f} Hz: {len(out)} packet(s), "
            f"{again} heard again, {bad} with a bad check")
    # the data's own deviation: where packets were found (their preamble and themselves), half of
    # the samples are under the first number and 95 in 100 under the second. The burst's p99
    # takes in a radio's call sign in Morse, which has a deviation of its own
    spans = [y[max(0, int(j - 8 * ML_PRE_AIR * sps)):int(j + 8 * (len(ML_SYNC) + ML_LEN) * sps)] for j in found]
    data = None
    if spans:
        dd = np.abs(np.concatenate(spans))
        data = (float(np.percentile(dd, 50)), float(np.percentile(dd, 95)))
        line += f"; the data's deviation {data[0]:.0f} Hz (half under), {data[1]:.0f} Hz (95 in 100 under)"
    if baud == BAUD and detail is None and not gears:
        return out, line
    # the rate, where packets were found; with none found, in the burst's first six tenths (a
    # radio's call sign in Morse comes last)
    if found:
        rates = [r for r in (symbol_rate(x, lo=lo) for x in spans) if r]
        rate = float(np.median(rates)) if rates else None
    else:
        up = np.flatnonzero(pw > 0.5 * np.percentile(pw, 90))
        rate = symbol_rate(y[up[0]:up[0] + int(0.6 * (up[-1] - up[0]))], lo=lo) if len(up) > 1 else None
    # the width of the data alone where packets were found (not of the Morse ident behind them)
    k = fs / fsk.FS
    cut = [np.asarray(iq[max(0, int((j - 8 * ML_PRE_AIR * sps) * k)):int((j + 8 * (len(ML_SYNC) + ML_LEN) * sps) * k)])
           for j in found]
    w = width99(np.concatenate(cut), fs, on=False) if cut else width99(iq, fs)
    m = {"seconds": round(len(iq) / fs, 2), "carrier_hz": round(float(off)), "deviation_p99_hz": round(p99),
         "data_deviation_hz": None if data is None else [round(data[0]), round(data[1])],
         "rate_baud": None if rate is None else round(rate, 1), "rate_from": "packets" if found else "burst",
         "width99_hz": None if w is None else round(w), "syncs": len(found), "packets": len(out), "again": again,
         "bad": bad, "bad_known_bits_wrong": wrong, "known_bits": 8 * len(KNOWN), "seqs": [p["seq"] for p in out]}
    if gears:
        m["gear"] = baud
    if detail is not None:
        detail.update(m)
    line += (f"; at {baud} baud: rate found {'none' if rate is None else format(rate, '.0f')} baud"
             f" ({'in the packets' if found else 'no sync: the burst first part'}), 99 % of "
             f"{'the data' if found else 'the burst'}'s power in "
             f"{'?' if w is None else format(w / 1000.0, '.1f')} kHz")
    if wrong:
        line += f", bad checks' known bits wrong of {8 * len(KNOWN)}: {','.join(str(n) for n in wrong)}"
    return out, line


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

    def __init__(self, rig, log, dev=3000.0, sleep=asyncio.sleep, now=time.monotonic, baud=BAUD, beacon=0,
                 beacon_after=0.0, gears=None, echo=False, heard=None, copies=COPIES, pre_next=None,
                 over_pkts=OVER_PKTS, wide=False, gap_ms=0.0):
        self.rig, self.log, self.dev, self.sleep, self.now, self.baud = rig, log, dev, sleep, now, baud
        # --copies, --pre-next, --over-pkts: the Mini's fast link (mod/link.h LINK_COPIES,
        # LINK_PRE_NEXT, LINK_MANY_PKTS): each packet once, a short preamble after an over's
        # first, more packets an over
        self.copies, self.pre_next, self.over_pkts = copies, pre_next, over_pkts
        # --wide: frames of up to ML_WIDE_MAX bytes taken; a frame over ML_MAX goes as a ML_WIDE packet
        self.frame_max = ML_WIDE_MAX if wide else ML_MAX
        self.gap_ms = gap_ms            # --gap-ms: bare carrier between copies, as a radio sender leaves
        # --heard FILE: every new data packet heard, one JSON line each (utc, seq, data in hex), for
        # a tool that checks what came over the air against the sender's own record
        self.heard = heard
        # --baud auto: every burst is tried at each of these, and the modem sends at the rate
        # the far end was last heard at (baud until then)
        self.gears = tuple(gears) if gears else None
        # --echo: every burst with new data in it is answered with one packet of the modem's own,
        # "AG7EW ECHO qq" with the first packet's number, at the rate it sends at (with --baud
        # auto: the burst's)
        self.echo = echo
        self.q, self.host, self.ptt, self.keyed, self.seq = collections.deque(), None, False, False, 0
        # --beacon: overs of its own making, full ones, for a receiver under test to count
        self.q.extend(b"AG7EW RATE %03d" % (i + 1) for i in range(beacon * over_pkts))
        self.hold = now() + beacon_after
        self.last = (None, None, 0.0)
        self.stats = {"overs": 0, "packets_sent": 0, "bursts": 0, "packets_heard": 0, "echoes": 0, "errors": []}
        self.stats["burst_log"] = []    # what was measured of each burst (decode_burst)
        if baud != BAUD:
            self.stats["baud"] = baud
        if self.gears:
            self.stats["gears"], self.stats["gear"], self.stats["shifts"] = list(self.gears), baud, 0
        if echo:
            self.stats["answers"] = 0

    def note_heard(self, p):
        import json
        from datetime import datetime, timezone
        line = {"utc": datetime.now(timezone.utc).isoformat(timespec="milliseconds"), "seq": p["seq"],
                "data": bytes(p["data"]).hex()}
        with open(self.heard, "a") as f:
            f.write(json.dumps(line) + "\n")

    def send(self, body):
        if len(self.q) >= QUEUE_MAX:
            return False
        self.q.append(bytes(body))
        return True

    async def _over(self, ear):
        frames = [self.q.popleft() for _ in range(min(self.over_pkts, len(self.q)))]
        if not self.ptt:
            self.ptt = True
            self.host.ptt(True)
        floor = ear.floor()
        await asyncio.to_thread(ear.stop)                   # no receive while the over goes out
        self.keyed = True
        try:
            track = over_track(frames, self.seq + 1, self.dev, copies=self.copies, baud=self.baud,
                               pre_next=self.pre_next, gap_ms=self.gap_ms)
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
                    detail = {}
                    pkts, line = await asyncio.to_thread(decode_burst, burst, self.rig.fs, self.baud, detail,
                                                         self.gears)
                    self.log("pluto: heard " + line)
                    if self.gears and pkts and detail.get("gear", self.baud) != self.baud:
                        self.log(f"pluto: the far end is at {detail['gear']} baud: sending at that from here "
                                 f"(it was {self.baud})")
                        self.baud = self.stats["gear"] = detail["gear"]
                        self.stats["shifts"] += 1
                    if detail and len(self.stats["burst_log"]) < BURST_LOG_MAX:
                        self.stats["burst_log"].append(detail)
                    new = []
                    for p in pkts:
                        # a packet's second copy in a burst of its own (the carrier fell between
                        # the two): still the one packet
                        again = (p["kind"], p["seq"]) == self.last[:2] and self.now() - self.last[2] < AGAIN_S
                        self.last = (p["kind"], p["seq"], self.now())
                        if again:
                            continue
                        if p["kind"] in (ML_DATA, ML_WIDE):
                            self.stats["packets_heard"] += 1
                            new.append(p["seq"])
                            host.heard(p["data"])
                            if self.heard:
                                self.note_heard(p)
                        else:           # a K6's echo of somebody's data: nobody's frame
                            self.stats["echoes"] += 1
                    if self.echo and new and len(self.q) < QUEUE_MAX:
                        self.q.append(b"AG7EW ECHO %02x" % new[0])
                        self.stats["answers"] += 1
                    quiet = self.now()
                    continue
                if ear.busy():
                    quiet = self.now()
                elif self.q and self.now() - quiet >= CLEAR_S and self.now() >= self.hold:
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
    baud, gears = getattr(a, "baud", BAUD), None
    if baud == "auto":
        try:
            gears = tuple(sorted({int(g) for g in str(getattr(a, "gears", None) or ",".join(map(str, GEARS))).split(",")}))
        except ValueError:
            raise SystemExit("--gears: rates with commas between them, as 1200,2400,4800")
        if not 1 <= len(gears) <= 6 or not all(BAUDS[0] <= g <= BAUDS[1] for g in gears):
            raise SystemExit(f"--gears: up to 6 rates of {BAUDS[0]}..{BAUDS[1]}")
        baud = BAUD if BAUD in gears else gears[0]
    if not isinstance(baud, int) or not BAUDS[0] <= baud <= BAUDS[1]:
        raise SystemExit(f"--baud {baud}: {BAUDS[0]}..{BAUDS[1]}, or auto")
    beacon, after = getattr(a, "beacon", 0), getattr(a, "beacon_after", 0.0)
    if not 0 <= beacon <= QUEUE_MAX // OVER_PKTS or not 0 <= after <= 600:
        raise SystemExit(f"--beacon 0..{QUEUE_MAX // OVER_PKTS} overs, --beacon-after 0..600 s")
    copies, pre_next, over_pkts = getattr(a, "copies", COPIES), getattr(a, "pre_next", None), getattr(a, "over_pkts", OVER_PKTS)
    if copies not in (1, 2) or not (pre_next is None or 0 <= pre_next <= ML_PRE_AIR - 20) or not 1 <= over_pkts <= 24:
        raise SystemExit(f"--copies 1 or 2, --pre-next 0..{ML_PRE_AIR - 20}, --over-pkts 1..24")
    if not 0.0 <= float(getattr(a, "gap_ms", 0.0) or 0.0) <= 300.0:
        raise SystemExit("--gap-ms 0..300")
    radio = PlutoRadio(rig, log, dev=a.dev, baud=baud, beacon=beacon, beacon_after=after, gears=gears,
                       echo=bool(getattr(a, "echo", False)), heard=getattr(a, "heard", None),
                       copies=copies, pre_next=pre_next, over_pkts=over_pkts, wide=bool(getattr(a, "wide", False)),
                       gap_ms=float(getattr(a, "gap_ms", 0.0) or 0.0))
    out = {"radio": "pluto", "modems": []}
    print(f"link modem on {a.hz} Hz for {a.minutes:g} min: TX gain {a.gain:g} dB, +-{a.dev:g} Hz, RX gain {a.rx_gain} dB"
          + (f", {baud} baud" if baud != BAUD else "")
          + (f", every burst tried at {', '.join(map(str, gears))} baud and answers at the rate last heard"
             if gears else "")
          + (f", {beacon} over(s) of its own after {after:g} s" if beacon else ""), flush=True)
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
