#!/usr/bin/env python3
"""Fit the K6 PA loop's model to a Pluto slice of the PA probe (c/k6/mod/usbtx.h -D UV_TX_LADDER=5):

  k6_pa_fit.py SLICE.json OUT.json [APCS]      SLICE: the runner's iqslice of the over
                                               APCS: the probe's 16 targets, comma separated

Tyler F. Carr's method and model (flux_radio tools/ssb_bench/pa_fit.py and tools/ssb_paon_model.py,
MIT), read from our 8 kHz slice instead of his RTL-SDR's file: output level = driver code level +
gate bias gain b (dB); the loop drives b until the PA current, a curve of level and b, meets the
APC target after a first-order filter (time constant ts):
  s' = (APC - s) / ts      b' = g (s - I(level + b) - kb b), g = gu going up, gd going down
The probe's steps are 500 us; the slice's samples 125 us. Writes ts, gu, gd, kb, G, KN, m (the
curve: the APC target that holds each level KN, dB re the top target's), lv (each code's level).
SPDX-License-Identifier: MIT"""
import base64
import json
import os
import sys

import numpy as np
from scipy.optimize import least_squares

FS = 8000
N = 8000                                   # steps
STEP = 4                                   # slice samples a step
APCS = [40, 48, 54, 58, 62, 66, 70, 76, 82, 90, 100, 112, 126, 140, 155, 170]
# Tyler's 0x4819 driver code levels (ssb_paon_gen.py ORANGE), the probe's 11, as the fit's start
LV0 = np.array([0, -3.4, -7.2, -9, -11.6, -13.9, -19.5, -20.9, -23.8, -27, -33.7])
OFFSET = float(os.environ.get("PA_OFFSET", "0"))     # slice samples, for a look at the timing
KN = np.array([-45, -38, -31, -25, -20, -15, -11, -8, -5.5, -3.5, -2, -1, 0, 2.])


def sequence(apcs, n=N):
    """the probe's (APC, code index) a step: Tyler's ssb_pa_dyn.c"""
    m, x, ha, hc, av, cc = 0xFFFFFFFF, 2463534242, 0, 0, 0, 0
    a, k = np.empty(n), np.empty(n, int)
    for i in range(n):
        x ^= (x << 13) & m
        x ^= x >> 17
        x ^= (x << 5) & m
        if not ha:
            av, ha = apcs[x & 15], 8 + (x >> 4 & 31)
        if not hc:
            cc = x >> 12 & 15
            cc = cc - 11 if cc > 10 else cc
            hc = 1 + (x >> 16 & 7)
        ha, hc = ha - 1, hc - 1
        a[i], k[i] = av, cc
    return a, k


def load(path):
    j = json.load(open(path))
    b = np.frombuffer(base64.b64decode(j["iq"]), np.int8).astype(float)
    return j, (b[0::2] + 1j * b[1::2]) * j["scale"] / 127


def first_mark(pw):
    """the first marker burst: 20 ms up (a CW element is 40 or 120 ms), with the second one 4.08 s
    after it (20 ms, 30 ms down, the 8000 steps, 30 ms down)"""
    sm = np.convolve(pw, np.ones(16) / 16, "same")
    up = sm > sm.max() / 1000              # the PA climbs from off: the marks come up slowly
    edges = np.flatnonzero(np.diff(up.astype(int)))
    starts, ends = edges[up[edges + 1]] + 1, edges[~up[edges + 1]] + 1
    marks = [st for st in starts if len(ends[ends > st]) and 0.006 * FS <= ends[ends > st][0] - st <= 0.03 * FS]
    for m in marks:
        if any(abs(m2 - m - 4.08 * FS) <= 0.01 * FS for m2 in marks):
            return m, ends[ends > m][0]
    raise SystemExit("no marker bursts 4.08 s apart (found %d bursts of about 20 ms)" % len(marks))


