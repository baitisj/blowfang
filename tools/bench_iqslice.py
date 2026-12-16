#!/usr/bin/env python3
"""bench_iqslice: a narrow, short slice of a Pluto IQ capture, made small enough to come back
through the bench inbox as text (the runner's decode step, DECODERS "iqslice" in
bench_runner.py). The inbox returns only small text files, so a capture otherwise never leaves
hamlet; this lets a thread demodulate a few seconds of a signal itself (USB, FM, its own modem)
without a new decoder for each.

  bench_iqslice.py IN.cf32 OUT.json     IN: pluto_bench rx OUT.cf32 (complex64 at 240 kS/s, its
                                        .json beside it). Prints a summary and writes OUT.json

The slice: the strongest line in the capture (a carrier, such as a CW ID's: bench_carrier's
strongest_line) plus CENTER_OVER_HZ is moved to 0 Hz, low-passed to +-BW_HZ and resampled to
FS_OUT; then the longest stretch where the signal is up (UP_DB over the floor, gaps under
GAP_S bridged), at most MAX_S, is kept. OUT.json holds
  - "line_hz": the strongest line, from the capture's centre (the Pluto's LO); "center_hz": the
    slice's 0 Hz, from the same centre (line_hz + CENTER_OVER_HZ)
  - "fs": FS_OUT, "t0": the slice's start in the capture (s), "n": samples
  - "scale": the int8 full scale (a sample is (I + jQ) * scale / 127)
  - "iq": base64 of n int8 pairs, I then Q
  - "floor_dbfs", "hz" (the capture's LO), "seconds" (the capture's)
At FS_OUT 8000 and MAX_S 20 that is 320 KB of samples, 427 KB of text: under the inbox's
512 KB a file. Receive only; numpy and scipy, as tools/pluto_bench.py. SPDX-License-Identifier: MIT"""
import base64
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench_carrier import FS_IN, read_cap, strongest_line  # noqa: E402

FS_OUT = 8000
CENTER_OVER_HZ = 2000.0   # the slice spans line - 2 kHz .. line + 6 kHz: a USB voice over the carrier
BW_HZ = 3900.0
MAX_S = 20.0
UP_DB = 15.0
GAP_S = 1.0
BLOCK_S = 0.05


def slice_iq(iq, fs):
    """-> (line Hz, centre Hz, start s, complex baseband at FS_OUT, floor dBFS)"""
    from scipy.signal import butter, resample_poly, sosfiltfilt
    line = strongest_line(iq, fs)
    cen = line + CENTER_OVER_HZ
    dec = int(round(fs / FS_OUT))
    parts, step = [], 1 << 20
    for k in range(0, len(iq), step):
        t = np.arange(k, min(k + step, len(iq))) / fs
        parts.append((iq[k:k + step] * np.exp(-2j * np.pi * cen * t)).astype(np.complex64))
    bb = np.concatenate(parts)
    bb = resample_poly(bb, 1, dec) if dec > 1 else bb
    sos = butter(8, BW_HZ, fs=FS_OUT, output="sos")
    bb = sosfiltfilt(sos, bb.real) + 1j * sosfiltfilt(sos, bb.imag)
    blk = max(1, int(FS_OUT * BLOCK_S))
    nb = len(bb) // blk
    pw = 10 * np.log10(np.mean(np.abs(bb[:nb * blk].reshape(nb, blk)) ** 2, axis=1) + 1e-30)
    floor = float(np.percentile(pw, 10)) if nb else -200.0
    up = pw > floor + UP_DB
    best, cur, gap = (0, 0), None, 0           # the longest run of up blocks, short gaps bridged
    for i, u in enumerate(up):
        if u:
            cur = (cur[0] if cur else i, i + 1)
            gap = 0
            if cur[1] - cur[0] > best[1] - best[0]:
                best = cur
        elif cur:
            gap += 1
            if gap * BLOCK_S > GAP_S:
                cur, gap = None, 0
    a, b = best[0] * blk, min(best[1] * blk, best[0] * blk + int(MAX_S * FS_OUT))
    return line, cen, a / FS_OUT, bb[a:b], floor


def pack(z):
    """complex -> (scale, base64 of int8 I, Q pairs)"""
    scale = float(np.max(np.abs(np.concatenate([z.real, z.imag])))) if len(z) else 1.0
    scale = scale or 1.0
    q = np.empty(2 * len(z), np.int8)
    q[0::2] = np.clip(np.round(z.real / scale * 127), -127, 127)
    q[1::2] = np.clip(np.round(z.imag / scale * 127), -127, 127)
    return scale, base64.b64encode(q.tobytes()).decode("ascii")


def unpack(d):
    """OUT.json's dict -> complex samples at d["fs"] (for the reader's side)"""
    q = np.frombuffer(base64.b64decode(d["iq"]), np.int8).astype(np.float32)
    return (q[0::2] + 1j * q[1::2]) * d["scale"] / 127.0


def main(argv):
    if len(argv) != 3:
        print(__doc__.split("\n\n")[1])
        return 2
    iq, meta = read_cap(argv[1])
    fs = float(meta.get("fs", FS_IN))
    line, cen, t0, z, floor = slice_iq(iq, fs)
    scale, b64 = pack(z)
    out = {"hz": meta.get("hz"), "seconds": round(len(iq) / fs, 3), "line_hz": round(line, 2),
           "center_hz": round(cen, 2), "fs": FS_OUT, "t0": round(t0, 3), "n": len(z),
           "scale": scale, "floor_dbfs": round(floor, 1), "iq": b64}
    with open(argv[2], "w") as f:
        json.dump(out, f)
    print(f"iqslice: line {line:+.1f} Hz, centre {cen:+.1f} Hz, {len(z) / FS_OUT:.2f} s from {t0:.2f} s,"
          f" {FS_OUT} S/s, {os.path.getsize(argv[2]) >> 10} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
