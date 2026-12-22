#!/usr/bin/env python3
"""mini_fmssb_demod.py: the USB audio a receiver hears from mod/fmssb.c, from the bench runner's
decoder outputs (no IQ leaves hamlet: "iqslice" gives 8 kS/s IQ around the signal, "carrier" its
10 ms frequency trace).

  mini_fmssb_demod.py CAL.json SEQ.h IQ.json CARRIER.json OUT.wav|OUT.flac [--split K]
                      [--secs 15] [--dial 600] [--skew MAP.json]

The dial belongs FS_DIAL_HZ over the plain carrier, but the plain carrier is not always the
capture's strongest line: in a clip with many pauses the strongest line is the pause hold (g 0,
about 689 Hz up), and a dial set from it puts every voice frequency 689 Hz low (run mini-fmssb4,
STOI 0.33 against 0.50). So the plain carrier is found by sliding the sequence's 10 ms means
(SEQ.h through CAL.json) along the carrier trace, each over on its own (--split K: the write where
mod/fmssb.c re-keyed), and taking the median difference where they agree best.
Prints the plain carrier and the fit; writes 8 kHz mono 16-bit audio (FLAC as HamFLAC's), cut or
padded to --secs. --skew (a clip with a driver-gain envelope, MAP.json = data/pagain_map.json) also
prints how far the envelope sits from the phase on air: the host model's signal, its envelope moved
a step at a time, against the capture's IQ in 16 ms pieces. Both signs are tried, so it can tell
early from late; the envelope alone, matched to a model, cannot. Needs numpy, scipy (and soundfile for FLAC). SPDX-License-Identifier: MIT"""
import argparse
import base64
import json
import re
import sys

import numpy as np


def read_seq(path):
    t = open(path).read()
    start = t.index("{", t.index("FS_SEQ["))           # FS_SEQ only (an FS_ENV[] may follow it)
    body = t[start + 1:t.index("}", start)]
    rate = int(re.search(r"FS_RATE (\d+)", t).group(1))
    dial = int(re.search(r"FS_DIAL_HZ (-?\d+)", t).group(1))
    return np.array([int(x) for x in re.findall(r"\d+", body)]), rate, dial


