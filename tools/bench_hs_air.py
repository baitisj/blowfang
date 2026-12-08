#!/usr/bin/env python3
"""bench_hs_air.py: the UV-5R Mini's headset voice, sent as sotto in link packets
(radios/uv5rmini/mod/hssotto.c), checked against what the Pluto heard.

  bench_hs_air.py check --mini LOG --heard HEARD.jsonl [--out OUT.json] [--bits PREFIX]

LOG holds the radio's cable lines: each packet the module handed to the link is there as
"hs air seq=N first=F n=K HEX" (K superframes of 6 bytes from superframe F of the talk), and
"hs sotto talk=T sf=S ..." when a talk ends. HEARD.jsonl is `pluto_bench.py tnc --heard`'s
record: a JSON line for each data packet the Pluto read (utc, seq, data in hex), whose data is
'S', F (2 bytes, low first), K, then the superframes.

It counts the packets sent, heard, heard exactly as sent (by sequence number, or by content when
the numbers disagree: matched_by_content), and the superframes that made it
over the air, and passes (exit 0) when every packet sent was heard exactly. With --bits it
writes PREFIX.radio.bit (each talk's superframes as the radio coded them) and PREFIX.air.bit
(the same from the air, a superframe missing on the air written as six zero bytes): sotto 1200
bitstreams for the sotto decoder (sotto/c: fixed/sotto_dec_fx). Only numbers go to OUT.json.

`selftest` checks the parsing with made-up lines.
SPDX-License-Identifier: MIT"""
import argparse
import json
import re
import sys

SF = 6                                  # bytes a superframe (sotto 1200, 40 ms)
TAG = ord("S")
RE_AIR = re.compile(r"hs air seq=(\d+) first=(\d+) n=(\d+) ([0-9A-Fa-f]+)")
RE_TALK = re.compile(r"hs sotto talk=(\d+) sf=(\d+)")


def radio_packets(text):
    """the radio's record: [(seq, first, n, bytes)], in order sent"""
    out = []
    for m in RE_AIR.finditer(text):
        seq, first, n, hx = int(m[1]), int(m[2]), int(m[3]), m[4]
        out.append((seq, first, n, bytes.fromhex(hx)))
    return out


def heard_packets(lines):
    """the Pluto's record: {seq: data} (the first copy of a seq heard)"""
    out = {}
    for ln in lines:
        ln = ln.strip()
        if not ln:
            continue
        x = json.loads(ln)
        out.setdefault(int(x["seq"]), bytes.fromhex(x["data"]))
    return out


def check(text, heard_lines):
    sent = radio_packets(text)
    heard = heard_packets(heard_lines)
    talks = [(int(m[1]), int(m[2])) for m in RE_TALK.finditer(text)]
    res = {"packets_sent": len(sent), "packets_heard": 0, "packets_exact": 0, "packets_wrong": 0,
           "sf_sent": sum(n for _, _, n, _ in sent), "sf_heard": 0, "talks": [{"talk": t, "sf": s} for t, s in talks]}
    radio_bits, air_bits = [], []
    by_data = set(heard.values())
    for seq, first, n, sfs in sent:
        want = bytes([TAG, first & 0xFF, first >> 8, n]) + sfs
        d = heard.get(seq)
        if d != want and want in by_data:         # (a sequence number off: the content decides)
            d = want
            res["matched_by_content"] = res.get("matched_by_content", 0) + 1
        radio_bits.append(sfs)
        exact = d == want
        if d is not None:
            res["packets_heard"] += 1
            res["packets_exact"] += exact
            res["packets_wrong"] += not exact
        if exact:
            res["sf_heard"] += n
            air_bits.append(sfs)
        else:
            air_bits.append(bytes(n * SF))
    if sent and res["packets_exact"] == len(sent):
        res["pass"], res["why"] = True, f"all {len(sent)} packets ({res['sf_sent']} superframes) heard exactly"
    else:
        res["pass"] = False
        res["why"] = ("no packet in the radio's lines" if not sent else
                      f"{res['packets_exact']} of {len(sent)} packets heard exactly "
                      f"({res['packets_heard']} heard, {res['packets_wrong']} different)")
    return res, b"".join(radio_bits), b"".join(air_bits)


def selftest():
    sfs = [bytes(range(i * 6, i * 6 + 6)) for i in range(8)]
    text = "\n".join([
        "10:00:00.000 hs sotto talk=1 sf=8 slim=2100/3900 us full=0",
        "10:00:01.000 hs air seq=1 first=0 n=6 " + b"".join(sfs[:6]).hex().upper(),
        "10:00:01.100 hs air seq=2 first=6 n=2 " + b"".join(sfs[6:]).hex().upper(),
    ])
    d1 = bytes([TAG, 0, 0, 6]) + b"".join(sfs[:6])
    d2 = bytes([TAG, 6, 0, 2]) + b"".join(sfs[6:])
    good = [json.dumps({"utc": "x", "seq": 1, "data": d1.hex()}), json.dumps({"utc": "x", "seq": 2, "data": d2.hex()}),
            json.dumps({"utc": "x", "seq": 2, "data": d2.hex()})]
    bad = []

    def ok(what, cond):
        print(("ok   " if cond else "FAIL ") + what)
        if not cond:
            bad.append(what)

    r, rb, ab = check(text, good)
    ok("both packets heard exactly: pass", r["pass"] and r["packets_exact"] == 2 and r["sf_heard"] == 8)
    ok("the two bitstreams equal, 48 bytes", rb == ab and len(rb) == 48 and r["talks"] == [{"talk": 1, "sf": 8}])
    r, rb, ab = check(text, good[:1])
    ok("one packet missing: fail, zeros in its place on the air",
       not r["pass"] and r["packets_heard"] == 1 and ab[36:] == bytes(12) and rb[36:] == b"".join(sfs[6:]))
    wrong = json.dumps({"utc": "x", "seq": 2, "data": (d2[:-1] + b"\x00").hex()})
    r, _, _ = check(text, [good[0], wrong])
    ok("a packet with a wrong byte counts as wrong", not r["pass"] and r["packets_wrong"] == 1)
    shifted = [json.dumps({"utc": "x", "seq": 2, "data": d1.hex()}), json.dumps({"utc": "x", "seq": 3, "data": d2.hex()})]
    r, _, _ = check(text, shifted)
    ok("sequence numbers one off: matched by content", r["pass"] and r["matched_by_content"] == 2)
    r, _, _ = check("", [])
    ok("no packets: fail", not r["pass"])
    print("selftest ok" if not bad else "selftest FAIL")
    return 1 if bad else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("check")
    c.add_argument("--mini", required=True, help="the radio's cable lines")
    c.add_argument("--heard", required=True, help="pluto_bench.py tnc --heard's file")
    c.add_argument("--out", help="the counts as JSON")
    c.add_argument("--bits", metavar="PREFIX", help="PREFIX.radio.bit and PREFIX.air.bit")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "selftest":
        return selftest()
    text = open(o.mini, errors="replace").read()
    try:
        lines = open(o.heard).read().splitlines()
    except FileNotFoundError:
        lines = []
    res, rb, ab = check(text, lines)
    if o.bits:
        open(o.bits + ".radio.bit", "wb").write(rb)
        open(o.bits + ".air.bit", "wb").write(ab)
    if o.out:
        json.dump(res, open(o.out, "w"), indent=1)
    print(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
    return 0 if res["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
