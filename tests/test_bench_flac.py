"""tools/bench_flac.py: the bench runner's flac decoder (a WAV -> lossless FLAC)."""
import json
import os
import shutil
import subprocess
import sys
import wave

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOL = os.path.join(ROOT, "tools", "bench_flac.py")


def test_needs_a_flac_name(tmp_path):
    r = subprocess.run([sys.executable, TOOL, "a.wav", "b.wav"], capture_output=True, text=True)
    assert r.returncode == 2


@pytest.mark.skipif(not shutil.which("ffmpeg"), reason="no ffmpeg")
def test_round_trip_is_lossless(tmp_path):
    rng = np.random.default_rng(1)
    t = np.arange(16000 * 2) / 16000
    x = (3000 * np.sin(2 * np.pi * 440 * t) + rng.normal(0, 200, t.size)).astype("<i2")
    src, out, back = (str(tmp_path / n) for n in ("a.wav", "a.flac", "b.wav"))
    with wave.open(src, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(16000)
        w.writeframes(x.tobytes())
    r = subprocess.run([sys.executable, TOOL, src, out], capture_output=True, text=True)
    assert r.returncode == 0, r.stderr
    info = json.loads(r.stdout)
    assert info["seconds"] == 2.0 and info["rate"] == 16000 and 0 < info["ratio"] < 1
    assert open(out, "rb").read(4) == b"fLaC"
    subprocess.run(["ffmpeg", "-nostdin", "-loglevel", "error", "-y", "-i", out, back], check=True)
    with wave.open(back, "rb") as w:
        y = np.frombuffer(w.readframes(w.getnframes()), "<i2")
    assert np.array_equal(x, y)
