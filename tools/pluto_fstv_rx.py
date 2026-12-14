#!/usr/bin/env python3
"""The reference FSTV receiver (docs/uv5rmini-fstv-plan.md): complex IQ of a tools/pluto_fstv.py
picture (the Pluto's own RX for pluto_bench fstv --check, or the Mini's raw 6 MS/s tap) ->
sync statistics and the picture as a PNG. Numpy only; the Mini's on-radio demodulator
(radios/uv5rmini/mod/fstv_core.h) is checked against what this one sees.

    python3 tools/pluto_pluto_fstv_rx.py CAP --fs 4000000 [--format cs16|cf32] [--mode am|vsb|nbfm]
                             [--carrier-hz F] [--png OUT.png] [--json OUT.json]

CAP is int16 interleaved IQ (cs16, iio_readdev's) or complex64 (cf32). --carrier-hz: where the
picture's carrier sits in the capture (the Mini's tap puts it +1.5 MHz above its LO).
SPDX-License-Identifier: MIT
"""
import argparse
import json
import os
import struct
import sys
import zlib

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pluto_fstv as fc  # noqa: E402

PASS_BW = 1_400_000.0          # the receive low-pass: the video's 1.25 MHz and a little
H_US = (3.5, 6.0)              # a pulse this wide is an H-sync
EQ_US = (1.5, 3.2)
BROAD_US = (20.0, 30.0)
SNAP_US = 1.5                  # an active line's start moves to an H-sync found this near


def shift(z, fs, carrier_hz):
    if not carrier_hz:
        return z
    n = np.arange(len(z))
    return z * np.exp(-2j * np.pi * carrier_hz / fs * n)


