#!/usr/bin/env python3
"""mini_ft8seq: the REG_51 writes that send an FT8 (or WSPR) frame from the UV-5R Mini's carrier,
for mod/cdcss_ft8.c (docs/bk-ssb-test-plan.md Stage 3a, on the path Stage 2a found on the Mini).

With an all-ones CDCSS word primed, REG_51 = 0xA000 | g moves the BK4829's carrier up by an
amount that grows with the 7-bit gain g, and 0x8000 | g down (measured on the bench,
mini-cdcss2c and mini-cdcurve*): in USB a carrier f above the dial is a tone f, so a single-tone
mode needs only those writes. The steps are uneven and a few Hz at best, and the path has a
low-pass between 100 and 300 Hz, so each write picks one of the two gains either side of the
wanted frequency by first-order error feedback: the low-pass averages the dither and the mean
over a symbol lands on the tone (as c/common/tone_fsk.c does with PLL steps).

  mini_ft8seq.py CAL.json OUT.h [--text "CQ AG7EW CN87"] [--mode ft8|wspr] [--base HZ]
                 [--writes N]

CAL.json: {"pos": [[g, Hz], ...], "neg": [[g, Hz], ...]}, the measured carrier offset for gains
(0..127) with bit 13 set (pos) and clear (neg), Hz from the carrier with REG_51 = 0. Gains in
between are interpolated. --base: tone 0's offset from the plain carrier (default: the
middle of the steepest-free stretch the table offers for the frame's span, printed). OUT.h:
static const uint8_t CF_SEQ[] (bit 7 set = 0xA000 | g, clear = 0x8000 | g), CF_N, CF_WRITES (a
second), CF_BASE_HZ, CF_TEXT. Numpy only. SPDX-License-Identifier: MIT"""
import argparse
import json
import math
import os
import sys

import numpy as np

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
sys.path.insert(0, ROOT)

MODES = {
    # tones, spacing Hz, symbol s, GFSK BT (0 = plain FSK)
    "ft8": (
        8,
        6.25,
        0.16,
        2.0,
    ),
    "wspr": (
        4,
        12000.0 / 8192.0,
        8192.0 / 12000.0,
        0.0,
    ),
}


def table(cal):
    """sorted (Hz, code) of every gain the calibration covers, interpolated between its points;
    code = 0x80 | g for the pos side, g for the neg side"""
    out = []
    for side, flag in (("pos", 0x80), ("neg", 0x00)):
        pts = sorted(cal.get(side, []))
        if len(pts) < 2:
            continue
        g = np.array([p[0] for p in pts], float)
        hz = np.array([p[1] for p in pts], float)
        for k in range(int(g[0]), int(g[-1]) + 1):
            out.append((float(np.interp(k, g, hz)), flag | k))
    out.sort()
    return out


def tones_of(mode, text):
    if mode == "ft8":
        from sim.k6digi import ft8ref
        return list(ft8ref.encode(text)[1])
    from sim.k6digi import wsprref
    return list(wsprref.encode(text))


def wanted(tones, spacing, sym, bt, writes, base):
    """mean frequency (Hz from the plain carrier) over each write's interval"""
    n = int(math.ceil(len(tones) * sym * writes))
    t = (np.arange(n * 8) + 0.5) / (writes * 8)                # 8 points a write, then averaged
    k = np.clip((t / sym).astype(int), 0, len(tones) - 1)
    f = np.array(tones, float)[k] * spacing
    if bt > 0:                                                    # GFSK: each step through erf
        from math import erf
        c = math.pi * math.sqrt(2.0 / math.log(2.0)) * bt
        f = np.full_like(t, tones[0] * spacing)
        for i in range(1, len(tones)):
            d = (tones[i] - tones[i - 1]) * spacing
            x = (t - i * sym) / sym
            f += d * 0.5 * (1.0 + np.vectorize(erf)(c * x))
    return base + f.reshape(n, 8).mean(axis=1)


def pick_base(tab, span):
    """tone 0's offset: the stretch of span Hz with the smallest largest gap between gains"""
    hz = np.array([h for h, _ in tab])
    best = None
    for lo in np.arange(hz[0], hz[-1] - span, 5.0):
        inside = hz[(hz >= lo - 1) & (hz <= lo + span + 1)]
        if len(inside) < 3:
            continue
        gap = float(np.max(np.diff(inside)))
        if best is None or gap < best[0] - 0.5:
            best = (gap, float(lo))
    if best is None:
        raise SystemExit("the calibration has no stretch wide enough")
    return best[1] + 2.0, best[0]


def dither(f, tab):
    """first-order error feedback over the table's gains: -> codes, the Hz each gives"""
    hz = np.array([h for h, _ in tab])
    codes, got, acc = [], [], 0.0
    for want in f:
        aim = want + acc
        i = int(np.clip(np.searchsorted(hz, aim), 1, len(hz) - 1))
        j = i if abs(hz[i] - aim) < abs(hz[i - 1] - aim) else i - 1
        codes.append(tab[j][1])
        got.append(hz[j])
        acc += want - hz[j]
    return codes, np.array(got)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cal")
    ap.add_argument("out")
    ap.add_argument("--text", default="CQ AG7EW CN87")
    ap.add_argument("--mode", choices=sorted(MODES), default="ft8")
    ap.add_argument("--base", type=float, default=None)
    ap.add_argument("--writes", type=float, default=500.0, help="REG_51 writes a second (the bus takes ~270 us each)")
    a = ap.parse_args(argv)
    if "AG7EW" not in a.text:
        raise SystemExit("the message must carry AG7EW")
    with open(a.cal) as fh:
        tab = table(json.load(fh))
    ntones, spacing, sym, bt = MODES[a.mode]
    span = (ntones - 1) * spacing
    base, gap = (a.base, None) if a.base is not None else pick_base(tab, span)
    tones = tones_of(a.mode, a.text)
    f = wanted(tones, spacing, sym, bt, a.writes, base)
    codes, got = dither(f, tab)
    per = int(round(sym * a.writes))
    sym_err = [abs(float(np.mean(got[i * per:(i + 1) * per] - f[i * per:(i + 1) * per])))
               for i in range(len(tones))]
    with open(a.out, "w") as fh:
        fh.write(f"/* written by radios/uv5rmini/tools/mini_ft8seq.py: {a.mode} \"{a.text}\", tone 0 at "
                 f"{base:.1f} Hz over the plain carrier, {a.writes:g} writes a second. SPDX-License-Identifier: MIT */\n")
        fh.write(f"#define CF_TEXT \"{a.text}\"\n#define CF_N {len(codes)}u\n#define CF_WRITES {int(a.writes)}u\n")
        fh.write(f"#define CF_BASE_HZ {int(round(base))}\n")
        fh.write("static const uint8_t CF_SEQ[CF_N] = {\n")
        for i in range(0, len(codes), 24):
            fh.write("  " + ", ".join(f"0x{c:02X}" for c in codes[i:i + 24]) + ",\n")
        fh.write("};\n")
    print(f"{a.out}: {a.mode} {len(tones)} symbols, {len(codes)} writes ({len(codes) / a.writes:.2f} s), tone 0 at "
          f"{base:.1f} Hz" + (f" (largest gain step there {gap:.1f} Hz)" if gap is not None else "")
          + f", worst symbol mean error {max(sym_err):.2f} Hz")
    return 0


if __name__ == "__main__":
    sys.exit(main())
