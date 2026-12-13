#!/usr/bin/env python3
"""The Mini's FSTV module's cable lines (radios/uv5rmini/mod/fstv.c) -> pictures and a summary.

    python3 fstv_lines.py mini-system.out [--out PREFIX]

"vid row LN HEX" lines (strips, VID_MODE 1: a field line's 128 pixels, 2 hex digits each) go
into PREFIX-rows.png, each field line on its picture row ((LN - 20) / 2), later lines over
earlier ones; "vid pic R HEX" lines (the held live picture, VID_MODE 2: 1 hex digit a pixel)
into PREFIX-pic.png. Both twice size. The "vid sync" and "vid grab" lines are summed up.
SPDX-License-Identifier: MIT
"""
import argparse
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pluto_fstv_rx as fr  # noqa: E402

W, H, FIRST, LAST = 128, 120, 20, 259
KV = re.compile(r"(\w+)=(-?\d+)")


def parse(text):
    rows = np.zeros((H, W), np.uint8)
    got_rows = np.zeros(H, bool)
    pic = np.zeros((H, W), np.uint8)
    got_pic = np.zeros(H, bool)
    syncs, grabs, lives = [], [], []
    for line in text.splitlines():
        i = line.find("vid ")
        if i < 0:
            continue
        line = line[i:].strip()
        parts = line.split()
        if line.startswith("vid row ") and len(parts) == 4 and len(parts[3]) == 2 * W:
            ln = int(parts[2])
            if FIRST <= ln <= LAST:
                r = (ln - FIRST) // 2
                rows[r] = np.frombuffer(bytes.fromhex(parts[3]), np.uint8)
                got_rows[r] = True
        elif line.startswith("vid pic ") and len(parts) == 4 and len(parts[3]) == W:
            r = int(parts[2])
            if 0 <= r < H:
                pic[r] = np.array([int(c, 16) * 17 for c in parts[3]], np.uint8)
                got_pic[r] = True
        elif line.startswith("vid sync "):
            syncs.append({k: int(v) for k, v in KV.findall(line)})
        elif line.startswith("vid grab "):
            grabs.append({k: int(v) for k, v in KV.findall(line)})
        elif line.startswith("vid fps="):
            lives.append({k: int(v) for k, v in KV.findall(line)})
    return rows, got_rows, pic, got_pic, syncs, grabs, lives


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--out", default=None, help="PREFIX for the PNGs (default: beside the log)")
    a = ap.parse_args(argv)
    with open(a.log, errors="replace") as f:
        rows, got_rows, pic, got_pic, syncs, grabs, lives = parse(f.read())
    out = a.out or os.path.splitext(a.log)[0] + "-fstv"
    for g in grabs:
        print(f"grab {g.get('n')} words: ok {g.get('ok')}, {g.get('tk')} ticks, mean {g.get('mi')},{g.get('mq')},"
              f" dev {g.get('ri')},{g.get('rq')}")
    ok = [s for s in syncs if s.get("ok")]
    print(f"{len(syncs)} bursts, {len(ok)} synced, {sum(1 for s in ok if s.get('vl', -1) >= 0)} with a V-sync")
    if syncs:
        z = sorted(s.get("z", 0) for s in syncs)
        print(f"z (x10): median {z[len(z) // 2]}, max {z[-1]}; front end {max(s.get('fr', 0) for s in syncs)} ms,"
              f" sync {max(s.get('sy', 0) for s in syncs)} ms at most")
    for v in lives[-3:]:
        print("live:", " ".join(f"{k}={v[k]}" for k in v))
    if got_rows.any():
        fr.write_png(out + "-rows.png", rows, 2)
        print(f"{out}-rows.png: {int(got_rows.sum())} of {H} rows")
    if got_pic.any():
        fr.write_png(out + "-pic.png", pic, 2)
        print(f"{out}-pic.png: {int(got_pic.sum())} of {H} rows")
    return 0


if __name__ == "__main__":
    sys.exit(main())
