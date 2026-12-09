#!/usr/bin/env python3
"""bench_hs_play.py: sotto for the UV-5R Mini to play into its Bluetooth headset
(radios/uv5rmini/mod/hsplay.c), sent by the Pluto, and what the headset heard checked.

  bench_hs_play.py send --bits F.bit [--kiss-port 8130] [--max-sf N] [--pkt-sf 6] [--hold S]
  bench_hs_play.py compare --heard HEARD.raw --pcm PC.raw [--out OUT.json]
  bench_hs_play.py selftest

send: a talk's superframes (sotto 1200, 6 bytes each: mod/hssotto.c's, as tools/bench_hs_air.py
keeps them in PREFIX.radio.bit) cut into link packets as hssotto sends them ('S', the first
superframe's number, 2 bytes low first, the count 1..6, the superframes) and written as KISS data
frames to `pluto_bench.py tnc`'s KISS port, which sends them on 440.850 (each twice, up to five an
over, AG7EW in Morse around every over). --max-sf sends only the talk's first N superframes. The
connection is held --hold seconds (default 120) so the modem finishes its overs.

compare: what hamlet heard from the radio (tools/bench_hfp.py --listen --heard-out: 8 kHz 16-bit,
CVSD both ways, so not bit-exact) against the PC's decode of the same superframes
(mod/host/hsplay_host --pcm): the loudness envelopes (10 ms frames, log), the best lag and its
correlation, and how much of the PC's talk was heard. Numbers only to OUT.json; passes (exit 0)
at a correlation of 0.8 or more.
SPDX-License-Identifier: MIT"""
import argparse
import json
import math
import os
import socket
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench_ble import kiss  # noqa: E402

SF = 6                                  # bytes a superframe (sotto 1200, 40 ms)
PKT_SF = 6                              # superframes a packet (mod/hssotto.c HS_PKT_SF)
TAG = ord("S")
RATE = 8000
FRAME = 80                              # 10 ms at 8 kHz
R_PASS = 0.8


def packets(bits, max_sf=None, pkt_sf=PKT_SF):
    """the data of each link packet for a talk's superframes, as mod/hssotto.c cuts them (pkt_sf 9:
    a LINK_WIDE hssotto's, 58 bytes, which the Pluto's tnc sends as wide packets with --wide)"""
    n = len(bits) // SF
    if max_sf is not None:
        n = min(n, max_sf)
    out = []
    for first in range(0, n, pkt_sf):
        k = min(pkt_sf, n - first)
        out.append(bytes([TAG, first & 0xFF, first >> 8, k]) + bits[first * SF:(first + k) * SF])
    return out


def envelope(x):
    """log loudness of each 10 ms frame"""
    out = []
    for i in range(0, len(x) - FRAME + 1, FRAME):
        part = x[i:i + FRAME]
        out.append(math.log10(math.sqrt(sum(v * v for v in part) / FRAME) + 30.0))
    return out


def best_lag(a, b, span):
    """the lag of b in a (frames, -span..span) with the highest normalised correlation"""
    best = (-2.0, 0)
    for lag in range(-span, span + 1):
        pa, pb = [], []
        for i, v in enumerate(b):
            j = i + lag
            if 0 <= j < len(a):
                pa.append(a[j])
                pb.append(v)
        if len(pa) < 20:
            continue
        ma, mb = sum(pa) / len(pa), sum(pb) / len(pb)
        sab = sum((x - ma) * (y - mb) for x, y in zip(pa, pb))
        saa = sum((x - ma) ** 2 for x in pa)
        sbb = sum((y - mb) ** 2 for y in pb)
        r = sab / math.sqrt(saa * sbb) if saa > 0 and sbb > 0 else 0.0
        if r > best[0]:
            best = (r, lag)
    return best


