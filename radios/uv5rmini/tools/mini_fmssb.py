#!/usr/bin/env python3
"""mini_fmssb: speech as frequency-only ("phase-only") SSB for the UV-5R Mini, as REG_70 writes
for mod/fmssb.c (docs/bk-ssb-test-plan.md, Probe 2a-ii).

On image 10 a module can hold the BK4829's FSK modulator on its "one" side (a payload of ones at
50 baud) and steer the carrier by REG_70's 7-bit gain, at audio rates (run mini-fskdc2,
2026-12-16: a 32/96 square wave kept its full swing to the bus's ~1.7 kHz). An SSB voice signal
is a carrier whose instantaneous frequency follows the speech's analytic signal; with no
amplitude control (that needs REG_36, a new image) the receiver hears the speech infinitely
clipped, which stays largely intelligible. So: speech -> 300-2700 Hz -> analytic signal ->
instantaneous frequency (smoothed, held to LO_HZ .. HI_HZ) -> + the dial (it sits --dial Hz
over the plain carrier) -> the gain that gives it, from the measured table, with first-order
error feedback between neighbours. A constant envelope sounds a tone wherever it sits, so in the
pauses (the speech's envelope under SIL of its peak) the gain goes to 0: with the dial 600 Hz up,
gain 0 (+689 Hz, run mini-fdcurve2) is 89 Hz of audio, under the receiver's passband. The host
model (STOI against the clip): 0.35 with a 300 Hz tone in the pauses, 0.47 gated, about what
ideal frequency-only SSB scores (0.54); the write rate (2k-8k a second) hardly matters.

  mini_fmssb.py CAL.json OUT.h [--wav SPEECH.wav --start S --secs S] [--rate 2000] [--dial 600]
                [--env BIAS.json --pa 128 --env-div 10]

--env (image 11 on: REG_36 keyed): the speech's envelope as well, through the measured bias
table (tools/data/bias_cal.json, level against bias): the envelope (50 Hz low-pass) in dB from
its loud end (99.5th percentile) held to the table's range under --pa (the bias the module keys
with; 72 and under is the chip's leak, so a pause is a mute, MUTE_BIAS), one bias every
--env-div writes (that write sets REG_36 in REG_70's place: the frequency holds one slot longer).
OUT.h then also has FS_ENV[] (one bias every FS_ENV_DIV writes), FS_ENV_DIV and FS_PA.

CAL.json: {"pos": [[g, Hz], ...]}, the carrier's offset for REG_70 = 0x80 | g (g 0..127) while
the modulator holds its "one" side, Hz from the plain carrier. Without --wav it writes a test
sweep (a 300 -> 2700 Hz glide and back), which needs no recording in the repository. OUT.h:
FS_SEQ[] (one gain a write), FS_N, FS_RATE (writes a second), FS_DIAL_HZ, FS_TEXT.
Numpy and scipy only. SPDX-License-Identifier: MIT"""
import argparse
import json
import os
import sys

import numpy as np

LO_HZ = 300.0
HI_HZ = 3000.0
SIL = 0.07
MUTE_BIAS = 64


def gain_table(cal):
    """-> (gains, Hz), the measured points sorted, monotonic"""
    pts = sorted((int(g), float(h)) for g, h in cal["pos"])
    g = np.array([p[0] for p in pts], float)
    h = np.maximum.accumulate(np.array([p[1] for p in pts], float))
    return g, h


def inst_freq(x, fs, smooth_hz=1200.0):
    """(the speech's analytic signal's instantaneous frequency in Hz, low-passed to smooth_hz and
    held to LO_HZ .. HI_HZ; True where the envelope is under SIL of its peak: a pause)"""
    from scipy.signal import butter, hilbert, sosfiltfilt
    bp = butter(6, [300.0, 2700.0], "bandpass", fs=fs, output="sos")
    a = hilbert(sosfiltfilt(bp, x))
    ph = np.unwrap(np.angle(a))
    f = np.clip(np.gradient(ph) * fs / (2 * np.pi), LO_HZ, HI_HZ)
    f = np.clip(sosfiltfilt(butter(2, smooth_hz, fs=fs, output="sos"), f), LO_HZ, HI_HZ)
    env = sosfiltfilt(butter(2, 50.0, fs=fs, output="sos"), np.abs(a))
    return f, env < SIL * np.max(env), env


def to_bias(env, sil, cal, pa):
    """the envelope (linear) -> REG_36 biases 0..pa: its level in dB from the clip's loud end,
    through the table's level against bias (from pa down to the knee's foot), pauses muted"""
    pts = sorted((int(b), float(d)) for b, d in cal["level_db"] if MUTE_BIAS < int(b) <= pa)
    b = np.array([q[0] for q in pts], float)
    d = np.maximum.accumulate(np.array([q[1] for q in pts], float))
    d = d - d[-1]                                  # dB from the level at pa
    ref = np.percentile(env[~sil], 99.5) if (~sil).any() else np.max(env)
    want = np.clip(20 * np.log10(np.maximum(env, 1e-9) / ref), d[0], 0.0)
    out = np.round(np.interp(want, d, b)).astype(np.uint8)
    out[sil] = MUTE_BIAS
    return out


