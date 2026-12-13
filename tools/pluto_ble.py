#!/usr/bin/env python3
"""The Pluto listens to Bluetooth LE advertising (receive only) and measures one advertiser:
how far its carrier is off the channel, its deviation and its level at the Pluto.

    pluto_ble.py rx OUT.json --addr C2:46:4D:49:4E:01 [--channel 37] [--seconds 5] [--gain 50]
                    [--hz F]        listen on F (2.4 GHz band) with --channel's whitening
                    [--by-data]     the same for each advertising data the address sent
    pluto_ble.py read CAP.cs16 --addr ... [--rate 4000000] [--channel 37]

A radio whose Bluetooth part runs without its factory frequency trim may sit tens of kHz off
(the link layer allows +-150 kHz), and both ends then lose packets; its level here before and
after a change of its power step says what the step bought.

Every advertising packet whose CRC is right is counted. Only the asked address is named in
what is written: the others (neighbours' lamps, phones) are a count and the middle of their
carrier errors, which checks the Pluto's own frequency, never their addresses or their data.
Nothing is transmitted.
"""
import argparse
import json
import os
import sys

import numpy as np

ADV_HZ = {37: 2_402_000_000, 38: 2_426_000_000, 39: 2_480_000_000}
ACCESS = 0x8E89BED6          # the advertising channels' access address
RATE = 4_000_000             # 4 samples a symbol
BW = 2_000_000
DEV = 250_000.0              # nominal deviation, Hz
MAX_PDU = 2 + 37             # header + the longest legacy advertising payload
ISM_LO_HZ = 2_400_000_000     # rx --hz: anywhere in the 2.4 GHz band (a radio moved off the
ISM_HI_HZ = 2_483_500_000     # advertising channels, e.g. the Mini's on 2405 MHz); receive only


# ---- bits ----
def bits_of(data):
    """bytes -> bits, each byte's low bit first (the order on air)"""
    return np.unpackbits(np.frombuffer(bytes(data), np.uint8), bitorder="little")


def bytes_of(bits):
    return np.packbits(np.asarray(bits, np.uint8), bitorder="little").tobytes()


def whitening(channel, n):
    """n bits of the whitening sequence for a channel (x^7 + x^4 + 1; position 0 set, positions
    1..6 the channel's number, high bit first; the output is position 6)"""
    lfsr = (channel & 0x3F) | 0x40
    out = np.zeros(n, np.uint8)
    for i in range(n):
        b = lfsr & 1
        out[i] = b
        lfsr >>= 1
        if b:
            lfsr ^= 0x44
    return out


def crc24(data, init=0x555555):
    """the link layer's CRC over the PDU -> the 24 bits in the order they are sent"""
    crc = init
    for b in bits_of(data):
        top = (crc >> 23) & 1
        crc = (crc << 1) & 0xFFFFFF
        if top ^ int(b):
            crc ^= 0x00065B
    return np.array([(crc >> (23 - i)) & 1 for i in range(24)], np.uint8)


def head_bits():
    """preamble and access address: the 40 bits every advertising packet starts with"""
    aa = bits_of(ACCESS.to_bytes(4, "little"))
    pre = np.array([0, 1] * 4 if aa[0] == 0 else [1, 0] * 4, np.uint8)
    return np.concatenate([pre, aa])


def packet_bits(pdu, channel=37):
    """a PDU (header and payload) -> the packet's bits on air"""
    body = np.concatenate([bits_of(pdu), crc24(pdu)])
    return np.concatenate([head_bits(), body ^ whitening(channel, len(body))])


def adv_pdu(addr, data=b"", kind=0, random_addr=True):
    """an ADV_IND style PDU from the address as written (C2:46:...:01) and advertising data"""
    a = bytes.fromhex(addr.replace(":", ""))[::-1]
    return bytes([kind | (0x40 if random_addr else 0), 6 + len(data)]) + a + bytes(data)


# ---- the waveform ----
def gauss(sps, bt=0.5, span=3):
    t = np.arange(-span * sps, span * sps + 1) / sps
    s = np.sqrt(np.log(2)) / (2 * np.pi * bt)
    g = np.exp(-t * t / (2 * s * s))
    return g / g.sum()


