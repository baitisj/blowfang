#!/usr/bin/env python3
"""mini_fmssb: speech as frequency-only or envelope-shaped SSB for the UV-5R Mini, as REG_70
writes for mod/fmssb.c (docs/bk-ssb-test-plan.md, Probe 2a-ii).

On image 10 a module can hold the BK4829's FSK modulator on its "one" side (a payload of ones at
50 baud) and steer the carrier by REG_70's 7-bit gain, at audio rates (run mini-fskdc2,
2026-12-16: a 32/96 square wave kept its full swing to the bus's ~1.7 kHz). An SSB voice signal
is a carrier whose phase follows the speech's analytic signal; with no amplitude control (image 10)
the receiver hears the speech infinitely clipped, and with REG_36 keyed (image 11, --env) the PA
bias follows the 50 Hz syllable envelope.

To keep voice harmonics intact across pitch nulls (where true instantaneous frequency spikes outside
300..3000 Hz to execute a sharp phase flip), the sequence is built by closed-loop phase tracking
rather than open-loop clamped/smoothed frequency: at each slot, the tracker picks the calibrated
REG_70 gain whose measured Hz offset moves the transmitter's actual phase closest to the analytic
signal's unwrapped target phase at the next slot boundary (automatically integrating Hz/phase error
across REG_70's nonlinear step doublings at g 32 and g 64, and across any slot held while mod/fmssb.c
writes REG_36 on every --env-div-th slot). Without --env, in pauses (envelope under SIL of peak)
the gain holds 0: with the default --dial 600 Hz, gain 0 (+689 Hz, run mini-fdcurve2) sits at +89
Hz, under the receiver's 300-2800 Hz USB passband and outside the lower sideband. With --env the
bias mutes the pauses instead and the phase keeps tracking through them.

  mini_fmssb.py CAL.json OUT.h [--wav SPEECH.wav --start S --secs S] [--rate 2000] [--dial 600]
                [--env BIAS.json --pa 128 --env-div 10] [--gains MAP.json --env-hz 100 --deep]
                [--apc [--apc-hz 85 --apc-iter 8 --apc-knee 0.55]] [--env-lead-ms 0.0]
                [--preemph 0.0]
  mini_fmssb.py --selftest

--env (image 11 on: REG_36 keyed): the speech's envelope as well, through the measured bias
table (tools/data/bias_cal.json, level against bias): the envelope (50 Hz low-pass) in dB from
its loud end (99.5th percentile) held to the table's range under --pa (the bias the module keys
with; 72 and under is the chip's leak, so a pause is a mute, MUTE_BIAS), one bias every
--env-div writes (that write sets REG_36 in REG_70's place: the frequency holds one slot longer).
OUT.h then also has FS_ENV[] (one bias every FS_ENV_DIV writes), FS_ENV_DIV and FS_PA.
--gains (image 12 on): the envelope by the fast driver gains at the held bias --pa instead (FS_ENVG:
FS_ENV[] is then REG_36's low byte); --env-hz its low-pass, --deep the ladder down to C3. The best
on the air so far (run mini-fmssb23): --rate 4000 --env-div 8 --env-hz 100 --deep, fmssb.c at 120 MHz.
--apc: clean-room iterative Alternating-Projection Controlled-Envelope SSB (CESSB, W9GR-style
envelope-bandlimit projection) before polar extraction so the analytic envelope naturally fits the
slow REG_36 path, cutting opposite-sideband/adjacent splatter and PAPR with zero firmware change.
--env-lead-ms: moves the envelope against the phase stream (> 0 earlier, < 0 later). On air the
envelope arrives about 1.75 ms before the phase (REG_70's path is the slower one), so the value to
send is about -1.75; tools/mini_fmssb_demod.py --skew measures it on a capture. --preemph: gentle raised-cosine high-frequency shelf
above 1.3 kHz (dB) to counter measured on-air high-band rolloff.

CAL.json: {"pos": [[g, Hz], ...]}, the carrier's offset for REG_70 = 0x80 | g (g 0..96) while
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


def _wrap_pi(a):
    return (a + np.pi) % (2 * np.pi) - np.pi


def preemph_shelf(x, fs, boost_db, corner_hz=1300.0):
    """zero-phase raised-cosine high-frequency shelf: 0 dB below 0.75*corner_hz, +boost_db above
    1.5*corner_hz, to compensate measured on-air HF rolloff without adding group delay"""
    x = np.asarray(x, float)
    if not boost_db or len(x) == 0:
        return x
    n = 1 << int(np.ceil(np.log2(len(x) + 512)))
    fr = np.fft.rfftfreq(n, 1.0 / float(fs))
    f0, f1 = corner_hz * 0.75, corner_hz * 1.5
    u = np.clip((fr - f0) / max(f1 - f0, 1.0), 0.0, 1.0)
    gain = 10.0 ** (float(boost_db) * 0.5 * (1.0 - np.cos(np.pi * u)) / 20.0)
    return np.fft.irfft(np.fft.rfft(x, n) * gain, n)[:len(x)]


def apc_cessb(x, fs, env_hz=85.0, n_iter=8, knee=0.55, lo=300.0, hi=2700.0):
    """clean-room iterative Alternating-Projection Controlled-Envelope SSB (CESSB): repeatedly
    smooths (and optionally soft-knee compresses) the complex analytic envelope to <= env_hz, then
    projects back onto the [lo..hi] Hz USB passband. Returns real speech whose analytic envelope
    naturally fits a band-limited PA envelope path with far lower opposite-sideband splatter."""
    from scipy.signal import butter, sosfiltfilt
    x = np.asarray(x, float)
    if len(x) == 0 or n_iter <= 0:
        return x
    n = 1 << int(np.ceil(np.log2(len(x) + 1024)))
    fr = np.fft.fftfreq(n, 1.0 / float(fs))
    edge = 50.0
    mask = np.zeros(n, float)
    mask[(fr >= lo) & (fr <= hi)] = 1.0
    t_lo = (fr >= lo - edge) & (fr < lo)
    t_hi = (fr > hi) & (fr <= hi + edge)
    mask[t_lo] = 0.5 * (1.0 - np.cos(np.pi * (fr[t_lo] - (lo - edge)) / edge))
    mask[t_hi] = 0.5 * (1.0 + np.cos(np.pi * (fr[t_hi] - hi) / edge))

    z = np.fft.ifft(np.fft.fft(x, n) * (2.0 * mask))[:len(x)]
    sos_lp = butter(2, float(env_hz), "lowpass", fs=float(fs), output="sos")
    for _ in range(int(n_iter)):
        mag = np.abs(z)
        peak = float(np.max(mag))
        if peak <= 1e-12:
            break
        if 0.0 < knee < 1.0:
            active = mag > 0.05 * peak
            ref = float(np.percentile(mag[active], 99.5)) if active.any() else peak
            kn = float(knee) * ref
            span = max(ref - kn, 1e-12)
            mc = np.where(mag <= kn, mag, kn + span * np.tanh((mag - kn) / span))
        else:
            mc = mag
        m_sm = np.maximum(sosfiltfilt(sos_lp, mc), 0.0)
        z = z * (m_sm / (mag + 1e-12))
        z = np.fft.ifft(np.fft.fft(z, n) * mask)[:len(x)]
    return z.real


def shift_slots(arr, lead_slots):
    """shift a slot-rate array ahead by lead_slots (>0: earlier, <0: later), edge-clamped"""
    arr = np.asarray(arr)
    k = int(lead_slots)
    if k == 0 or len(arr) == 0:
        return arr
    if abs(k) >= len(arr):
        return np.repeat(arr[-1:] if k > 0 else arr[:1], len(arr))
    if k > 0:
        return np.r_[arr[k:], np.repeat(arr[-1:], k)]
    k = -k
    return np.r_[np.repeat(arr[:1], k), arr[:-k]]


def analytic_speech(x, fs, rate, up=4, env_hz=50.0):
    """band-passed speech -> (target phase at slot boundaries [n+1], pause mask [n], env [n]: the
    envelope under env_hz; the pause mask always comes from the 50 Hz envelope)"""
    from scipy.signal import butter, hilbert, resample_poly, sosfiltfilt
    fs_hi = rate * up
    xr = resample_poly(x, fs_hi, fs) if fs != fs_hi else np.asarray(x, float)
    bp = butter(6, [300.0, 2700.0], "bandpass", fs=fs_hi, output="sos")
    a = hilbert(sosfiltfilt(bp, xr))
    ph_hi = np.unwrap(np.angle(a))
    slow_hi = np.maximum(sosfiltfilt(butter(2, 50.0, fs=fs_hi, output="sos"), np.abs(a)), 0.0)
    env_hi = slow_hi if env_hz == 50.0 else np.maximum(
        sosfiltfilt(butter(2, float(env_hz), fs=fs_hi, output="sos"), np.abs(a)), 0.0)
    n = len(xr) // up
    ph = np.empty(n + 1, float)
    ph[:n] = ph_hi[:n * up:up]
    ph[n] = ph_hi[min(n * up, len(ph_hi) - 1)]
    env = env_hi[:n * up].reshape(n, up).mean(1)
    slow = slow_hi[:n * up].reshape(n, up).mean(1)
    peak = float(np.max(slow)) if n else 0.0
    sil = slow < SIL * peak if peak > 0.0 else np.ones(n, bool)
    return ph, sil, env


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


def track_phase(ph, sil, rate, dial, gt, ht, env_div=0):
    """slot-boundary target phase ph[n+1] -> REG_70 gains[n] by closed-loop phase tracking across
    the measured table (exact Hz/radian feedback). When env_div > 0, matches mod/fmssb.c's schedule:
    slot 0 is loaded by fsk_start(), and every subsequent i % env_div == 0 writes REG_36 instead of
    REG_70 so the prior gain holds for two slots; the slot before looks two slots ahead."""
    n = len(ph) - 1
    g_lo, g_hi = int(gt[0]), int(gt[-1])
    g_all = np.arange(g_lo, g_hi + 1, dtype=np.uint8)
    h_all = np.interp(g_all.astype(float), gt, ht)
    f_all = h_all - float(dial)
    dt = 1.0 / float(rate)
    two_pi_dt = 2.0 * np.pi * dt

    seq = np.zeros(n, np.uint8)
    ph_tx = float(ph[0]) if n else 0.0
    prev_idx = 0
    was_sil = True
    for i in range(n):
        # mod/fmssb.c writes REG_36 on every i % env_div == 0; slot 0 already has FS_SEQ[0] via
        # fsk_start(), while later multiples hold the previous slot's REG_70 gain.
        if env_div and i > 0 and (i % env_div == 0):
            seq[i] = g_all[prev_idx]
            if sil[i]:
                ph_tx = float(ph[i + 1])
                was_sil = True
            elif not was_sil:
                ph_tx += two_pi_dt * f_all[prev_idx]
            continue

        if sil[i]:
            seq[i] = g_all[0]
            prev_idx = 0
            ph_tx = float(ph[i + 1])
            was_sil = True
            continue

        if was_sil:
            ph_tx = float(ph[i])
            was_sil = False

        holds_next = bool(env_div and i + 1 < n and ((i + 1) % env_div == 0) and not sil[i + 1])
        span = 2 if holds_next else 1
        dph = (ph[i + span] - ph[i]) + _wrap_pi(ph[i] - ph_tx)
        f_want = dph / (two_pi_dt * span)
        idx = int(np.argmin(np.abs(f_all - f_want)))
        seq[i] = g_all[idx]
        prev_idx = idx
        ph_tx += two_pi_dt * f_all[idx]

    return seq


def sweep(rate, secs=4.0):
    n = int(rate * secs)
    t = np.arange(n) / n
    return LO_HZ + (HI_HZ - 300.0 - LO_HZ) * (1 - np.abs(2 * t - 1))


GAINS_MUTE = 0xC4        # tools/data/pagain_map.json: about 26 dB down at bias 120; the deeper C1 (70 dB) did no better on air (mini-fmssb16)
GAINS_DEEP = 0xC3        # --deep: the ladder's last rung, about 36 dB down at bias 120 (and the pauses' level)
GAINS_SKIP = (0xC0,)     # louder than C1-C4 at every bias (unexplained): left out of the ladder


def gain_ladder(gmap, pa, deep=False):
    """pagain_map.json's row for bias pa -> (codes, dB from the row's loudest), loudest first;
    the codes whose carrier fell out of reach are left to the mute. deep: the rungs go on down
    through the mute code to GAINS_DEEP (the quiet end of speech then keeps its level: held at
    the old last rung, 18 dB down, it cost the host model 0.06 STOI)"""
    row = gmap["level_db"][str(pa)]
    levels = dict(zip(gmap["codes"], row))
    last = GAINS_DEEP if deep else GAINS_MUTE
    floor = levels.get("%02X" % last)
    seen = {}
    for c, v in zip(gmap["codes"], row):
        if v is None or int(c, 16) in GAINS_SKIP:
            continue
        if int(c, 16) == last:
            if not deep:
                continue
        elif floor is not None and v <= floor:   # the ladder stops above its last rung
            continue
        seen.setdefault(int(c, 16), v)
    codes = sorted(seen, key=lambda c: -seen[c])
    top = seen[codes[0]]
    return np.array(codes), np.array([seen[c] - top for c in codes])


def to_gains(env, sil, gmap, pa, deep=False):
    """the envelope (linear) -> whole REG_36 values (image 12 on): the bias held at pa, the
    driver-gain code nearest the envelope's level in dB from the clip's loud end (the ladder
    reaches about -18 dB at pa 120, -36 dB with deep), pauses muted by the gain (C4; with deep
    the pauses just follow the envelope down the ladder) at the same bias"""
    codes, d = gain_ladder(gmap, pa, deep)
    ref = np.percentile(env[~sil], 99.5) if (~sil).any() else np.max(env)
    want = np.clip(20 * np.log10(np.maximum(env, 1e-9) / ref), d[-1], 0.0)
    out = (pa << 8 | codes[np.argmin(np.abs(want[:, None] - d[None, :]), 1)]).astype(np.uint16)
    # pauses by the gain alone, the bias held: a bias muted to MUTE_BIAS comes back too slowly at
    # the next onset (run mini-fmssb13: 30 dB rms off the wanted level in the 2 ms after a mute)
    if not deep:
        out[sil] = pa << 8 | GAINS_MUTE
    return out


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
            gains = env.dtype == np.uint16          # to_gains: whole REG_36 values, the bias held at pa
            if gains:
                assert np.all(env >> 8 == pa)
                env = env & 0xFF
                f.write("#define FS_ENVG 1\n")
            f.write("static const uint8_t FS_ENV[(FS_N + FS_ENV_DIV - 1u) / FS_ENV_DIV] = {\n")
            for i in range(0, len(env), 24):
                f.write("  " + ", ".join("%d" % v for v in env[i:i + 24]) + ",\n")
            f.write("};\n")


def _sim_usb(seq, rate, dial, gt, ht, bias=None, bcal=None, pa=128, env_div=0, fs=8000,
             gmap=None, env_lag_ms=0.0):
    """playback model matching mod/fmssb.c (bias RC or driver-gain ladder + optional lag), USB demod"""
    from scipy.signal import butter, sosfiltfilt
    up = fs // rate
    n_slots = len(seq)
    n_samp = n_slots * up
    amp = np.ones(n_samp, float)
    if bias is not None and env_div:
        if gmap is not None:
            row = gmap["level_db"][str(pa)]
            cmap = {int(c, 16): v for c, v in zip(gmap["codes"], row) if v is not None}
            top = max(v for c, v in cmap.items() if c not in GAINS_SKIP)
            cur_c = int(bias[0]) & 0xFF
            for i in range(n_slots):
                if i % env_div == 0:
                    cur_c = int(bias[i // env_div]) & 0xFF
                amp[i * up:(i + 1) * up] = 10.0 ** ((cmap[cur_c] - top) / 20.0)
        elif bcal is not None:
            pts = sorted((int(b), float(d)) for b, d in bcal["level_db"])
            ab = np.array([q[0] for q in pts], float)
            ad = np.array([q[1] for q in pts], float)
            ad -= np.interp(float(pa), ab, ad)
            b_raw = np.empty(n_samp, float)
            cur_b = int(bias[0])
            for i in range(n_slots):
                if i % env_div == 0:
                    cur_b = int(bias[i // env_div])
                b_raw[i * up:(i + 1) * up] = cur_b
            alpha = 1.0 - np.exp(-2.0 * np.pi * float(bcal.get("bw_hz", 80.0)) / fs)
            b_rc = np.empty(n_samp, float)
            v = b_raw[0]
            for k in range(n_samp):
                v += alpha * (b_raw[k] - v)
                b_rc[k] = v
            amp = 10.0 ** (np.interp(b_rc, ab, ad) / 20.0)
        d = int(round(env_lag_ms * 1e-3 * fs))
        if d:
            amp = shift_slots(amp, -d)

    iq = np.empty(n_samp, complex)
    ph = 0.0
    cur_g = int(seq[0])
    for i in range(n_slots):
        if not (env_div and i % env_div == 0):
            cur_g = int(seq[i])
        f_tx = float(np.interp(cur_g, gt, ht)) - float(dial)
        dph = 2.0 * np.pi * f_tx / fs
        for k in range(up):
            ph += dph
            iq[i * up + k] = amp[i * up + k] * np.exp(1j * ph)

    S = np.abs(np.fft.fft(iq * np.hanning(n_samp))) ** 2
    f = np.fft.fftfreq(n_samp, 1.0 / fs)
    sup_db = 10.0 * np.log10((np.sum(S[(f >= 300) & (f <= 2800)]) + 1e-30) /
                             (np.sum(S[(f <= -300) & (f >= -2800)]) + 1e-30))
    mid = 1550.0
    idx = np.arange(n_samp)
    z = iq * np.exp(-2j * np.pi * mid * idx / fs)
    sos = butter(8, 1250.0, "lowpass", fs=fs, output="sos")
    z = sosfiltfilt(sos, z.real) + 1j * sosfiltfilt(sos, z.imag)
    y = (z * np.exp(2j * np.pi * mid * idx / fs)).real
    return y, float(sup_db)


def _spec_corr(a, b, fs=8000):
    n_fft, hop = 512, 256
    w = np.hanning(n_fft)
    freqs = np.fft.rfftfreq(n_fft, 1.0 / fs)
    mask = (freqs >= 300.0) & (freqs <= 2700.0)
    cs = []
    for off in range(0, min(len(a), len(b)) - n_fft + 1, hop):
        rb = b[off:off + n_fft]
        if np.mean(rb ** 2) < 1e-4:
            continue
        ma = np.abs(np.fft.rfft(a[off:off + n_fft] * w))[mask]
        mb = np.abs(np.fft.rfft(rb * w))[mask]
        c = np.corrcoef(ma, mb)[0, 1]
        if np.isfinite(c):
            cs.append(c)
    return float(np.mean(cs))


def selftest():
    """verify closed-loop phase tracking, APC-CESSB, envelope lead alignment, preemph, and sweep"""
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "data", "fskhold_cal.json")) as f:
        gt, ht = gain_table(json.load(f))
    with open(os.path.join(here, "data", "bias_cal.json")) as f:
        bcal = json.load(f)
    with open(os.path.join(here, "data", "pagain_map.json")) as f:
        gmap = json.load(f)
    fs, rate, dial = 8000, 2000, 600

    # 1. Pure 1000 Hz tone: frequency accuracy and USB/LSB suppression
    t = np.arange(fs) / fs
    x1 = np.sin(2.0 * np.pi * 1000.0 * t)
    ph1, sil1, _ = analytic_speech(x1, fs, rate)
    seq1 = track_phase(ph1, sil1, rate, dial, gt, ht)
    y1, sup1 = _sim_usb(seq1, rate, dial, gt, ht, fs=fs)
    f1 = np.fft.rfftfreq(len(y1), 1.0 / fs)
    s1 = np.abs(np.fft.rfft(y1 * np.hanning(len(y1))))
    peak1 = f1[int(np.argmax(s1))]
    assert abs(peak1 - 1000.0) < 5.0, peak1
    assert sup1 > 25.0, sup1

    # 2. Two-tone (800 + 1000 Hz): envelope nulls flip phase by pi at 200/s. Open-loop clamped
    # frequency collapses this toward the 900 Hz midpoint; closed-loop phase tracking preserves both.
    x2 = np.sin(2.0 * np.pi * 800.0 * t) + 0.99 * np.sin(2.0 * np.pi * 1000.0 * t)
    ph2, sil2, _ = analytic_speech(x2, fs, rate)
    seq2 = track_phase(ph2, sil2, rate, dial, gt, ht)
    y2, sup2 = _sim_usb(seq2, rate, dial, gt, ht, fs=fs)
    s2 = np.abs(np.fft.rfft(y2 * np.hanning(len(y2))))
    p800 = float(np.max(s2[(f1 >= 780) & (f1 <= 820)]))
    p1000 = float(np.max(s2[(f1 >= 980) & (f1 <= 1020)]))
    pmid = float(np.max(s2[(f1 >= 860) & (f1 <= 940)]))
    assert p800 > 20.0 * pmid and p1000 > 20.0 * pmid, (p800, p1000, pmid)
    assert sup2 > 20.0, sup2

    # 3. Synthetic voiced speech (125 Hz harmonic train shaped into two formants + pauses) with
    # --env (env_div=10 skipped slots): verify held slots, pause mute, re-lock, and formant fidelity.
    t3 = np.arange(2 * fs) / fs
    env_shape = np.where((t3 >= 0.25) & (t3 < 0.95), np.sin(np.pi * (t3 - 0.25) / 0.70), 0.0)
    env_shape += np.where((t3 >= 1.20) & (t3 < 1.85), np.sin(np.pi * (t3 - 1.20) / 0.65), 0.0)
    x3 = np.zeros_like(t3)
    for h in range(3, 20):
        fh = 125.0 * h
        w = np.exp(-0.5 * ((fh - 650.0) / 180.0) ** 2) + 0.7 * np.exp(-0.5 * ((fh - 1650.0) / 260.0) ** 2)
        x3 += w * np.sin(2.0 * np.pi * fh * t3 + 0.3 * h)
    x3 *= env_shape
    ph3, sil3, env3 = analytic_speech(x3, fs, rate)
    div = 10
    seq3 = track_phase(ph3, sil3, rate, dial, gt, ht, env_div=div)
    assert seq3.max() <= int(gt[-1])
    for i in range(div, len(seq3), div):
        assert seq3[i] == seq3[i - 1], (i, seq3[i], seq3[i - 1])
    n_b = (len(seq3) + div - 1) // div
    pad = n_b * div - len(seq3)
    e3 = np.r_[env3, np.repeat(env3[-1:], pad)].reshape(n_b, div).mean(1)
    sl3 = np.r_[sil3, np.repeat(sil3[-1:], pad)].reshape(n_b, div).mean(1) > 0.5
    bias3 = to_bias(e3, sl3, bcal, 128)
    assert (bias3[sl3] == MUTE_BIAS).all()
    y3, sup3 = _sim_usb(seq3, rate, dial, gt, ht, bias=bias3, bcal=bcal, pa=128, env_div=div, fs=fs)
    sc3 = _spec_corr(y3, x3, fs=fs)
    assert sc3 > 0.68, sc3
    assert sup3 > 15.0, sup3

    # 4. Sweep: exact Hz phase tracking across the g=32 and g=64 slope doublings
    hz_s = sweep(rate)
    ph_s = np.r_[0.0, np.cumsum(2.0 * np.pi * hz_s / rate)]
    seq_s = track_phase(ph_s, np.zeros(len(hz_s), bool), rate, dial, gt, ht)
    got_s = np.interp(seq_s.astype(float), gt, ht) - dial
    n10 = len(hz_s) // 20
    rms_10ms = float(np.sqrt(np.mean((got_s[:n10 * 20].reshape(n10, 20).mean(1) -
                                      hz_s[:n10 * 20].reshape(n10, 20).mean(1)) ** 2)))
    assert rms_10ms < 5.0, rms_10ms

    # 5. Clean-room APC-CESSB on voiced speech through the driver-gain ladder (4 kHz, pa=120 --deep):
    # raises opposite-sideband suppression sharply while keeping formant structure intact.
    def run_gains(sig, r=4000, d=8, ehz=100.0, lead_ms=0.0, lag_ms=0.0):
        ph_g, sil_g, env_g = analytic_speech(sig, fs, r, env_hz=ehz)
        ls = int(round(lead_ms * 1e-3 * r))
        if ls:
            env_g = shift_slots(env_g, ls)
            sil_g = shift_slots(sil_g, ls)
        seq_g = track_phase(ph_g, np.zeros_like(sil_g), r, dial, gt, ht, env_div=d)
        nb = (len(seq_g) + d - 1) // d
        pd = nb * d - len(seq_g)
        eg = np.r_[env_g, np.repeat(env_g[-1:], pd)].reshape(nb, d).mean(1)
        sg = np.r_[sil_g, np.repeat(sil_g[-1:], pd)].reshape(nb, d).mean(1) > 0.5
        cg = to_gains(eg, sg, gmap, 120, deep=True)
        return _sim_usb(seq_g, r, dial, gt, ht, bias=cg, pa=120, env_div=d,
                        fs=max(fs, r * 2), gmap=gmap, env_lag_ms=lag_ms)

    y_raw, sup_raw = run_gains(x3)
    x3_apc = apc_cessb(x3, fs, env_hz=85.0, n_iter=8, knee=0.55)
    y_apc, sup_apc = run_gains(x3_apc)
    assert sup_apc > sup_raw + 6.0 and sup_apc > 28.0, (sup_raw, sup_apc)
    sc_apc_ref = _spec_corr(y_apc, x3_apc, fs=fs)
    sc_apc = _spec_corr(y_apc, x3, fs=fs)
    assert sc_apc_ref > 0.95 and sc_apc > 0.60, (sc_apc_ref, sc_apc)

    # 6. Envelope lead alignment (--env-lead-ms): cancels the radio's 1.75 ms early envelope on a
    # 700 + 900 Hz two-tone pair (200 Hz envelope beat, 4 kHz / div 4 / 300 Hz envelope).
    x_pair = np.sin(2.0 * np.pi * 700.0 * t) + np.sin(2.0 * np.pi * 900.0 * t)
    yp0, _ = run_gains(x_pair, r=4000, d=4, ehz=300.0, lead_ms=0.0, lag_ms=-1.75)
    yp1, _ = run_gains(x_pair, r=4000, d=4, ehz=300.0, lead_ms=-1.75, lag_ms=-1.75)

    def pair_purity(y):
        seg = y[int(0.1 * fs):int(0.9 * fs)]
        p = np.abs(np.fft.rfft(seg * np.hanning(len(seg)))) ** 2
        fr = np.fft.rfftfreq(len(seg), 1.0 / fs)
        band = (fr >= 300.0) & (fr <= 2800.0)
        both = (np.abs(fr - 700.0) <= 25.0) | (np.abs(fr - 900.0) <= 25.0)
        return float(10.0 * np.log10((p[both].sum() + 1e-30) / (p[band & ~both].sum() + 1e-30)))

    pur0, pur1 = pair_purity(yp0), pair_purity(yp1)
    assert pur1 > pur0 + 5.0 and pur1 > 14.0, (pur0, pur1)

    # 7. Pre-emphasis shelf: flat at 600 Hz, +2.0 dB at 2200 Hz
    x_lo = np.sin(2.0 * np.pi * 600.0 * t)
    x_hi = np.sin(2.0 * np.pi * 2200.0 * t)
    g_lo = 20.0 * np.log10(np.std(preemph_shelf(x_lo, fs, 2.0)[400:-400]) / np.std(x_lo[400:-400]))
    g_hi = 20.0 * np.log10(np.std(preemph_shelf(x_hi, fs, 2.0)[400:-400]) / np.std(x_hi[400:-400]))
    assert abs(g_lo) < 0.05 and abs(g_hi - 2.0) < 0.1, (g_lo, g_hi)

    print("mini_fmssb selftest ok (tone=%.1f Hz sup=%.1f dB, voice corr=%.3f sup=%.1f dB, "
          "apc sup=%.1f->%.1f dB, lead purity=%.1f->%.1f dB, sweep=%.2f Hz rms)" % (
              peak1, sup1, sc3, sup3, sup_raw, sup_apc, pur0, pur1, rms_10ms))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("cal", nargs="?")
    ap.add_argument("out", nargs="?")
    ap.add_argument("--wav")
    ap.add_argument("--start", type=float, default=0.0)
    ap.add_argument("--secs", type=float, default=4.5)
    ap.add_argument("--rate", type=int, default=2000)   # image 10: 0 late writes at 2,000 a second, 13% late at 3,333 (runs mini-fmssb0/2)
    ap.add_argument("--dial", type=int, default=600)
    ap.add_argument("--env", help="bias table (tools/data/bias_cal.json): add the envelope (image 11 on)")
    ap.add_argument("--pa", type=int, default=128, help="the bias the module keys with (the envelope's top)")
    ap.add_argument("--env-div", type=int, default=10, help="writes per envelope write")
    ap.add_argument("--gains", help="driver-gain map (tools/data/pagain_map.json): with --env, the "
                    "envelope by the fast driver gains at a held bias --pa (image 12 on; 112 or 120)")
    ap.add_argument("--env-hz", type=float, default=50.0, help="the envelope's low-pass (with --gains 100 at most: faster, "
                    "a code every millisecond, the gain codes do not settle, run mini-fmssb17; the bias follows ~80 Hz)")
    ap.add_argument("--deep", action="store_true", help="with --gains: the ladder down to C3 (-36 dB), no separate mute")
    ap.add_argument("--apc", action="store_true", help="run iterative APC-CESSB before polar extraction (matches --apc-hz)")
    ap.add_argument("--apc-hz", type=float, default=0.0, help="APC envelope low-pass Hz (0: match --env-hz)")
    ap.add_argument("--apc-iter", type=int, default=8, help="APC alternating-projection iterations (default 8)")
    ap.add_argument("--apc-knee", type=float, default=0.55, help="APC soft-knee fraction (1.0: smooth only, no compression)")
    ap.add_argument("--env-lead-ms", type=float, default=0.0, help="move the envelope ahead of the phase, ms (< 0: later; the radio wants about -1.75)")
    ap.add_argument("--preemph", type=float, default=0.0, help="zero-phase HF shelf boost above 1.3 kHz (dB)")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args(argv)
    if a.selftest:
        return selftest()
    if not a.cal or not a.out:
        ap.error("CAL.json and OUT.h are required (or --selftest)")
    if a.env and a.env_div < 2:
        ap.error("--env-div must be at least 2")
    with open(a.cal) as f:
        gt, ht = gain_table(json.load(f))
    if a.wav:
        import soundfile as sf
        x, fs = sf.read(a.wav)
        if x.ndim > 1:
            x = x[:, 0]
        x = x[int(a.start * fs):int((a.start + a.secs) * fs)]
        if a.preemph:
            x = preemph_shelf(x, fs, a.preemph)
        if a.apc:
            apc_hz = a.apc_hz if a.apc_hz > 0.0 else a.env_hz
            x = apc_cessb(x, fs, env_hz=apc_hz, n_iter=a.apc_iter, knee=a.apc_knee)
        ph, sil, env = analytic_speech(x, fs, a.rate, env_hz=a.env_hz)
        text = "speech " + os.path.basename(a.wav)
    else:
        hz = sweep(a.rate)
        ph = np.r_[0.0, np.cumsum(2.0 * np.pi * hz / a.rate)]
        sil = np.zeros(len(hz), bool)
        env = np.ones(len(hz))
        text = "sweep 300-2700 Hz"
    env_div = a.env_div if a.env else 0
    # with --env the bias mutes the pauses, so the phase keeps tracking through them: parking at
    # gain 0 and re-locking at each onset cost 0.025 STOI on the host model (0.703 -> 0.728) and
    # showed on air (mini-fmssb11 0.61/0.65 against mini-fmssb8's ungated 0.63/0.69)
    seq = track_phase(ph, np.zeros_like(sil) if a.env else sil, a.rate, a.dial, gt, ht, env_div=env_div)
    bias = None
    if a.env:
        with open(a.env) as f:
            bcal = json.load(f)
        if not 0 < a.pa <= bcal["pa_max"]:
            ap.error("--pa must be 1..%d (the stock low power's bias)" % bcal["pa_max"])
        div = a.env_div
        lead_slots = int(round(a.env_lead_ms * 1e-3 * a.rate))
        env_s = shift_slots(env, lead_slots) if lead_slots else env
        sil_s = shift_slots(sil, lead_slots) if lead_slots else sil
        # each envelope write stands for its DIV writes: the envelope's mean over them, muted
        # only if most of them are pauses
        n = (len(seq) + div - 1) // div
        pad = n * div - len(seq)
        e = np.r_[env_s, np.repeat(env_s[-1:], pad)].reshape(n, div).mean(1)
        sl = np.r_[sil_s, np.repeat(sil_s[-1:], pad)].reshape(n, div).mean(1) > 0.5
        if a.gains:
            with open(a.gains) as f:
                gmap = json.load(f)
            if str(a.pa) not in gmap["level_db"]:
                ap.error("--pa must be one of the map's biases: %s" % ", ".join(gmap["level_db"]))
            bias = to_gains(e, sl, gmap, a.pa, a.deep)
        else:
            bias = to_bias(e, sl, bcal, a.pa)
        print("envelope: %d values (1 every %d writes%s), %d..%d, %.0f%% muted" % (
            len(bias), div, (", lead %+.2f ms" % a.env_lead_ms) if lead_slots else "",
            bias.min(), bias.max(), 100.0 * np.mean((bias & 0xFF == (GAINS_DEEP if a.deep else GAINS_MUTE)) if a.gains else (bias == MUTE_BIAS))))
    write_h(a.out, seq, a.rate, a.dial, text, bias, a.env_div, a.pa)
    got = np.interp(seq.astype(float), gt, ht) - a.dial
    want = np.diff(ph) * a.rate / (2.0 * np.pi)
    print("%s: %d writes (%.2f s), gains %d..%d, %.0f%% pauses, mean error %.1f Hz" % (
        a.out, len(seq), len(seq) / a.rate, seq.min(), seq.max(), 100.0 * np.mean(sil),
        float(np.mean((got - want)[~sil])) if (~sil).any() else 0.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
