#!/usr/bin/env python3
"""bench_usbwav: the SSB (USB) overs in a Pluto IQ capture as a WAV to listen to, on hamlet (the
runner's decode step, DECODERS "usbwav" in bench_runner.py).

  bench_usbwav.py IN.cf32 OUT.wav       IN: pluto_bench rx OUT.cf32 (complex64 at 240 kS/s, its
                                        .json beside it). OUT: 16-bit mono at 8 kHz

Every stretch with a signal (UP_DB over the floor, gaps under GAP_S bridged) within SPAN_HZ of the
capture's middle goes in, one after the other. The dial is NOTE_HZ under the strongest steady line
in them: the call sign the Mini sends as CW inside its SSB (radios/uv5rmini/mod/ssbtalk_core.h).
The WAV stays in the run folder on hamlet (the inbox sends back text only): somebody's voice may
be in it. Receive only; numpy and scipy. SPDX-License-Identifier: MIT"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench_carrier import FS_IN, read_cap  # noqa: E402

FS_MID = 24000
FS_OUT = 8000
SPAN_HZ = 11000.0
NOTE_HZ = 697.0
UP_DB = 15.0
GAP_S = 1.0
BLOCK_S = 0.05
PAD_S = 0.2
NFFT = 4096


def overs(z, fs):
    """(first, last) samples of each stretch with a signal"""
    blk = int(fs * BLOCK_S)
    nb = len(z) // blk
    if not nb:
        return []
    pw = 10 * np.log10(np.mean(np.abs(z[:nb * blk].reshape(nb, blk)) ** 2, axis=1) + 1e-30)
    out = []
    for i in np.flatnonzero(pw > np.percentile(pw, 10) + UP_DB):
        if out and (i - out[-1][1]) * BLOCK_S <= GAP_S:
            out[-1][1] = i + 1
        else:
            out.append([i, i + 1])
    pad = int(PAD_S * fs)
    return [(max(0, a * blk - pad), min(len(z), b * blk + pad)) for a, b in out if (b - a) * BLOCK_S > 0.2]


def main(argv):
    if len(argv) != 3 or not argv[2].endswith(".wav"):
        print(__doc__.split("\n\n")[1])
        return 2
    from scipy.io import wavfile
    from scipy.signal import butter, resample_poly, sosfiltfilt
    iq, meta = read_cap(argv[1])
    fs = int(meta.get("fs", FS_IN))
    z = resample_poly(iq, 1, fs // FS_MID).astype(np.complex64)
    sos = butter(6, SPAN_HZ, fs=FS_MID, output="sos")
    z = sosfiltfilt(sos, z.real) + 1j * sosfiltfilt(sos, z.imag)
    parts = overs(z, FS_MID)
    if not parts:
        print("no signal in the capture")
        return 1
    p = np.zeros(NFFT)
    for a, b in parts:
        for k in range(a, b - NFFT, NFFT // 2):
            p += np.abs(np.fft.fft(z[k:k + NFFT] * np.hanning(NFFT))) ** 2
    f = np.fft.fftfreq(NFFT, 1.0 / FS_MID)
    p[np.abs(f) < 500.0] = 0.0                  # the Pluto's own DC and LO leak
    dial = float(f[int(np.argmax(p))]) - NOTE_HZ
    band = butter(6, [150.0, 3000.0], "bandpass", fs=FS_MID, output="sos")
    out = []
    for a, b in parts:
        y = z[a:b] * np.exp(-2j * np.pi * dial * np.arange(b - a) / FS_MID)
        s = np.fft.fft(y)
        s[np.fft.fftfreq(len(y)) < 0] = 0       # the upper sideband alone
        out.append(resample_poly(sosfiltfilt(band, np.fft.ifft(s).real), 1, FS_MID // FS_OUT))
        print(f"over at {a / FS_MID:.1f} s, {(b - a) / FS_MID:.1f} s long")
    x = np.concatenate(out)
    x = x / (np.max(np.abs(x)) + 1e-12) * 26000.0
    wavfile.write(argv[2], FS_OUT, np.round(x).astype(np.int16))
    print(f"{os.path.basename(argv[2])}: {len(x) / FS_OUT:.1f} s, dial {dial:+.0f} Hz from {meta.get('hz')}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
