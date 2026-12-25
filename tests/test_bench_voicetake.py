"""tools/bench_voicetake.py: the talk-test trigger (Jeff 2026-12-25: 30 s ring, a significant rise over
a rolling 5 s, the ident in the first pause)"""
import json
import os
import subprocess
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import bench_voicetake as vt  # noqa: E402

RATE = 16000


def audio(spec, seed=1):
    """spec: (seconds, tone amplitude) pieces over hiss at amplitude 300"""
    rng = np.random.default_rng(seed)
    out = []
    for sec, amp in spec:
        n = int(sec * RATE)
        t = np.arange(n) / RATE
        x = 300 * rng.standard_normal(n) + amp * np.sin(2 * np.pi * 700 * t) * (0.6 + 0.4 * np.sin(2 * np.pi * 3 * t))
        out.append(x)
    return np.clip(np.concatenate(out), -32768, 32767).astype(np.int16)


def blocks(x):
    blk = int(RATE * vt.BLOCK_S)
    return [vt.block_db(x[i:i + blk]) for i in range(0, len(x) - blk + 1, blk)]


def run(x, **kw):
    tr = vt.Trigger(**kw)
    evs = []
    for i, db in enumerate(blocks(x)):
        evs += [(e, i * vt.BLOCK_S) for e in tr.feed(db)]
    return tr, evs


def test_noise_only_never_triggers():
    for seed in range(5):
        tr, evs = run(audio([(120, 0)], seed))
        assert tr.state == "ARMED" and not evs


def test_weak_signal_triggers_near_its_start():
    tr, evs = run(audio([(20, 0), (8, 1500), (30, 0)]))     # about 8 dB over the hiss
    t = dict((e, s) for e, s in reversed(evs))
    assert abs(t["trigger"] - 20.0) < 1.0
    assert 28.0 <= t["pause"] < 29.5


def test_over_trigger_pause_and_done():
    tr, evs = run(audio([(10, 0), (6, 6000), (2, 0), (5, 6000), (70, 0)]), idle_s=60.0)
    names = [e for e, _ in evs]
    assert names == ["trigger", "pause", "done"]
    assert len(tr.stretches) == 2


def test_end_to_end_ring_keeps_the_start(tmp_path):
    x = audio([(40, 0), (5, 6000), (12, 0)])
    out = str(tmp_path / "take.wav")
    p = subprocess.run([sys.executable, os.path.join(os.path.dirname(vt.__file__), "bench_voicetake.py"),
                        out, "--source", "stdin", "--idle-s", "5"], input=x.tobytes(), capture_output=True)
    assert p.returncode == 0, p.stderr
    r = json.load(open(str(tmp_path / "take.json")))
    assert r["state"] == "DONE"
    assert 29.0 <= r["trigger_s_in_wav"] <= 31.0           # the 30 s ring is before it
    assert abs(r["stretches_s"][0][1] - 5.0) < 0.8
