"""tools/bench_wavstats.py: levels of a WAV of talk, no audio back (the K6 USB TRX's hiss, 12-25)"""
import json
import os
import subprocess
import sys
import wave

import numpy as np

TOOL = os.path.join(os.path.dirname(__file__), "..", "tools", "bench_wavstats.py")


def test_talk_over_hiss(tmp_path):
    fs = 16000
    rng = np.random.default_rng(1)
    t = np.arange(fs * 10) / fs
    x = 0.01 * rng.standard_normal(len(t))
    for a in (1, 4, 7):
        m = (t > a) & (t < a + 1.5)
        x[m] += 0.3 * np.sin(2 * np.pi * 1000 * t[m])
    p = str(tmp_path / "a.wav")
    with wave.open(p, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(fs)
        w.writeframes((np.clip(x, -1, 1) * 32767).astype(np.int16).tobytes())
    out = str(tmp_path / "a.json")
    subprocess.run([sys.executable, TOOL, p, out], check=True, capture_output=True)
    r = json.load(open(out))
    assert len(r["stretches"]) == 3
    assert abs(r["talk_s"] - 4.5) < 0.3
    assert r["talk_over_pause_db"] > 20
    assert r["bands_talk_over_pause_db"]["1000"] > 30
    assert abs(r["bands_talk_over_pause_db"]["4000"]) < 3
