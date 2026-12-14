"""Fast-scan TV for the bench Pluto (tools/pluto_fstv.py, pluto_bench.py fstv) and the reference
receiver (tools/pluto_pluto_fstv_rx.py): the field's timing, its spectrum, the ID framing, the transmit
checks and a round trip through noise for each mode (docs/uv5rmini-fstv-plan.md, phase 1).
SPDX-License-Identifier: MIT"""
import os
import sys

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pluto_fstv as fc  # noqa: E402
import pluto_fstv_rx as fr  # noqa: E402
import pluto_bench as pl  # noqa: E402


def test_whole_lines_at_both_rates():
    assert fc.samples_per_line(4e6) == 254 and fc.samples_per_line(6e6) == 381
    with pytest.raises(ValueError):
        fc.samples_per_line(2.4e6)


def test_field_timing():
    """sync widths, the V-sync's broad pulses and the picture lines, read off the levels"""
    fs = 6e6
    v = fc.field_levels(fc.test_card(), fs)
    n = fc.samples_per_line(fs)
    assert len(v) == fc.LINES * n
    st, ln = fr.runs(v >= fc.SYNC - 1e-9)
    us = ln / fs * 1e6
    assert np.sum(np.abs(us - fc.HSYNC_US) < 0.2) == fc.LINES - 9           # one a line, but lines 1-9
    assert np.sum(np.abs(us - fc.EQ_US) < 0.2) == 12                       # 2 a line, lines 1-3 and 7-9
    assert np.sum(np.abs(us - fc.BROAD_US) < 0.2) == 6
    h = st[np.abs(us - fc.HSYNC_US) < 0.2]
    assert set(np.diff(h)) == {n}
    lines = v.reshape(fc.LINES, n)
    assert np.all(lines[: fc.FIRST_ACTIVE - 1, int(10e-6 * fs):int(60e-6 * fs)][9:] == fc.BLANK)
    assert lines[fc.FIRST_ACTIVE - 1, int(15e-6 * fs)] < fc.BLANK


def test_card_has_the_call_and_bars():
    img = fc.test_card()
    assert img.shape == (fc.H, fc.W) and img.dtype == np.uint8
    bars = [int(img[10, 16 * k + 8]) for k in range(8)]
    assert bars == sorted(bars) and bars[0] == 0 and bars[-1] == 255
    assert img[34:55, 2:90].mean() > 40                                     # AG7EW large
    moved = [fc.test_card(k) for k in (0, 5)]
    assert not np.array_equal(*moved)
    clip = fc.burn_id(np.full((fc.H, fc.W), 200, np.uint8))
    assert clip[fc.H - 11:, :33].min() == 0 and clip[fc.H - 9:fc.H - 2, 2:32].max() == 255


@pytest.mark.parametrize("mode", fc.MODES)
def test_spectrum_stays_inside(mode):
    z = fc.field_iq(fc.test_card(), 4e6, mode)
    assert np.max(np.abs(z)) <= 1.0 + 1e-6
    p = np.abs(np.fft.fft(z)) ** 2
    f = np.fft.fftfreq(len(z), 1 / 4e6)
    assert p[np.abs(f) <= pl.FSTV_HALF_BW[mode]].sum() / p.sum() > 0.985


@pytest.mark.parametrize("mode,fs,snr_db", [
    ("am", 4e6, 30),
    ("am", 6e6, 15),
    ("vsb", 6e6, 20),
    ("nbfm", 4e6, 10),
    ("nbfm", 6e6, 8),
])
def test_round_trip(mode, fs, snr_db):
    """three fields through white noise and a carrier offset -> locked sync, the bars in order,
    the call readable (the picture close to the card where AG7EW is)"""
    rng = np.random.default_rng(7)
    z = np.tile(fc.field_iq(fc.test_card(), fs, mode), 3)
    z = z * np.exp(2j * np.pi * 3e3 * np.arange(len(z)) / fs)            # 3 kHz off: AM doesn't mind, FM shifts
    s = np.sqrt(np.mean(np.abs(z) ** 2)) * 10 ** (-snr_db / 20) / np.sqrt(2)
    r = fr.receive(z + s * (rng.standard_normal(len(z)) + 1j * rng.standard_normal(len(z))), fs, mode)
    assert r["fields"] >= 2 and r["lock"] > 0.8 and abs(r["line_us"] - fc.LINE_US) < 0.01
    assert r["bars"] == sorted(r["bars"]) or np.all(np.diff(r["bars"]) > -8), r["bars"]
    card = fc.test_card().astype(float)
    pic = r["picture"].astype(float)
    assert np.corrcoef(card[34:76, 2:90].ravel(), pic[34:76, 2:90].ravel())[0, 1] > 0.8


