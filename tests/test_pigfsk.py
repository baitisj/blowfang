"""modem/pigfsk.py (pigalarm's repeater-proof 16-FSK) and its FM repeater model (sim/fmrepeater.py)"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from modem import pigfsk as pg  # noqa: E402
from sim import fmrepeater as fr  # noqa: E402


def test_costas_is_a_costas_array():
    c = pg.COSTAS
    assert sorted(c) == list(range(16))
    for d in range(1, 16):
        vec = [(c[i + d] - c[i]) for i in range(16 - d)]
        assert len(vec) == len(set(vec))


def test_packet_layout_and_payload():
    pay = pg.test_payload(3, "slow")
    assert len(pay) == pg.PAYLOAD
    s = pg.symbols(pay)
    assert len(s) == pg.NSYM == 240
    assert list(s[:16]) == list(pg.COSTAS)
    assert list(s[112:128]) == list(pg.COSTAS)
    assert list(s[-16:]) == list(pg.COSTAS)


def test_clean_round_trip_two_packets():
    pays = [pg.test_payload(i, "fast") for i in range(2)]
    x, spans = pg.transmission(pays, "fast")
    got = pg.decode(x, "fast")
    assert [g["payload"] for g in got] == pays
    for g, (s0, _) in zip(got, spans):
        assert abs(g["start_s"] - s0) < 0.01


def test_noisy_audio_and_other_rate():
    rng = np.random.default_rng(3)
    pay = pg.payload_of("ALERT TEMP=1.07 THRESH=2.00")
    x, _ = pg.transmission([pay], "fast", fs=16000)
    y = x + rng.standard_normal(len(x)) * 1.5             # about -9 dB SNR in the 8 kHz band
    got = pg.decode(y, "fast", fs=16000)
    assert [g["payload"] for g in got] == [pay]


def test_through_the_repeater_model():
    rng = np.random.default_rng(5)
    pay = pg.test_payload(0, "fast")
    x, _ = pg.transmission([pay], "fast", ident=False)
    y, pl = fr.through(x * 3250.0, 0.0, rng=rng)            # CNR 0 dB: well under the FM threshold
    assert pl > 10
    assert [g["payload"] for g in pg.decode(y, "fast")] == [pay]


def test_nothing_in_noise():
    rng = np.random.default_rng(9)
    assert pg.decode(rng.standard_normal(8000 * 15), "fast") == []


# ---- pigcap: the K6's own receiver records the bursts (chirpcap -D CAP_HZ) ----

def test_cap_plan_and_track_follow_chirpcaps_grid():
    pl = pg.cap_plan()
    assert len(pl) == pg.CAP_ROUNDS * (len(pg.CAP_STEPS) + 1) == 39
    assert [st for _, st in pl[:13]] == list(pg.CAP_STEPS) + [None]
    track, level, segs = pg.cap_track("fast", 1, fs=8000)
    assert len(segs) == 13 and len(track) == 13 * 6 * 8000
    n = len(pg.cap_symbols(0)) * 320
    assert n / 8000 <= pg.CAP_BURST_S and pg.CAP_BURST_S - n / 8000 < 0.04
    assert level[100] == 1.0 and level[n + 10] == 0
    k = 6 * 8000 * 5                                       # slot 5: -20 dB
    assert abs(level[k + 1000] - 0.1) < 1e-9
    assert np.all(level[12 * 6 * 8000:] == 0)              # the silent slot
    assert np.max(np.abs(track)) <= pg.CAP_DEV + 1e-6


def fake_cap(slot, amp, sigma, fs=7900.0, rng=None):
    """what chirpcap keeps of slot k: PRE samples after the slot's start, about 2 s"""
    rng = rng or np.random.default_rng(slot)
    a = np.zeros(int(fs * 3))
    s = pg.cap_symbols(slot)
    if amp:
        x = pg.fsk_audio(s, "fast", int(fs))
        a[:len(x)] = amp * x
    y = a[pg.CAP_PRE:pg.CAP_PRE + 15800] + rng.standard_normal(15800) * sigma
    return {"slot": slot, "x": y, "fs": fs, "rs": -120, "rm": -100 - slot, "over": 0, "short": 0}


def test_cap_measure_reads_esn0_and_errors_from_a_capture():
    c = fake_cap(1, 1.0, 1.0)
    syms = pg.cap_symbols(1)
    r = pg.cap_measure(c["x"], c["fs"], syms, "fast", -pg.CAP_PRE / c["fs"])
    # a tone of amplitude 1 over 316 samples against noise of 1: Es/N0 = 316 / 4, 19 dB
    assert abs(r["esn0_db"] - 19.0) < 1.0 and r["ser"] == 0
    assert abs(r["tau"] + pg.CAP_PRE / c["fs"]) < 0.006
    r = pg.cap_measure(fake_cap(1, 1.0, 5.0)["x"], c["fs"], syms, "fast", -pg.CAP_PRE / c["fs"])
    assert 3.0 < r["esn0_db"] < 8.0 and 0.1 < r["ser"] < 0.8


def test_cap_report_sums_each_step():
    caps = [fake_cap(k, (1.0 if st is not None else 0.0) * 10 ** ((st or 0) / 20), 0.3)
            for k, st in pg.cap_plan(1)]
    rep = pg.cap_report(caps, "fast", 1)
    steps = {s["step"]: s for s in rep["steps"]}
    assert len(rep["rows"]) == 13 and steps[0]["ser"] == 0 and steps[0]["rm_dbm"] == -100
    assert steps[None]["ser"] > 0.7 and steps[-44]["ser"] > 0.5
    assert "silent" in pg.cap_table(rep)
