#!/usr/bin/env python3
"""The fast two-stage sweep ("ultra scan") on the UV-5R Mini: set the module up for a band and
read what it said. The module is mod/scan.c, which is the K6's sweep (c/k6/mod/scan.c,
docs/k6-scan.md) as it stands with the Mini's calls under it, so the parameter block, the
lines and their reading are tools/k6_scan.py's: this tool only knows what differs on the Mini.

    python3 mini_scan.py plan                       the named segments and what fits
    python3 mini_scan.py patch IN.m5u OUT.m5u SEG... [--seconds N] [--quick-us N] [--rows]
                                                    [--cols N] [--narrow] [--no-refine]
                                                    an unsigned module (mini_mod.py build
                                                    mod/scan.c) set up for those segments: a
                                                    name from `plan`, or LO-HI[/STEP_kHz] in MHz
    python3 mini_scan.py decode LOG... [--segments SEG...] [--svg F] [--csv F]
                                                    the sweeps, signals and bins a second from
                                                    what the cable tool printed (mini_system.py
                                                    PORT mod, the runner's mini-system.out)
    python3 mini_scan.py selftest
    python3 mini_scan.py host [--cc CC]             the module's C on the PC (mod/host/mod_host.c
                                                    stands in for the image): a made-up band
                                                    with a steady carrier and a keyed one, which
                                                    the sweep must find, with every move a hop

The module is sent and run like any other (`mini_system.py PORT mod scan.m5u SECONDS`, the
runner's mini.system step); the run length in the block and the step's seconds go together
(give the step the block's seconds and thirty more: the floors, the first tune, the summary).
What differs from the K6: 2,048 bins in all (the floors are on an 8 KB stack), no limit from a
module store, and the waterfall's R lines are off unless --rows asks (the cable is 9600 baud:
a row of 128 columns is a fifth of a second, a sweep's own time on image 5).
SPDX-License-Identifier: MIT"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools"))
import k6_scan  # noqa: E402

FLMAX, ROWMAX = 2048, 160           # mod/scan.c
STAMP = re.compile(r"^\s*module \d\d:\d\d:\d\d\.\d{3}: ")


def fits(segs, cols=128):
    """the floors and the row fit on the Mini's stack"""
    most = max(n for _, _, n, _ in segs)
    row = min(cols, most) if cols else most
    total = sum(n for _, _, n, _ in segs)
    return total <= FLMAX and total + row <= FLMAX + ROWMAX


def block(a):
    segs = [k6_scan.parse_seg(s) for s in a.segments]
    if not fits(segs, a.cols):
        sys.exit(f"too many bins: {FLMAX} in all, and {FLMAX + ROWMAX} with the row")
    return segs, k6_scan.pack(segs, seconds=a.seconds, quick_us=a.quick_us, wide=0 if a.narrow else 1,
                              cols=a.cols, refine=not a.no_refine, rows=a.rows)


def plain(text):
    """what the module said, without the cable tool's time stamps; other lines as they are"""
    return "\n".join(STAMP.sub("", ln) for ln in text.splitlines())


def moves(text):
    """the module's last line: (quick moves, slow moves, the image's level) or None"""
    m = re.search(r"^uscan fast=(\d+) slow=(\d+) level=(\d+)$", plain(text), re.M)
    return tuple(int(x) for x in m.groups()) if m else None


def cmd_plan(_a):
    print(f"{FLMAX} bins in all, and a row of up to {FLMAX + ROWMAX} less the bins")
    print(f"{'segment':<6} {'MHz':<19} {'bins':>4} {'step':>6} {'fits':>4}  what")
    for name, (lo, step, n, snap, what) in k6_scan.SEGMENTS.items():
        ok = fits([(lo, step, n, snap)])
        print(f"{name:<6} {k6_scan.mhz(lo):>8}-{k6_scan.mhz(lo + n * step):<10} {n:>4} {step / 1e3:>5g}k "
              f"{'yes' if ok else 'NO':>4}  {what}")


def cmd_patch(a):
    code = open(a.inp, "rb").read()
    if code[:3] != b"M5M":
        sys.exit(f"{a.inp}: not a Mini module (mini_mod.py build mod/scan.c -o scan.m5u)")
    segs, blk = block(a)
    open(a.out, "wb").write(k6_scan.patch(code, blk))
    total = sum(n for _, _, n, _ in segs)
    print(f"{a.out}: {len(segs)} segment(s), {total} bins, {a.seconds} s"
          + ("" if a.rows else ", no R lines"))
    for lo, step, n, _ in segs:
        print(f"   {k6_scan.mhz(lo)}-{k6_scan.mhz(lo + n * step)} MHz, {n} bins of {step / 1e3:g} kHz")


def cmd_decode(a):
    text = "\n".join(plain(open(f, errors="replace").read()) for f in a.logs)
    res = k6_scan.decode(text)
    segs = [k6_scan.parse_seg(s) for s in a.segments] or None
    print(k6_scan.report(res, segs))
    mv = moves(text)
    if mv:
        print(f"moves: {mv[0]} quick (hop), {mv[1]} slow (the image's tune); image level {mv[2]}")
    if a.svg:
        k6_scan.svg(res, segs or [], a.svg)
    if a.csv:
        k6_scan.write_csv(res, a.csv)
    return 0 if res["z"] else 1