@pytest.mark.parametrize("mode", [
    "am",
    "vsb",
    "nbfm",
])
def test_check_survives_rx_dc_tracking(mode):
    """the Pluto's RX takes out DC; --check's LO offset keeps the AM/VSB carrier off 0 Hz"""
    fs = pl.FSTV_RATE
    off = pl.FSTV_CHECK_IF[mode]
    z = np.tile(fc.field_iq(fc.test_card(), fs, mode), 3)
    z = z * np.exp(2j * np.pi * off * np.arange(len(z)) / fs)
    dc = np.zeros_like(z)
    acc = 0j
    for i in range(0, len(z), 256):                   # a slow running mean, as the tracking loop
        dc[i:i + 256] = acc
        acc += 0.25 * (z[i:i + 256].mean() - acc)
    r = fr.receive(z - dc, fs, mode, off)
    assert r["fields"] >= 2 and r["lock"] > 0.9
    assert np.all(np.diff(r["bars"]) > 0), r["bars"]


def test_receiver_finds_nothing_in_noise():
    rng = np.random.default_rng(1)
    r = fr.receive(rng.standard_normal(200_000) + 1j * rng.standard_normal(200_000), 4e6)
    assert r["fields"] == 0


def test_chunks_have_the_id_first_and_last():
    fields = fc.Fields(pl.FSTV_RATE, "am")
    ident = pl.id_track()
    parts = list(pl.fstv_chunks(ident, fields, 3))
    id_bytes = len(b"".join(pl.iq_chunks(ident, rate=pl.FSTV_RATE)))
    body = len(fields.field(0)) * 4
    assert sum(map(len, parts)) == 2 * id_bytes + 3 * body
    x = np.frombuffer(b"".join(parts), np.int16).astype(float)
    iq = x[0::2] + 1j * x[1::2]
    n_id = id_bytes // 4
    first = iq[:n_id]
    assert np.all(np.abs(np.abs(first) - pl.AMP) < 2)                       # the ID: FM, constant envelope
    assert np.allclose(iq[n_id:n_id + 3 * len(fields.field(0))].imag, 0)    # AM picture: real
    assert np.all(np.abs(np.abs(iq[-n_id:]) - pl.AMP) < 2)


class _FakeFields:
    """a clip of distinct one-sample "fields" (the picture's index as the sample), for the order"""

    def __init__(self, fail_at=None):
        self.fail_at = fail_at

    def picture(self, k):
        return k // 3

    def field(self, k):
        if k == self.fail_at:
            raise RuntimeError("field failed")
        return np.array([self.picture(k) / 1000.0], np.complex64)


