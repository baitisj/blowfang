"""python3 -m sim.soapyfang.strip BEFORE.json AFTER.json [--radio uv21|rt950]: compare the SURF
history strip in two screens a --drive saved (sim/soapyfang/page.py screen_json), for a check that
the strip comes back exactly as it was after a round trip of moves (Jeff, 2026-12-04: "push
up-down-up-down ... and notice that the bars drift"). The columns pushed between the two screens
are found as the shift that matches best; the old columns' cells that still differ under it are
counted, by bin. Prints one JSON line. SPDX-License-Identifier: MIT"""
from __future__ import annotations

import argparse
import json

# the strip on each radio's screen: its first column, columns, top bin's first row, rows a bin
STRIP = {"uv21": (76, 52, 24, 2), "rt950": (136, 104, 36, 4)}
NV = 63


def cells(shot, radio):
    """bin i's strip, newest column first, as RGB565 values: [bin][column]"""
    hx, hn, by, rh = STRIP[radio]
    rows = shot["rgb565"]
    return [[int(rows[by + rh * (NV - 1 - i)][4 * x:4 * x + 4], 16) for x in range(hx, hx + hn)]
            for i in range(NV)]


def compare(before, after, radio="uv21", max_shift=None):
    a, b = cells(before, radio), cells(after, radio)
    hn = STRIP[radio][1]
    best = None
    for p in range(0, max_shift or hn - 8):
        pairs = [(i, c) for i in range(NV) for c in range(hn - p)]
        bad = [(i, c) for i, c in pairs if a[i][c] != b[i][c + p]]
        if best is None or len(bad) / len(pairs) < best[2]:
            best = (p, bad, len(bad) / len(pairs), len(pairs))
    p, bad, _, n = best
    return {"radio": radio, "shift": p, "old_cells": n, "differ": len(bad),
            "bins": sorted({i for i, _ in bad}), "seconds": [before.get("seconds"), after.get("seconds")]}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("before")
    ap.add_argument("after")
    ap.add_argument("--radio", choices=sorted(STRIP), default="uv21")
    a = ap.parse_args(argv)
    with open(a.before) as f, open(a.after) as g:
        print(json.dumps(compare(json.load(f), json.load(g), a.radio)))


if __name__ == "__main__":
    main()
