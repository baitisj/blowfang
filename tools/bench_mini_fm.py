#!/usr/bin/env python3
"""bench_mini_fm.py: reads the UV-5R Mini's FM receiver runs (radios/uv5rmini/mod/fmprobe.c,
mod/hsfm.c) from the module's lines as the bench runner keeps them (mini-system.out). Host-only:
nothing here talks to a radio. Findings: docs/uv5rmini-fm-receiver.md.

  bench_mini_fm.py audio  mini-system.out OUTDIR   fmprobe FP_MODE 7: each capture to a WAV
                                                    (9.4 kHz, mean removed) and its tone and offset
  bench_mini_fm.py grabs  mini-system.out          FP_MODE 6: where a CW carrier sits in each
                                                    512-word grab, read as real and as I/Q
  bench_mini_fm.py adc    mini-system.out          FP_MODE 14: each dump's mean, spread and
                                                    strongest lines, real and as interleaved I/Q
  bench_mini_fm.py filters mini-system.out runner.log   FP_MODE 13: the channel filters' response
                                                    sweep, and each filter's tone SNR per Pluto send
  bench_mini_fm.py hsfm   mini-system.out          hsfm: halves a second, ring drops, squelch, and
                                                    the seconds kept while it played

The FM block's output is its discriminator at 601.6 kS/s, about -337 counts a kHz (the carrier's
offset is the mean). SPDX-License-Identifier: MIT"""
import argparse
import math
import os
import re
import statistics
import sys
import wave

import numpy as np

FS = 601600.0                                     # the discriminator's rate, samples a second
COUNTS_PER_KHZ = 337.0                            # (negative: a carrier above the tuning reads below 0)
AUDIO_FS = 9400                                   # FP_MODE 7: boxcar means of 64


def read_lines(path):
    with open(path, errors="replace") as f:
        return f.read().splitlines()


def words_s32(hexwords):
    """32-bit words written as hex, two's complement"""
    return np.array(hexwords, np.uint32).view(np.int32).astype(float)


# ---- audio (FP_MODE 7) ----
RE_AUD = re.compile(r"fp a (\d+) (\d+) ([0-9A-Fa-f]+)\s*$")


def audio_caps(lines):
    """{capture: samples} from "fp a N IDX HEX..." lines (46 four-digit s16 words a line)"""
    caps = {}
    for ln in lines:
        m = RE_AUD.search(ln)
        if m:
            h = m.group(3)
            caps.setdefault(int(m.group(1)), {})[int(m.group(2))] = [int(h[k:k + 4], 16) for k in range(0, len(h), 4)]
    return {n: np.concatenate([np.array(d[i], np.uint16).view(np.int16) for i in sorted(d)]).astype(float)
            for n, d in sorted(caps.items())}


def tone_report(x, fs=AUDIO_FS):
    """(carrier offset kHz, tone Hz, tone/noise dB over 7 bins, peak deviation kHz if a sine)"""
    off_khz = -x.mean() / COUNTS_PER_KHZ
    y = x - x.mean()
    p = np.abs(np.fft.rfft(y * np.hanning(len(y)))) ** 2
    f = np.fft.rfftfreq(len(y), 1 / fs)
    low = int(np.sum(f <= 200))
    k = int(np.argmax(p[low:])) + low
    band = (f > 300) & (f < 3400) & (np.abs(f - f[k]) > 60)
    snr = 10 * math.log10(p[k - 3:k + 4].sum() / (np.mean(p[band]) * 7))
    return off_khz, float(f[k]), snr, math.sqrt(2) * y.std() / COUNTS_PER_KHZ