def test_chunks_keep_the_clip_order_through_the_worker():
    ident = pl.id_track()
    n_id = len(list(pl.iq_chunks(ident, rate=pl.FSTV_RATE)))
    parts = list(pl.fstv_chunks(ident, _FakeFields(), 200, ahead=4))
    body = parts[n_id:-n_id]
    got = [int(round(np.frombuffer(b, np.int16)[0] / pl.AMP * 1000)) for b in body]
    assert got == [k // 3 for k in range(200)]


def test_chunks_take_the_picture_level():
    ident = pl.id_track()
    n_id = len(list(pl.iq_chunks(ident, rate=pl.FSTV_RATE)))
    parts = list(pl.fstv_chunks(ident, _FakeFields(), 6, ahead=2, amp=0.9 * 32767))
    got = [np.frombuffer(b, np.int16)[0] for b in parts[n_id:-n_id]]
    assert got[3] == round(0.9 * 32767 / 1000.0)                    # picture 1 at amp 0.9
    x = np.frombuffer(parts[0], np.int16).astype(float)
    assert np.all(np.abs(np.hypot(x[0::2], x[1::2]) - pl.AMP) < 2)   # the ID stays at AMP


def test_fstv_amp_needs_full_power(monkeypatch):
    calls = run_fstv(monkeypatch, "amp", 0.9, job="mini-13cm-vid-a")  # BAND13 is marked full_power
    assert calls[-1][0] == "stream"
    import bench_jeff_ok as jo
    real = jo.entry
    monkeypatch.setattr(jo, "entry", lambda *a, **k: {k2: v for k2, v in (real(*a, **k) or {}).items() if k2 != "full_power"})
    with pytest.raises(SystemExit, match="full_power"):
        run_fstv(monkeypatch, "amp", 0.9, job="mini-13cm-vid-a")
    run_fstv(monkeypatch, job="mini-13cm-vid-a")                     # the default level needs nothing


def test_chunks_raise_what_the_worker_raised():
    with pytest.raises(RuntimeError, match="field failed"):
        list(pl.fstv_chunks(pl.id_track(), _FakeFields(fail_at=9), 20, ahead=2))


def test_moving_card_and_clip_pictures():
    f = fc.Fields(4e6, "am", motion=True)
    assert len({f.picture(k) for k in range(64)}) == 16
    clip = np.zeros((10, fc.H, fc.W), np.uint8)
    c = fc.Fields(4e6, "am", frames=clip, fps=24)
    assert c.picture(0) == 0 and c.picture(int(round(1.01 / c.field_s))) == 4    # a second in: frame 24 of 10
    assert c.frames[0][fc.H - 9:fc.H - 2, 2:32].max() == 255                  # AG7EW burnt in
    with pytest.raises(ValueError):
        fc.Fields(4e6, "am", frames=np.zeros((2, 64, 64), np.uint8), fps=24)


def run_fstv(monkeypatch, *argv, job=None):
    calls = []
    monkeypatch.setattr(pl, "JEFF_OK", job)
    monkeypatch.setattr(pl, "setup", lambda *a, **k: calls.append(("setup", a, k)))
    monkeypatch.setattr(pl, "stream", lambda *a, **k: (calls.append(("stream", a, k)), (1.0, 1.0))[1])
    monkeypatch.setattr(pl, "park_rx", lambda *a, **k: None)
    import k6_bench as kb
    import contextlib
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    a = pl.argparse.Namespace(**{"hz": 2_410_000_000, "mode": "am", "seconds": 10.0, "motion": False, "video": None,
                                 "offset_hz": 0.0, "gain": -10.0, "rf_off": False, "check": 0.0, "check_gain": 10,
                                 "out": None, "uri": None, "amp": pl.FSTV_AMP})
    for k, v in zip(argv[0::2], argv[1::2]):
        setattr(a, k, v)
    pl.cmd_fstv(a)
    return calls


def test_fstv_transmit_checks(monkeypatch):
    calls = run_fstv(monkeypatch, job="mini-13cm-vid-a")
    assert calls[0][0] == "setup" and calls[0][2]["tx_bw"] == pl.FSTV_TX_BW and calls[0][1][0] == pl.FSTV_RATE
    assert calls[1][2]["hz"] == 2_410_000_000
    for argv, job in [((), None),                                       # no OK
                      ((), "mini-btcw-a"),                              # an OK for 2402 alone
                      (("gain", 0.5), "mini-13cm-vid-a"),               # above full power (0 dB)
                      (("hz", 2_400_500_000), "mini-13cm-vid-a"),       # the picture's edge under 2400
                      (("hz", 440_850_000), "mini-13cm-vid-a"),         # 70 cm: never a TV picture
                      (("seconds", 200.0), "mini-13cm-vid-a"),
                      (("check", 5.0), "mini-13cm-vid-a"),
                      (("amp", 0.95), "mini-13cm-vid-a"),                # over the DAC's ceiling
                      (("motion", True, "video", "x.npz"), "mini-13cm-vid-a")]:
        with pytest.raises(SystemExit):
            run_fstv(monkeypatch, *argv, job=job)


def test_color_card_and_quadrature_sync_clean():
    card = fc.test_card_color()
    assert card.shape == (fc.H, fc.W, 3) and card.dtype == np.uint8
    for b, expected in enumerate(fc.COLOR_BARS):
        assert tuple(card[10, 16 * b + 8]) == expected
    fish = fc.fish_rgb()
    assert fish.shape == (48, 60, 3)
    assert np.array_equal(card[31:79, 66:126], fish)                  # the Blowfang fish, right of the text
    orange = (fish[..., 0] > 200) & (fish[..., 1] > 120) & (fish[..., 2] < 120)
    assert orange.mean() > 0.2
    fs = 4e6
    q = fc.field_chroma(card, fs).reshape(fc.LINES, fc.samples_per_line(fs))
    # sync, equalizing, broad pulses, and back porch (0..9.0 us) must have strictly zero Q
    assert np.all(q[:fc.FIRST_ACTIVE - 1] == 0.0)
    assert np.all(q[:, :int(9.0e-6 * fs)] == 0.0)
    z = fc.field_iq(card, fs, "color")
    assert np.max(np.abs(z)) <= 1.0 + 1e-6
    p = np.abs(np.fft.fft(z)) ** 2
    freq = np.fft.fftfreq(len(z), 1 / fs)
    assert p[np.abs(freq) <= pl.FSTV_HALF_BW["color"]].sum() / p.sum() > 0.985
    # moving color card & RGB clip burn_id support
    f = fc.Fields(fs, "color", motion=True)
    assert len({f.picture(k) for k in range(64)}) == 16
    clip = np.zeros((4, fc.H, fc.W, 3), np.uint8)
    c = fc.Fields(fs, "color", frames=clip, fps=12)
    assert c.frames[0][fc.H - 9:fc.H - 2, 2:32].max() == 255


@pytest.mark.parametrize("fs,snr_db", [(4e6, 25), (6e6, 18)])
def test_color_round_trip(fs, snr_db):
    """three color fields through noise and +3 kHz carrier offset recover all 8 SMPTE color bars"""
    rng = np.random.default_rng(11)
    card = fc.test_card_color()
    z = np.tile(fc.field_iq(card, fs, "color"), 3)
    z = z * np.exp(2j * np.pi * 3e3 * np.arange(len(z)) / fs)
    s = np.sqrt(np.mean(np.abs(z) ** 2)) * 10 ** (-snr_db / 20) / np.sqrt(2)
    r = fr.receive(z + s * (rng.standard_normal(len(z)) + 1j * rng.standard_normal(len(z))), fs, "color")
    assert r["fields"] >= 2 and r["lock"] > 0.9 and r["picture"].shape == (fc.H, fc.W, 3)
    for b, exp in enumerate(fc.COLOR_BARS):
        got = r["color_bars"][b]
        for ch in range(3):
            if exp[ch] == 255:
                assert got[ch] > 195, f"bar {b} ch {ch}: got {got}, exp {exp}"
            else:
                assert got[ch] < 60, f"bar {b} ch {ch}: got {got}, exp {exp}"


def test_color_check_survives_rx_dc_tracking(tmp_path):
    fs = pl.FSTV_RATE
    off = pl.FSTV_CHECK_IF["color"]
    z = np.tile(fc.field_iq(fc.test_card_color(), fs, "color"), 3)
    z = z * np.exp(2j * np.pi * off * np.arange(len(z)) / fs)
    dc = np.zeros_like(z)
    acc = 0j
    for i in range(0, len(z), 256):
        dc[i:i + 256] = acc
        acc += 0.25 * (z[i:i + 256].mean() - acc)
    r = fr.receive(z - dc, fs, "color", off)
    assert r["fields"] >= 2 and r["lock"] > 0.9
    out_png = tmp_path / "color.png"
    fr.write_png(str(out_png), r["picture"], 2)
    assert out_png.read_bytes().startswith(b"\x89PNG\r\n\x1a\n")

