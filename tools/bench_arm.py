#!/usr/bin/env python3
"""Armed bench tests (docs/armed-tests.md): the pieces a job needs besides the radio's module.

  bench_arm.py dtmf OUT.wav [--digit 1] [--ms 600] [--gap-ms 400] [--times 2]
      a DTMF digit as audio, for `pluto send` as the go of a hands-free check (the radio's own
      tone detector hears it: c/common/arm.h). 8 kHz mono 16-bit, the two tones at -9 dBFS
      each, 5 ms edges; the Pluto's send puts AG7EW in Morse before and after it.
  bench_arm.py check JOB.json
      the runner's own checks on a job (bench_runner.check_job), the armed-test order among them

Standard library only. SPDX-License-Identifier: MIT
"""
import argparse
import json
import math
import os
import struct
import sys
import wave

DTMF = {
    "1": (697, 1209),
    "2": (697, 1336),
    "3": (697, 1477),
    "4": (770, 1209),
    "5": (770, 1336),
    "6": (770, 1477),
    "7": (852, 1209),
    "8": (852, 1336),
    "9": (852, 1477),
    "0": (941, 1336),
    "*": (941, 1209),
    "#": (941, 1477),
}
FS = 8000


def dtmf_samples(digit, ms=600, gap_ms=400, times=2, level=0.35):
    """the digit `times` times, ms long with gap_ms of silence between and around"""
    lo, hi = DTMF[digit]
    n, edge = FS * ms // 1000, FS * 5 // 1000
    gap = [0] * (FS * gap_ms // 1000)
    out = list(gap)
    for _ in range(times):
        for i in range(n):
            g = min(1.0, i / edge, (n - 1 - i) / edge)
            v = level * g * (math.sin(2 * math.pi * lo * i / FS) + math.sin(2 * math.pi * hi * i / FS))
            out.append(int(round(v * 32767)))
        out += gap
    return out


def write_wav(path, samples):
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(FS)
        w.writeframes(struct.pack(f"<{len(samples)}h", *samples))


def cmd_dtmf(a):
    if a.digit not in DTMF:
        raise SystemExit(f"--digit one of {''.join(DTMF)}")
    if not (100 <= a.ms <= 2000 and 0 <= a.gap_ms <= 2000 and 1 <= a.times <= 5):
        raise SystemExit("--ms 100..2000, --gap-ms 0..2000, --times 1..5")
    s = dtmf_samples(a.digit, a.ms, a.gap_ms, a.times)
    write_wav(a.out, s)
    print(f"{a.out}: DTMF {a.digit} x{a.times}, {a.ms} ms each, {len(s) / FS:.1f} s")
    return 0


def cmd_check(a):
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import bench_runner as br
    probs = br.check_job(json.load(open(a.job)))
    print("\n".join(probs) if probs else "ok")
    return 1 if probs else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    d = sub.add_parser("dtmf")
    d.add_argument("out")
    d.add_argument("--digit", default="1")
    d.add_argument("--ms", type=int, default=600)
    d.add_argument("--gap-ms", type=int, default=400)
    d.add_argument("--times", type=int, default=2)
    d.set_defaults(fn=cmd_dtmf)
    c = sub.add_parser("check")
    c.add_argument("job")
    c.set_defaults(fn=cmd_check)
    a = ap.parse_args(argv)
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