def cmd_host(a):
    import subprocess
    import tempfile
    mod = os.path.join(HERE, "..", "mod")
    with tempfile.TemporaryDirectory() as d:
        exe = os.path.join(d, "scan")
        subprocess.run([a.cc, "-O1", "-Wall", "-Wextra", "-Werror", "-I", mod, "-o", exe,
                        os.path.join(mod, "scan.c"), os.path.join(mod, "host", "mod_host.c")], check=True)
        out = subprocess.run([exe, "--ms", "12000", "--carrier", "443250000:200",
                              "--carrier", "446000000:180:2000:1500"], check=True, capture_output=True,
                             text=True).stdout
    text = "\n".join(ln[8:] for ln in out.splitlines())      # (the host's ms column)
    res = k6_scan.decode(text)
    mv = moves(text)
    new = sorted((round(n["f"]), n["lvl"]) for n in res["new"])
    overs = [o for o in res["overs"] if round(o["f"]) == 446_000_000]
    print(k6_scan.report(res, [k6_scan.parse_seg("70w")]))
    print(f"new {new}, {len(overs)} overs of the keyed one, moves {mv}")
    ok = (new == [(443_250_000, -74), (446_000_000, -84)] or new == [(443_250_000, -74), (446_000_000, -85)]) \
        and len(overs) >= 2 and all(1000 <= o["ms"] <= 2600 for o in overs) \
        and res["z"] and res["z"]["bps"] > 200 and res["z"]["hot"] == 2 and mv and mv[1] == 0 and mv[0] > 2000
    print("PASS" if ok else "FAILED")
    return 0 if ok else 1


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    seg = k6_scan.parse_seg("70w")
    blk = k6_scan.pack([seg], seconds=30, rows=False)
    mod = b"M5M\0" + bytes(12) + b"code" + k6_scan.pack([k6_scan.parse_seg("2m")]) + b"more" + bytes(8)
    out = k6_scan.patch(mod, blk)
    q = k6_scan.unpack(out[out.find(k6_scan.MAGIC):][:len(blk)])
    check("a module's block is replaced in place, nothing else moves",
          len(out) == len(mod) and out[:20] == mod[:20] and out[-12:] == mod[-12:] and blk in out and bool(q))
    check("2,048 bins fit and 2,049 do not; a row needs room after them",
          fits([(430_000_000, 12_500, 1600, 12_500)]) and fits([(1, 1, 1024, 0), (1, 1, 1024, 0)])
          and not fits([(1, 1, 1024, 0), (1, 1, 1025, 0)]) and not fits([(1, 1, 2000, 0), (1, 1, 40, 0)], cols=0)
          and fits([(1, 1, 2000, 0), (1, 1, 48, 0)], cols=128))
    log = """MODULE RUNNING
   module 06:50:01.120: F0 -114 q-116: -114 -114 -113 -114 -115 -114 -114 -114
   module 06:50:02.300: S0 0 1180 c0 h0
   module 06:50:02.900: N 440.850 -74 fl-114 z63 b34
   module 06:50:03.500: S0 1 1210 c1 h1
   module 06:50:04.100: H 440.850 900 -74 a1800
   module 06:50:04.200: T 440.850 n1 t1 -74 d0
   module 06:50:04.300: Z sw=2 bins=800 ms=2390 bps=334 hot=1
   module 06:50:04.310: uscan fast=842 slow=0 level=2
MODULE END 00000001
"""
    res = k6_scan.decode(plain(log))
    check("the cable tool's stamped lines read as the K6's: floors, sweeps, a signal, an over, the summary",
          res["floors"] == [-114] and len(res["sweeps"]) == 2 and res["sweeps"][1]["ms"] == 1210
          and len(res["new"]) == 1 and len(res["overs"]) == 1 and res["z"] and res["z"]["bps"] == 334)
    check("the last line: quick moves, slow moves, the image's level", moves(log) == (842, 0, 2))
    check("a log without the last line has none", moves(log.replace("uscan", "xscan")) is None)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("plan")
    p = sub.add_parser("patch")
    p.add_argument("inp")
    p.add_argument("out")
    p.add_argument("segments", nargs="+")
    p.add_argument("--seconds", type=int, default=60)
    p.add_argument("--quick-us", type=int, default=1500)
    p.add_argument("--cols", type=int, default=128)
    p.add_argument("--narrow", action="store_true")
    p.add_argument("--no-refine", action="store_true")
    p.add_argument("--rows", action="store_true", help="the waterfall's R lines too (slow on this cable)")
    d = sub.add_parser("decode")
    d.add_argument("logs", nargs="+")
    d.add_argument("--segments", nargs="*", default=[])
    d.add_argument("--svg")
    d.add_argument("--csv")
    sub.add_parser("selftest")
    h = sub.add_parser("host")
    h.add_argument("--cc", default="cc")
    a = ap.parse_args()
    if a.cmd == "host":
        return cmd_host(a)
    if a.cmd == "plan":
        return cmd_plan(a)
    if a.cmd == "patch":
        return cmd_patch(a)
    if a.cmd == "decode":
        return cmd_decode(a)
    return selftest()


if __name__ == "__main__":
    sys.exit(main())
