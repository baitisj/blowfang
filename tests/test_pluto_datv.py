"""Tests for DATV-OFDM (tools/pluto_datv.py & pluto_bench.py datv): Golay (24,12) 3-bit FEC,
DXT1 color strip round-trip, OFDM spectrum containment, and full frame recovery through noise
and large carrier frequency offset (+28 kHz, spanning multiple FFT bins).
SPDX-License-Identifier: MIT"""
import contextlib
import os
import sys

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pluto_bench as pl  # noqa: E402
import pluto_datv as dv  # noqa: E402
import pluto_fstv as fc  # noqa: E402


def test_golay_corrects_up_to_3_bit_errors():
    pkt = bytes((i * 37 + 11) & 0xFF for i in range(dv.PKT_BYTES))
    coded = dv.golay_encode_packet(pkt)
    assert len(coded) == dv.CODED_BITS
    rng = np.random.default_rng(42)
    corrupted = coded.copy()
    for cw in range(dv.GOLAY_WORDS):
        flips = rng.choice(24, size=3, replace=False)
        corrupted[cw * 24 + flips] ^= 1
    out, bad = dv.golay_decode_packet(corrupted)
    assert bad == 0 and out == pkt


def test_dxt1_color_card_round_trip():
    card = fc.test_card_color()
    strips = dv.dxt1_encode_frame(card)
    assert strips.shape == (dv.STRIPS_PER_FRAME, dv.PKT_PAYLOAD_BYTES)
    rec = np.vstack([dv.dxt1_decode_strip(strips[s]) for s in range(dv.STRIPS_PER_FRAME)])
    assert rec.shape == card.shape
    for b, exp in enumerate(fc.COLOR_BARS):
        got = rec[4:26, 16 * b + 4:16 * b + 12].mean(axis=(0, 1))
        assert np.all(np.abs(got - exp) < 8), f"bar {b}: {got} vs {exp}"


def test_ofdm_spectrum_and_round_trip_with_cfo_and_noise():
    card = fc.test_card_color()
    iq = dv.modulate_frame(card, frame_id=7)
    assert np.max(np.abs(iq)) <= 1.0 + 1e-6
    p = np.abs(np.fft.fft(iq)) ** 2
    f = np.fft.fftfreq(len(iq), 1 / dv.FS_TX)
    assert p[np.abs(f) <= dv.HALF_BW].sum() / p.sum() > 0.98
    # Add +28 kHz CFO (> 2 FFT bins!), random timing prefix, and 10 dB SNR AWGN
    rng = np.random.default_rng(9)
    z = np.concatenate([np.zeros(73, np.complex64), iq, iq[:8192]])
    cfo = 28_000.0
    z = z * np.exp(2j * np.pi * cfo * np.arange(len(z)) / dv.FS_TX)
    sig = np.sqrt(np.mean(np.abs(iq) ** 2))
    n_std = sig * 10 ** (-10.0 / 20.0) / np.sqrt(2.0)
    z = z + n_std * (rng.standard_normal(len(z)) + 1j * rng.standard_normal(len(z)))
    r = dv.receive(z, dv.FS_TX)
    assert r["crc_ok"] >= 28 and r["strips_got"] >= 28, r
    assert abs(r["cfo_hz"] - cfo) < 400.0, r["cfo_hz"]
    assert r["picture"].shape == (fc.H, fc.W, 3)


def test_datv_transmit_checks(monkeypatch):
    calls = []
    monkeypatch.setattr(pl, "JEFF_OK", "mini-13cm-vid-a")
    monkeypatch.setattr(pl, "setup", lambda *a, **k: calls.append(("setup", a, k)))
    monkeypatch.setattr(pl, "stream", lambda *a, **k: (calls.append(("stream", a, k)), (1.0, 1.0))[1])
    monkeypatch.setattr(pl, "park_rx", lambda *a, **k: None)
    import k6_bench as kb
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    a = pl.argparse.Namespace(hz=2_410_000_000, seconds=5.0, motion=False, video=None,
                              offset_hz=0.0, gain=-10.0, rf_off=False, check=0.0,
                              check_gain=10, out=None, uri=None)
    pl.cmd_datv(a)
    assert calls[0][0] == "setup" and calls[0][1][0] == dv.FS_TX
    monkeypatch.setattr(pl, "JEFF_OK", None)
    with pytest.raises(SystemExit):
        pl.cmd_datv(a)
