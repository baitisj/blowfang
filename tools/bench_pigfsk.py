#!/usr/bin/env python3
"""bench_pigfsk: PigAlarm's 16-FSK (modem/pigfsk.py) in a Pluto FM capture, decoded on hamlet
(the runner's decode step, DECODERS "pigfsk" in bench_runner.py), so the audio stays there.

  bench_pigfsk.py IN.wav OUT.json   IN: pluto_bench rx OUT.wav (--wav-only), the FM discriminator
                                    with 5000 Hz deviation at full scale. Prints a line per packet
                                    and writes them all to OUT.json

For every profile (fast, slow, slower) the packets modem.pigfsk decode finds, each with its
start, Es/N0, raw symbol errors and payload; and for the whole capture where the carrier is up
(the discriminator's noise above 3.4 kHz quieted): the data tones' deviation (600-1400 Hz, rms x
sqrt 2 over the frames that carry data: a single tone's peak), the CTCSS tone and its deviation, and the seconds on air. That is
what a sender (the UV-5R Mini's radios/uv5rmini/mod/pig16tx.c) is tuned by. Receive only.
SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

FULL_DEV_HZ = 5000.0      # pluto_bench WAV_FULL_DEV: rx OUT.wav full scale
FRAME_S = 0.05
QUIET_DB = 10.0           # the carrier is up where the 3.4 kHz-up noise sits this far under its loudest


def read_wav(path):
    import soundfile as sf
    x, fs = sf.read(path, dtype="float64", always_2d=True)
    return x[:, 0], int(fs)


def on_air(x, fs):
    """a bool a FRAME_S frame: the carrier up (the discriminator's high band quieted)"""
    from scipy.signal import butter, sosfiltfilt
    hi = min(3800.0, 0.48 * fs)
    noise = sosfiltfilt(butter(4, [3400.0, hi], "bandpass", fs=fs, output="sos"), x)
    n = int(FRAME_S * fs)
    k = len(x) // n
    p = 10 * np.log10(np.mean(noise[:k * n].reshape(k, n) ** 2, axis=1) + 1e-20)
    return p < np.max(p) - QUIET_DB if k else np.zeros(0, bool)


def levels(x, fs, up):
    """{"on_air_s", "data_dev_hz", "ctcss_hz", "ctcss_dev_hz"} over the frames with the carrier up"""
    from scipy.signal import butter, sosfiltfilt
    n = int(FRAME_S * fs)
    if not up.any():
        return {"on_air_s": 0.0, "data_dev_hz": None, "ctcss_hz": None, "ctcss_dev_hz": None}
    seg = np.concatenate([x[i * n:(i + 1) * n] for i in np.flatnonzero(up)])
    data = sosfiltfilt(butter(4, [600.0, 1400.0], "bandpass", fs=fs, output="sos"), seg)
    k = len(data) // n
    rms = np.sqrt(np.mean(data[:k * n].reshape(k, n) ** 2, axis=1))
    tone = rms[rms > 0.5 * np.max(rms)] if k else np.zeros(1)     # the frames with data on them
    out = {"on_air_s": round(len(seg) / fs, 2),
           "data_dev_hz": round(float(np.median(tone) * np.sqrt(2) * FULL_DEV_HZ), 1)}
    w = np.hanning(len(seg))
    s = np.abs(np.fft.rfft(seg * w)) * 2 / np.sum(w)
    f = np.fft.rfftfreq(len(seg), 1.0 / fs)
    m = (f >= 60.0) & (f <= 260.0)
    i = int(np.argmax(s[m]))
    dev = float(s[m][i]) * FULL_DEV_HZ
    out["ctcss_hz"] = round(float(f[m][i]), 1) if dev >= 50.0 else None
    out["ctcss_dev_hz"] = round(dev, 1) if dev >= 50.0 else None
    return out


def measure(x, fs):
    from modem import pigfsk
    up = on_air(x, fs)
    out = {"seconds": round(len(x) / fs, 2), **levels(x, fs, up), "packets": []}
    for prof in sorted(pigfsk.PROFILES):
        for r in pigfsk.decode(x, prof, fs=fs):
            out["packets"].append({"profile": prof, "start_s": round(r["start_s"], 2),
                                   "esn0_db": round(r["snr_db"], 1), "ser": round(r["ser"], 3),
                                   "payload": r["payload"].decode("ascii", "replace")})
    return out


def main(argv=None):
    a = sys.argv[1:] if argv is None else argv
    if len(a) != 2:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    x, fs = read_wav(a[0])
    out = measure(x, fs)
    for p in out["packets"]:
        print(f"pigfsk {p['profile']} t={p['start_s']} esn0={p['esn0_db']} ser={p['ser']} pay={p['payload']!r}")
    print(f"pigfsk on_air={out['on_air_s']} s data_dev={out['data_dev_hz']} Hz ctcss={out['ctcss_hz']} Hz"
          f" ({out['ctcss_dev_hz']} Hz dev) packets={len(out['packets'])}")
    with open(a[1], "w") as f:
        json.dump(out, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
