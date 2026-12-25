#!/usr/bin/env python3
"""bench_wavstats: the levels of a WAV of somebody talking, as JSON, on hamlet (the runner's decode
step, DECODERS "wavstats" in bench_runner.py).

  bench_wavstats.py IN.wav OUT.json     IN: 16-bit PCM, mono or stereo (the first channel), any rate
                                        (ic7100.rec's WAV, usbwav's OUT)

Only levels come back, never the audio: the WAV may hold somebody's voice, so it stays on hamlet.
50 ms blocks are split into talk and pause by level (the floor is the 10th percentile of the block
levels; a block TALK_DB over it is talk). OUT holds the block level percentiles, how long the talk
and the pauses were, the stretches of talk (start and length), and the level in bands of 1/3
octave for the talk and for the pauses, so a hiss under the voice shows as how far the talk stands
over the pauses band by band (the K6 USB TRX's hiss, 2026-12-25). numpy only.
SPDX-License-Identifier: MIT"""
import json
import sys
import wave

import numpy as np

BLOCK_S = 0.05
TALK_DB = 10.0
GAP_S = 0.4
BANDS_HZ = (
    100,
    125,
    160,
    200,
    250,
    315,
    400,
    500,
    630,
    800,
    1000,
    1250,
    1600,
    2000,
    2500,
    3150,
    4000,
    5000,
    6300,
)


def read_wav(path):
    """-> (samples as float in -1..1, rate)"""
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            raise SystemExit(f"{path}: 16-bit PCM only")
        n, ch, fs = w.getnframes(), w.getnchannels(), w.getframerate()
        x = np.frombuffer(w.readframes(n), np.int16)
    return x[::ch].astype(np.float64) / 32768.0, fs


def db(p):
    return 10.0 * np.log10(np.maximum(p, 1e-20))


def stretches(mask, blk_s):
    """(start s, length s) of each run of True, gaps under GAP_S bridged"""
    out, start, last = [], None, None
    gap = int(round(GAP_S / blk_s))
    for i in np.flatnonzero(mask):
        if start is None:
            start = last = i
        elif i - last > gap:
            out.append((start, last))
            start = last = i
        else:
            last = i
    if start is not None:
        out.append((start, last))
    return [(round(a * blk_s, 2), round((b - a + 1) * blk_s, 2)) for a, b in out]


def band_levels(x, fs, blocks, blk):
    """dB FS in each 1/3 octave band over the given blocks (mean power spectrum, Hann)"""
    if not len(blocks):
        return None
    nfft = 1 << int(np.ceil(np.log2(blk)))
    win = np.hanning(blk)
    acc = np.zeros(nfft // 2 + 1)
    for b in blocks:
        acc += np.abs(np.fft.rfft(x[b * blk:(b + 1) * blk] * win, nfft)) ** 2
    acc /= len(blocks) * np.sum(win ** 2) / 2.0
    f = np.fft.rfftfreq(nfft, 1.0 / fs)
    out = {}
    for c in BANDS_HZ:
        lo, hi = c / 2 ** (1 / 6), c * 2 ** (1 / 6)
        if hi > fs / 2:
            break
        sel = (f >= lo) & (f < hi)
        if sel.any():
            out[str(c)] = round(float(db(acc[sel].sum())), 1)
    return out


def stats(x, fs):
    blk = int(fs * BLOCK_S)
    nb = len(x) // blk
    if nb < 4:
        raise SystemExit("under 0.2 s of audio")
    p = np.mean(x[:nb * blk].reshape(nb, blk) ** 2, axis=1)
    lv = db(p)
    floor = float(np.percentile(lv, 10))
    talk = lv > floor + TALK_DB
    quiet = lv < floor + 3.0
    tb, qb = np.flatnonzero(talk), np.flatnonzero(quiet)
    bt, bq = band_levels(x, fs, tb, blk), band_levels(x, fs, qb, blk)
    over = {k: round(bt[k] - bq[k], 1) for k in bt} if bt and bq else None
    pct = {f"p{q}": round(float(np.percentile(lv, q)), 1) for q in (10, 25, 50, 75, 90, 99)}
    return {
        "rate": fs,
        "seconds": round(len(x) / fs, 2),
        "block_s": BLOCK_S,
        "level_dbfs": pct,
        "peak_dbfs": round(float(db(np.max(x ** 2))), 1),
        "floor_dbfs": round(floor, 1),
        "talk_db_over_floor": TALK_DB,
        "talk_s": round(len(tb) * BLOCK_S, 2),
        "talk_median_dbfs": round(float(np.median(lv[tb])), 1) if len(tb) else None,
        "talk_over_pause_db": round(float(np.median(lv[tb]) - np.median(lv[qb])), 1)
        if len(tb) and len(qb) else None,
        "stretches": stretches(talk, BLOCK_S),
        "bands_talk_dbfs": bt,
        "bands_pause_dbfs": bq,
        "bands_talk_over_pause_db": over,
    }


def main(argv):
    if len(argv) != 3:
        raise SystemExit(__doc__)
    x, fs = read_wav(argv[1])
    r = stats(x, fs)
    json.dump(r, open(argv[2], "w"), indent=1)
    print(f"{r['seconds']} s, floor {r['floor_dbfs']} dB FS, talk {r['talk_s']} s at "
          f"{r['talk_median_dbfs']} dB FS ({r['talk_over_pause_db']} dB over the pauses), "
          f"{len(r['stretches'])} stretches")


if __name__ == "__main__":
    main(sys.argv)
