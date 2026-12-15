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
