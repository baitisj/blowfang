#!/usr/bin/env python3
"""Read pluto_sotto's records (pluto_sotto.c says what they are) and keep each talk it heard:

  OUTDIR/<MHz>_<UTC>.wav     the voice, 8 kHz
  OUTDIR/<MHz>_<UTC>.sotto   its sotto 1200 superframes (sotto/c's sotto_dec -1200 plays them)
  OUTDIR/talks.jsonl         a line a talk: who, how much of it came, level, carrier error, deviation
  OUTDIR/packets.jsonl       a line a packet, good or bad
  OUTDIR/levels.jsonl        a line a second: the channel's level and floor, the converter's peak

Each talk is also said on a line as it ends. pluto_bench.py sotto runs the listener on the Pluto and
gives its output to this; on its own:  pluto_sotto.py STREAM|- OUTDIR [--hz 440850000] [--t0 EPOCH]
SPDX-License-Identifier: MIT
"""
import argparse
import json
import os
import struct
import sys
import time


def records(f):
    """-> (tag, body) for each record: JSON as a dict, 'S' and 'W' as bytes. One cut short is left out"""
    while True:
        h = f.read(5)
        if len(h) < 5:
            return
        tag, n = chr(h[0]), struct.unpack("<I", h[1:])[0]
        if tag not in "LPOSWE":
            raise SystemExit(f"pluto_sotto.py: bad record {h!r}")
        b = f.read(n)
        if len(b) < n:
            return
        yield tag, b if tag in "SW" else json.loads(b)


def line(t, name=None):
    """a talk in words"""
    lost = t["superframes"] - t["heard"]
    return (f"{t['call'] or 'no call sign'}: {t['voice_s']:.1f} s of voice, "
            + ("all of it heard" if not lost else f"{lost * 0.04:.1f} s of it lost")
            + f"; packets {t['packets_good']} good, {t['packets_bad']} bad; {t['level_dbfs']:.0f} dBFS, "
            f"{t['over_floor_db']:.0f} dB over the floor; carrier {t['carrier_hz']:+.0f} Hz, "
            f"deviation {t['deviation_hz'] / 1000:.1f} kHz" + (f" -> {name}" if name else ""))


def keep(f, outdir, hz, t0, say=print, heard=None):
    """the records from f into outdir -> the end's totals (None: the stream was cut). heard(path): called
    with each talk's WAV"""
    os.makedirs(outdir, exist_ok=True)
    end, base, clipped = None, None, False
    with open(os.path.join(outdir, "talks.jsonl"), "a") as talks, \
            open(os.path.join(outdir, "packets.jsonl"), "a") as packets, \
            open(os.path.join(outdir, "levels.jsonl"), "a") as levels:
        for tag, b in records(f):
            if tag in "LPO":
                b = {"utc": utc(t0 + b["t"]), **b}
            if tag == "L":
                levels.write(json.dumps(b) + "\n")
                levels.flush()
                if b["clipped"] and not clipped:
                    say(f"{b['utc']} the signal is too strong for this gain (it is clipping): lower --gain")
                clipped = clipped or bool(b["clipped"])
            elif tag == "P":
                packets.write(json.dumps(b) + "\n")
                packets.flush()
            elif tag == "O":
                base = f"{hz / 1e6:.4f}_{b['utc'].replace('-', '').replace(':', '').replace('.', '')}"
                b["file"] = base + ".wav"
                talks.write(json.dumps(b) + "\n")
                talks.flush()
                say(f"{b['utc']} {line(b, b['file'])}")
            elif tag in "SW":
                p = os.path.join(outdir, base + (".sotto" if tag == "S" else ".wav"))
                with open(p, "wb") as o:
                    o.write(b)
                if tag == "W" and heard:
                    heard(p)
            else:
                end = b
                break
    return end


def utc(t):
    return time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(t)) + f".{int(t % 1 * 10)}Z"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("stream")
    ap.add_argument("outdir")
    ap.add_argument("--hz", type=int, default=440_850_000)
    ap.add_argument("--t0", type=float, default=None, help="the stream's start, epoch s (default: now)")
    a = ap.parse_args(argv)
    f = sys.stdin.buffer if a.stream == "-" else open(a.stream, "rb")
    print(json.dumps(keep(f, a.outdir, a.hz, time.time() if a.t0 is None else a.t0)))


if __name__ == "__main__":
    main()