def fir(z, h):
    n = len(z) + len(h) - 1
    m = 1 << (n - 1).bit_length()
    y = np.fft.ifft(np.fft.fft(z, m) * np.fft.fft(h, m))[:n]
    return y[len(h) // 2: len(h) // 2 + len(z)]


def detect_iq(z, fs, carrier_hz=0.0):
    """shift carrier to 0 Hz and low-pass to PASS_BW"""
    return fir(shift(np.asarray(z, np.complex128), fs, carrier_hz),
               fc.lowpass(int(round(41 * fs / 4e6)) | 1, PASS_BW, fs))


def detect(z, fs, mode="am", carrier_hz=0.0):
    """IQ -> y, larger toward sync tip (the AM envelope, or minus the FM discriminator)"""
    zf = detect_iq(z, fs, carrier_hz)
    if mode in ("am", "vsb", "color"):
        return np.abs(zf)
    d = np.angle(zf[1:] * np.conj(zf[:-1])) * fs / (2 * np.pi)
    return -np.concatenate([d[:1], d])


def runs(mask):
    """(start, length) of each run of True"""
    m = np.concatenate([[False], np.asarray(mask, bool), [False]])
    e = np.flatnonzero(np.diff(m.astype(np.int8)))
    return e[0::2], e[1::2] - e[0::2]


def smooth(y, n):
    if n <= 1:
        return y
    c = np.cumsum(np.concatenate([[0.0], y]))
    out = (c[n:] - c[:-n]) / n
    return np.concatenate([np.full(n // 2, out[0]), out, np.full(len(y) - len(out) - n // 2, out[-1])])


def pulses(y, fs, slice_):
    st, ln = runs(y > slice_)
    us = ln / fs * 1e6
    return {
        "h": st[(us >= H_US[0]) & (us <= H_US[1])],
        "eq": st[(us >= EQ_US[0]) & (us <= EQ_US[1])],
        "broad": st[(us >= BROAD_US[0]) & (us <= BROAD_US[1])],
    }


def levels(y, fs, h_edges):
    """sync tip and blanking, read where the H-syncs say they are"""
    n_sync = int(3.0e-6 * fs)
    a, b = int(5.5e-6 * fs), int(8.5e-6 * fs)
    e = h_edges[(h_edges + b) < len(y)]
    if len(e) < 4:
        return None, None
    tip = float(np.median([y[k + int(0.8e-6 * fs): k + n_sync].mean() for k in e]))
    blank = float(np.median([y[k + a: k + b].mean() for k in e]))
    return tip, blank


def _coherent_field(zf, fs, line1, period):
    """de-rotate a filtered complex field using its Q=0 sync+back-porch windows (0.7..7.5 us)"""
    i0 = max(0, int(np.floor(line1)))
    i1 = min(len(zf), int(np.ceil(line1 + fc.LINES * period)))
    seg = zf[i0:i1]
    a, b = int(0.7e-6 * fs), int(7.5e-6 * fs)
    ph_t, ph_z = [], []
    for ln in range(10, fc.LINES + 1):
        s = int(round(line1 + (ln - 1) * period)) - i0
        if s + a >= 0 and s + b <= len(seg):
            ph_t.append(s + 0.5 * (a + b))
            ph_z.append(seg[s + a: s + b].mean())
    ph_t = np.asarray(ph_t, float)
    ph_z = np.asarray(ph_z, np.complex128)
    ang = np.unwrap(np.angle(ph_z))
    dph, ph0 = np.polyfit(ph_t, ang, 1)
    n = np.arange(len(seg), dtype=float)
    return i0, seg * np.exp(-1j * (ph0 + dph * n))


def receive(z, fs, mode="am", carrier_hz=0.0):
    """-> dict: the picture (120 x 128 uint8, or 120 x 128 x 3 RGB for mode='color', the fields
    averaged, or None), and the sync's statistics: lines (H-syncs seen), line_us (their period),
    jitter_us, vsyncs, fields, lock (share of the fields' picture lines with their H-sync where the
    flywheel put it), tip, blank, bars (the eight bars' grey, for monotonicity), color_bars (mean
    RGB per bar when mode='color')"""
    zf = detect_iq(z, fs, carrier_hz)
    if mode in ("am", "vsb", "color"):
        y = np.abs(zf)
    else:
        d = np.angle(zf[1:] * np.conj(zf[:-1])) * fs / (2 * np.pi)
        y = -np.concatenate([d[:1], d])
    ys = smooth(y, max(1, int(round(0.5e-6 * fs))))
    lo, hi = np.percentile(ys, 2), np.percentile(ys, 99.7)
    p = pulses(ys, fs, lo + 0.85 * (hi - lo))
    tip, blank = levels(ys, fs, p["h"])
    if tip is not None and tip > blank:
        p = pulses(ys, fs, 0.5 * (tip + blank))
        tip, blank = levels(ys, fs, p["h"])
    out = {"samples": len(y), "fs": fs, "mode": mode, "lines": int(len(p["h"])), "vsyncs": 0, "fields": 0,
           "line_us": None, "jitter_us": None, "lock": 0.0, "tip": tip, "blank": blank, "bars": None,
           "color_bars": None, "picture": None}
    if tip is None or tip <= blank or len(p["h"]) < 8:
        return out
    d = np.diff(p["h"]) / fs * 1e6
    near = d[np.abs(d - fc.LINE_US) < 1.0]
    line = float(np.median(near)) if len(near) else fc.LINE_US
    out["line_us"] = line
    period = line * 1e-6 * fs
    if len(near) > 2:
        k = np.round((p["h"] - p["h"][0]) / period)
        resid = (p["h"] - p["h"][0]) - k * period
        resid -= np.median(resid)
        out["jitter_us"] = float(np.std(resid[np.abs(resid) < 0.2 * period]) / fs * 1e6)
    # V-sync: the first broad pulse after a gap of more than a line (read from a heavier
    # smoothing, so noise does not split it); it starts line 4. Its estimate is then put on the
    # H-syncs' lattice, which hundreds of edges fix far better than one pulse
    yb = smooth(y, max(1, int(round(4e-6 * fs))))
    st, ln = runs(yb > 0.5 * (tip + blank))
    us = ln / fs * 1e6
    b = st[(us >= 15.0) & (us <= 34.0)]
    k = np.round((p["h"] - p["h"][0]) / period)
    resid = (p["h"] - p["h"][0]) - k * period
    phase = p["h"][0] + float(np.median(resid))
    firsts = [phase + round((int(x) - phase) / period) * period
              for i, x in enumerate(b) if i == 0 or x - b[i - 1] > 2 * period]
    out["vsyncs"] = len(firsts)
    # the picture: each field whose 262 lines are all in the capture
    to_gray = 255.0 / (fc.BLACK - fc.WHITE)
    acc = np.zeros((fc.H, fc.W))
    acc_cb = np.zeros((fc.H, fc.W))
    acc_cr = np.zeros((fc.H, fc.W))
    got, want = 0, 0
    act0, act_n = fc.ACTIVE_AT_US * 1e-6 * fs, fc.ACTIVE_US * 1e-6 * fs
    edges = np.sort(p["h"])
    for v in firsts:
        line1 = v - 3 * period
        if line1 < 0 or line1 + fc.LINES * period > len(y):
            continue
        if mode == "color":
            i0, zb = _coherent_field(zf, fs, line1, period)
            yi, yq = np.real(zb), np.imag(zb)
            ftip, fblank = levels(yi, fs, edges[(edges >= i0) & (edges < i0 + len(yi))] - i0)
            if ftip is None or ftip <= fblank:
                ftip, fblank = tip, blank
            peak = (ftip - fblank) / (fc.SYNC - fc.BLANK)
            img = np.zeros((fc.LAST_ACTIVE - fc.FIRST_ACTIVE + 1, fc.W))
            cb_f = np.zeros((fc.H, fc.W))
            cr_f = np.zeros((fc.H, fc.W))
            idx = np.arange(len(yi))
            for i, ln in enumerate(range(fc.FIRST_ACTIVE, fc.LAST_ACTIVE + 1)):
                s = line1 + (ln - 1) * period
                j = np.searchsorted(edges, s)
                cand = [edges[c] for c in (j - 1, j) if 0 <= c < len(edges)]
                want += 1
                if cand:
                    c = min(cand, key=lambda e: abs(e - s))
                    if abs(c - s) <= SNAP_US * 1e-6 * fs:
                        s, got = c, got + 1
                x = (s - i0) + act0 + (np.arange(fc.W) + 0.5) * act_n / fc.W
                a = np.interp(x, idx, yi)
                norm = fc.BLANK + (a - fblank) * (fc.SYNC - fc.BLANK) / (ftip - fblank)
                img[i] = (fc.BLACK - norm) * to_gray
                q = np.interp(x, idx, yq) / (peak * fc.CHROMA_GAIN)
                if i & 1:
                    cr_f[i // 2] = q
                else:
                    cb_f[i // 2] = q
            acc += img.reshape(fc.H, 2, fc.W).mean(axis=1)
            acc_cb += cb_f
            acc_cr += cr_f
        else:
            img = np.zeros((fc.LAST_ACTIVE - fc.FIRST_ACTIVE + 1, fc.W))
            for i, ln in enumerate(range(fc.FIRST_ACTIVE, fc.LAST_ACTIVE + 1)):
                s = line1 + (ln - 1) * period
                j = np.searchsorted(edges, s)
                cand = [edges[c] for c in (j - 1, j) if 0 <= c < len(edges)]
                want += 1
                if cand:
                    c = min(cand, key=lambda e: abs(e - s))
                    if abs(c - s) <= SNAP_US * 1e-6 * fs:
                        s, got = c, got + 1
                x = s + act0 + (np.arange(fc.W) + 0.5) * act_n / fc.W
                a = np.interp(x, np.arange(len(y)), y)
                norm = fc.BLANK + (a - blank) * (fc.SYNC - fc.BLANK) / (tip - blank)   # back into the card's units
                img[i] = (fc.BLACK - norm) * to_gray
            acc += img.reshape(fc.H, 2, fc.W).mean(axis=1)
        out["fields"] += 1
    if out["fields"]:
        nf = out["fields"]
        out["lock"] = got / want
        if mode == "color":
            pic_y = np.clip(acc / nf, 0, 255)
            rgb = fc.ycbcr_to_rgb(pic_y, acc_cb / nf, acc_cr / nf)
            out["picture"] = rgb
            out["bars"] = [int(pic_y[4:26, 16 * k + 4: 16 * k + 12].mean()) for k in range(8)]
            out["color_bars"] = [[int(rgb[4:26, 16 * k + 4: 16 * k + 12, ch].mean()) for ch in range(3)]
                                 for k in range(8)]
        else:
            pic = np.clip(acc / nf, 0, 255).astype(np.uint8)
            out["picture"] = pic
            out["bars"] = [int(pic[4:26, 16 * k + 4: 16 * k + 12].mean()) for k in range(8)]
    return out


def write_png(path, img, scale=1):
    """a grey (2-D) or RGB (3-D) PNG (uint8), each pixel scale x scale"""
    a = np.asarray(img, np.uint8)
    if scale > 1:
        a = a.repeat(scale, 0).repeat(scale, 1)
    if a.ndim == 2:
        h, w, ctype = a.shape[0], a.shape[1], 0
    elif a.ndim == 3 and a.shape[2] == 3:
        h, w, ctype = a.shape[0], a.shape[1], 2
    else:
        raise ValueError(f"write_png expects HxW or HxWx3, not {a.shape}")
    raw = b"".join(b"\x00" + a[r].tobytes() for r in range(h))

    def chunk(kind, data):
        c = kind + data
        return struct.pack(">I", len(data)) + c + struct.pack(">I", zlib.crc32(c) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, ctype, 0, 0, 0)) + \
        chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(png)


def summary(r):
    def f(v, fmt):
        return "-" if v is None else format(v, fmt)
    return (f"fstv rx: {r['samples'] / r['fs'] * 1e3:.1f} ms, {r['lines']} H-syncs, line {f(r['line_us'], '.3f')} us,"
            f" jitter {f(r['jitter_us'], '.3f')} us, {r['vsyncs']} V-syncs, {r['fields']} fields,"
            f" lock {100 * r['lock']:.0f}%, bars {r['bars']}")


def read_iq(path, fmt):
    if fmt == "cf32":
        return np.fromfile(path, np.complex64)
    x = np.fromfile(path, np.int16).astype(np.float32)
    return x[0::2] + 1j * x[1::2]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cap")
    ap.add_argument("--fs", type=float, required=True)
    ap.add_argument("--format", choices=("cs16", "cf32"), default="cs16")
    ap.add_argument("--mode", choices=fc.MODES, default="am")
    ap.add_argument("--carrier-hz", type=float, default=0.0)
    ap.add_argument("--png")
    ap.add_argument("--json")
    a = ap.parse_args(argv)
    r = receive(read_iq(a.cap, a.format), a.fs, a.mode, a.carrier_hz)
    print(summary(r))
    if a.png and r["picture"] is not None:
        write_png(a.png, r["picture"], 2)
    if a.json:
        with open(a.json, "w") as f:
            json.dump({k: v for k, v in r.items() if k != "picture"}, f, indent=1)
    return 0 if r["fields"] else 1


if __name__ == "__main__":
    sys.exit(main())
