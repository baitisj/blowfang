#!/usr/bin/env python3
"""bench_carrier: where a carrier sits, moment by moment, in a Pluto IQ capture, measured on hamlet
(the runner's decode step, DECODERS "carrier" in bench_runner.py), so the IQ never has to leave
hamlet.

  bench_carrier.py IN.cf32 OUT.json     IN: pluto_bench rx OUT.cf32 (complex64 at 240 kS/s, its
                                        .json beside it). Prints a summary and writes OUT.json

For transmitters that move their carrier by register writes (docs/bk-ssb-test-plan.md: the
BK4829's all-ones CDCSS with REG_51's gain, or REG_40) the questions are how far each write moves
the carrier, whether it stays there (droop), and how fast it follows (the modulation's
bandwidth). So the strongest line is found, moved to 0 Hz and kept to +-BW_HZ, and the FM
discriminator (the carrier's instantaneous frequency) is read at FS_OUT. OUT.json holds:
  - "carrier_hz": the strongest line, from the capture's centre (the Pluto's LO); every frequency
    below is from there too
  - "trace": [t s, frequency Hz, level dBFS] every TRACE_S where the carrier is up (level 20 dB
    over the capture's floor): the mean frequency over the slot (a step's size, droop and settling)
  - "win": [t s, mean Hz, p-p Hz, tone Hz, tone Hz peak] every WIN_S with the carrier up: the
    spread of the instantaneous frequency (2nd to 98th percentile) and the strongest tone in it,
    10 Hz to BW_HZ, with its peak deviation (a square wave toggled between two carrier places
    shows its fundamental at 4/pi times half the step; that against the toggle rate is the
    modulation's frequency response)
  - "floor_dbfs", "seconds", "fs", "hz" (the capture's LO)
Receive only; numpy and scipy, as tools/pluto_bench.py. SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np

FS_IN = 240_000           # pluto_bench IQ_FS_SAVE, when the capture's .json does not say
FS_OUT = 24_000
BW_HZ = 6000.0
TRACE_S = 0.01
WIN_S = 0.05
UP_DB = 20.0
MIN_TONE_HZ = 10.0


def read_cap(path):
    iq = np.fromfile(path, np.complex64)
    try:
        with open(path + ".json") as f:
            meta = json.load(f)
    except (OSError, ValueError):
        meta = {}
    return iq, meta


def strongest_line(iq, fs, nfft=1 << 16):
    """the strongest line's frequency (Hz from the centre), from averaged power spectra"""
    n = len(iq) // nfft
    if n == 0:
        nfft, n = 1 << int(np.log2(max(len(iq), 2))), 1
    w = np.hanning(nfft)
    p = np.zeros(nfft)
    step = max(1, n // 64)
    for k in range(0, n, step):
        p += np.abs(np.fft.fft(iq[k * nfft:(k + 1) * nfft] * w)) ** 2
    p = np.fft.fftshift(p)
    f = np.fft.fftshift(np.fft.fftfreq(nfft, 1.0 / fs))
    p[np.abs(f) < 500.0] = 0.0                  # the Pluto's own DC and LO leak
    k = int(np.argmax(p))
    if 0 < k < nfft - 1:                        # parabolic peak
        a, b, c = np.log(p[k - 1:k + 2] + 1e-30)
        d = 0.5 * (a - c) / (a - 2 * b + c) if a - 2 * b + c else 0.0
    else:
        d = 0.0
    return float(f[k] + d * fs / nfft)


def analyse(iq, fs):
    from scipy.signal import butter, resample_poly, sosfiltfilt
    car = strongest_line(iq, fs)
    dec = max(1, int(round(fs / FS_OUT)))
    parts, step = [], 1 << 20                   # mixed to 0 Hz and decimated a piece at a time
    for k in range(0, len(iq), step):
        t = (np.arange(k, min(k + step, len(iq))) / fs)
        parts.append((iq[k:k + step] * np.exp(-2j * np.pi * car * t)).astype(np.complex64))
    bb = resample_poly(np.concatenate(parts), 1, dec) if dec > 1 else np.concatenate(parts)
    fo = fs / dec
    bb = sosfiltfilt(butter(6, BW_HZ, fs=fo, output="sos"), bb)
    inst = np.angle(bb[1:] * np.conj(bb[:-1])) * fo / (2 * np.pi)
    inst = np.concatenate([inst[:1], inst])

    n = int(TRACE_S * fo)
    m = len(bb) // n
    lv = np.array([10 * np.log10(np.mean(np.abs(bb[i * n:(i + 1) * n]) ** 2) + 1e-24) for i in range(m)])
    floor = float(np.percentile(lv, 10)) if m else 0.0
    trace = []
    for i in range(m):
        if lv[i] < floor + UP_DB:
            continue
        s = bb[i * n:(i + 1) * n]
        f = np.angle(np.sum(s[1:] * np.conj(s[:-1]))) * fo / (2 * np.pi)
        trace.append([round(i * TRACE_S, 3), round(car + float(f), 2), round(float(lv[i]), 1)])

    wn = int(WIN_S * fo)
    win = []
    hann = np.hanning(wn)
    fr = np.fft.rfftfreq(wn, 1.0 / fo)
    band = (fr >= MIN_TONE_HZ) & (fr <= BW_HZ)
    for i in range(len(bb) // wn):
        sl = slice(i * wn, (i + 1) * wn)
        if 10 * np.log10(np.mean(np.abs(bb[sl]) ** 2) + 1e-24) < floor + UP_DB:
            continue
        x = inst[sl]
        lo, hi = np.percentile(x, [2, 98])
        spec = np.abs(np.fft.rfft((x - np.mean(x)) * hann)) * 2 / np.sum(hann)
        k = int(np.argmax(np.where(band, spec, 0)))
        win.append([round(i * WIN_S, 3), round(car + float(np.mean(x)), 1), round(float(hi - lo), 1),
                    round(float(fr[k]), 1), round(float(spec[k]), 1)])
    return {"carrier_hz": round(car, 2), "floor_dbfs": round(floor, 1), "trace": trace, "win": win}


def main(argv):
    if len(argv) != 3:
        print(__doc__.split("\n\n")[1])
        return 2
    iq, meta = read_cap(argv[1])
    fs = int(meta.get("fs", FS_IN))
    out = {"hz": meta.get("hz"), "fs": fs, "seconds": round(len(iq) / fs, 3)}
    out.update(analyse(iq, fs))
    with open(argv[2], "w") as f:
        json.dump(out, f, separators=(",", ":"))
    tr = out["trace"]
    up = len(tr) * TRACE_S
    print(f"{os.path.basename(argv[1])}: {out['seconds']:.1f} s, carrier {out['carrier_hz']:+.1f} Hz from "
          f"{out['hz']}, up {up:.1f} s, floor {out['floor_dbfs']:.1f} dBFS, {len(tr)} trace points, "
          f"{len(out['win'])} windows")
    if tr:
        f = np.array([p[1] for p in tr])
        print(f"carrier places: {np.min(f):+.1f} .. {np.max(f):+.1f} Hz, level {max(p[2] for p in tr):.1f} dBFS at most")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
