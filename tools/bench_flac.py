#!/usr/bin/env python3
"""A WAV -> FLAC, lossless, for the bench runner's `flac` decoder (docs/bench-runner.md).

  bench_flac.py IN.wav OUT.flac

FLAC is the one audio the inbox sends back to the jobs branch (bench_inbox.RETURN_AUDIO_TYPES),
so that a take of our own transmissions can be heard off hamlet. It runs ffmpeg, or the flac
command when ffmpeg is missing, and prints one JSON line: seconds, rate, channels, bytes, ratio.
"""
import json
import os
import shutil
import subprocess
import sys
import wave


def encoders(src, out):
    """the commands to try, in order"""
    cmds = []
    if shutil.which("ffmpeg"):
        cmds.append([
            "ffmpeg",
            "-nostdin",
            "-hide_banner",
            "-loglevel",
            "error",
            "-y",
            "-i",
            src,
            "-c:a",
            "flac",
            "-compression_level",
            "8",
            out,
        ])
    if shutil.which("flac"):
        cmds.append([
            "flac",
            "--silent",
            "--force",
            "-8",
            "-o",
            out,
            src,
        ])
    return cmds


def main(argv):
    if len(argv) != 2 or not argv[1].endswith(".flac"):
        print("usage: bench_flac.py IN.wav OUT.flac", file=sys.stderr)
        return 2
    src, out = argv
    with wave.open(src, "rb") as w:
        rate, ch, n = w.getframerate(), w.getnchannels(), w.getnframes()
        width = w.getsampwidth()
    cmds = encoders(src, out)
    if not cmds:
        print("bench_flac: neither ffmpeg nor flac is installed", file=sys.stderr)
        return 3
    why = ""
    for c in cmds:
        r = subprocess.run(c, capture_output=True, text=True)
        if r.returncode == 0 and os.path.getsize(out) > 0:
            break
        why = f"{c[0]} exited {r.returncode}: {r.stderr.strip()[-300:]}"
    else:
        print(f"bench_flac: {why}", file=sys.stderr)
        return 1
    size = os.path.getsize(out)
    print(json.dumps({
        "flac": os.path.basename(out),
        "seconds": round(n / rate, 2) if rate else 0,
        "rate": rate,
        "channels": ch,
        "bytes": size,
        "ratio": round(size / max(1, n * ch * width), 3),
    }))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
