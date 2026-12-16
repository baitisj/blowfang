#!/usr/bin/env python3
"""bench_ft8usb: FT8 sent as a single moving carrier (an SSB-style FT8 transmitter), decoded from a
Pluto IQ capture on hamlet (the runner's decode step, DECODERS "ft8usb" in bench_runner.py).

  bench_ft8usb.py IN.cf32 OUT.json      IN: pluto_bench rx OUT.cf32 (complex64 at 240 kS/s, its
                                        .json beside it). Prints each decode and writes OUT.json

The transmitter's strongest line marks where it is; the dial (USB's suppressed carrier) is put
DIAL_UNDER Hz under it, the capture is made into USB audio at 12 kHz, and the K6's FT8 decoder
(sim/k6digi/ft8_wav.py, c/k6/ft8) reads it from a window starting every STEP_S (the bench sends
at no particular time of the minute), over LO_HZ..HI_HZ only. OUT.json: "dial_hz" (from the
capture's LO), "decodes": [{"start_s", "dt", "f0", "snr", "text"}], each text once at its best
SNR. For docs/bk-ssb-test-plan.md Stage 3a (the UV-5R Mini's REG_51 FT8, mod/cdcss_ft8.c).
Receive only; numpy and scipy. SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

FS_AUDIO = 12000
DIAL_UNDER = 1500.0
WIN_S = 15.0
STEP_S = 1.0
LO_HZ = 1200.0
HI_HZ = 1900.0


def usb_audio(iq, fs, dial):
    """the capture as USB audio at FS_AUDIO with its suppressed carrier at dial Hz"""
    from scipy.signal import butter, resample_poly, sosfiltfilt
    parts, step = [], 1 << 20
    for k in range(0, len(iq), step):
        t = np.arange(k, min(k + step, len(iq))) / fs
        parts.append((iq[k:k + step] * np.exp(-2j * np.pi * dial * t)).astype(np.complex64))
    z = resample_poly(np.concatenate(parts), FS_AUDIO, fs) if fs != FS_AUDIO else np.concatenate(parts)
    z = sosfiltfilt(butter(6, [100.0, 3000.0], "bandpass", fs=FS_AUDIO, output="sos"), z)
    # USB: keep the positive frequencies (the analytic signal is already one-sided above the dial)
    zz = np.fft.fft(z)
    f = np.fft.fftfreq(len(z), 1.0 / FS_AUDIO)
    zz[f < 0] = 0
    return np.real(np.fft.ifft(zz))


def main(argv):
    if len(argv) != 3:
        print(__doc__.split("\n\n")[1])
        return 2
    import bench_carrier
    from sim.k6digi import ft8_wav
    iq, meta = bench_carrier.read_cap(argv[1])
    fs = int(meta.get("fs", bench_carrier.FS_IN))
    line = bench_carrier.strongest_line(iq, fs)
    dial = round(line - DIAL_UNDER)
    x = usb_audio(iq, fs, dial)
    x = x / (np.max(np.abs(x)) + 1e-12) * 20000.0
    best = {}
    n = int(WIN_S * FS_AUDIO)
    for s in np.arange(0.0, max(0.0, len(x) / FS_AUDIO - WIN_S) + 1e-6, STEP_S):
        k = int(s * FS_AUDIO)
        for dt, f0, snr, text in ft8_wav.decode_all(x[k:k + n], FS_AUDIO, LO_HZ, HI_HZ):
            if text not in best or snr > best[text]["snr"]:
                best[text] = {"start_s": float(s), "dt": round(float(dt), 2), "f0": round(float(f0), 1),
                              "snr": int(snr), "text": text}
    out = {"hz": meta.get("hz"), "line_hz": round(line, 1), "dial_hz": dial, "decodes": sorted(best.values(), key=lambda d: d["start_s"])}
    with open(argv[2], "w") as f:
        json.dump(out, f, indent=1)
    print(f"{os.path.basename(argv[1])}: line {line:+.1f} Hz from {meta.get('hz')}, dial {dial:+d} Hz, "
          f"{len(best)} decode(s)")
    for d in out["decodes"]:
        print(f"  at {d['start_s']:.0f} s + {d['dt']:.2f}: {d['f0']:.0f} Hz snr {d['snr']}  {d['text']}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
