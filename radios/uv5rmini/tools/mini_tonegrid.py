#!/usr/bin/env python3
"""mini_tonegrid: a tone grid for the UV-5R Mini's SSB voice chain (mod/fmssb.c), and its score.

  mini_tonegrid.py wav OUT.wav [--pairs] [--lead S]  the test signal (16 kHz)
  mini_tonegrid.py score AUDIO.wav --t0 S[,S2 --split-seg K] [--pairs]   each tone as a receiver heard it

Jeff, 2026-12-16: "modulate tones at particular frequency intervals at different amplitudes".
The grid: every tone of TONES_HZ at every level of LEVELS_DB, SEG_S each with GAP_S of silence
between (the gap mutes: a marker in the capture), loudest first within a tone. Made into a clip
by mini_fmssb.py as speech is (--wav OUT.wav --secs grid_secs()), sent by mod/fmssb.c, heard by
mini_fmssb_demod.py; `score` then reads each segment of that audio (or of the host model's):
  the tone's frequency (the strongest line, 2 Hz bins), its level against the same tone's
  loudest segment, and its purity: the power within +-PURE_HZ of the tone over all the rest of
  300-2800 Hz (dB; an SSB receiver hears everything else as distortion); the mains hum's
  lines around the tone (60 Hz apart) are also given apart, and the purity without them
--pairs (Jeff: "pairs of tones ... easier to detect and characterize") is the two-tone test:
PAIRS' two tones together, PAIR_SEG_S each, the second at its level under the first. A phase-only
transmitter cannot send two tones at all (their beat is pure envelope), so the pairs test the
envelope path. Scored: each tone's level against the first, the third-order products 2f1-f2 and
2f2-f1 against the first tone (dB; the classic two-tone figure), and the purity (both tones
over all the rest).
--t0 is where segment 0 begins in AUDIO.wav; with a clip sent as two overs, the second over's
start and --split-seg, its first segment. --json writes the table.
SPDX-License-Identifier: MIT
"""
import argparse
import json
import sys

import numpy as np

FS = 16000
TONES_HZ = (
    400,
    600,
    800,
    1000,
    1300,
    1600,
    2000,
    2400,
)
LEVELS_DB = (
    0,
    -6,
    -12,
    -18,
)
PAIRS = (                 # (f1 Hz, f2 Hz, f2's level under f1 dB)
    (700, 900, 0),
    (700, 1100, 0),
    (1000, 1600, 0),
    (700, 1900, 0),
    (1000, 1200, -6),
    (1000, 1200, -12),
    (700, 1900, -6),
    (700, 1900, -12),
)
PAIR_SEG_S = 0.50
SEG_S = 0.28
GAP_S = 0.04
PURE_HZ = 25.0
HUM_HZ = 60.0            # the mains lines around a tone: every HUM_HZ out to HUM_LINES of them, +-HUM_W
HUM_LINES = 8
HUM_W = 8.0
BAND = (300.0, 2800.0)


def segments():
    """[(tone Hz, level dB)] in the order sent"""
    return [(f, lv) for f in TONES_HZ for lv in LEVELS_DB]


def grid_secs(pairs=False):
    return len(PAIRS) * (PAIR_SEG_S + GAP_S) if pairs else len(segments()) * (SEG_S + GAP_S)


def _window(secs, fs):
    ramp = int(0.004 * fs)
    w = np.ones(int(secs * fs))
    w[:ramp] = np.sin(np.linspace(0, np.pi / 2, ramp)) ** 2
    w[-ramp:] = w[:ramp][::-1]
    return w


def make_pairs(fs=FS):
    out = []
    w = _window(PAIR_SEG_S, fs)
    t = np.arange(len(w)) / fs
    for f1, f2, lv in PAIRS:
        out.append(0.4 * w * (np.sin(2 * np.pi * f1 * t) + 10 ** (lv / 20) * np.sin(2 * np.pi * f2 * t)))
        out.append(np.zeros(int(GAP_S * fs)))
    return np.concatenate(out)


