#!/usr/bin/env python3
"""bench_hs_pcm.py: the headset voice the UV-5R Mini kept (radios/uv5rmini/mod/hspcm.c),
gathered from the module's cable lines into files, on hamlet.

  bench_hs_pcm.py gather --log MODULE.log --out DIR [--host HSPCM_HOST]
  bench_hs_pcm.py selftest

gather: reads the module's lines ("hs raw K OFFSET BASE64" and "hs raw end talk=K n=N
fnv=XXXXXXXX"; a time or other text in front of "hs" is fine), puts each talk's CVSD bytes
together, checks every byte came (offsets with no gap) and the FNV-1a against the end line, and
writes DIR/talkK.cvsd. With --host (mod/host/hspcm_host built for the PC), each whole talk is
also decoded as the radio decoded it, DIR/talkK.raw (8 kHz 16-bit LE, the samples the sotto
encoder was handed), DIR/talkK.wav (the same), and coded as hssotto codes it, DIR/talkK.bit.
Prints numbers only and writes them to DIR/gather.json: talk, bytes, seconds, whole, fnv ok,
rms, peak, superframes. The files are the operator's voice: they stay on hamlet, never in git.
SPDX-License-Identifier: MIT"""
import argparse
import base64
import json
import os
import re
import subprocess
import sys
import wave

RE_RAW = re.compile(r"hs raw (\d+) (\d+) ([A-Za-z0-9+/=]+)\s*$")
RE_END = re.compile(r"hs raw end talk=(\d+) n=(\d+) fnv=([0-9a-fA-F]{8})")
RE_PCM = re.compile(r"hs pcm n=(\d+) rms=(\d+) peak=(\d+) sf=(\d+) hash=([0-9a-f]{8})")
RATE = 8000


def fnv1a(b):
    h = 2166136261
    for x in b:
        h = ((h ^ x) * 16777619) & 0xFFFFFFFF
    return h


def parse(lines):
    """{talk: {"parts": {offset: bytes}, "end": (n, fnv) or None}}"""
    talks = {}
    for ln in lines:
        m = RE_END.search(ln)
        if m:
            t = talks.setdefault(int(m.group(1)), {"parts": {}, "end": None})
            t["end"] = (int(m.group(2)), int(m.group(3), 16))
            continue
        m = RE_RAW.search(ln)
        if m:
            try:
                data = base64.b64decode(m.group(3), validate=True)
            except ValueError:
                continue                    # a line cut on the cable: its bytes count as missing
            t = talks.setdefault(int(m.group(1)), {"parts": {}, "end": None})
            t["parts"][int(m.group(2))] = data
    return talks


def assemble(t):
    """(bytes, whole): the talk's bytes in order up to the first gap, and whether all came"""
    out = bytearray()
    for off in sorted(t["parts"]):
        if off != len(out):
            if off > len(out):
                break
            continue                        # (a repeat)
        out += t["parts"][off]
    whole = t["end"] is not None and len(out) == t["end"][0] and fnv1a(out) == t["end"][1]
    return bytes(out), whole


def write_wav(path, raw):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(raw)


def gather(log_lines, out, host=None):
    os.makedirs(out, exist_ok=True)
    res = []
    for k, t in sorted(parse(log_lines).items()):
        data, whole = assemble(t)
        r = {
            "talk": k,
            "bytes": len(data),
            "want": t["end"][0] if t["end"] else None,
            "seconds": round(len(data) / RATE, 3),
            "whole": whole,
        }
        base = os.path.join(out, "talk%d" % k)
        with open(base + ".cvsd", "wb") as f:
            f.write(data)
        if host and data:
            p = subprocess.run([host, base + ".cvsd", base + ".raw", "--bits", base + ".bit"],
                               capture_output=True, text=True, check=True)
            m = RE_PCM.search(p.stdout)
            if m:
                r.update(rms=int(m.group(2)), peak=int(m.group(3)), sf=int(m.group(4)),
                         hash=m.group(5))
            with open(base + ".raw", "rb") as f:
                write_wav(base + ".wav", f.read())
        res.append(r)
    with open(os.path.join(out, "gather.json"), "w") as f:
        json.dump(res, f, indent=1)
    return res


def selftest():
    import tempfile
    body = bytes((i * 37 + 11) & 0xFF for i in range(200))
    lines = ["hs cap talk=1 n=200 full=0 fnv=%08x" % fnv1a(body)]
    for off in range(0, 200, 48):
        lines.append("12:00:00.000 hs raw 1 %d %s" % (off, base64.b64encode(body[off:off + 48]).decode()))
    lines.append("hs raw 1 48 %s" % base64.b64encode(body[48:96]).decode())    # a repeat
    lines.append("hs raw end talk=1 n=200 fnv=%08x" % fnv1a(body))
    lines.append("hs raw 2 0 %s" % base64.b64encode(body[:48]).decode())       # talk 2 cut short
    lines.append("hs raw 2 96 %s" % base64.b64encode(body[96:144]).decode())
    lines.append("hs raw end talk=2 n=200 fnv=%08x" % fnv1a(body))
    with tempfile.TemporaryDirectory() as d:
        r = gather(lines, d)
        assert r[0]["whole"] and r[0]["bytes"] == 200, r
        with open(os.path.join(d, "talk1.cvsd"), "rb") as f:
            assert f.read() == body
        assert not r[1]["whole"] and r[1]["bytes"] == 48, r
    print("selftest ok")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gather")
    g.add_argument("--log", required=True)
    g.add_argument("--out", required=True)
    g.add_argument("--host", help="mod/host/hspcm_host built for the PC")
    sub.add_parser("selftest")
    a = ap.parse_args(argv)
    if a.cmd == "selftest":
        return selftest()
    with open(a.log, errors="replace") as f:
        res = gather(f.read().splitlines(), a.out, a.host)
    for r in res:
        print(" ".join("%s=%s" % (k, v) for k, v in r.items()))
    return 0 if res and all(r["whole"] for r in res) else 1


if __name__ == "__main__":
    sys.exit(main())