def fit(path, apcs=APCS):
    j, z = load(path)
    pw = np.abs(z) ** 2
    # Timing from the first marker's end: PACTL going off takes the carrier down at once, where the
    # climb at its start is the loop's own (from APC 0 it shows only after about 10 ms). Aligning on
    # a smoothed copy of the APC instead (as pa_fit.py does) made the loop look 3-4 ms faster here.
    m0, fall = first_mark(pw)
    L = 10 * np.log10(pw + 1e-14)
    peak = L[m0:fall].max()
    fall = m0 + int(np.flatnonzero(L[m0:fall + 16] > peak - 3)[-1]) + 1     # the last sample near the top
    a, k = sequence(apcs)
    cs = np.r_[0, np.cumsum(pw)]
    # the slice is int8: a step under about -42 dB reads 0, so the floor is the quantizing step's
    noise = max(np.median(pw[: max(m0 - FS // 10, FS // 20)]), (j["scale"] / 127) ** 2 / 4)

    def meas(o):
        e = (fall + FS * 0.03 + o + np.arange(N + 1) * STEP).astype(int)
        e = np.clip(e, 0, len(pw))
        return 10 * np.log10((cs[e[1:]] - cs[e[:-1]]) / STEP + 1e-14)

    g = np.zeros(N)
    v = a[0]
    for i in range(N):
        v += (a[i] - v) * .3
        g[i] = v
    o = int(OFFSET)
    c = np.corrcoef(np.maximum(meas(o), 10 * np.log10(noise + 1e-14)), np.log(g))[0, 1]
    print("marker %.4f-%.4f s in the slice, offset %+d samples, corr with the smoothed APC %.3f" % (
        m0 / FS + j["t0"], fall / FS + j["t0"], o, c))
    D = np.maximum(meas(o), 10 * np.log10(noise))
    dt = STEP / FS * 1000                       # ms a step
    C, B = 200, 60

    def ch(v):
        return np.stack([v[max(i - B, 0):max(i - B, 0) + C + B] for i in range(0, N, C)])
    AC, DB, K = ch(a), ch(D), ch(k)
    keep = np.ones(AC.shape, bool)
    keep[1:, :B] = False
    keep[0, C:] = False
    top, n = max(apcs), len(KN)

    def curve(p):
        return top - np.r_[np.cumsum(p[5:5 + n - 1][::-1])[::-1], 0] + p[5 + n - 2]

    def sim(p):
        ts, gu, gd, kb, G = p[:5]
        mm = curve(p)
        lv = np.r_[0, p[5 + n - 1:]][K]
        s = AC[:, 0].copy()
        b = np.interp(s, mm, KN) - lv[:, 0]
        out = np.empty(AC.shape)
        h = dt / 4
        al = 1 - np.exp(-h / ts)
        for i in range(AC.shape[1]):
            acc = 0
            for _ in range(4):
                s += (AC[:, i] - s) * al
                e = s - np.interp(lv[:, i] + b, KN, mm) - kb * b
                b = np.clip(b + h * np.where(e > 0, gu, gd) * e, -60, 60)
                acc = acc + 10 ** ((lv[:, i] + b) / 10)
            out[:, i] = 10 * np.log10(acc / 4)
        return out + G

    def cost(p):
        r = 10 * np.log10(10 ** (sim(p) / 10) + noise) - DB
        return np.r_[r[keep] / 3, (p[5 + n - 1:] - LV0[1:]) / 15, p[3] * 2]
    d0 = np.array([1, 2, 3, 4, 5, 8, 8, 12, 14, 16, 20, 20, 30.])
    p0 = np.r_[1.4, .5, .5, .05, np.percentile(D, 98), d0[:n - 1], LV0[1:]]
    lo = np.r_[.1, .005, .005, -.5, p0[4] - 8, [.02] * (n - 1), [-45] * 10]
    hi = np.r_[8, 8, 8, 3, p0[4] + 8, [90] * (n - 1), [6] * 10]
    q = least_squares(cost, p0, bounds=(lo, hi), loss="soft_l1", diff_step=1e-4, max_nfev=60,
                      x_scale=np.r_[1, .2, .2, .2, 2, [4] * (n - 1), [3] * 10])
    p = q.x
    R = (10 * np.log10(10 ** (sim(p) / 10) + noise) - DB)[keep]
    print("miss rms %.2f dB, median %.2f" % (np.sqrt(np.mean(R ** 2)), np.median(abs(R))))
    print("ts %.2f gu %.3f gd %.3f kb %.3f G %.1f" % tuple(p[:5]))
    print("m ", np.round(curve(p), 1).tolist())
    print("lv", np.round(p[5 + n - 1:], 1).tolist())
    return dict(ts=p[0], gu=p[1], gd=p[2], kb=p[3], G=p[4], KN=KN.tolist(), m=curve(p).tolist(),
                lv=[0] + p[5 + n - 1:].tolist(), miss_rms=float(np.sqrt(np.mean(R ** 2))))


if __name__ == "__main__":
    apcs = [int(v) for v in sys.argv[3].split(",")] if len(sys.argv) > 3 else APCS
    json.dump(fit(sys.argv[1], apcs), open(sys.argv[2], "w"), indent=1)