def _lines(x, fs):
    n = int(fs / 2.0)                                       # 2 Hz bins
    return np.abs(np.fft.rfft(x * np.hanning(len(x)), n)) ** 2, np.fft.rfftfreq(n, 1 / fs)


def score_pairs(y, fs, t0s, split_seg=0):
    """-> [{f1, f2, level_db, f2_db, im_lo_db, im_hi_db, purity_db}] (dB from f1's line)"""
    rows = []
    step = PAIR_SEG_S + GAP_S
    for i, (f1, f2, lv) in enumerate(PAIRS):
        t0 = t0s[1] - split_seg * step if (split_seg and i >= split_seg) else t0s[0]
        x = y[int((t0 + i * step + 0.03) * fs):int((t0 + i * step + PAIR_SEG_S - 0.03) * fs)]
        r = {"f1": f1, "f2": f2, "level_db": lv, "f2_db": None, "im_lo_db": None, "im_hi_db": None, "purity_db": None}
        rows.append(r)
        if len(x) < 0.2 * fs:
            continue
        p, fr = _lines(x, fs)
        at = lambda f: p[np.abs(fr - f) <= PURE_HZ].sum() + 1e-30      # noqa: E731
        band = (fr >= BAND[0]) & (fr <= BAND[1])
        both = (np.abs(fr - f1) <= PURE_HZ) | (np.abs(fr - f2) <= PURE_HZ)
        r["f2_db"] = float(10 * np.log10(at(f2) / at(f1)))
        for k, f in (("im_lo_db", 2 * f1 - f2), ("im_hi_db", 2 * f2 - f1)):
            if BAND[0] <= f <= BAND[1]:
                r[k] = float(10 * np.log10(at(f) / at(f1)))
        r["purity_db"] = float(10 * np.log10((p[both].sum() + 1e-30) / (p[band & ~both].sum() + 1e-30)))
    return rows


def table_pairs(rows):
    f = lambda v: "     -" if v is None else "%6.1f" % v                  # noqa: E731
    out = ["  f1    f2  level   f2 dB  2f1-f2  2f2-f1  purity dB"]
    for r in rows:
        out.append("%4d  %4d  %4d  %s  %s  %s  %s" % (r["f1"], r["f2"], r["level_db"], f(r["f2_db"]),
                                                     f(r["im_lo_db"]), f(r["im_hi_db"]), f(r["purity_db"])))
    return "\n".join(out)


def make(fs=FS):
    out = []
    ramp = int(0.004 * fs)
    w = np.ones(int(SEG_S * fs))
    w[:ramp] = np.sin(np.linspace(0, np.pi / 2, ramp)) ** 2
    w[-ramp:] = w[:ramp][::-1]
    t = np.arange(len(w)) / fs
    for f, lv in segments():
        out.append(0.8 * 10 ** (lv / 20) * w * np.sin(2 * np.pi * f * t))
        out.append(np.zeros(int(GAP_S * fs)))
    return np.concatenate(out)


