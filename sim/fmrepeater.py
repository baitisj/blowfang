"""An FM voice repeater between two radios, for audio modes (modem/pigfsk.py): a weak uplink with
real FM threshold behaviour (complex noise ahead of an IF filter and a limiter-discriminator, so
the clicks below threshold come out as they do in a radio), the repeater's audio chain
(de-emphasis, PL high-pass, 3 kHz low-pass, pre-emphasis, deviation limiter), and a strong,
clean downlink. Host-only: nothing here talks to a radio.

  python3 -m sim.fmrepeater sweep [--profile slow] [--cnr 6:-12:-1] [--trials 4] [--json OUT]

Levels: CNR is carrier to noise in the repeater's IF bandwidth (--if-bw, 12 kHz: a 25 kHz-channel
receiver; 7.5 kHz for a narrow one). dBm is that with a noise figure (--nf 7 dB):
-174 + 10 log10(IF bw) + NF + CNR, about -126 dBm at CNR 0 dB in 12 kHz. A radio's "0.2 uV for
12 dB SINAD" (-121 dBm) sits at CNR ~ +5 dB in this model.

The PL figure is the repeater's 100 Hz tone over the noise beside it in a 2 Hz bin (0.5 s
windows) at the discriminator: what a tone squelch has to work with. Where it drops under ~6 dB
a real repeater's tone squelch starts to drop out and stops relaying; a carrier squelch set
above the noise closes earlier still. SPDX-License-Identifier: MIT
"""
import argparse
import json
import sys

import numpy as np
from scipy import signal as sps

FS_A = 8000
FS_RF = 48000
EMPH_HZ = 300.0                 # amateur FM: 6 dB an octave from ~300 Hz
EMPH_TOP = 3000.0
LIMIT_HZ = 5000.0


def _emph(fs, inverse=False):
    """pre-emphasis (zero at EMPH_HZ, pole at EMPH_TOP), or its inverse, normalised at 1 kHz"""
    w1, w2 = 1.0 / (2 * np.pi * EMPH_HZ), 1.0 / (2 * np.pi * EMPH_TOP)
    num, den = [w1, 1.0], [w2, 1.0]
    if inverse:
        num, den = den, num
    b, a = sps.bilinear(num, den, fs)
    _, h = sps.freqz(b, a, [1000.0], fs=fs)
    return b / abs(h[0]), a


def uplink(track_hz, cnr_db, if_bw=12000.0, rng=None):
    """audio as deviation in Hz at FS_A -> the repeater receiver's discriminator at FS_RF, Hz"""
    rng = np.random.default_rng() if rng is None else rng
    f = sps.resample_poly(np.asarray(track_hz, float), FS_RF // FS_A, 1)
    s = np.exp(2j * np.pi * np.cumsum(f) / FS_RF)
    sigma2 = FS_RF / (if_bw * 10 ** (cnr_db / 10))
    n = (rng.standard_normal(len(s)) + 1j * rng.standard_normal(len(s))) * np.sqrt(sigma2 / 2)
    h = sps.firwin(255, if_bw / 2, fs=FS_RF)
    y = sps.lfilter(h, 1.0, s + n)
    return np.angle(y[1:] * np.conj(y[:-1])) * FS_RF / (2 * np.pi)


def pl_snr_db(disc, pl_hz=100.0, win_s=0.5):
    """the PL tone's power over its neighbours' median (2 Hz bins), mean over windows, dB"""
    x = sps.resample_poly(disc, 1, FS_RF // 1000)                # 1 kHz
    n = int(win_s * 1000)
    vals = []
    for i in range(0, len(x) - n, n):
        X = np.abs(np.fft.rfft(x[i:i + n] * np.hanning(n))) ** 2
        k = int(round(pl_hz * win_s))
        nb = np.concatenate([X[k - 20:k - 3], X[k + 4:k + 21]])
        vals.append(X[k] / (np.median(nb) + 1e-30))
    return 10 * np.log10(np.mean(vals)) if vals else None


def repeater_audio(disc, limit_hz=LIMIT_HZ, emph=True):
    """the repeater's audio chain: discriminator (FS_RF) -> what it transmits (deviation, FS_A)"""
    lp = sps.firwin(255, 3000.0, fs=FS_RF)
    a = sps.lfilter(lp, 1.0, disc)[::FS_RF // FS_A]
    if emph:
        b, aa = _emph(FS_A, inverse=True)
        a = sps.lfilter(b, aa, a)
    hp = sps.butter(6, 300.0, btype="high", fs=FS_A, output="sos")   # the PL filter
    a = sps.sosfilt(hp, a)
    if emph:
        b, aa = _emph(FS_A)
        a = sps.lfilter(b, aa, a)
    return np.clip(a, -limit_hz, limit_hz)


def through(track_hz, cnr_db, if_bw=12000.0, rng=None, emph=True):
    """-> (audio our receiver hears off the downlink, Hz at FS_A; the PL figure, dB)"""
    d = uplink(track_hz, cnr_db, if_bw, rng)
    return repeater_audio(d, emph=emph), pl_snr_db(d)


def dbm(cnr_db, if_bw=12000.0, nf=7.0):
    return -174.0 + 10 * np.log10(if_bw) + nf + cnr_db


def sweep(profile, cnrs, trials, dev=3250.0, if_bw=12000.0, nf=7.0, seed=1, log=print):
    from modem import pigfsk as pg
    rng = np.random.default_rng(seed)
    rows = []
    for c in cnrs:
        ok = n = 0
        pls, snrs = [], []
        for t in range(trials):
            pay = pg.test_payload(t, profile)
            x, spans = pg.transmission([pay], profile, ident=False)
            y, pl = through(x * dev, c, if_bw, rng)
            got = pg.decode(y, profile)
            n += 1
            hit = [g for g in got if g["payload"] == pay]
            ok += bool(hit)
            pls.append(pl)
            if hit:
                snrs.append(hit[0]["snr_db"])
        row = {"cnr_db": c, "dbm": round(float(dbm(c, if_bw, nf)), 1), "decoded": ok, "trials": n,
               "pl_snr_db": round(float(np.mean(pls)), 1),
               "est_snr_db": round(float(np.mean(snrs)), 1) if snrs else None}
        rows.append(row)
        log(f"{profile:6s} CNR {c:+5.1f} dB ({row['dbm']:6.1f} dBm): {ok}/{n} decoded, "
            f"PL {row['pl_snr_db']:5.1f} dB, symbol SNR {row['est_snr_db']}")
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(prog="sim.fmrepeater", description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("sweep", help="decode rate of modem.pigfsk packets against the uplink's CNR")
    s.add_argument("--profile", default="slow")
    s.add_argument("--cnr", default="6:-12:-1", help="start:stop:step dB (stop included)")
    s.add_argument("--trials", type=int, default=4)
    s.add_argument("--dev", type=float, default=3250.0, help="full-scale deviation (data 77 %%, PL 23 %%)")
    s.add_argument("--if-bw", type=float, default=12000.0)
    s.add_argument("--nf", type=float, default=7.0)
    s.add_argument("--seed", type=int, default=1)
    s.add_argument("--json")
    a = ap.parse_args(argv)
    lo, hi, st = (float(v) for v in a.cnr.split(":"))
    cnrs = list(np.arange(lo, hi + st / 2, st))
    rows = sweep(a.profile, cnrs, a.trials, a.dev, a.if_bw, a.nf, a.seed)
    if a.json:
        with open(a.json, "w") as f:
            json.dump({"profile": a.profile, "dev": a.dev, "if_bw": a.if_bw, "nf": a.nf, "rows": rows}, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
