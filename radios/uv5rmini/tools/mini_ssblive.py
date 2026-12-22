#!/usr/bin/env python3
"""Clips and checks for SSB made on the radio while it is sent (mod/ssblive.h, fmssb.c -D FS_LIVE).

  mini_ssblive.py clip SPEECH.wav OUT.h [--start S] [--secs N] [--rate R]
  mini_ssblive.py writes HOST CLIP.h OUT.bin [--split N] [--iters I] [--drive D]
  mini_ssblive.py score HOST SPEECH.wav [--start S] [--secs N] [--iters I] [--drive D]
  mini_ssblive.py selftest HOST

HOST is mod/host/ssblive_host.c built on the PC: the radio's own arithmetic as a filter.
clip: 8 kHz mu-law speech as mod/fmssb.c's header (whole blocks of 64 samples; --rate: the writes
a second it is paced at, 8000 on the radio, slower in the simulator).
writes: the bytes the radio should send for that clip, each over from a fresh start.
score: STOI and the sidebands through the measured model (mini_fmssb_model.py), the envelope
1.75 ms early as on the radio.
SPDX-License-Identifier: MIT"""
import argparse
import json
import os
import re
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mini_fmssb as mf  # noqa: E402
import mini_fmssb_model as mm  # noqa: E402

FS, HOP, DIV, PA, DIAL = 8000, 64, 8, 120, 600
DELAY = 66          # the block, and the tracker's two samples ahead


