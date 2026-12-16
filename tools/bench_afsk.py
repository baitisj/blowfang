#!/usr/bin/env python3
"""bench_afsk: Bell 202 AFSK overs in a Pluto FM capture, measured on hamlet (the runner's decode
step, DECODERS "afsk" in bench_runner.py), so the audio never has to leave hamlet.

  bench_afsk.py IN.wav OUT.json     IN: pluto_bench rx OUT.wav (--wav-only, 16 kHz or more), the FM
                                    discriminator with 5000 Hz deviation at full scale. Prints a line
                                    per burst of tones and writes them all to OUT.json

A burst is where the carrier is up (the discriminator's noise above 5 kHz quieted) and the
1200/2200 Hz band stands 15 dB over that noise for 150 ms or more. For each one:
  - the frames blowfang's APRS decoder reads (modem/aprs.py decode_any, after a 250 Hz high-pass
    that takes a CTCSS tone out), and through a 300-3000 Hz voice band as well;
  - the mark and space tones: their frequency and deviation (the median over the samples whose
    instantaneous frequency is within 150 Hz of 1200 or 2200), and the space over the mark (dB);
  - the share of the burst on neither tone (changes of tone, glitches, noise);
  - the bit clock: the tone changes' best-fitting rate (1100-1300 baud), how well they sit on it
    (0 to 1: 1 is every change on one grid) and their scatter around it (us rms), and the runs
    shorter than 0.4 bit (glitches);
  - the CTCSS (a tone at 60-260 Hz): its frequency and deviation;
  - in OUT.json only, the tone changes themselves ("changes_us": us from the burst's start, up to
    MAX_CHANGES, in the first DETAIL_BURSTS bursts, and "first_space": whether the burst starts on
    the space), so the bits sent can be read back and every change set against where it should
    have been; "bursts_dropped" counts any past MAX_BURSTS.

PigAlarm's stage 2 (the UV-5R Mini's AFSK through Jeff's cross-band repeater): the K6 read the
Pluto's AFSK through it but none of the Mini's, even direct (pigafsk-6). Receive only; numpy and
scipy, as tools/pluto_bench.py. SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

FULL_DEV_HZ = 5000.0      # pluto_bench WAV_FULL_DEV: rx OUT.wav full scale
FRAME_S = 0.01
MIN_BURST_S = 0.15
MERGE_S = 0.03
OVER_DB = 15.0
MAX_BURSTS = 600         # a 45-minute drive test makes ~300 (an over and its ID tail split up)
DETAIL_BURSTS = 60       # the first ones keep their changes_us; the rest only their measures
MAX_CHANGES = 3000
MARK = 1200.0
SPACE = 2200.0


def read_wav(path):
    """(mono float samples, rate): 16-bit PCM or float, as pluto_bench writes"""
    import soundfile as sf
    x, fs = sf.read(path, dtype="float64", always_2d=True)
    return x[:, 0], int(fs)


def bursts(x, fs):
    """[(start, end)] sample spans with the carrier up and the AFSK band over the noise"""
    from scipy.signal import butter, sosfiltfilt
    hi = min(12000.0, 0.45 * fs)
    lo = 5000.0 if hi > 6000.0 else 0.75 * hi
    tone = sosfiltfilt(butter(4, [1000.0, 2400.0], "bandpass", fs=fs, output="sos"), x)
    noise = sosfiltfilt(butter(4, [lo, hi], "bandpass", fs=fs, output="sos"), x)
    n = int(FRAME_S * fs)
    k = len(x) // n
    if k == 0:
        return []
    pt = np.mean(tone[:k * n].reshape(k, n) ** 2, axis=1) / 1400.0
    pn = np.mean(noise[:k * n].reshape(k, n) ** 2, axis=1) / (hi - lo) + 1e-20
    on = 10 * np.log10(pt / pn + 1e-20) > OVER_DB
    spans, st, gap = [], None, 0
    for i, v in enumerate(list(on) + [False] * (int(MERGE_S / FRAME_S) + 2)):
        if v:
            if st is None:
                st = i
            gap = 0
        elif st is not None:
            gap += 1
            if gap > MERGE_S / FRAME_S:
                end = i - gap + 1
                if (end - st) * FRAME_S >= MIN_BURST_S:
                    spans.append((st * n, min(end * n, len(x))))
                st, gap = None, 0
    return spans


def tones(x, fs):
    """the mark and space as seen: {"mark_hz", "mark_dev_hz", "space_hz", "space_dev_hz",
    "twist_db", "other", "changes"} and the change times (s)"""
    from scipy.signal import butter, hilbert, sosfiltfilt
    z = hilbert(sosfiltfilt(butter(4, [900.0, 2600.0], "bandpass", fs=fs, output="sos"), x))
    f = np.diff(np.unwrap(np.angle(z))) * fs / (2 * np.pi)
    k = max(1, int(fs * 0.0002))
    f = np.convolve(f, np.ones(k) / k, "same")
    a = np.abs(z[1:]) * FULL_DEV_HZ
    mk = np.abs(f - MARK) < 150.0
    sp = np.abs(f - SPACE) < 150.0
    hi = f > 0.5 * (MARK + SPACE)
    ch = np.flatnonzero(np.diff(hi.astype(np.int8))) / fs
    r = {
        "mark_hz": round(float(np.median(f[mk])), 1) if mk.any() else None,
        "mark_dev_hz": round(float(np.median(a[mk])), 1) if mk.any() else None,
        "space_hz": round(float(np.median(f[sp])), 1) if sp.any() else None,
        "space_dev_hz": round(float(np.median(a[sp])), 1) if sp.any() else None,
        "other": round(float(1.0 - mk.mean() - sp.mean()), 3),
        "changes": int(len(ch)),
    }
    r["twist_db"] = (round(20 * np.log10(r["space_dev_hz"] / r["mark_dev_hz"]), 1)
                     if r["mark_dev_hz"] and r["space_dev_hz"] else None)
    r["first_space"] = bool(hi[(mk | sp)][0]) if (mk | sp).any() else None
    r["changes_us"] = [int(round(t * 1e6)) for t in ch[:MAX_CHANGES]]
    return r, ch


def clock(ch):
    """the tone changes' bit clock: {"baud", "lock" (0-1), "jitter_us", "short_runs"}"""
    if len(ch) < 8:
        return {"baud": None, "lock": 0.0, "jitter_us": None, "short_runs": 0}
    best = (0.0, 0.0, 0.0)
    for b in np.arange(1100.0, 1300.0, 0.25):
        v = np.mean(np.exp(2j * np.pi * b * ch))
        if abs(v) > best[0]:
            best = (abs(v), b, float(np.angle(v)))
    lock, b, ph = best
    e = ch * b - ph / (2 * np.pi)
    e = (e - np.round(e)) / b * 1e6
    runs = np.diff(ch) * b
    return {"baud": round(float(b), 2), "lock": round(float(lock), 3),
            "jitter_us": round(float(np.sqrt(np.mean(e ** 2))), 1),
            "short_runs": int(np.sum(runs < 0.4))}


