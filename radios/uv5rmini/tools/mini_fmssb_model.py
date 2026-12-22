#!/usr/bin/env python3
"""Score an fmssb clip on the host before it goes on air: what a USB receiver should hear.

  mini_fmssb_model.py CAL.json SEQ.h SPEECH.wav --start S [--bias BIAS.json] [--gains MAP.json]
                      [--env-lag-ms 0.0] [--out DIR]
  mini_fmssb_model.py --selftest

SEQ.h is mini_fmssb.py's header for the same speech (--start and its --secs as given to it);
CAL.json the held-FSK gain table (tools/data/fskhold_cal.json); BIAS.json the bias table
(tools/data/bias_cal.json), needed for a bias-envelope header; MAP.json the driver-gain map
(tools/data/pagain_map.json), needed for an FS_ENVG header (image 12 on). The model:
  - the carrier at the sequence's place (sample-and-hold at FS_RATE, through CAL.json), heard
    on a dial FS_DIAL_HZ over the plain carrier
  - its level from FS_ENV: either through BIAS.json behind the bias node's first-order low-pass
    (--bias-hz, 80 Hz measured in run mini-env2), or (when FS_ENVG is set) through MAP.json's
    row for FS_PA; --env-lag-ms moves the envelope against the phase (> 0 late, < 0
    early; on air it is about 1.75 ms early, so -1.75 is the radio)
  - a 300-2800 Hz USB receiver
and prints STOI (pystoi) against the speech in the same band, opposite-sideband suppression
(-2700..-300 Hz), and upper-adjacent suppression (+2800..+6000 Hz).
--out DIR writes the three as 8 kHz WAVs (ideal_phase.wav, seq_freq.wav, seq_env.wav).
SPDX-License-Identifier: MIT"""
import argparse
import json
import os
import re
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mini_fmssb as mf  # noqa: E402

FS = 8000
BAND = (300.0, 2800.0)


def parse_h(path):
    """-> (FS_SEQ, FS_ENV or None, {define: int})"""
    t = open(path).read()
    defs = {m.group(1): int(m.group(2)) for m in re.finditer(r"#define (FS_\w+) (-?\d+)u?\b", t)}

    def arr(name):
        m = re.search(name + r"\[[^\]]*\]\s*=\s*\{(.*?)\};", t, re.S)
        return np.array([int(v) for v in re.findall(r"\d+", m.group(1))]) if m else None

    return arr("FS_SEQ"), arr("FS_ENV"), defs


def realized(seq, defs, env, g0=None):
    """the gains the carrier really holds slot by slot: fmssb.c writes REG_36 instead of REG_70
    in slots i % FS_ENV_DIV == 0 (with an envelope), so those hold the slot before's gain;
    slot 0 holds g0 (default FS_SEQ[0], which fmssb.c writes before play)"""
    r = np.array(seq, int)
    div = defs.get("FS_ENV_DIV", 0) if env is not None else 0
    r[0] = r[0] if g0 is None else g0
    if div:
        for i in range(div, len(r), div):
            r[i] = r[i - 1]
    return r


def model(cal, seq, env, defs, bias=None, bias_hz=80.0, up=16, g0=None, gmap=None, env_lag_ms=0.0):
    """-> (complex baseband around the dial at FS_RATE x up, its rate)"""
    from scipy.signal import lfilter
    g, h = mf.gain_table(cal)
    rate = defs["FS_RATE"]
    fs = rate * up
    hz = np.repeat(np.interp(realized(seq, defs, env, g0).astype(float), g, h) - defs["FS_DIAL_HZ"], up)
    z = np.exp(2j * np.pi * np.cumsum(hz) / fs)
    if env is None:
        return z, fs
    per = defs["FS_ENV_DIV"] * up
    if defs.get("FS_ENVG"):
        if gmap is None:
            return z, fs
        pa_key = str(defs["FS_PA"])
        row = gmap["level_db"][pa_key]
        cmap = {int(c, 16): v for c, v in zip(gmap["codes"], row) if v is not None}
        top = max(v for c, v in cmap.items() if c not in mf.GAINS_SKIP)
        lev_slots = np.array([cmap[int(c) & 0xFF] - top for c in env], float)
        lev = np.repeat(lev_slots, per)[:len(hz)]
        if len(lev) < len(hz):
            lev = np.concatenate([lev, np.full(len(hz) - len(lev), lev[-1])])
        amp = 10.0 ** (lev / 20.0)
    else:
        if bias is None:
            return z, fs
        bb = np.array([p[0] for p in bias["level_db"]], float)
        dd = np.array([p[1] for p in bias["level_db"]], float)
        lev = np.interp(np.repeat(env, per)[:len(hz)].astype(float), bb, dd) - np.interp(defs["FS_PA"], bb, dd)
        if len(lev) < len(hz):
            lev = np.concatenate([lev, np.full(len(hz) - len(lev), lev[-1])])
        a = np.exp(-2 * np.pi * bias_hz / fs)
        amp = lfilter([1 - a], [1, -a], 10 ** (lev / 20))
    d = int(round(env_lag_ms * 1e-3 * fs))
    if d and abs(d) < len(amp):
        amp = mf.shift_slots(amp, -d)
    return z * amp, fs