def speech(path, start, secs):
    import soundfile as sf
    from scipy.signal import resample_poly
    x, fs = sf.read(path)
    if x.ndim > 1:
        x = x[:, 0]
    x = x[int(start * fs):int((start + secs) * fs)]
    x = resample_poly(x, FS, fs) if fs != FS else x
    x = x[:len(x) // HOP * HOP]
    return np.round(32000 * x / max(np.max(np.abs(x)), 1e-9)).astype(int)


def ulaw(x):
    m = np.minimum(np.abs(x), 32635) + 132
    e = np.floor(np.log2(m)).astype(int) - 7
    return (~(np.where(x < 0, 0x80, 0) | e << 4 | (m >> (e + 3) & 15)) & 0xFF).astype(np.uint8)


def unulaw(b):
    u = ~np.asarray(b, int) & 0xFF
    v = (((u & 15) << 3) + 132 << (u >> 4 & 7)) - 132
    return np.where(u & 0x80, -v, v)


def run(host, x, iters=0, drive=16):
    r = subprocess.run([host, str(iters), str(drive)], input=np.asarray(x, "<i2").tobytes(),
                       capture_output=True, check=True)
    return np.frombuffer(r.stdout, np.uint8)


def heard(out, up=4):
    """the writes through the measured model -> (complex baseband on the dial, its rate)"""
    cal = json.load(open(os.path.join(HERE, "data", "fskhold_cal.json")))
    gmap = json.load(open(os.path.join(HERE, "data", "pagain_map.json")))
    seq = out.astype(int)
    env = (PA << 8 | seq[::DIV]).astype(np.uint16)
    seq[::DIV] = np.r_[0, seq[DIV - 1:-1:DIV]]     # an envelope write: the frequency holds
    defs = {
        "FS_RATE": FS,
        "FS_DIAL_HZ": DIAL,
        "FS_ENV_DIV": DIV,
        "FS_ENVG": 1,
        "FS_PA": PA,
    }
    return mm.model(cal, seq, env, defs, gmap=gmap, env_lag_ms=-1.75, up=up)


def write_clip(path, x, rate, text):
    b = ulaw(x)
    with open(path, "w") as f:
        f.write("/* written by radios/uv5rmini/tools/mini_ssblive.py: %s, 8 kHz mu-law, for mod/fmssb.c"
                " -D FS_LIVE. SPDX-License-Identifier: MIT */\n" % text)
        f.write('#define FS_TEXT "%s"\n#define FS_N %du\n#define FS_RATE %du\n#define FS_DIAL_HZ %d\n'
                "#define FS_ENV_DIV %du\n#define FS_PA %du\n#define FS_ENVG 1\n#define FS_LIVE 1\n"
                % (text, len(b), rate, DIAL, DIV, PA))
        f.write("static const uint8_t FS_PCM[FS_N] = {\n")
        for i in range(0, len(b), 24):
            f.write("  " + ", ".join("%d" % v for v in b[i:i + 24]) + ",\n")
        f.write("};\n")


def read_clip(path):
    t = open(path).read()
    return unulaw([int(v) for v in re.findall(r"\d+", t[t.index("{", t.index("FS_PCM[")):].split("}")[0])])


def selftest(host):
    # the core's tables are the measured ones
    core = open(os.path.join(HERE, "..", "mod", "ssblive_core.h")).read()

    def table(name):
        return core[core.index("{", core.index(name + "[")):].split("};")[0]

    gt, ht = mf.gain_table(json.load(open(os.path.join(HERE, "data", "fskhold_cal.json"))))
    assert list(gt) == list(range(0, 97, 4))
    assert [int(v) for v in re.findall(r"\d+", table("SL_HZ10"))] == [round(10 * h) for h in ht]
    codes, d = mf.gain_ladder(json.load(open(os.path.join(HERE, "data", "pagain_map.json"))), PA, True)
    rows = re.findall(r"\{0x(\w\w), (\d+)\}", table("SL_LADDER"))
    assert [int(c, 16) for c, _ in rows] == [int(c) for c in codes]
    under = [round(32768 * 10 ** ((a + b) / 40)) for a, b in zip(d, d[1:])] + [0]
    assert [int(v) for _, v in rows] == under

    x = np.arange(-32000, 32001, 7)
    assert np.max(np.abs(unulaw(ulaw(x)) - x)) <= 512

    t = np.arange(2 * FS) / FS
    # one tone: the carrier sits on it, at a level that does not move
    out = run(host, 20000 * np.sin(2 * np.pi * 1000 * t), drive=8)
    z, zfs = heard(out)
    z = z[zfs // 4:]
    f = np.fft.fftfreq(len(z), 1 / zfs)
    peak = f[np.argmax(np.abs(np.fft.fft(z * np.hanning(len(z)))))]
    assert abs(peak - 1000) < 2 and len(set(out[FS // 4::DIV])) == 1, (peak, set(out[FS // 4::DIV]))
    # a voice-like sound (harmonics of 125 Hz, a level that comes and goes): the wanted sideband
    # over the other, better with every APC pass; quiet and loud talkers alike; 6 dB more drive louder
    v = sum(np.cos(2 * np.pi * 125 * k * t + k * k) / k for k in range(3, 21)) * (0.55 + 0.45 * np.sin(2 * np.pi * 3 * t))
    v = 30000 * v / np.max(np.abs(v))
    osb = [mm.osb_db(*heard(run(host, v, i, 8))) for i in (0, 2, 4)]
    assert osb[0] > 12 and osb[1] > osb[0] + 2 and osb[2] > osb[1], osb

    def power(o):
        return float(10 * np.log10(np.mean(np.abs(heard(o)[0]) ** 2)))

    loud, quiet, driven = power(run(host, v, 0, 8)), power(run(host, v / 10, 0, 8)), power(run(host, v, 0, 16))
    assert abs(loud - quiet) < 0.5 and driven > loud + 2, (loud, quiet, driven)
    assert set(run(host, np.zeros(1024))[::DIV]) == {0xC3}      # silence: the ladder's foot
    run(host, 32767 * np.sign(np.sin(2 * np.pi * 440 * t)), 8, 32)   # full scale: no overflow (sanitizer)
    print("mini_ssblive selftest ok (tone %.0f Hz, opposite sideband %.1f, %.1f, %.1f dB down at 0, 2, 4 passes, "
          "6 dB drive %+.1f dB)" % (peak, *osb, driven - loud))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="do", required=True)
    p = {n: sub.add_parser(n) for n in ("clip", "writes", "score", "selftest")}
    for n in ("writes", "score", "selftest"):
        p[n].add_argument("host")
    for n in ("clip", "score"):
        p[n].add_argument("wav")
        p[n].add_argument("--start", type=float, default=0.0)
        p[n].add_argument("--secs", type=float, default=5.9)
    p["clip"].add_argument("out")
    p["clip"].add_argument("--rate", type=int, default=FS)
    p["writes"].add_argument("clip")
    p["writes"].add_argument("out")
    p["writes"].add_argument("--split", type=int, default=0)
    for n in ("writes", "score"):
        p[n].add_argument("--iters", type=int, default=0)
        p[n].add_argument("--drive", type=int, default=16)
    a = ap.parse_args(argv)
    if a.do == "selftest":
        return selftest(a.host)
    if a.do == "clip":
        x = speech(a.wav, a.start, a.secs)
        write_clip(a.out, x, a.rate, "live " + os.path.basename(a.wav))
        print("%s: %d samples (%.2f s)" % (a.out, len(x), len(x) / FS))
        return 0
    if a.do == "writes":
        x = read_clip(a.clip)
        parts = [x[:a.split], x[a.split:]] if a.split else [x]
        open(a.out, "wb").write(b"".join(run(a.host, q, a.iters, a.drive).tobytes() for q in parts))
        return 0
    from pystoi import stoi
    from scipy.signal import butter, resample_poly, sosfiltfilt
    x = speech(a.wav, a.start, a.secs)
    z, zfs = heard(run(a.host, x, a.iters, a.drive))
    bp = butter(6, mm.BAND, "bandpass", fs=FS, output="sos")
    y = sosfiltfilt(bp, resample_poly(z, FS, zfs).real)[DELAY:]
    ref = sosfiltfilt(bp, x / 32768.0)[:len(y)]
    print("STOI %.3f  opposite sideband %.1f dB down  hi-adj %.1f dB down  mean power %.1f dB" % (
        stoi(ref, y, FS), mm.osb_db(z, zfs), mm.hi_adj_db(z, zfs), 10 * np.log10(np.mean(np.abs(z) ** 2))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
