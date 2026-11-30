"""The receive-only FT8 sweep (modem/ft8sweep.py, tools/pluto_bench.py ft8, c/k6/mod/ft8sweep.c):
the frames' labels, the levels, the check tones' read-back, and a whole run against a modelled K6
(the Pluto's track through a complex baseband model into the K6's own waterfall code).
SPDX-License-Identifier: MIT"""
import base64
import contextlib
import json
import os
import shutil
import sys
import tempfile
import time as _time

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
from modem import ft8sweep as fs8  # noqa: E402

need_cc = pytest.mark.skipif(not shutil.which("cc"), reason="needs a C compiler")
FS = 48_000
NB = 32


def test_every_frame_says_what_it_is():
    from sim.k6digi import ft8ref
    seen = set()
    for blk in fs8.plan():
        for fr in blk["frames"]:
            if fr is None:
                continue
            b, _ = ft8ref.encode(fr["text"])
            back = ft8ref.unpack_text(b)
            assert back == fr["text"] and fs8.label(back) == (fr["kind"], fr["round"], fr["index"])
            seen.add(fr["text"])
    assert len(seen) == 2 * 2 * 15
    assert fs8.label("CQ AG7EW CN87") is None and fs8.label("DE AG7EW R+05") == ("fm", 2, 5)


def test_the_ladder():
    p = fs8.plan(-48.0)
    assert [b["gain"] for b in p] == [-48.0, -68.0, -88.0]           # the Pluto's floor is -89.75
    assert [s[1] + s[2] for s in fs8.steps()] == list(range(0, -60, -4))
    assert all(b["frames"][-1] is None for b in p)
    assert sum(1 for b in p for f in b["frames"] if f) == 60
    dbm = [round(-48 + s + fs8.PLUTO_TO_K6_DB, 1) for s in (0, -56)]
    assert dbm == [-66.7, -122.7]


def test_tracks():
    f, a = fs8.frame_track("usb", fs8.text("usb", 1, 0), FS, offset_hz=-30.0)
    on = a > 0.99
    assert len(f) == 15 * FS and abs(f[on].min() - (fs8.F0 - 30)) < 2 and abs(f[on].max() - (fs8.F0 + 7 * 6.25 - 30)) < 2
    assert a[:int(0.49 * FS)].max() == 0 and a[int(13.2 * FS):].max() == 0
    f, a = fs8.frame_track("fm", fs8.text("fm", 1, 0), FS)
    on = a > 0
    assert np.all(a[on] == 1.0) and abs(np.abs(f[on]).max() - fs8.FM_DEV) < 50
    f, a = fs8.block_track(fs8.plan()[0], FS)
    assert len(f) == len(fs8.plan()[0]["frames"]) * 15 * FS
    assert abs(a.max() - 1.0) < 1e-9 and abs(a[int(9 * 15 * FS):int(10 * 15 * FS)].max() - 10 ** (-16 / 20)) < 1e-6


# ---- the modelled K6: the Pluto's carrier (frequency track, amplitude) -> waterfall rows ----
def k6_rows(f, a, scale, noise=60.0, seed=1):
    """the signal (Hz over 440.850, amplitude) at FS as the K6's waterfall: mixed down by the
    window's 1500 Hz, 200 Hz complex, receiver noise of rms `noise`, ft8k's rows"""
    from scipy import signal
    from sim.k6digi import ft8_wav
    ph = 2 * np.pi * np.cumsum(f) / FS
    z = a * np.exp(1j * ph) * np.exp(-2j * np.pi * 1500 * np.arange(len(f)) / FS)
    z = signal.resample_poly(z, 1, 240, window=("kaiser", 8.0)) * scale
    rng = np.random.default_rng(seed)
    z = z + (rng.normal(0, noise / np.sqrt(2), len(z)) + 1j * rng.normal(0, noise / np.sqrt(2), len(z)))
    z = np.clip(np.round(z), -8000, 8000)
    iq = np.empty(2 * len(z), np.int16)
    iq[0::2], iq[1::2] = z.real, z.imag
    fd, wf = tempfile.mkstemp(suffix=".wf")
    os.close(fd)
    try:
        ft8_wav.run_iq(iq, NB, ["wfout=" + wf])
        return open(wf, "rb").read()
    finally:
        os.unlink(wf)


