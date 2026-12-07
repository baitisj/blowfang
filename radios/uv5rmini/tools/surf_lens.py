#!/usr/bin/env python3
"""surf_lens.py: the lens's two tables for a SURF with more bins than the K6's 63.

SURF's scale (c/common/surf_core.inc, lens()) is a geometric curve out from the middle bin:
bin C+-j lies off(j) = a (r^j - 1) from the middle, in units of 500 Hz, worked in fixed point
as g += g * k >> 12 from g = 256 a. For each span the two numbers k (table LK) and 256 a (table
LG) are chosen so that the last bin, C, lands exactly on the span and bin KI on 20 kHz (the
lens's edge, the "+20K" label; where no pair does both, the nearest to 20 kHz). The core's
own tables are for C = 31, KI = 8. A radio with more bins (the UV-5R Mini, mod/surf.c: two
colour stripes a bin, C = 63, KI = 16) needs its own, and this finds them:

    surf_lens.py fit C KI        the two tables, as C
    surf_lens.py check FILE.c    the tables in FILE.c (with its C and KI) still do that

SPDX-License-Identifier: MIT"""
import re
import sys

SPANS = [40, 100, 200, 400, 1000, 2000, 4000, 10000]   # surf_core.inc's, x 2.5 kHz
EDGE = 40                                              # 20 kHz in the scale's 500 Hz units
SLACK = 2                                              # the lens's edge may miss by 1 kHz


def lens(k, g0, c):
    """surf_core.inc's lens(): the offsets of bins 0 to c from the middle"""
    g, off = g0, [0]
    for _ in range(c):
        g += (g >> 12) * k + (((g & 4095) * k) >> 12)
        v = (g - g0 + 128) >> 8
        off.append(v if v > off[-1] else off[-1] + 1)
    return off


def fit(c, ki, units):
    """(k, g0, the edge it gives) for a span of units x 500 Hz"""
    lo, hi = 1.0000001, 3.0
    for _ in range(200):                                # r from a (r^ki - 1) = EDGE, a (r^c - 1) = units
        mid = (lo + hi) / 2
        if (mid ** c - 1) / (mid ** ki - 1) > units / EDGE:
            hi = mid
        else:
            lo = mid
    k0 = round((lo - 1) * 4096)
    best = None
    for k in range(max(1, k0 - 40), k0 + 41):
        a, z = 1, 1 << 26                               # the smallest g0 whose last bin reaches the span
        while a < z:
            m = (a + z) // 2
            if lens(k, m, c)[c] < units:
                a = m + 1
            else:
                z = m
        for g0 in range(max(1, a - 3), a + 400):
            off = lens(k, g0, c)
            if off[c] > units:
                break
            if off[c] == units and g0 < 65536:
                cand = (abs(off[ki] - EDGE), abs(k - k0), k, g0, off[ki])
                if best is None or cand < best:
                    best = cand
    if best is None:
        raise SystemExit(f"no pair for a span of {units} units with C {c}, KI {ki}")
    return best[2:]


def table(name, vals):
    return f"static const uint16_t {name}[] = {{{', '.join(str(v) for v in vals)}}};"


def check(path):
    src = open(path).read()

    def num(name):
        m = re.search(rf"#define {name} (\d+)", src)
        if not m:
            raise SystemExit(f"{path}: no #define {name}")
        return int(m.group(1))

    def tab(name):
        m = re.search(rf"static const uint16_t {name}\[\] = \{{([^}}]*)\}};", src)
        if not m:
            raise SystemExit(f"{path}: no table {name}")
        return [int(v) for v in m.group(1).split(",")]

    c, ki, lk, lg = num("C"), num("KI"), tab("LK"), tab("LG")
    if num("NV") != 2 * c + 1 or num("NB") < num("NV") or num("NB") % 32:
        raise SystemExit(f"{path}: NV is not 2 C + 1, or NB is not a multiple of 32 that holds it")
    if len(lk) != len(SPANS) or len(lg) != len(SPANS):
        raise SystemExit(f"{path}: the tables do not have a pair for each of the {len(SPANS)} spans")
    for span, k, g0 in zip(SPANS, lk, lg):
        off = lens(k, g0, c)
        steps = [b - a for a, b in zip(off, off[1:])]
        if off[c] != 5 * span or abs(off[ki] - EDGE) > SLACK or min(steps) < 1:
            raise SystemExit(f"{path}: span {span}: the last bin is at {off[c]} (want {5 * span}), "
                             f"bin {ki} at {off[ki]} (want {EDGE}), steps from {min(steps)}")
        print(f"span +-{span * 2.5:g} kHz: bin {ki} at {off[ki] / 2:g} kHz, the steps {steps[0] / 2:g} to "
              f"{steps[-1] / 2:g} kHz")
    print(f"{path}: the lens's tables are right for C {c}, KI {ki}")


def main(argv):
    if len(argv) == 4 and argv[1] == "fit":
        c, ki = int(argv[2]), int(argv[3])
        got = [fit(c, ki, 5 * s) for s in SPANS]
        print(table("LK", [g[0] for g in got]))
        print(table("LG", [g[1] for g in got]))
        print("/* bin KI, x 500 Hz: " + ", ".join(str(g[2]) for g in got) + " */")
        return 0
    if len(argv) == 3 and argv[1] == "check":
        check(argv[2])
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