def osb_db(z, fs):
    """the wanted sideband (+300..+2700 Hz on the dial) over the opposite one (-2700..-300), dB"""
    f = np.fft.fftfreq(len(z), 1 / fs)
    p = np.abs(np.fft.fft(z * np.hanning(len(z)))) ** 2
    usb = p[(f > 300) & (f < 2700)].sum()
    lsb = p[(f < -300) & (f > -2700)].sum()
    return float(10 * np.log10(usb / max(lsb, 1e-30)))


def hi_adj_db(z, fs):
    """wanted USB (+300..+2700 Hz) over upper-adjacent splatter (+2800..+6000 Hz), dB"""
    f = np.fft.fftfreq(len(z), 1 / fs)
    p = np.abs(np.fft.fft(z * np.hanning(len(z)))) ** 2
    usb = p[(f > 300) & (f < 2700)].sum()
    hi = p[(f > 2800) & (f < 6000)].sum()
    return float(10 * np.log10(usb / max(hi, 1e-30)))


def selftest():
    """verify bias and FS_ENVG driver-gain modeling plus --env-lag-ms without needing pystoi"""
    import tempfile
    here = os.path.dirname(os.path.abspath(__file__))
    cal = json.load(open(os.path.join(here, "data", "fskhold_cal.json")))
    bcal = json.load(open(os.path.join(here, "data", "bias_cal.json")))
    gmap = json.load(open(os.path.join(here, "data", "pagain_map.json")))
    gt, ht = mf.gain_table(cal)

    # Build a 0.5 s 1000 Hz tone with a stepped envelope (0 dB -> -18 dB) through FS_ENVG
    fs, rate, dial, div = 8000, 4000, 600, 8
    t = np.arange(fs // 2) / fs
    x = np.sin(2.0 * np.pi * 1000.0 * t) * np.where(t < 0.25, 1.0, 0.125)
    ph, sil, env = mf.analytic_speech(x, fs, rate, env_hz=100.0)
    seq = mf.track_phase(ph, np.zeros_like(sil), rate, dial, gt, ht, env_div=div)
    nb = (len(seq) + div - 1) // div
    pad = nb * div - len(seq)
    e = np.r_[env, np.repeat(env[-1:], pad)].reshape(nb, div).mean(1)
    sl = np.r_[sil, np.repeat(sil[-1:], pad)].reshape(nb, div).mean(1) > 0.5
    codes = mf.to_gains(e, sl, gmap, 120, deep=True)

    with tempfile.TemporaryDirectory() as d:
        hp = os.path.join(d, "t.h")
        mf.write_h(hp, seq, rate, dial, "selftest", codes, div, 120)
        seq2, env2, defs = parse_h(hp)
        assert defs.get("FS_ENVG") == 1 and defs["FS_PA"] == 120 and len(env2) == len(codes)
        z0, zfs = model(cal, seq2, env2, defs, gmap=gmap, up=4)
        z1, _ = model(cal, seq2, env2, defs, gmap=gmap, up=4, env_lag_ms=2.0)
        # Check amplitude step between first half (0.05..0.20 s) and second half (0.30..0.45 s)
        hi_lvl = float(np.mean(np.abs(z0[int(0.05 * zfs):int(0.20 * zfs)])))
        lo_lvl = float(np.mean(np.abs(z0[int(0.30 * zfs):int(0.45 * zfs)])))
        drop_db = 20.0 * np.log10(lo_lvl / hi_lvl)
        assert -22.0 < drop_db < -14.0, drop_db
        # Check that env_lag_ms=2.0 shifts the 50% step edge later by ~2.0 ms
        mid_lvl = 0.5 * (hi_lvl + lo_lvl)
        t_edge0 = int(np.where(np.abs(z0) < mid_lvl)[0][0]) / zfs * 1000.0
        t_edge1 = int(np.where(np.abs(z1) < mid_lvl)[0][0]) / zfs * 1000.0
        assert 1.5 < (t_edge1 - t_edge0) < 2.5, (t_edge0, t_edge1)
        z2, _ = model(cal, seq2, env2, defs, gmap=gmap, up=4, env_lag_ms=-2.0)
        t_edge2 = int(np.where(np.abs(z2) < mid_lvl)[0][0]) / zfs * 1000.0
        assert -2.5 < (t_edge2 - t_edge0) < -1.5, (t_edge0, t_edge2)
        osb = osb_db(z0, zfs)
        hadj = hi_adj_db(z0, zfs)
        assert osb > 35.0 and hadj > 25.0, (osb, hadj)

        # Also verify legacy bias header (no FS_ENVG) still works
        b_seq = mf.to_bias(e, sl, bcal, 128)
        hp_b = os.path.join(d, "tb.h")
        mf.write_h(hp_b, seq, rate, dial, "selftest-bias", b_seq, div, 128)
        seq_b, env_b, defs_b = parse_h(hp_b)
        zb, zfs_b = model(cal, seq_b, env_b, defs_b, bias=bcal, up=4)
        assert osb_db(zb, zfs_b) > 35.0
    print("mini_fmssb_model selftest ok (FS_ENVG drop=%.1f dB, lag=%.2f ms, osb=%.1f dB, hi=%.1f dB)" % (
        drop_db, t_edge1 - t_edge0, osb, hadj))
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cal", nargs="?")
    ap.add_argument("seq", nargs="?")
    ap.add_argument("wav", nargs="?")
    ap.add_argument("--start", type=float, default=0.0)
    ap.add_argument("--bias", help="tools/data/bias_cal.json (for a bias-envelope header)")
    ap.add_argument("--gains", help="tools/data/pagain_map.json (for an FS_ENVG driver-gain header)")
    ap.add_argument("--bias-hz", type=float, default=80.0)
    ap.add_argument("--env-lag-ms", type=float, default=0.0, help="the envelope against the phase, ms: > 0 late, < 0 early (the radio: -1.75)")
    ap.add_argument("--g0", type=int, default=None, help="the gain slot 0 holds (default FS_SEQ[0], as fmssb.c sets it)")
    ap.add_argument("--out")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args(argv)
    if a.selftest:
        return selftest()
    if not a.cal or not a.seq or not a.wav:
        ap.error("CAL.json, SEQ.h, and SPEECH.wav are required (or --selftest)")

    import soundfile as sf
    from pystoi import stoi
    from scipy.signal import butter, hilbert, resample_poly, sosfiltfilt

    seq, env, defs = parse_h(a.seq)
    cal = json.load(open(a.cal))
    bias = json.load(open(a.bias)) if a.bias else None
    gmap = json.load(open(a.gains)) if a.gains else None
    if env is not None and defs.get("FS_ENVG") and gmap is None:
        ap.error("SEQ.h has FS_ENVG (driver gains): pass --gains tools/data/pagain_map.json")
    x, fs = sf.read(a.wav)
    if x.ndim > 1:
        x = x[:, 0]
    x = resample_poly(x[int(a.start * fs):], FS, fs)
    bp = butter(6, BAND, "bandpass", fs=FS, output="sos")

    def rx(z, zfs):
        y = resample_poly(z, FS, zfs) if zfs != FS else z
        return sosfiltfilt(bp, np.real(y))

    zf, zfs = model(cal, seq, None, defs, g0=a.g0)
    outs = {"seq_freq": zf}
    if env is not None and (gmap is not None if defs.get("FS_ENVG") else bias is not None):
        outs["seq_env"] = model(cal, seq, env, defs, bias=bias, bias_hz=a.bias_hz,
                                g0=a.g0, gmap=gmap, env_lag_ms=a.env_lag_ms)[0]
    n = min(len(x), len(zf) * FS // zfs)
    ref = sosfiltfilt(bp, x[:n])
    an = hilbert(ref)
    z_ip = np.exp(1j * np.angle(an))
    ys = {"ideal_phase": (sosfiltfilt(bp, np.real(z_ip)), osb_db(z_ip, FS), hi_adj_db(z_ip, FS))}
    for k, z in outs.items():
        ys[k] = (rx(z, zfs)[:n], osb_db(z, zfs), hi_adj_db(z, zfs))
    for k, (y, o, h) in ys.items():
        print(f"{k:12s} STOI {stoi(ref, y, FS):.3f}  opposite sideband {o:5.1f} dB down  hi-adj {h:5.1f} dB down")
        if a.out:
            os.makedirs(a.out, exist_ok=True)
            sf.write(os.path.join(a.out, k + ".wav"), 0.8 * y / (np.max(np.abs(y)) + 1e-12), FS)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