def score(y, fs, t0s, split_seg=0):
    """-> [{hz, level_db, got_hz, got_db, rel_db, purity_db}]"""
    rows = []
    segs = segments()
    for i, (f, lv) in enumerate(segs):
        t0 = t0s[1] - split_seg * (SEG_S + GAP_S) if (split_seg and i >= split_seg) else t0s[0]
        a = int((t0 + i * (SEG_S + GAP_S) + 0.03) * fs)
        b = int((t0 + i * (SEG_S + GAP_S) + SEG_S - 0.03) * fs)
        x = y[a:b]
        if len(x) < 0.1 * fs:
            rows.append({"hz": f, "level_db": lv, "got_hz": None, "got_db": None, "rel_db": None, "purity_db": None,
                         "hum_db": None, "purity_nohum_db": None})
            continue
        n = int(fs / 2.0)                                   # 2 Hz bins
        p = np.abs(np.fft.rfft(x * np.hanning(len(x)), n)) ** 2
        fr = np.fft.rfftfreq(n, 1 / fs)
        band = (fr >= BAND[0]) & (fr <= BAND[1])
        k = np.argmax(np.where(band, p, 0))
        near = np.abs(fr - f) <= PURE_HZ
        tone = p[near].sum()
        rest = p[band & ~near].sum()
        # the mains hum's lines around the tone (a supply fault, not the modulation's): counted apart
        hum = np.zeros(len(fr), bool)
        for m in range(1, HUM_LINES + 1):
            hum |= (np.abs(fr - f - m * HUM_HZ) <= HUM_W) | (np.abs(fr - f + m * HUM_HZ) <= HUM_W)
        hum &= band & ~near
        rows.append({"hz": f, "level_db": lv, "got_hz": float(fr[k]), "got_db": float(10 * np.log10(tone + 1e-30)),
                     "purity_db": float(10 * np.log10((tone + 1e-30) / (rest + 1e-30))),
                     "hum_db": float(10 * np.log10((p[hum].sum() + 1e-30) / (tone + 1e-30))),
                     "purity_nohum_db": float(10 * np.log10((tone + 1e-30) / (p[band & ~near & ~hum].sum() + 1e-30)))})
    top = {r["hz"]: r["got_db"] for r in rows if r["level_db"] == 0 and r["got_db"] is not None}
    for r in rows:
        r["rel_db"] = None if r["got_db"] is None or r["hz"] not in top else r["got_db"] - top[r["hz"]]
    return rows


def table(rows):
    out = ["  Hz  level   heard Hz   level dB  purity dB  hum dB  purity less hum"]
    for r in rows:
        if r["got_hz"] is None:
            out.append("%4d  %4d   (not in the audio)" % (r["hz"], r["level_db"]))
        else:
            out.append("%4d  %4d   %8.0f   %8.1f  %9.1f  %6.1f  %15.1f" % (
                r["hz"], r["level_db"], r["got_hz"], r["rel_db"], r["purity_db"], r["hum_db"], r["purity_nohum_db"]))
    return "\n".join(out)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("wav")
    w.add_argument("out")
    w.add_argument("--pairs", action="store_true")
    w.add_argument("--lead", type=float, default=0.0, help="seconds of the lowest tone first (then a gap)")
    s = sub.add_parser("score")
    s.add_argument("audio")
    s.add_argument("--t0", required=True, help="seconds: segment 0's start[,the second over's start]")
    s.add_argument("--split-seg", type=int, default=0)
    s.add_argument("--json")
    s.add_argument("--pairs", action="store_true")
    a = ap.parse_args(argv)
    import soundfile as sf
    if a.cmd == "wav":
        x = make_pairs() if a.pairs else make()
        if a.lead > 0:
            # the runner's iqslice centres its 8 kHz 2 kHz over the capture's strongest line: a long
            # lowest tone first makes that line the band's low end (without it run mini-tone1's
            # slice sat on the 2400 Hz tone and cut the 400 Hz row off)
            t = np.arange(int(a.lead * FS)) / FS
            x = np.r_[0.8 * _window(a.lead, FS) * np.sin(2 * np.pi * TONES_HZ[0] * t), np.zeros(int(GAP_S * FS)), x]
        sf.write(a.out, x, FS)
        print("%s: %d segments, %.2f s (segment 0 at %.2f s)" % (
            a.out, len(PAIRS) if a.pairs else len(segments()), len(x) / FS, a.lead + GAP_S if a.lead > 0 else 0.0))
        return 0
    y, fs = sf.read(a.audio)
    t0s = [float(v) for v in a.t0.split(",")]
    rows = score_pairs(y, fs, t0s, a.split_seg) if a.pairs else score(y, fs, t0s, a.split_seg)
    print(table_pairs(rows) if a.pairs else table(rows))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(rows, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