@need_cc
@pytest.mark.parametrize("off", [40.0, -150.0, 170.0])
def test_check_tones_find_the_offset(off):
    f, a = fs8.cal_track(FS)
    pad = np.zeros(FS)
    rows = k6_rows(np.concatenate([pad, f + off, pad]), np.concatenate([pad, a, pad]), 300.0)
    got, per = fs8.offset_from_rows(rows, NB, 1500.0, int(round(1.0 / 0.08)))
    assert got is not None and abs(got - off) < 4.0, per
    assert sum(1 for p in per if p.get("contrast", 0) >= 4) == 1


@need_cc
def test_no_tone_no_offset():
    f, a = fs8.cal_track(FS)
    got, per = fs8.offset_from_rows(k6_rows(f, a * 0, 300.0), NB, 1500.0, 0)
    assert got is None and len(per) == 3


class FakeK6:
    """the K6 under ft8sweep, on a virtual clock: rows for every second that passes, the Pluto's
    signal in them while it streams, a status line every 5 s with a made-up meter"""

    def __init__(self, log, scale0, base_gain, off):
        self.log, self.scale0, self.base, self.off = log, scale0, base_gain, off
        self.now, self.rows, self.gain, self.sent, self.seed = 1_000_000.0, 0, base_gain, 0, 1
        self.rssi = -110
        with open(log, "w") as f:
            f.write("12:00:00.000 K6 MOD say ft8wf start nb=32 f=1500 inv=0 cal=-16580\n"
                    "12:00:01.000 K6 MOD say ft8wf gain rms=4.7 g=03ff rms=9.1 r2=27 ks=5490\n")

    def _put(self, rows, rssi):
        rb = NB // 2
        out = []
        n = len(rows) // rb
        for i in range(0, n - 1, 2):
            out.append("12:00:02.000 K6 MOD say w %d %s" % (
                self.sent, base64.b64encode(rows[i * rb:(i + 2) * rb]).decode()))
            self.sent += 2
            self.rows += 2
            if self.rows % 62 < 2:
                out.append("12:00:02.000 K6 MOD say ft8wf st t=%d lost=0 ks=5490 flo=812 idle=40 rssi=%d"
                           % (self.rows * 0.08, rssi))
        with open(self.log, "a") as f:
            f.write("\n".join(out) + "\n")

    def sleep(self, s):
        if s >= 0.5:
            n = int(round(s * FS))
            self.seed += 1
            self._put(k6_rows(np.zeros(n), np.zeros(n), 0.0, seed=self.seed), -110)
        self.now += s

    def stream(self, track, rate=None, uri=None, rf=True, what="", level=None, if_hz=0.0, hz=None):
        # the Pluto's carrier sits at track Hz above the LO + if_hz; the K6 hears it -off Hz away
        # from nominal; the track's own ID is FM around 0 Hz, out of the window
        sc = self.scale0 * 10 ** ((self.gain - self.base) / 20)
        self.seed += 1
        lv = np.asarray(level, float)
        self._put(k6_rows(np.asarray(track, float) + self.off, lv, sc, seed=self.seed),
                  int(-60 + (self.gain - self.base)))
        secs = len(track) / FS
        self.now += secs
        return secs, secs