def means_10ms(hz, rate):
    idx = (np.arange(len(hz)) * 100 // rate).astype(int)
    return np.bincount(idx, hz) / np.bincount(idx)


def fit_plain(trace, sm, cover=0.8):
    """(plain carrier Hz, rms Hz, t s) for the lag where sm best matches the trace"""
    tr = np.asarray(trace, float)
    grid = np.full(int(round(tr[-1, 0] / 0.01)) + 1, np.nan)
    grid[np.round(tr[:, 0] / 0.01).astype(int)] = tr[:, 1]
    best = None
    for lag in range(len(grid) - len(sm) + 1):
        seg = grid[lag:lag + len(sm)]
        ok = ~np.isnan(seg)
        if ok.sum() < cover * len(sm):
            continue
        d = seg[ok] - sm[ok]
        off = float(np.median(d))
        e = float(np.sqrt(np.mean((d - off) ** 2)))
        if best is None or e < best[1]:
            best = (off, e, lag * 0.01)
    if best is None:
        raise SystemExit("the carrier trace is shorter than the clip")
    return best


def unpack(d):
    q = np.frombuffer(base64.b64decode(d["iq"]), np.int8).astype(np.float32)
    return (q[0::2] + 1j * q[1::2]) * d["scale"] / 127.0


def demod(iq, fs, dial_in_slice, lo=300.0, hi=2800.0):
    """a true USB receiver: only lo..hi Hz above the dial (the plain carrier, 600 Hz under it,
    would come through as a tone if the lower side were folded in by taking the real part)"""
    from scipy.signal import butter, sosfiltfilt
    n = np.arange(len(iq))
    mid = (lo + hi) / 2
    z = iq * np.exp(-2j * np.pi * (dial_in_slice + mid) * n / fs)
    sos = butter(8, (hi - lo) / 2, "lowpass", fs=fs, output="sos")
    z = sosfiltfilt(sos, z.real) + 1j * sosfiltfilt(sos, z.imag)
    y = (z * np.exp(2j * np.pi * mid * n / fs)).real
    return y / max(np.max(np.abs(y)), 1e-12) * 0.8


def skew(iq, fs, dial_in_slice, seq_h, cal, gmap, parts, starts, moves):
    """[(best move ms, its coherence, the coherence at 0)] per over; > 0: the envelope is late"""
    import mini_fmssb_model as mm
    from scipy.signal import resample_poly
    seq, env, defs = mm.parse_h(seq_h)
    if env is None or not defs.get("FS_ENVG"):
        raise SystemExit("--skew needs a clip with a driver-gain envelope (FS_ENVG)")
    rate = defs["FS_RATE"]
    up = 4
    z = iq * np.exp(-2j * np.pi * dial_in_slice * np.arange(len(iq)) / fs)
    n = int(0.016 * fs)

    def pieces(v):
        return v[:len(v) // n * n].reshape(-1, n)

    got = [[] for _ in parts]
    for ms in moves:
        w, wfs = mm.model(cal, seq, env, defs, up=up, gmap=gmap, env_lag_ms=ms)
        w = resample_poly(w, fs, wfs)
        for k, ((i, j), s0) in enumerate(zip(parts, starts)):
            m = pieces(w[int(i * fs / rate):int(j * fs / rate)])
            best = 0.0
            for lag in range(-fs // 50, fs // 50 + 1):
                a = int(s0 * fs) + lag
                seg = z[max(a, 0):max(a, 0) + m.size]
                if a < 0 or len(seg) < m.size:
                    continue
                c = np.abs((pieces(seg) * m.conj()).sum(1)).sum()
                best = max(best, c / np.sqrt((np.abs(seg) ** 2).sum() * (np.abs(m) ** 2).sum()))
            got[k].append(best)
    zero = int(np.argmin(np.abs(np.asarray(moves))))
    return [(moves[int(np.argmax(g))], max(g), g[zero]) for g in got]


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cal")
    ap.add_argument("seq")
    ap.add_argument("iq")
    ap.add_argument("carrier")
    ap.add_argument("out")
    ap.add_argument("--split", type=int, default=0)
    ap.add_argument("--secs", type=float, default=0.0, help="cut or pad to this (0: as captured)")
    ap.add_argument("--dial", type=float, default=None, help="Hz over the plain carrier (default: SEQ.h's)")
    ap.add_argument("--cover", type=float, default=0.8, help="the share of the clip the carrier trace must cover"
                    " (an envelope that mutes the pauses fast, --gains, leaves gaps: 0.3)")
    ap.add_argument("--skew", metavar="MAP.json", help="also print the envelope's offset from the phase")
    a = ap.parse_args(argv)
    cal = np.array(json.load(open(a.cal))["pos"], float)
    seq, rate, dial = read_seq(a.seq)
    if a.dial is not None:
        dial = a.dial
    hz = np.interp(seq, cal[:, 0], cal[:, 1])
    parts = [(0, a.split), (a.split, len(seq))] if 0 < a.split < len(seq) else [(0, len(seq))]
    car = json.load(open(a.carrier))
    fits = [fit_plain(car["trace"], means_10ms(hz[i:j], rate), a.cover) for i, j in parts]
    for (i, j), (p, e, t) in zip(parts, fits):
        print(f"writes {i}..{j - 1}: at {t:.2f} s, plain carrier {p:+.1f} Hz, rms {e:.1f} Hz")
    plain = float(np.mean([p for p, _, _ in fits]))
    d = json.load(open(a.iq))
    print(f"plain carrier {plain:+.1f} Hz (strongest line {d['line_hz']:+.1f}), dial {plain + dial:+.1f} Hz"
          f" from {d['hz']}")
    if a.skew:
        moves = [0.25 * k for k in range(-12, 13)]
        res = skew(unpack(d), d["fs"], plain + dial - d["center_hz"], a.seq, json.load(open(a.cal)),
                   json.load(open(a.skew)), parts, [t - d["t0"] for _, _, t in fits], moves)
        for (i, j), (ms, c, c0) in zip(parts, res):
            print(f"writes {i}..{j - 1}: the envelope is {abs(ms):.2f} ms {'late' if ms > 0 else 'early'}"
                  f" against the phase (coherence {c:.4f}, {c0:.4f} as if together)")
    y = demod(unpack(d), d["fs"], plain + dial - d["center_hz"])
    if a.secs > 0:
        n = int(a.secs * d["fs"])
        y = np.concatenate([y, np.zeros(max(0, n - len(y)))])[:n]
    pcm = (y * 32767).astype(np.int16)
    if a.out.lower().endswith(".flac"):
        import soundfile
        soundfile.write(a.out, pcm, d["fs"], subtype="PCM_16", format="FLAC")
    else:
        from scipy.io import wavfile
        wavfile.write(a.out, d["fs"], pcm)
    print(f"{a.out}: {len(pcm) / d['fs']:.2f} s at {d['fs']} Hz")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