def shape(bits, sps):
    """bits -> the frequency track in units of the deviation (+1 for a one), sps samples a bit"""
    x = np.repeat(2.0 * np.asarray(bits, float) - 1.0, sps)
    return np.convolve(x, gauss(sps), "same")


def modulate(bits, fs=RATE, dev=DEV, off_hz=0.0):
    """bits -> GFSK IQ at fs (tests and rehearsals; nothing here goes to a transmitter)"""
    f = shape(bits, fs // 1_000_000) * dev + off_hz
    return np.exp(2j * np.pi * np.cumsum(f) / fs).astype(np.complex64)


# ---- reading a capture ----
def lowpass(n, cut_hz, fs):
    """a windowed-sinc low-pass of n taps (n odd), unity at 0 Hz"""
    t = np.arange(n) - (n - 1) / 2
    h = np.sinc(2 * cut_hz / fs * t) * np.hamming(n)
    return (h / h.sum()).astype(np.float32)


def fit(d, tpl):
    """d = a * tpl + c by least squares -> a, c, the share of d's variance it explains"""
    t = tpl - tpl.mean()
    den = float(t @ t)
    if den <= 0:
        return 0.0, float(d.mean()), 0.0
    a = float((d - d.mean()) @ t) / den
    c = float(d.mean() - a * tpl.mean())
    r = d - (a * tpl + c)
    v = float(np.var(d))
    return a, c, (1.0 - float(np.var(r)) / v) if v > 0 else 0.0


def packets(iq, fs=RATE, channel=37, min_fit=0.5):
    """complex IQ centred on the channel -> a list of dicts, one a packet whose CRC is right:
    pdu (bytes), offset_hz, dev_hz, level (mean power in the channel, linear), at (sample)"""
    return scan(iq, fs, channel, min_fit)[0]


def scan(iq, fs=RATE, channel=37, min_fit=0.5):
    """-> packets (see there), the floor (power in the channel with nothing on it, linear)"""
    sps = int(round(fs / 1_000_000))
    if sps < 2 or abs(fs - sps * 1_000_000) > 1:
        raise ValueError("the rate must be a whole number of MHz, 2 MS/s or more")
    iq = np.asarray(iq, np.complex64)
    x = np.convolve(iq, lowpass(8 * sps + 1, 650_000, fs), "same")
    p = np.abs(x) ** 2
    floor = max(float(np.percentile(p[::64], 20)), 1e-30) if len(p) else 1e-30
    d = (np.angle(x[1:] * np.conj(x[:-1])) * (fs / (2 * np.pi))).astype(np.float64)
    head = head_bits()
    tpl = shape(head, sps)
    nh = len(tpl)
    if len(d) < nh + 8 * (2 + 3) * sps:
        return [], floor
    # the head's fit at every place at once: d = a * tpl + c over nh samples (as fit() does it)
    t = tpl - tpl.mean()
    den = float(t @ t)
    a_all = np.correlate(d, t, "valid") / den
    c1 = np.concatenate([[0.0], np.cumsum(d)])
    c2 = np.concatenate([[0.0], np.cumsum(d * d)])
    m = (c1[nh:] - c1[:-nh]) / nh
    var = np.maximum((c2[nh:] - c2[:-nh]) / nh - m * m, 1e-9)
    r2 = a_all * a_all * (den / nh) / var
    ok = (a_all > 0.4 * DEV) & (a_all < 2.0 * DEV) & (r2 > min_fit)
    cand = np.flatnonzero(ok)
    out = []
    last_end = -1
    white = whitening(channel, 8 * (MAX_PDU + 3))
    k = 0
    while k < len(cand):
        # one place a packet: the best fit among the places that follow one another
        e = k
        while e + 1 < len(cand) and cand[e + 1] - cand[e] <= sps:
            e += 1
        st = int(cand[k + int(np.argmax(r2[cand[k: e + 1]]))])
        k = e + 1
        if st < last_end:
            continue
        c = float(m[st] - a_all[st] * tpl.mean())
        t0 = st + nh                                    # the first sample of the PDU's first bit
        nb = 8 * (MAX_PDU + 3)
        idx = t0 + (np.arange(nb) * sps) + sps // 2
        idx = idx[idx < len(d)]
        if len(idx) < 8 * (2 + 3):
            continue
        # a bit's value: the mean of its middle samples against the fitted carrier
        w = max(sps // 2, 1)
        mid = np.stack([d[np.clip(idx + j - w // 2, 0, len(d) - 1)] for j in range(w)]).mean(axis=0)
        raw = (mid > c).astype(np.uint8)
        bits = raw ^ white[: len(raw)]
        n = int(bytes_of(bits[8:16])[0]) & 0x3F
        if n < 6 or n > 37 or 8 * (2 + n + 3) > len(bits):
            continue
        pdu = bytes_of(bits[: 8 * (2 + n)])
        if not np.array_equal(crc24(pdu), bits[8 * (2 + n): 8 * (2 + n + 3)]):
            continue
        # the whole packet against its own bits: carrier and deviation from all of it
        full = shape(np.concatenate([head, raw[: 8 * (2 + n + 3)]]), sps)
        seg = d[st: st + len(full)]
        full = full[: len(seg)]
        a2, c2_, _ = fit(seg, full)
        out.append({"pdu": pdu, "offset_hz": c2_, "dev_hz": a2,
                    "level": float(p[st: st + len(full)].mean()), "at": st})
        last_end = st + len(full)
    return out, floor


def summary(pk, addr, floor=None, by_data=False):
    """what is written: the asked address's packets measured, the others only counted.
    by_data: the asked address's packets once more, apart by their advertising data (hex): a
    radio that steps a setting and says its value there gives the carrier at each value"""
    want = bytes.fromhex(addr.replace(":", ""))[::-1]
    mine = [q for q in pk if q["pdu"][2:8] == want]
    rest = [q for q in pk if q["pdu"][2:8] != want]

    def mid(v):
        return float(np.median(v)) if len(v) else None

    def spread(v):
        return float(np.percentile(v, 75) - np.percentile(v, 25)) if len(v) > 1 else None

    def db(v):
        return float(10 * np.log10(v)) if v and v > 0 else None

    out = {"addr": addr, "packets": len(mine),
           "offset_hz": mid([q["offset_hz"] for q in mine]),
           "offset_iqr_hz": spread([q["offset_hz"] for q in mine]),
           "dev_hz": mid([q["dev_hz"] for q in mine]),
           "level_dbfs": db(mid([q["level"] for q in mine])),
           "kinds": sorted({q["pdu"][0] & 0x0F for q in mine}),
           "others": {"packets": len(rest),
                      "advertisers": len({q["pdu"][2:8] for q in rest if len(q["pdu"]) >= 8}),
                      "offset_median_hz": mid([q["offset_hz"] for q in rest]),
                      "offset_iqr_hz": spread([q["offset_hz"] for q in rest])}}
    if floor is not None:
        out["floor_dbfs"] = db(floor)
    if by_data:
        groups = {}
        for q in mine:
            groups.setdefault(q["pdu"][8:].hex(), []).append(q)
        out["by_data"] = {k: {"packets": len(v), "offset_hz": mid([q["offset_hz"] for q in v]),
                              "level_dbfs": db(mid([q["level"] for q in v]))}
                          for k, v in sorted(groups.items())}
    return out


def from_cs16(raw):
    a = np.frombuffer(raw, np.int16).astype(np.float32) / 2048.0
    return (a[0::2] + 1j * a[1::2]).astype(np.complex64)


class Reader:
    """a long capture a block at a time, as it comes (blocks overlap by a packet's length, and
    a packet in the overlap counts once); only the packets are kept"""

    def __init__(self, fs, channel, block_s=1.0):
        self.fs, self.channel = fs, channel
        self.n = int(block_s * fs)
        self.over = int(0.0006 * fs)
        self.buf = np.zeros(0, np.complex64)
        self.at = 0                                     # the sample number of buf[0]
        self.pk, self.floors, self.samples = [], [], 0

    def feed(self, iq):
        self.samples += len(iq)
        self.buf = np.concatenate([self.buf, np.asarray(iq, np.complex64)])
        while len(self.buf) >= self.n + self.over:
            self._block(self.buf[: self.n + self.over])
            self.buf = self.buf[self.n:]
            self.at += self.n

    def feed_cs16(self, raw):
        self.feed(from_cs16(raw))

    def _block(self, iq):
        got, floor = scan(iq, self.fs, self.channel)
        self.floors.append(floor)
        for q in got:
            at = self.at + q["at"]
            if any(abs(at - o["at"]) < self.over for o in self.pk[-8:]):
                continue
            q["at"] = at
            self.pk.append(q)

    def end(self, addr, by_data=False):
        if len(self.buf) > self.over:
            self._block(self.buf)
        self.buf = self.buf[:0]
        return summary(self.pk, addr, floor=float(np.median(self.floors)) if self.floors else None,
                       by_data=by_data)


def read(iq, fs, channel, addr, block_s=1.0, by_data=False):
    """a whole capture in memory -> the summary"""
    r = Reader(fs, channel, block_s)
    r.feed(iq)
    return r.end(addr, by_data)


def cmd_rx(a):
    import pluto_bench as pb
    hz = a.hz or ADV_HZ[a.channel]
    if not (ISM_LO_HZ <= hz <= ISM_HI_HZ):
        raise SystemExit(f"--hz {hz}: the 2.4 GHz band ({ISM_LO_HZ}..{ISM_HI_HZ})")
    r = Reader(a.rate, a.channel)
    keep = open(a.keep, "wb") if a.keep else None

    def sink(raw):                                      # read as it comes: a long capture is not held
        if keep:
            keep.write(raw)
        r.feed_cs16(raw)

    try:
        _, meta = pb.capture(a.seconds, hz, a.gain, a.uri, rate=a.rate, sink=sink, raw=True, rx_bw=BW)
    finally:
        if keep:
            keep.close()
    out = r.end(a.addr, a.by_data)
    out.update(hz=hz, channel=a.channel, seconds=r.samples / a.rate, rate=a.rate, gain=a.gain,
               xo=meta.get("xo"), utc=meta.get("utc"))
    with open(a.out, "w") as f:
        json.dump(out, f, indent=1)
    print(json.dumps(out))


def cmd_read(a):
    r = Reader(a.rate, a.channel)
    with open(a.cap, "rb") as f:
        while True:
            raw = f.read(1 << 22)
            if not raw:
                break
            r.feed_cs16(raw)
    print(json.dumps(r.end(a.addr, a.by_data)))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--uri", default=None)
    ap.add_argument("--as", dest="as_who", metavar="WHO", help="who uses the bench (the runner sets it)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("rx", help="capture an advertising channel and measure --addr")
    r.add_argument("out", help="OUT.json")
    r.add_argument("--seconds", type=float, default=5.0)
    r.add_argument("--gain", type=int, default=50, help="RX gain, dB (manual)")
    r.add_argument("--hz", type=int, default=None,
                   help="listen here instead of --channel's own frequency (--channel still names the whitening)")
    r.add_argument("--keep", metavar="CAP.cs16",
                   help="keep the raw capture (it holds other people's advertising: never to a public place)")
    r.set_defaults(fn=cmd_rx)
    d = sub.add_parser("read", help="measure --addr in a kept capture")
    d.add_argument("cap")
    d.set_defaults(fn=cmd_read)
    for p in (r, d):
        p.add_argument("--addr", required=True, help="the advertiser to measure, as written (C2:46:...)")
        p.add_argument("--channel", type=int, default=37, choices=sorted(ADV_HZ))
        p.add_argument("--rate", type=int, default=RATE)
        p.add_argument("--by-data", action="store_true",
                       help="--addr's packets apart by their advertising data as well (hex)")
    a = ap.parse_args(argv)
    if a.as_who:
        os.environ["K6_BENCH_AS"] = a.as_who
    a.fn(a)


if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    main()