def samples(raw):
    return struct.unpack(f"<{len(raw) // 2}h", raw[: len(raw) // 2 * 2])


def compare(heard, pc, span_s=3.0):
    """numbers: where the PC's decode sits in what was heard, and how alike they are"""
    eh, ep = envelope(heard), envelope(pc)
    r, lag = best_lag(eh, ep, int(span_s * 1000 / 10)) if ep else (0.0, 0)
    loud = [i for i, v in enumerate(ep) if v > math.log10(30.0) + 1.0]   # frames well above silence
    covered = [i for i in loud if 0 <= i + lag < len(eh)]
    rms = (lambda x: round(math.sqrt(sum(v * v for v in x) / len(x)), 1) if x else 0.0)
    res = {
        "heard_s": round(len(heard) / RATE, 2),
        "pc_s": round(len(pc) / RATE, 2),
        "heard_rms": rms(heard),
        "pc_rms": rms(pc),
        "lag_ms": lag * 10,
        "r": round(r, 3),
        "loud_frames": len(loud),
        "loud_heard": len(covered),
    }
    res["pass"] = r >= R_PASS and len(covered) >= 0.9 * max(1, len(loud))
    return res


def cmd_send(a):
    bits = open(a.bits, "rb").read()
    if not 1 <= a.pkt_sf <= 9:
        raise SystemExit("--pkt-sf 1..9 (9: the tnc needs --wide)")
    pk = packets(bits, a.max_sf, a.pkt_sf)
    s = socket.create_connection(("127.0.0.1", a.kiss_port), timeout=10)
    for d in pk:
        s.sendall(kiss(d))
    print(f"sent {len(pk)} packets ({sum(d[3] for d in pk)} superframes) to the KISS port", flush=True)
    end = time.monotonic() + a.hold
    s.settimeout(1.0)
    while time.monotonic() < end:           # (what the modem hears comes back here: not needed)
        try:
            if not s.recv(4096):
                break
        except socket.timeout:
            pass
        except OSError:
            break
    s.close()
    return 0


def cmd_compare(a):
    res = compare(samples(open(a.heard, "rb").read()), samples(open(a.pcm, "rb").read()))
    if a.out:
        with open(a.out, "w") as f:
            json.dump(res, f, indent=1)
    print(json.dumps(res))
    return 0 if res["pass"] else 1


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    bits = bytes(range(6)) * 14
    pk = packets(bits)
    check("14 superframes: packets of 6, 6 and 2", [d[3] for d in pk] == [6, 6, 2])
    check("a packet: 'S', the first number low first, the count, the superframes",
          pk[1][:4] == bytes([TAG, 6, 0, 6]) and pk[1][4:] == bits[36:72] and all(len(d) <= 40 for d in pk))
    check("--max-sf cuts the talk", [d[3] for d in packets(bits, 7)] == [6, 1])
    check("--pkt-sf 9: wide packets of 58 bytes", [len(d) for d in packets(bits, 10, 9)] == [58, 10])
    talk = [int(8000 * math.sin(i / 7.0) * (1 if (i // 2400) % 2 == 0 else 0.05)) for i in range(4 * RATE)]
    heard = [0] * 3000 + [v // 2 for v in talk] + [0] * 2000
    res = compare(heard, talk)
    check("a delayed, quieter copy: found 370-380 ms late, alike", 370 <= res["lag_ms"] <= 380 and res["pass"])
    res = compare([0] * len(heard), talk)
    check("silence heard: fails", not res["pass"])
    print("selftest " + ("ok" if not bad else "FAIL"))
    return 1 if bad else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("send")
    s.add_argument("--bits", required=True)
    s.add_argument("--kiss-port", type=int, default=8130)
    s.add_argument("--max-sf", type=int)
    s.add_argument("--pkt-sf", type=int, default=PKT_SF, help="superframes a packet (9: LINK_WIDE; the tnc needs --wide)")
    s.add_argument("--hold", type=float, default=120.0)
    c = sub.add_parser("compare")
    c.add_argument("--heard", required=True)
    c.add_argument("--pcm", required=True)
    c.add_argument("--out")
    sub.add_parser("selftest")
    a = ap.parse_args(argv)
    if a.cmd == "send":
        return cmd_send(a)
    if a.cmd == "compare":
        return cmd_compare(a)
    return selftest()


if __name__ == "__main__":
    sys.exit(main())
