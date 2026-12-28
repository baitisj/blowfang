"""What SOTTO TRX puts on the air, as the Pluto's converter would give it: the over the module's own
code made on the emulated Cortex-M0 (tests/data/pluto/sottotrx-over-7s.json says how), or one built from
superframes, as int16 IQ with noise, a carrier error and lost packets. For
tests/test_pluto_sotto.py. SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))

import pluto_minilink as pm  # noqa: E402
from modem import fsk  # noqa: E402

FS = 48_000
SYNC = bytes([0x07, 0x6B, 0x3E, 0x36])
OVER = os.path.join(ROOT, "tests", "data", "pluto", "sottotrx-over-7s.json")


def bits_track(data, dev=3000.0, baud=2400):
    """bytes -> the carrier's shift, Hz at FS"""
    return fsk.nrz(np.unpackbits(np.frombuffer(bytes(data), np.uint8)), baud, FS, 0.5) * dev


def module_over(dev=3000.0, mcw_dev=2500.0, drop=(), swap=False, invert=False):
    """the module's own over -> (track, its superframes). drop: numbers of packets sent (0, 1: the two
    copies of the first) that the air loses; swap, invert: as the other chip sends it (minilink.h)"""
    o = json.load(open(OVER))
    x = np.zeros(int(o["over_us"] * FS / 1e6))
    pk = [bytes.fromhex(h) for h in o["packets"]]
    for k, us in enumerate(o["packet_us"]):
        if k in drop:
            continue
        p = pk[k // 2]
        if swap:
            p = bytes(p[i ^ 1] for i in range(64))
        t = bits_track(b"\x55" * 64 + SYNC + p, -dev if invert else dev)
        i = int(us * FS / 1e6)
        x[i:i + len(t)] = t[:len(x) - i]
    for a, b in zip(o["tone_us"][::2], o["tone_us"][1::2]):
        i, j = int(a * FS / 1e6), int(b * FS / 1e6)
        x[i:j] = mcw_dev * np.sin(2 * np.pi * 800 * np.arange(j - i) / FS)
    return x, superframes(pk)


def superframes(pk):
    """link packets, whitened -> the talk's superframes in order"""
    sf = {}
    for p in pk:
        _way, _kind, _seq, d = pm.open_packet(p)
        assert d[:1] == b"S"
        for j in range(d[3]):
            sf[int.from_bytes(d[1:3], "little") + j] = d[4 + 6 * j:10 + 6 * j]
    assert sorted(sf) == list(range(len(sf)))
    return b"".join(sf[k] for k in range(len(sf)))


def talk(sf, wide=False, copies=2, gap_s=0.07, dev=3000.0, lead_s=0.25, tail_s=0.5):
    """superframes as either radio would send them (wide: the Mini's ML_WIDE, 9 a packet) -> a track"""
    n = 9 if wide else 6
    out, seq = [np.zeros(int(lead_s * FS))], 1
    for k in range(0, len(sf) // 6, n):
        part = sf[6 * k:6 * (k + n)]
        d = b"S" + k.to_bytes(2, "little") + bytes([len(part) // 6]) + part
        p = pm.packet(pm.ML_WIDE if wide else pm.ML_DATA, seq, d)
        seq += 1
        out += [bits_track(b"\x55" * 64 + SYNC + p, dev), np.zeros(int(gap_s * FS))] * copies
    return np.concatenate(out + [np.zeros(int(tail_s * FS))])


def quiet(seconds):
    """nobody transmitting, as part of a track"""
    return np.full(int(seconds * FS), np.nan)


def iq(track, rate, offset_hz, cnr_db=30.0, level=0.1, err_hz=0.0, seed=1, bw_hz=12_000.0, chunk_s=0.5):
    """a track (Hz at FS; NaN: no carrier) -> chunks of int16 IQ at rate, the signal offset_hz + err_hz
    above the LO at level (of full scale), with white noise that puts it cnr_db over what is in bw_hz"""
    rng = np.random.default_rng(seed)
    sg = level * 10 ** (-cnr_db / 20) * np.sqrt(rate / bw_hz / 2)
    up, n = rate / FS, int(chunk_s * FS)
    ph = 0.0
    for a in range(0, len(track), n):
        t = track[a:a + n + 1]
        m = int(round((min(len(track), a + n) - a) * up))
        pos = np.arange(m) / up
        on = np.isfinite(t)
        f = np.interp(pos, np.arange(len(t)), np.where(on, t, 0.0)) + offset_hz + err_hz
        p = ph + 2 * np.pi * np.cumsum(f) / rate
        ph = float(p[-1] % (2 * np.pi))
        amp = np.float32(level) * on[np.minimum(pos.astype(int), len(t) - 1)]
        x = np.empty((m, 2), np.float32)
        x[:, 0], x[:, 1] = amp * np.cos(p), amp * np.sin(p)
        x += np.float32(sg) * rng.standard_normal((m, 2), np.float32)
        yield np.clip(np.round(x * 2048), -2048, 2047).astype("<i2").tobytes()