@need_cc
def test_a_whole_run_against_a_modelled_k6(tmp_path, monkeypatch, capsys):
    """the check finds the Pluto 60 Hz high; the frames go out 60 Hz low; the strong frames of both
    kinds decode, the 30 dB weaker ones and the next block don't; the report says so with the
    meter readings of each frame, and the parts and the plan are left for the inbox"""
    import k6_bench as kb
    import pluto_bench as pl
    monkeypatch.setattr(fs8, "BLOCKS", (0, -40))
    monkeypatch.setattr(fs8, "DIGITAL", (0, -30))
    monkeypatch.setattr(fs8, "ROUNDS", 1)
    log = str(tmp_path / "k6.log")
    k6 = FakeK6(log, 300.0, -48.0, 60.0)

    class T:
        time = staticmethod(lambda: k6.now)
        sleep = staticmethod(k6.sleep)
        gmtime = staticmethod(_time.gmtime)
        strftime = staticmethod(_time.strftime)
    monkeypatch.setattr(pl, "time", T)
    monkeypatch.setattr(pl, "stream", k6.stream)
    monkeypatch.setattr(pl, "setup", lambda rate, tx_hz=None, gain=None, uri=None, **kw: setattr(k6, "gain", gain))
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    out = str(tmp_path / "ft8s")
    pl.main(["ft8", "--follow", log, "--out", out, "--rf-off", "--done-wait-s", "1"])
    text = capsys.readouterr().out
    plan = json.load(open(out + ".plan.json"))
    assert abs(plan["cal"]["offset"] - 60.0) < 4.0, plan["cal"]
    rep = json.load(open(out + ".json"))
    st = {r["index"]: r for r in rep["steps"]}
    assert st[0]["usb"] == "1/1" and st[0]["fm"] == "1/1", text
    assert st[1]["usb"] == st[1]["fm"] == st[2]["usb"] == st[3]["fm"] == "0/1", text
    assert st[0]["usb_rssi"] and set(st[0]["usb_rssi"]) == {-60} and set(st[2]["fm_rssi"]) == {-100}, text
    assert rep["other"] == [] and rep["edge"]["usb"]["last_any"] == round(-48 + fs8.PLUTO_TO_K6_DB, 1)
    assert os.path.exists(out + "-00.txt") and "weakest with any decode" in text


def test_ft8_refuses_a_gain_out_of_range():
    import pluto_bench as pl
    with pytest.raises(SystemExit):
        pl.main(["ft8", "--gain", "-20", "--rf-off"])
    with pytest.raises(SystemExit):           # its last block would be under the Pluto's -89.75
        pl.main(["ft8", "--gain", "-55", "--rf-off"])


def test_split_keeps_only_the_module_lines():
    lines = ["12:00 K6 MOD say ft8wf start nb=32", "12:00 K6 BOOT", "12:01 K6 MOD say w 0 AAAA"] * 5000
    parts = fs8.split(lines, max_bytes=50_000)
    assert len(parts) > 1 and all(len(p) <= 50_000 for p in parts)
    assert "BOOT" not in "".join(parts) and "".join(parts).count("say w 0") == 5000


@need_cc
def test_a_silent_k6_stops_the_run(tmp_path, monkeypatch):
    """no waterfall during the check (the module died, job ft8s1): no frames go out"""
    import k6_bench as kb
    import pluto_bench as pl
    log = str(tmp_path / "k6.log")
    k6 = FakeK6(log, 300.0, -48.0, 0.0)
    sent = []

    class T:
        time = staticmethod(lambda: k6.now)
        sleep = staticmethod(lambda s: setattr(k6, "now", k6.now + s))
        gmtime = staticmethod(_time.gmtime)
        strftime = staticmethod(_time.strftime)
    monkeypatch.setattr(pl, "time", T)
    monkeypatch.setattr(pl, "stream", lambda track, *a, **kw: sent.append(len(track)) or (1.0, 1.0))
    monkeypatch.setattr(pl, "setup", lambda *a, **kw: None)
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    with pytest.raises(SystemExit, match="no waterfall"):
        pl.main(["ft8", "--follow", log, "--out", str(tmp_path / "ft8s"), "--rf-off"])
    assert len(sent) == 1                    # the check, and no block
