#!/usr/bin/env python3
"""bench_decode: small converters the bench runner's decode step runs on hamlet (DECODERS in
bench_runner.py), so a capture is turned into something a decoder reads there and never has to
leave hamlet.

  bench_decode.py uv380tap LOG OUT.wav    the UV-380 FM tap's log (uv380.rx tap / tap1c: "a SEQ" lines
                                          of 64 hex int16 samples) -> an 8 kHz 16-bit mono WAV; a
                                          missing SEQ is filled with silence. Prints the length, the
                                          lines lost and the level

The same parse as tools/uv380_i2sprobe.py audio_lines, kept here so a change to it runs only the
bench job's tests. Not modem.m17rx tap: its BERT search over minutes of speech outlasted the job
(wmuv-g, 2026-12-01). Standard library only. SPDX-License-Identifier: MIT"""
import array
import math
import sys
import wave

FS = 8000
PER_LINE = 64


def tap_samples(lines):
    """(int16 samples, lines lost) from the tap log's "a SEQ h h ..." lines; other lines skipped"""
    out, lost, nxt = array.array("h"), 0, None
    for ln in lines:
        w = ln.split()
        if len(w) < 3 or w[0] != "a" or not w[1].isdigit():
            continue
        try:
            v = [int(h, 16) for h in w[2:]]
        except ValueError:
            continue
        seq = int(w[1])
        if nxt is not None and seq > nxt:
            lost += seq - nxt
            out.extend([0] * PER_LINE * (seq - nxt))
        nxt = seq + 1
        out.extend(x - 65536 if x >= 32768 else x for x in v)
    return out, lost


def write_wav(path, x):
    with wave.open(path, "wb") as g:
        g.setnchannels(1)
        g.setsampwidth(2)
        g.setframerate(FS)
        if sys.byteorder != "little":     # WAV is little-endian
            x = array.array("h", x)
            x.byteswap()
        g.writeframes(x.tobytes())


def main(argv=None):
    a = list(sys.argv[1:] if argv is None else argv)
    if len(a) != 3 or a[0] != "uv380tap" or not a[2].endswith(".wav"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    with open(a[1], errors="replace") as f:
        x, lost = tap_samples(f)
    write_wav(a[2], x)
    rms = math.sqrt(sum(v * v for v in x) / len(x)) if len(x) else 0.0
    print(f"tap: {len(x)} samples ({len(x) / FS:.1f} s at 8 kHz), {lost} lines lost, rms {rms:.0f}, "
          f"peak {max((abs(v) for v in x), default=0)}; {a[2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