def ctcss(x, fs):
    """the sub-audible tone: {"ctcss_hz", "ctcss_dev_hz"} (None when there is none)"""
    if len(x) < fs // 2:
        return {"ctcss_hz": None, "ctcss_dev_hz": None}
    w = np.hanning(len(x))
    s = np.abs(np.fft.rfft(x * w)) * 2 / np.sum(w)
    f = np.fft.rfftfreq(len(x), 1.0 / fs)
    m = (f >= 60.0) & (f <= 260.0)
    i = int(np.argmax(s[m]))
    dev = float(s[m][i]) * FULL_DEV_HZ
    if dev < 50.0:
        return {"ctcss_hz": None, "ctcss_dev_hz": None}
    return {"ctcss_hz": round(float(f[m][i]), 1), "ctcss_dev_hz": round(dev, 1)}


def frames(x, fs):
    """(frames read flat after a 250 Hz high-pass, frames read through 300-3000 Hz): describe() each"""
    from scipy.signal import butter, sosfilt, sosfiltfilt
    from modem import aprs
    a = [aprs.describe(f) for _, f in aprs.decode_any(
        sosfiltfilt(butter(4, 250.0, "highpass", fs=fs, output="sos"), x), fs)]
    b = [aprs.describe(f) for _, f in aprs.decode_any(
        sosfilt(butter(4, [300.0, 3000.0], "bandpass", fs=fs, output="sos"), x), fs)]
    return a, b


def measure(x, fs):
    """{"seconds", "bursts": [...], "frames"}: every burst (up to MAX_BURSTS) measured, the tone
    changes of the first DETAIL_BURSTS only (it keeps OUT.json small)"""
    out = []
    pad = int(0.05 * fs)
    found = bursts(x, fs)
    for s, e in found[:MAX_BURSTS]:
        seg = x[s:e]
        r = {"start_s": round(s / fs, 3), "seconds": round((e - s) / fs, 3)}
        t, ch = tones(seg, fs)
        r.update(t)
        r.update(clock(ch))
        if len(out) >= DETAIL_BURSTS:
            r.pop("changes_us", None)
        r.update(ctcss(seg, fs))
        a, b = frames(x[max(0, s - pad):e + pad], fs)
        r["frames"] = a
        r["frames_voiceband"] = b
        out.append(r)
    return {"seconds": round(len(x) / fs, 2), "fs": fs, "bursts": out,
            "frames": sum(len(r["frames"]) for r in out), "bursts_dropped": max(0, len(found) - MAX_BURSTS)}


def line(r):
    def v(k, f="{:.0f}"):
        return "-" if r.get(k) is None else f.format(r[k])
    return (f"{r['start_s']:7.2f}s {r['seconds']:5.2f}s mark {v('mark_hz')} Hz {v('mark_dev_hz')} dev,"
            f" space {v('space_hz')} Hz {v('space_dev_hz')} dev, twist {v('twist_db', '{:+.1f}')} dB,"
            f" other {r['other']:.0%}; baud {v('baud', '{:.1f}')} lock {r['lock']:.2f}"
            f" jitter {v('jitter_us')} us short {r['short_runs']}; ctcss {v('ctcss_hz', '{:.1f}')} Hz"
            f" {v('ctcss_dev_hz')} dev; frames {len(r['frames'])}/{len(r['frames_voiceband'])}"
            + (f" {r['frames'][0]}" if r["frames"] else ""))


def main(argv=None):
    a = list(sys.argv[1:] if argv is None else argv)
    if len(a) != 2 or not a[0].endswith(".wav") or not a[1].endswith(".json"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    x, fs = read_wav(a[0])
    if fs < 16000:
        print(f"{a[0]}: {fs} Hz; the bursts need 16 kHz or more (rx --wav-rate)", file=sys.stderr)
        return 2
    m = measure(x, fs)
    with open(a[1], "w") as f:
        json.dump(m, f, indent=1)
    print(f"afsk: {m['seconds']} s at {fs} Hz, {len(m['bursts'])} bursts, {m['frames']} frames; {a[1]}")
    for r in m["bursts"]:
        print(line(r))
    return 0


if __name__ == "__main__":
    sys.exit(main())
