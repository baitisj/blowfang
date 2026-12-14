#!/usr/bin/env python3
"""The Mini's FSTV module's cable lines (radios/uv5rmini/mod/fstv.c) -> pictures and a summary.

    python3 fstv_lines.py mini-system.out [--out PREFIX]

"vid row LN HEX" lines (strips, VID_MODE 1: a field line's 128 pixels, 2 hex digits each) go
into PREFIX-rows.png, each field line on its picture row ((LN - 20) / 2), later lines over
earlier ones; "vid pic R H HEX" lines (the held live picture, VID_MODE 2: half H of row R, 64
pixels of 2 hex digits; older modules: "vid pic R HEX", 1 hex digit a pixel) into
PREFIX-pic.png. Both twice size. The "vid sync" and "vid grab" lines are summed up.
"vid raw B I WORDS" lines (VID_MODE 3: 16 tap words of 8 hex, I the low half, Q the high) go
into PREFIX-raw.npz (one complex array a burst, 6 MS/s, put in time order: the tap writes a burst
backwards, see fv_reverse in mod/fstv_core.h) and through tools/pluto_fstv_rx.py
with the carrier at +1.5 MHz.
"vid u|v ROW HEX" lines (VID_COLOR: a chroma row's 64 Cb or Cr samples, int8) colour the held
picture into PREFIX-color.png (4:2:0, BT.601 integers as fv_yuv_rgb565 in mod/fstv_core.h).
"datv dx S Q HEX" lines (mod/datv.c -D DATV_DUMP=1: quarter Q of strip S's last clean DXT1
payload, 64 bytes) go into PREFIX-datv.png through tools/pluto_datv.py's DXT1 decoder.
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
    raw = {}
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
        elif line.startswith("vid pic ") and len(parts) == 5 and len(parts[4]) == W:
            r, h = int(parts[2]), int(parts[3])
            if 0 <= r < H and h in (0, 1):
                pic[r, h * 64:h * 64 + 64] = np.frombuffer(bytes.fromhex(parts[4]), np.uint8)
                got_pic[r] = True
        elif line.startswith("vid raw ") and len(parts) == 5 and len(parts[4]) % 8 == 0:
            w = np.array([int(parts[4][k:k + 8], 16) for k in range(0, len(parts[4]), 8)], np.uint32)
            raw.setdefault(int(parts[2]), {})[int(parts[3])] = w
        elif line.startswith("vid sync "):
            syncs.append({k: int(v) for k, v in KV.findall(line)})
        elif line.startswith("vid grab "):
            grabs.append({k: int(v) for k, v in KV.findall(line)})
        elif line.startswith("vid fps="):
            lives.append({k: int(v) for k, v in KV.findall(line)})
    bursts = []
    for b in sorted(raw):
        w = np.concatenate([raw[b][i] for i in sorted(raw[b])])
        i = (w & 0xFFFF).astype(np.uint16).view(np.int16).astype(np.float32)
        q = (w >> 16).astype(np.uint16).view(np.int16).astype(np.float32)
        bursts.append((i + 1j * q)[::-1].conj())     # the tap writes backwards in time (fv_reverse)
    return rows, got_rows, pic, got_pic, syncs, grabs, lives, bursts


RAW_FS = 6e6
RAW_IF = 1.5e6


def color_pic(text, pic, got_pic):
    """the held picture coloured by its "vid u|v" chroma rows, or None"""
    uv = {"u": np.zeros((H // 2, W // 2), np.int32), "v": np.zeros((H // 2, W // 2), np.int32)}
    got = 0
    for m in re.finditer(r"vid ([uv]) (\d+) ([0-9a-f]{128})\b", text):
        r = int(m.group(2))
        if r < H // 2:
            uv[m.group(1)][r] = np.frombuffer(bytes.fromhex(m.group(3)), np.int8)
            got += 1
    if not got or not got_pic.any():
        return None
    u = uv["u"].repeat(2, 0).repeat(2, 1)
    v = uv["v"].repeat(2, 0).repeat(2, 1)
    y = pic.astype(np.int32)
    rgb = np.stack([y + ((359 * v + 128) >> 8),
                    y - ((88 * u + 183 * v + 128) >> 8),
                    y + ((454 * u + 128) >> 8)], axis=-1)
    return np.clip(rgb, 0, 255).astype(np.uint8)


def datv_pic(text):
    """(picture, strips got) from "datv dx S Q HEX" lines, or (None, 0)"""
    import pluto_datv as dv
    quarters = {}
    for m in re.finditer(r"datv dx (\d+) (\d) ([0-9a-f]{128})\b", text):
        quarters[(int(m.group(1)), int(m.group(2)))] = bytes.fromhex(m.group(3))
    pic = np.zeros((H, W, 3), np.uint8)
    got = 0
    for sy in range(H // 4):
        q = [quarters.get((sy, k)) for k in range(4)]
        if all(x is not None for x in q):
            pic[4 * sy:4 * sy + 4] = dv.dxt1_decode_strip(b"".join(q))
            got += 1
    return (pic, got) if got else (None, 0)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("log")
    ap.add_argument("--out", default=None, help="PREFIX for the PNGs (default: beside the log)")
    a = ap.parse_args(argv)
    with open(a.log, errors="replace") as f:
        text = f.read()
    rows, got_rows, pic, got_pic, syncs, grabs, lives, bursts = parse(text)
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
        rgb = color_pic(text, pic, got_pic)
        if rgb is not None:
            fr.write_png(out + "-color.png", rgb, 2)
            print(f"{out}-color.png: the held picture in color")
    dpic, dgot = datv_pic(text)
    if dpic is not None:
        fr.write_png(out + "-datv.png", dpic, 2)
        print(f"{out}-datv.png: {dgot} of {H // 4} strips")
    if bursts:
        np.savez(out + "-raw.npz", *bursts)
        for k, z in enumerate(bursts):
            r = fr.receive(z - z.mean(), RAW_FS, "am", RAW_IF)
            print(f"raw burst {k}: {len(z)} words, " + fr.summary(r))
        print(f"{out}-raw.npz: {len(bursts)} bursts")
    return 0


if __name__ == "__main__":
    sys.exit(main())
