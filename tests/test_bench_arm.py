"""tools/bench_arm.py: the DTMF go a hands-free armed check sends (docs/armed-tests.md)."""
import math
import os
import sys
import wave

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import bench_arm  # noqa: E402


def goertzel(x, f, fs=bench_arm.FS):
    k = 2 * math.cos(2 * math.pi * f / fs)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + k * s1 - s2, s1
    return s1 * s1 + s2 * s2 - k * s1 * s2


def test_dtmf_one_is_697_and_1209(tmp_path):
    p = str(tmp_path / "go.wav")
    assert bench_arm.main(["dtmf", p]) == 0
    with wave.open(p) as w:
        assert (w.getframerate(), w.getnchannels(), w.getsampwidth()) == (8000, 1, 2)
        raw = w.readframes(w.getnframes())
    x = [int.from_bytes(raw[i:i + 2], "little", signed=True) for i in range(0, len(raw), 2)]
    assert len(x) == 3200 * 3 + 4800 * 2           # three gaps of 400 ms, two digits of 600
    tone = x[3200 + 400:3200 + 4400]               # inside the first digit
    power = {f: goertzel(tone, f) for f in (697, 770, 852, 941, 1209, 1336, 1477)}
    top = sorted(power, key=power.get)[-2:]
    assert sorted(top) == [697, 1209] and max(abs(v) for v in x) < 32767


def test_check_says_ok_or_the_problems(tmp_path, capsys):
    import json
    j = tmp_path / "j.json"
    j.write_text(json.dumps({"id": "a", "who": "t", "freq_mhz": 440.85, "minutes": 5,
                             "steps": [{"do": "arm", "until": "soon"}]}))
    assert bench_arm.main(["check", str(j)]) == 1 and "until is ready or go" in capsys.readouterr().out