def to_gains(hz, gt, ht):
    """carrier offsets -> gains 0..127, first-order error feedback between table neighbours"""
    fine = np.interp(hz, ht, gt)
    out = np.empty(len(hz), np.uint8)
    e = 0.0
    for i, v in enumerate(fine):
        lo = np.floor(v + e)
        g = int(np.clip(lo if (v + e) - lo < 0.5 else lo + 1, 0, 127))
        e += v - g
        out[i] = g
    return out


def sweep(rate, secs=4.0):
    n = int(rate * secs)
    t = np.arange(n) / n
    return LO_HZ + (HI_HZ - 300.0 - LO_HZ) * (1 - np.abs(2 * t - 1))


def write_h(path, seq, rate, dial, text, env=None, div=0, pa=0):
    with open(path, "w") as f:
        f.write("/* written by radios/uv5rmini/tools/mini_fmssb.py: %s, %d writes a second, the dial %d Hz"
                " over the plain carrier. SPDX-License-Identifier: MIT */\n" % (text, rate, dial))
        f.write('#define FS_TEXT "%s"\n#define FS_N %du\n#define FS_RATE %du\n#define FS_DIAL_HZ %d\n'
                % (text, len(seq), rate, dial))
        f.write("static const uint8_t FS_SEQ[FS_N] = {\n")
        for i in range(0, len(seq), 24):
            f.write("  " + ", ".join("%d" % v for v in seq[i:i + 24]) + ",\n")
        f.write("};\n")
        if env is not None:
            f.write("#define FS_ENV_DIV %du\n#define FS_PA %du\n" % (div, pa))
            f.write("static const uint8_t FS_ENV[(FS_N + FS_ENV_DIV - 1u) / FS_ENV_DIV] = {\n")
            for i in range(0, len(env), 24):
                f.write("  " + ", ".join("%d" % v for v in env[i:i + 24]) + ",\n")
            f.write("};\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cal")
    ap.add_argument("out")
    ap.add_argument("--wav")
    ap.add_argument("--start", type=float, default=0.0)
    ap.add_argument("--secs", type=float, default=4.5)
    ap.add_argument("--rate", type=int, default=2000)   # image 10: 0 late writes at 2,000 a second, 13% late at 3,333 (runs mini-fmssb0/2)
    ap.add_argument("--dial", type=int, default=600)
    ap.add_argument("--env", help="bias table (tools/data/bias_cal.json): add the envelope (image 11 on)")
    ap.add_argument("--pa", type=int, default=128, help="the bias the module keys with (the envelope's top)")
    ap.add_argument("--env-div", type=int, default=10, help="writes per envelope write")
    a = ap.parse_args(argv)
    with open(a.cal) as f:
        gt, ht = gain_table(json.load(f))
    if a.wav:
        import soundfile as sf
        from scipy.signal import resample_poly
        x, fs = sf.read(a.wav)
        if x.ndim > 1:
            x = x[:, 0]
        x = x[int(a.start * fs):int((a.start + a.secs) * fs)]
        x = resample_poly(x, a.rate * 4, fs)
        hz, sil, env = inst_freq(x, a.rate * 4)
        hz, sil, env = hz[::4], sil[::4], env[::4]
        text = "speech " + os.path.basename(a.wav)
    else:
        hz = sweep(a.rate)
        sil = np.zeros(len(hz), bool)
        env = np.ones(len(hz))
        text = "sweep 300-2700 Hz"
    seq = to_gains(hz + a.dial, gt, ht)
    seq[sil] = 0
    bias = None
    if a.env:
        with open(a.env) as f:
            bcal = json.load(f)
        if not 0 < a.pa <= bcal["pa_max"]:
            ap.error("--pa must be 1..%d (the stock low power's bias)" % bcal["pa_max"])
        div = a.env_div
        # each envelope write stands for its DIV writes: the envelope's mean over them, muted
        # only if most of them are pauses
        n = (len(seq) + div - 1) // div
        pad = n * div - len(seq)
        e = np.r_[env, np.repeat(env[-1:], pad)].reshape(n, div).mean(1)
        sl = np.r_[sil, np.repeat(sil[-1:], pad)].reshape(n, div).mean(1) > 0.5
        bias = to_bias(e, sl, bcal, a.pa)
        print("envelope: %d biases (1 every %d writes), %d..%d, %.0f%% muted" % (
            len(bias), div, bias.min(), bias.max(), 100.0 * np.mean(bias == MUTE_BIAS)))
    write_h(a.out, seq, a.rate, a.dial, text, bias, a.env_div, a.pa)
    got = np.interp(seq.astype(float), gt, ht) - a.dial
    print("%s: %d writes (%.2f s), gains %d..%d, %.0f%% pauses, mean error %.1f Hz" % (
        a.out, len(seq), len(seq) / a.rate, seq.min(), seq.max(), 100.0 * np.mean(sil),
        float(np.mean((got - hz)[~sil])) if (~sil).any() else 0.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