def cmd_audio(o):
    lines = read_lines(o.log)
    for ln in lines:
        if "fp au" in ln or "fp aw" in ln:
            print(ln.strip())
    os.makedirs(o.outdir, exist_ok=True)
    for n, x in audio_caps(lines).items():
        off, tone, snr, dev = tone_report(x)
        print(f"cap {n}: {len(x)} samples ({len(x) / AUDIO_FS:.2f} s), carrier {off:+.2f} kHz from the tuning, "
              f"tone {tone:.1f} Hz, tone/noise {snr:.1f} dB, deviation ~{dev:.2f} kHz peak if a sine")
        y = x - x.mean()
        z = np.clip(y / max(1.0, np.abs(y).max()) * 30000, -32768, 32767).astype(np.int16)
        path = os.path.join(o.outdir, f"cap{n}.wav")
        with wave.open(path, "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(AUDIO_FS)
            w.writeframes(z.tobytes())
        print("  ", path)
    return 0


# ---- grabs (FP_MODE 6) and dumps (FP_MODE 14): "fp iq ..." then "fp w ..." lines ----
RE_IQ = re.compile(r"fp iq (\S+) (-?\d+)(?: (\d+) (-?\d+))?")
RE_W = re.compile(r"fp w \w+ (.*)")


def dumps(lines):
    """[{tag, khz, pw, w}] from "fp iq TAG KHZ [N PW ...]" and the "fp w" lines under it"""
    out, cur = [], None
    for ln in lines:
        m = RE_IQ.search(ln)
        if m:
            cur = {"tag": m.group(1), "khz": int(m.group(2)), "pw": int(m.group(4)) if m.group(4) else None, "w": []}
            out.append(cur)
            continue
        m = RE_W.search(ln)
        if m and cur is not None:
            cur["w"] += [int(x, 16) for x in m.group(1).split()]
        elif cur is not None and "fp " in ln:
            cur = None
    return out


def peak_real(a, fs=FS):
    p = np.abs(np.fft.rfft((a - a.mean()) * np.hanning(len(a)))) ** 2
    f = np.fft.rfftfreq(len(a), 1 / fs)
    i = int(np.argmax(p[2:])) + 2
    return float(f[i]), 10 * math.log10(p[i] / np.median(p))


def peak_iq(a, fs=FS):
    z = a[0::2] + 1j * a[1::2]
    p = np.fft.fftshift(np.abs(np.fft.fft((z - z.mean()) * np.hanning(len(z)))) ** 2)
    f = np.fft.fftshift(np.fft.fftfreq(len(z), 2 / fs))
    p[np.abs(f) < 1500] = 0
    i = int(np.argmax(p))
    return float(f[i]), 10 * math.log10(p[i] / np.median(p))


def cmd_grabs(o):
    for g in dumps(read_lines(o.log)):
        if len(g["w"]) != 512:
            continue
        a = words_s32(g["w"])
        fr, dr = peak_real(a)
        fi, di = peak_iq(a)
        print(f"{g['tag']:8s} {g['khz']:7d} pw {g['pw'] if g['pw'] is not None else '-':>4}  "
              f"real peak {fr / 1e3:7.1f} kHz {dr:5.1f} dB   iq peak {fi / 1e3:+7.1f} kHz {di:5.1f} dB")
    return 0


def top_lines(s, n=3):
    p = np.abs(np.fft.fft((s - s.mean()) * np.hanning(len(s)))) ** 2
    m = len(s)
    return " ".join(f"{(k if k < m / 2 else k - m)}:{10 * math.log10(p[k] / np.median(p)):.0f}dB"
                    for k in np.argsort(p)[::-1][:n])


def cmd_adc(o):
    for g in dumps(read_lines(o.log)):
        if not g["w"]:
            continue
        x = words_s32(g["w"])
        e, d = x[0::2], x[1::2]
        corr = np.corrcoef(e - e.mean(), d - d.mean())[0, 1] if len(d) > 1 else float("nan")
        print(f"{g['tag']:9s} {g['khz']} n {len(x)} mean {x.mean():.0f} sd {x.std():.0f} real[{top_lines(x)}] "
              f"cplx[{top_lines(e + 1j * d)}] corr_eo {corr:.2f}")
    return 0


# ---- the channel filters (FP_MODE 13) ----
RE_RS = re.compile(r"module (\d\d:\d\d:\d\d\.\d+): fp rs (\w+) (-?\d+) (-?\d+)")
RE_CF = re.compile(r"module (\d\d:\d\d:\d\d\.\d+): fp cf (\w+) (-?\d+) (-?\d+) (-?\d+) (-?\d+)")
ID_S = 3.7 + 1.0                                  # the Pluto's MCW ID at each end of a send, and a margin


def secs(hms):
    h, m, s = hms.split(":")
    return int(h) * 3600 + int(m) * 60 + float(s)


def filter_rows(out_lines, log_lines):
    """the response sweep {filter: [(kHz, pw)]} and, per send, {filter: (median SNR dB, median pw, n)}"""
    rs, cf = {}, []
    for ln in out_lines:
        m = RE_RS.search(ln)
        if m:
            rs.setdefault(m.group(2), []).append((int(m.group(3)), int(m.group(4))))
        m = RE_CF.search(ln)
        if m:
            cf.append((secs(m.group(1)), m.group(2), int(m.group(3)), int(m.group(4)), int(m.group(5))))
    sends, gain, t0 = [], None, None
    for ln in log_lines:
        m = re.search(r"--gain (-?\d+)", ln)
        if m and "send" in ln:
            gain = int(m.group(1))
        m = re.search(r"^start (\d\d:\d\d:\d\d)Z", ln)
        if m:
            t0 = secs(m.group(1))
        m = re.search(r"^end (\d\d:\d\d:\d\d)Z", ln)
        if m and t0 is not None:
            sends.append((gain, t0 + ID_S, secs(m.group(1)) - ID_S))
    rows = []
    names = sorted({c[1] for c in cf}, key=lambda n: (n != "stock", n))
    for g, a, b in sends:
        row = {}
        for f in names:
            v = [(10 * math.log10(max(tn, 1) / max(ms - tn, 1)), pw) for (t, ff, pw, ms, tn) in cf
                 if ff == f and a <= t <= b and ms > 0]
            if v:
                row[f] = (statistics.median(x[0] for x in v), statistics.median(x[1] for x in v), len(v))
        rows.append((g, row))
    return rs, rows


def cmd_filters(o):
    rs, rows = filter_rows(read_lines(o.log),
                           read_lines(o.runner_log))
    for f, v in rs.items():
        print("rs", f, " ".join(f"{d}:{p}" for d, p in v))
    for g, row in rows:
        print("  ".join([f"gain {g:4d}"] + [f"{f} snr {s:6.1f} dB pw {p:4.0f} n {n:2d}" for f, (s, p, n) in row.items()]))
    return 0


# ---- hsfm ----
def hsfm_seconds(lines):
    """[(kind, {field: int})] for each "fh sec=N ..." (not playing) and "fh ps N ..." (playing) line"""
    out = []
    for ln in lines:
        m = re.search(r"fh (sec=\d+|ps \d+)((?: \w+=-?\d+)+)", ln)
        if m:
            kv = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", m.group(1) + m.group(2))}
            out.append(("play" if m.group(1).startswith("ps") else "idle", kv))
    return out


def cmd_hsfm(o):
    lines = read_lines(o.log)
    rows = hsfm_seconds(lines)
    for kind in ("idle", "play"):
        hv = [kv["hv"] for k, kv in rows if k == kind and "hv" in kv]
        sq = [kv["sq"] for k, kv in rows if k == kind and "sq" in kv]
        if hv:
            print(f"{kind}: {len(hv)} s, halves a second median {statistics.median(hv):.0f} (1,175 = none missed), "
                  f"min {min(hv)}, squelch open {sum(sq)} s")
    ov = [kv["ov"] for _, kv in rows if "ov" in kv]
    if ov:
        print(f"ring drops by the end: {ov[-1]}")
    nz = [(kv["nz"], kv["sq"]) for k, kv in rows if k == "idle" and "nz" in kv]
    if nz:
        shut = [n for n, s in nz if not s]
        opened = [n for n, s in nz if s]
        if shut:
            print(f"noise while shut: median {statistics.median(shut):.0f}")
        if opened:
            print(f"noise while open: median {statistics.median(opened):.0f}")
    for ln in lines:
        if "fh end" in ln or "fh irq" in ln or "fh fm" in ln:
            print(ln.strip())
    return 0


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("audio")
    s.add_argument("log")
    s.add_argument("outdir")
    s.set_defaults(fn=cmd_audio)
    for name, fn in (("grabs", cmd_grabs), ("adc", cmd_adc), ("hsfm", cmd_hsfm)):
        s = sub.add_parser(name)
        s.add_argument("log")
        s.set_defaults(fn=fn)
    s = sub.add_parser("filters")
    s.add_argument("log")
    s.add_argument("runner_log")
    s.set_defaults(fn=cmd_filters)
    return ap.parse_args(argv)


def main(argv=None):
    o = options(argv)
    return o.fn(o)


if __name__ == "__main__":
    sys.exit(main())
