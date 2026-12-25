"""tools/pluto_bench.py, the ADALM-Pluto bench instrument: everything that runs without the Pluto
(the transmit checks, the IQ it streams, the FM audio it makes, its measurements and calibration,
how it reads iio_attr).
SPDX-License-Identifier: MIT"""
import json
import os
import sys

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pluto_bench as pl  # noqa: E402


def test_refuses_off_bench_transmits():
    assert pl.check_tx(440_850_000, -3000, -60) == 440_853_000
    assert pl.check_tx(432_100_000, 0, -45) == 432_100_000
    for hz, off, gain in [(440_850_000, 25_000, -60), (440_850_000, 0, -20), (440_850_000, 0, -95),
                          (146_520_000, 0, -60), (450_500_000, 0, -60), (430_005_000, 0, -60),
                          (430_015_000, 10_000, -60)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, off, gain)


def test_iq_is_phase_continuous_fm():
    """the IQ chunks join without a phase step and a discriminator gives the track back"""
    fs, rate = 48_000, 480_000
    t = np.arange(int(0.25 * fs)) / fs
    track = 2200.0 * np.sign(np.sin(2 * np.pi * 300 * t))
    raw = b"".join(pl.iq_chunks(track, fs, rate, chunk=1000))
    x = np.frombuffer(raw, np.int16).astype(float)
    iq = x[0::2] + 1j * x[1::2]
    assert len(iq) == len(track) * 10 and np.all(np.abs(np.abs(iq) - pl.AMP) < 2)
    d = np.angle(iq[1:] * np.conj(iq[:-1])) * rate / (2 * np.pi)
    ref = np.interp(np.arange(1, len(iq)) / rate, t, track)
    assert np.percentile(np.abs(d - ref), 99) < 30, np.percentile(np.abs(d - ref), 99)


def test_audio_track_scales_and_preemphasises():
    fs = 8000
    t = np.arange(fs) / fs
    x = np.sin(2 * np.pi * 1000 * t)
    tr = pl.audio_track(x, fs, 3000.0)
    assert len(tr) == pl.FS_TRACK and abs(np.max(np.abs(tr)) - 3000) < 5
    lo = pl.audio_track(0.3 * np.sin(2 * np.pi * 300 * t), fs, 3000.0, preemph=True)
    hi = pl.audio_track(0.3 * np.sin(2 * np.pi * 2500 * t), fs, 3000.0, preemph=True)
    at1k = pl.audio_track(0.3 * x, fs, 3000.0, preemph=True)
    r = lambda y: np.sqrt(np.mean(y[len(y) // 2:] ** 2))  # noqa: E731
    assert abs(r(at1k) / r(0.3 * 3000 * x) - 1) < 0.05
    assert r(lo) < 0.5 * r(at1k) < r(hi) * 0.5 * 1.2


def _fm(offset, dev, fs=pl.IQ_FS_SAVE, n=None, seed=1):
    n = n or fs
    t = np.arange(n) / fs
    f = offset + dev * np.sin(2 * np.pi * 800 * t) * (t > 0.3)
    iq = 0.1 * np.exp(2j * np.pi * np.cumsum(f) / fs)
    iq[: int(0.1 * fs)] = 0
    rng = np.random.default_rng(seed)
    return (iq + 0.001 * (rng.standard_normal(n) + 1j * rng.standard_normal(n))).astype(np.complex64)


def test_measure_reads_a_carrier():
    m = pl.measure(_fm(3210.0, 2500.0))
    assert abs(m["offset"] - 3210) < 30 and 2300 < m["dev"] < 2700 and 0.85 < m["share"] < 0.95, m
    assert abs(m["level_dbfs"] + 20) < 1.5 and m["floor_dbfs"] < -45, m
    assert pl.measure(_fm(0.0, 0.0) * 0)["offset"] is None


def test_peaks_finds_a_carrier_far_under_the_noise():
    """a steady line 15 dB under the noise in 16 kHz (measure() sees nothing) stands well up in 10 Hz bins"""
    fs = pl.IQ_FS_SAVE
    rng = np.random.default_rng(1)
    t = np.arange(fs * 4) / fs
    noise = (rng.standard_normal(len(t)) + 1j * rng.standard_normal(len(t))) / np.sqrt(2)
    amp = np.sqrt(16000 / fs) * 10 ** (-15 / 20)          # 15 dB under the noise in 16 kHz
    iq = (noise * 1e-3 + 1e-3 * amp * np.exp(2j * np.pi * -3210 * t)).astype(np.complex64)
    assert pl.measure(iq)["offset"] is None
    floor, pk = pl.lines(iq, fs, 10000.0, 10.0)
    off, over, _ = pk[0]
    assert abs(off + 3210) <= 10
    assert over > 15
    assert pk[1][1] < over - 10


def test_cal_moves_the_crystal_the_right_way():
    """a true 440.850 carrier read 1,000 Hz high: the LO was 1,000 Hz low, so the crystal is slow
    by 2.27 ppm; with that xo the same LO setting lands on the carrier"""
    xo = pl.xo_from(1000.0, 440_850_000, 40_000_000)
    assert xo == 40_000_000 - 91
    assert abs(440_850_000 * xo / 40_000_000 - (440_850_000 - 1000)) < 5


def test_cal_saves_and_setup_applies(tmp_path, monkeypatch):
    monkeypatch.setenv("BLOWFANG_WORK", str(tmp_path))
    cap = str(tmp_path / "id.cf32")
    _fm(-2000.0, 2500.0).tofile(cap)
    import json
    with open(cap + ".json", "w") as f:
        json.dump({"hz": 440_850_000, "fs": pl.IQ_FS_SAVE, "xo": 39_999_914, "utc": "x"}, f)
    pl.main(["cal", cap, "--save"])
    c = pl.load_cal()
    assert c and abs(c["xo"] - pl.xo_from(-2000.0, 440_850_000, 39_999_914)) <= 1, c
    calls = []
    monkeypatch.setattr(pl, "_iio", lambda args, uri=None, check=True: calls.append(args) or "")
    pl.setup(rx_hz=146_520_000, rx_gain=40)
    flat = [" ".join(map(str, a)) for a in calls]
    assert any(f"xo_correction {c['xo']}" in s for s in flat), flat
    assert any("altvoltage1 powerdown 1" in s for s in flat)
    assert any(f"altvoltage0 frequency {pl.RX_PARK_HZ}" in s for s in flat)   # quiet parks the RX LO first
    gain = [s for s in flat if "hardwaregain" in s]
    assert gain == ["-q -c -i ad9361-phy voltage0 hardwaregain 40"], gain
    assert all(("-i" in a or "-o" in a or "-d" in a) for a in calls)


def test_reads_iio_attr_lines():
    out = "dev 'ad9361-phy', channel 'altvoltage1' (output), attr 'frequency', value '440850000'\n"
    assert pl.parse_value(out) == "440850000"
    assert pl.parse_value("39999914\n") == "39999914"


def test_decimator_matches_one_shot():
    rng = np.random.default_rng(3)
    x = (rng.standard_normal(40_000) * 300).astype(np.int16)
    whole = pl.Decimator(2_400_000, 10)(x.tobytes())
    d = pl.Decimator(2_400_000, 10)
    parts = np.concatenate([d(x[a:a + 3998].tobytes()) for a in range(0, len(x), 3998)])
    assert len(whole) == len(parts) and np.allclose(whole, parts, atol=1e-4)


@pytest.mark.parametrize("ram", (True, False))
def test_capture_keeps_every_sample(tmp_path, monkeypatch, ram):
    """the same samples by way of RAM (filtered after the capture) and filtered as they come"""
    x = (np.random.default_rng(5).standard_normal(480_000) * 300).astype(np.int16)
    x.tofile(tmp_path / "iq")
    fake = tmp_path / "iio_readdev"
    fake.write_text(f"#!/bin/sh\nexec cat {tmp_path / 'iq'}\n")
    fake.chmod(0o755)
    monkeypatch.setenv("PATH", f"{tmp_path}:{os.environ['PATH']}")
    monkeypatch.setattr(pl, "_iio", lambda args, uri=None, check=True: "")
    if not ram:
        monkeypatch.setattr(pl, "ram_file", lambda size: None)
    y, meta = pl.capture(0.1, 440_845_000)
    assert np.allclose(y, pl.Decimator(2_400_000, 10)(x.tobytes()), atol=1e-4)
    assert meta["took_s"] >= 0
    assert pl.kept_up(61, 60) == "kept up" and "lost" in pl.kept_up(83, 60)


def test_refuses_to_stream_over_usb():
    """over usb: iio_writedev holds the interface and the TX LO couldn't be powered down"""
    with pytest.raises(SystemExit, match="usb:"):
        pl.stream(np.zeros(480), uri="usb:1.38.5", rf=False)
    assert pl.URI.startswith("ip:") or os.environ.get("PLUTO_URI")


def test_sweep_if_and_level():
    """the sweep's IF: the LO below the channel, refused when the LO or its image leave 70 cm;
    the level envelope scales the IQ, and the IF moves the tone"""
    assert pl.check_tx(440_850_000, 0, -70, 250_000) == 440_600_000
    with pytest.raises(SystemExit):
        pl.check_tx(430_400_000, 0, -70, 250_000)       # image 429.9 MHz
    with pytest.raises(SystemExit):
        pl.check_tx(440_850_000, 0, -70, 600_000)       # more than IF_MAX
    lev = np.r_[np.ones(4800), np.full(4800, 0.01)]
    raw = b"".join(pl.iq_chunks(np.zeros(9600), level=lev, if_hz=250_000.0))
    x = np.frombuffer(raw, np.int16).astype(float)
    iq = x[0::2] + 1j * x[1::2]
    assert abs(np.abs(iq[:1000]).max() - pl.AMP) < 2 and abs(np.abs(iq[-1000:]).max() - pl.AMP / 100) < 2
    f = np.angle(iq[101:200] * np.conj(iq[100:199])).mean() * pl.RATE / (2 * np.pi)
    assert abs(f - 250_000) < 10


def test_follow_sees_only_new_lines(tmp_path):
    import threading
    import time
    log = tmp_path / "k6.log"
    log.write_text("K6 MOD say fsk24 start hz=1 n=1\n")
    def later():
        time.sleep(0.2)
        with open(log, "a") as f:
            f.write("noise\nK6 MOD say fsk24 start hz=440850000 n=36\n")
    threading.Thread(target=later).start()
    _, ln = pl.follow(str(log), "say fsk24 start", 5.0, poll=0.02)
    assert "n=36" in ln


def test_follow_from_start_sees_a_line_already_there(tmp_path):
    log = tmp_path / "k6.log"
    log.write_text("K6 MOD say chirp start sel=1\nK6 MOD say chirp ready\n")
    _, ln = pl.follow(str(log), "say chirp ready", 1.0, poll=0.02, from_start=True)
    assert "chirp ready" in ln
    with pytest.raises(SystemExit):
        pl.follow(str(log), "say chirp ready", 0.2, poll=0.02)


def test_chirp_plan_matches_the_module_grid():
    """the cue ID at CUE_LEVEL, LEAD_S silent, then slot 0: chirpcap starts its grid at the cue's
    end; nothing is sent between packets"""
    from modem import chirp
    full, lev, s0, segs = pl.chirp_plan()
    ident = pl.id_track()
    assert len(full) == len(lev)
    assert np.all(lev[:len(ident)] == chirp.CUE_LEVEL) and np.all(lev[-len(ident):] == chirp.CUE_LEVEL)
    a = int(round(s0 * pl.FS_TRACK))
    assert np.all(lev[len(ident):a] == 0) and abs(s0 - len(ident) / pl.FS_TRACK - chirp.LEAD_S) < 1e-9
    assert len(segs) == 48 and lev.max() <= chirp.CUE_LEVEL
    t, sl, st, kind = segs[0]
    k = a + int(round(t * pl.FS_TRACK))
    assert lev[k - 1] == 0 and lev[k + 1000] == 10 ** (st / 20) and kind == "fm"
    _, _, _, lsegs = pl.chirp_plan(lin=True)
    assert {s[3] for s in lsegs} == {"fmo", "rf"} and len(lsegs) == 48


def test_chirp_read_leaves_parts_and_a_report(tmp_path, capsys):
    log = tmp_path / "k6.log"
    log.write_text("K6 MOD say chirp start sel=1 30=bff1\nK6 MOD say chirp ready\nK6 MOD say chirp cue t=0001\n"
                   "K6 MOD say chirp s 00 g=00 n=0030 t=0006 rs=7e rm=5c over=0000 at=0003\n"
                   "K6 MOD say c 00 0000 " + "00" * 24 + "\nK6 MOD say chirp done n=01\n")
    pl.chirp_read(str(log), str(tmp_path / "chirp1"), wait_s=1.0)
    assert (tmp_path / "chirp1-00.txt").read_text().startswith("K6 MOD say chirp start")
    assert json.load(open(tmp_path / "chirp1.json"))["slots"][0]["slot"] == 0
    assert "chirpcap: 1 captures" in capsys.readouterr().out


def test_chirp_refuses_a_gain_out_of_range():
    with pytest.raises(SystemExit):
        pl.main(["chirp", "--gain", "-20", "--rf-off"])


def test_upload_by_log_resends_until_the_module_runs(tmp_path, monkeypatch, capsys):
    """k6_upload --listen log: every chunk each send; a K6 report alone sends again, and so does a
    line of some other module (EXPLORE runs its own); the K6's run line for this transfer ends it"""
    import types
    import k6_upload as ku
    log = tmp_path / "k6.log"
    log.write_text("K6 BOOT end seq=1\n")
    lines = iter(["K6 ARQ sent seq=2 ms=900\n", "K6 MOD say DMR end n=0 h=1 lost=45 steps=1904\n",
                  "K6 MOD run serial={serial} code=3012 B at 0x20001010 stack=2200 B scratch=900 B\n"])
    sent, serials = [], []
    monkeypatch.setattr(ku, "mod_wav", lambda a, w, s, x, only, p: (sent.append(only), serials.append(s)) and "n chunks")
    monkeypatch.setattr(ku, "chunks_of", lambda a, p=None: 20)
    monkeypatch.setattr(ku, "key_and_play", lambda a, w: open(log, "a").write(next(lines).format(serial=serials[-1])))
    a = types.SimpleNamespace(log=str(log), payload="XL", phy="F", baud=1800.0, rounds=3, run_s=-25.0,
                              dry_run=False)
    assert ku.upload_by_log(a) == 0
    assert sent == [None, None, None] and len(set(serials)) == 1
    out = capsys.readouterr().out
    assert "K6 report, no run line" in out and f"no 'K6 MOD run serial={serials[0]}'" in out
    assert f"the K6 runs it: K6 MOD run serial={serials[0]}" in out
    lines = iter(["K6 ARQ sent seq=3 ms=900\n"])
    monkeypatch.setattr(ku, "log_watch", lambda path, since, seconds, serial=None: ("report", "K6 ARQ sent seq=3"))
    a.rounds = 1
    assert ku.upload_by_log(a) == 1


def test_steps_refuses_a_gain_out_of_range():
    with pytest.raises(SystemExit):
        pl.main(["steps", "x.wav", "--gains", "-70,-20", "--rf-off"])


def test_k6_upload_via_pluto_sends_with_pluto_bench(capsys):
    """k6_upload --via pluto: the Pluto sends (pre-emphasised, about 3 kHz peak at any --level),
    and a separate CW ID is skipped (pluto_bench IDs every send)"""
    import types
    import k6_upload as ku
    a = types.SimpleNamespace(via="pluto", freq=440_850_000, pluto_gain=-52.0, level=0.3, dry_run=True)
    ku.key_and_play(a, "up1.wav")
    out = capsys.readouterr().out
    assert "pluto_bench.py send up1.wav --hz 440850000 --preemph --gain -52.0 --dev 10000" in out
    ku.key_and_play(a, "id.wav", "id")
    assert capsys.readouterr().out == ""
    a.pluto_peak, a.level = 2500.0, 1.0
    ku.key_and_play(a, "up2.wav")
    assert "--dev 2500" in capsys.readouterr().out


def test_as_flag_sets_the_holder(monkeypatch):
    """--as WHO = $K6_BENCH_AS=WHO without an env prefix (allow rules match whole commands)"""
    monkeypatch.delenv("K6_BENCH_AS", raising=False)
    monkeypatch.setattr(pl, "cmd_info", lambda a: None)
    pl.main(["--as", "fsk24", "info"])
    assert os.environ["K6_BENCH_AS"] == "fsk24"


def test_a_pluto_send_does_not_wake_the_ic7100_keeper(tmp_path, monkeypatch):
    """the Pluto IDs itself (MCW first and last): its sends go in the logs but not in last_tx /
    last_id, so the keeper never keys the IC-7100 for a periodic ID after one (11-17)"""
    import subprocess as sp
    import time
    import k6_bench as kb
    monkeypatch.setenv("BLOWFANG_WORK", str(tmp_path))
    monkeypatch.delenv("K6_BENCH_AS", raising=False)

    class P:
        def __init__(self, *a, **k):
            self.stdin = open(os.devnull, "wb")

        def wait(self, timeout=None):
            return 0

        def poll(self):
            return 0

    monkeypatch.setattr(sp, "Popen", P)
    monkeypatch.setattr(pl, "tx_power", lambda on, uri=None: None)
    pl.stream(np.zeros(4800), uri="ip:192.168.2.1", rf=True, what="test", hz=440_850_000)
    assert kb._read("last_tx") == 0.0 and kb._read("last_id") == 0.0
    for later in (0, 300, 540, 600, 900):
        assert kb.keeper_due(time.time() + later, kb._read("last_tx"), kb._read("last_id")) is None
    assert "self-IDed" in open(kb.path("txlog")).read()
    assert "MCW" in open(kb.path("cwid_log")).read()


def test_peak_puts_the_wavs_own_peak_at_the_deviation():
    # modem.k6 audio is half scale: --dev 3700 sends it at 1850 Hz; --peak 3000 sends 3000 Hz
    x = 0.5 * np.sin(2 * np.pi * 1200 * np.arange(4800) / 48000)
    assert pl.full_scale_dev(x, 3700.0) == 3700.0
    dev = pl.full_scale_dev(x, 3700.0, peak=3000.0)
    assert abs(np.max(np.abs(pl.audio_track(x, 48000, dev))) - 3000.0) < 1.0
    with pytest.raises(SystemExit):
        pl.full_scale_dev(np.zeros(10), 3000.0, peak=3000.0)


def test_wav_only_sink_streams_fm_audio(tmp_path):
    """rx --wav-only: parts in, 8 kHz discriminator audio out, the same tone and deviation as one
    piece, and a carrier level each 0.1 s"""
    import soundfile as sf
    fs = pl.IQ_FS_SAVE
    t = np.arange(2 * fs) / fs
    iq = (0.1 * np.exp(1j * 2 * np.pi * np.cumsum(2500 * np.sin(2 * np.pi * 1000 * t)) / fs)).astype(np.complex64)
    out = str(tmp_path / "a.wav")
    s = pl.AudioSink(out, 8000)
    for i in range(0, len(iq), 13107):            # odd part sizes: the filters keep their state
        s(iq[i:i + 13107])
    s.close()
    x, r = sf.read(out)
    assert r == 8000 and abs(len(x) - 16000) <= 1
    y = x[2000:]
    assert abs(np.argmax(np.abs(np.fft.rfft(y))) * r / len(y) - 1000) < 2
    assert abs(np.std(y) * np.sqrt(2) * pl.WAV_FULL_DEV - 2500) < 100
    assert len(s.levels) == 20 and all(abs(v + 20) < 0.5 for v in s.levels)


def test_channels_sink_splits_one_capture(tmp_path):
    """rx --channels: one int16 IQ stream at 2.4 MS/s with two FM carriers -> a WAV each with its
    own tone and deviation, the empty channel's level 40 dB down, parts of odd sizes"""
    import soundfile as sf
    rate, lo = pl.RATE, 441_000_000
    t = np.arange(rate) / rate                     # 1 s
    iq = np.zeros(len(t), complex)
    for hz, tone, dev in ((440_250_000, 1000, 2500), (441_650_000, 700, 4000)):
        ph = 2 * np.pi * (hz - lo) * t + 2 * np.pi * np.cumsum(dev * np.sin(2 * np.pi * tone * t)) / rate
        iq += 0.1 * np.exp(1j * ph)
    raw = np.empty(2 * len(t), np.int16)
    raw[0::2], raw[1::2] = np.round(iq.real * 2048), np.round(iq.imag * 2048)
    raw = raw.tobytes()
    hzs = (440_250_000, 441_650_000, 440_825_000)
    sinks = [pl.ChannelSink(pl.channel_path(str(tmp_path / "c.wav"), h), h, lo) for h in hzs]
    ms = pl.MultiSink(sinks)
    i = 0
    while i < len(raw):
        n = 4 * 77_777
        ms(raw[i:i + n])
        i += n
    ms.close()
    for s, (tone, dev) in zip(sinks[:2], ((1000, 2500), (700, 4000))):
        x, r = sf.read(pl.channel_path(str(tmp_path / "c.wav"), s.hz))
        assert r == 8000 and abs(len(x) - 8000) <= 2
        y = x[1000:]
        assert abs(np.argmax(np.abs(np.fft.rfft(y))) * r / len(y) - tone) < 2
        assert abs(np.std(y) * np.sqrt(2) * pl.WAV_FULL_DEV - dev) < 150
        assert len(s.levels) == 10 and all(abs(v + 20) < 0.7 for v in s.levels[1:])
    assert max(sinks[2].levels[1:]) < -60
    assert tmp_path.joinpath("c_440.8250.wav").exists()


def test_stream_fir_matches_one_piece():
    from scipy import signal as sps
    x = np.random.default_rng(1).standard_normal(5000).astype(np.float32)
    h = sps.firwin(31, 0.2)
    f = pl.StreamFir(h, 3, np.float32)
    y = np.concatenate([f(x[i:i + 101]) for i in range(0, len(x), 101)])
    ref = sps.lfilter(h, 1.0, x)[::3]
    assert len(y) == len(ref) and np.allclose(y, ref, atol=1e-4)


def test_chan_refuses_an_unlisted_binary(tmp_path):
    """chan: only a build whose sha256 is in tools/pluto_chan/allowed.sha256 goes onto the Pluto"""
    b = tmp_path / "evil.armhf"
    b.write_bytes(b"\x7fELF not reviewed")
    with pytest.raises(SystemExit, match="not in"):
        pl.chan_allowed(str(b))


def test_chan_stream_to_files(tmp_path):
    """pluto_chan -f's records (levels, an over, the end) -> a FLAC an over, levels.json, overs.json"""
    import io
    import struct

    import soundfile as sf
    from pluto_chan import pluto_chan as pc
    x = (3000 * np.sin(2 * np.pi * 500 * np.arange(8000) / 8000)).astype(np.int16)
    fb = io.BytesIO()
    sf.write(fb, x, 8000, format="FLAC", subtype="PCM_16")
    flac = fb.getvalue()
    s = b"L" + bytes([2]) + struct.pack("<I", 0) + struct.pack("20b", *([-70] * 10 + [-30] * 10))
    s += b"O" + bytes([1]) + struct.pack("<II", 7, len(flac)) + flac
    s += b"E" + bytes([0]) + struct.pack("<I", 20)
    r = pc.write_stream(io.BytesIO(s), str(tmp_path), [440250000, 441650000], 0.0)
    assert r["overs"] == 1 and r["secs"] == 2.0 and r["bytes"] == len(s)
    name = "441.6500_19700101T0000007Z.flac"
    y, fs = sf.read(str(tmp_path / name), dtype="int16")
    assert fs == 8000 and np.array_equal(y, x)
    lv = json.load(open(tmp_path / "levels.json"))
    assert lv["levels_dbfs_100ms"] == [[-70] * 10, [-30] * 10]


def test_bin_stream_ids():
    """earshot's stream ID = bin + 1, bin k at LO + k * 50 kHz, k - 512 below the LO (earshot README)"""
    assert [pl.bin_stream(h, 160_000_000) for h in (162_400_000, 162_475_000, 162_550_000)] == [49, 51, 52]
    assert pl.bin_stream(470_309_441, 470_000_000) == 7
    assert pl.bin_stream(146_145_000, 146_195_000) == 512
    assert pl.bin_stream(145_230_000, 146_300_000) == 512 - 21 + 1


def test_chan_bins_refuses_an_unpinned_producer(tmp_path):
    """chan --bins: the producer that goes onto the Pluto must be the one pinned in pluto_fw.py"""
    p = tmp_path / "pluto-fpga-source"
    p.write_bytes(b"\x7fELF not pinned")
    a = pl.main.__globals__["argparse"].Namespace(bins=str(p), hz=146_300_000, gain=45, bin="x", uri=None)
    with pytest.raises(SystemExit, match="not the pinned earshot producer"):
        pl.chan_bins(a, [146_610_000], None)


def test_chan_band_summary(tmp_path):
    """pluto_chan -R's 'S' record (the heat map of earshot's PSD) -> band.json, bins of the band of
    interest low to high around the LO, the most active first"""
    import io
    import struct

    from pluto_chan import pluto_chan as pc
    js = json.dumps({"psd_bins": 512, "frames": 6000, "center_hz": 146_300_000, "k0": 202, "k1": 205,
                     "heat_s": 10.0, "score_s": [0, 12.5, 0, 3.0], "active_frames": [0, 100, 0, 20],
                     "max_db": [-60.0, -30.0, -61.0, -50.0], "heat_db": [[0, 20, 0, 0]]}).encode()
    s = b"S" + bytes([0]) + struct.pack("<II", 0, len(js)) + js + b"E" + bytes([0]) + struct.pack("<I", 6000)
    r = pc.write_stream(io.BytesIO(s), str(tmp_path), [146_610_000], 0.0)
    assert r["secs"] == 600.0
    b = json.load(open(tmp_path / "band.json"))
    assert [t["mhz"] for t in b["top"]] == [143.65, 143.75] and b["top"][0]["active_s"] == 10.0


def test_cw_keys_the_carrier_for_each_level():
    """cw: a keyed carrier (frequency track flat), TEXT's dits and dahs in the level track, once at
    each level, carrier off between"""
    from modem import k6
    track, lev, segs = pl.cw_plan("VVV DE AG7EW", 20, [0, -20])
    assert not np.any(track)
    fs, dit = pl.FS_TRACK, pl.FS_TRACK * 1.2 / 20
    assert [s[0] for s in segs] == [0, -20]
    for db, s0, s1 in segs:
        part = lev[int(s0 * fs):int(s1 * fs)]
        assert abs(part.max() - 10 ** (db / 20)) < 1e-9
        on = part > part.max() / 2
        edges = np.flatnonzero(np.diff(on.astype(int)))
        marks = np.round((edges[1::2] - edges[0::2]) / dit).astype(int)
        want = [1 if e == "." else 3 for ch in "VVVDEAG7EW" for e in k6.MORSE[ch]]
        assert list(marks) == want
    gap = lev[int(segs[0][2] * fs) + 100:int(segs[1][1] * fs)]
    assert gap.max() < 1e-6


def test_cw_refuses_what_it_should():
    for text, levels in [("VVV DE", [0]), ("CQ AG7EW ~", [0]), ("AG7EW", [3]),
                         ("VVV DE AG7EW " * 40, [0])]:
        with pytest.raises(SystemExit):
            pl.cw_plan(text, 20, levels)
    with pytest.raises(SystemExit):
        pl.main(["cw", "VVV DE AG7EW", "--gain", "-20", "--rf-off"])


def test_adv_packets_decode_on_each_channel():
    """each packet of the cycle decodes, CRC right, with its own channel's whitening"""
    import pluto_ble as pb
    cyc = pl.adv_cycle("AG7EW TEST")
    assert cyc.dtype == np.complex64
    seen = {}
    for ch in pl.ADV_CHANNELS:
        for p in pb.packets(cyc, pl.ADV_RATE, ch):
            seen.setdefault(ch, []).append(p["pdu"])
    assert sorted(seen) == list(pl.ADV_CHANNELS)
    for ch, pdus in seen.items():
        assert len(pdus) == 1, ch                     # only its own packet passes the CRC
        pdu = pdus[0]
        assert pdu[0] & 0x0F == 2                     # ADV_NONCONN_IND
        assert pdu[8:].endswith(b"AG7EW TEST")
        assert pdu[2:8] == bytes.fromhex(pl.ADV_ADDR.replace(":", ""))[::-1]


def test_adv_chunks_are_id_cycles_id():
    cyc = pl.adv_cycle("AG7EW", channels=(37,), gap_ms=1.0)
    ident = np.zeros(480)
    got = b"".join(pl.adv_chunks(ident, cyc, 3))
    n_id = 2 * 2 * int(len(ident) * pl.ADV_RATE / pl.FS_TRACK)
    assert len(got) == 2 * n_id + 3 * 4 * len(cyc)


# test-only OKs for the adv gates: a CW marker's and a packets one on 2405 MHz at -30 or lower.
# Jeff's real OKs carry dates and expire (mini-btpkt-a ran out 2026-12-19 and turned this test
# red), so the test brings its own with a far date and leaves the real ones alone
TEST_OK_MARKER = {
    "hz": 2_405_000_000,
    "until": "2099-12-31",
    "gain_max": -30.0,
    "why": "test only: a CW marker on 2405 MHz",
}
TEST_OK_PACKETS = dict(TEST_OK_MARKER, packets=True, why="test only: packets on 2405 MHz")


def test_adv_refuses_what_it_should(monkeypatch):
    import bench_jeff_ok as jo
    monkeypatch.setitem(jo.OK, "test-adv-marker", TEST_OK_MARKER)
    monkeypatch.setitem(jo.OK, "test-adv-packets", TEST_OK_PACKETS)
    for argv in (["adv", "--name", "HELLO"],
                 ["adv", "--seconds", "200"],
                 ["adv", "--channels", "12"],
                 ["adv", "--name", "AG7EW" + "X" * 20],
                 ["adv", "--gain", "-20"],
                 ["adv", "--hz", "2405000000"],        # 13 cm needs a job's OK
                 ["--jeff-ok", "test-adv-marker", "adv",   # and a CW marker's OK is not one
                  "--hz", "2405000000", "--gain", "-30"]):  # for packets
        with pytest.raises(SystemExit) as e:
            pl.main(argv)
        assert "refusing" in str(e.value)
    # the marker's OK is refused for naming no packets, not for anything else
    with pytest.raises(SystemExit) as e:
        pl.main(["--jeff-ok", "test-adv-marker", "adv", "--hz", "2405000000", "--gain", "-30"])
    assert "packets" in str(e.value)
    # under the packets OK the packet gate passes: what stops a too-loud send is the gain check
    with pytest.raises(SystemExit) as e:
        pl.main(["--jeff-ok", "test-adv-packets", "adv", "--hz", "2405000000", "--gain", "-20"])
    assert "packets" not in str(e.value) and "refusing" in str(e.value)
    # and at the OK's own gain it goes out (the radio stubbed)
    import contextlib
    import k6_bench as kb
    sent = []
    monkeypatch.setattr(pl, "setup", lambda *a, **k: None)
    monkeypatch.setattr(pl, "stream", lambda *a, **k: sent.append(1) or (1.0, 1.0))
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    pl.main(["--jeff-ok", "test-adv-packets", "adv", "--hz", "2405000000", "--gain", "-30",
             "--seconds", "1", "--rf-off"])
    assert sent


def test_adv_invert_mirrors_only_the_packets():
    import pluto_ble as pb
    cycle = pl.adv_cycle("AG7EW", (37,))
    ident = np.zeros(480)
    plain = b"".join(pl.adv_chunks(ident, cycle, 1, invert=False))
    mirror = b"".join(pl.adv_chunks(ident, cycle, 1, invert=True))
    assert len(plain) == len(mirror) and plain != mirror
    iq = np.frombuffer(mirror, np.int16).astype(np.float32)
    z = iq[0::2] + 1j * iq[1::2]
    n0 = len(b"".join(pl.iq_chunks(ident, rate=pl.ADV_RATE))) // 4
    pk = z[n0:n0 + len(cycle)]
    assert np.allclose(pk / pl.AMP, np.conj(cycle), atol=2 / pl.AMP)
    assert len(pb.packets(np.conj(pk).astype(np.complex64), pl.ADV_RATE, 37)) == 1   # mirrored back: decodes


def test_adv_opens_the_tx_filter(monkeypatch):
    """the packets are about a MHz wide: adv sets the TX analog filter wider than setup's 200 kHz"""
    import contextlib
    import k6_bench as kb
    seen = {}
    monkeypatch.setattr(pl, "setup", lambda *a, **k: seen.update(k))
    monkeypatch.setattr(pl, "stream", lambda *a, **k: (1.0, 1.0))
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    pl.main(["adv", "--hz", "440850000", "--seconds", "1", "--gain", "-60", "--rf-off"])
    assert seen["tx_bw"] >= 1_500_000


def test_adv_soft_edges_ramp_and_still_decode():
    """soft_burst: extra alternating bits each side, the amplitude ramped inside them, and the
    packet still decodes (the longer preamble is the same 0101); hard edges keep the old length"""
    import pluto_ble as pb
    pdu = pb.adv_pdu(pl.ADV_ADDR, b"\x06\x09AG7EW", kind=2)
    bits = pb.packet_bits(pdu, 37)
    sps = pl.ADV_RATE // 1_000_000
    z = pl.soft_burst(bits)
    assert len(z) == (len(bits) + 2 * pl.ADV_EDGE_BITS) * sps
    nr = int(pl.ADV_RAMP_US * sps)
    assert abs(z[0]) < 0.05 and abs(z[-1]) < 0.05                # starts and ends near nothing
    assert np.allclose(np.abs(z[nr:-nr]), 1.0, atol=1e-5)        # full level once ramped
    assert nr <= pl.ADV_EDGE_BITS * sps                          # the ramp stays in the extra bits
    lead = np.zeros(400, np.complex64)
    got = pb.packets(np.concatenate([lead, z, lead]), pl.ADV_RATE, 37)
    assert len(got) == 1 and got[0]["pdu"] == pdu
    hard = pl.adv_cycle("AG7EW", (37,), gap_ms=0.0, soft=False)
    soft = pl.adv_cycle("AG7EW", (37,), gap_ms=0.0)
    assert len(soft) - len(hard) == 2 * pl.ADV_EDGE_BITS * sps


def test_adv_check_reads_plain_and_mirrored():
    """the own-RX check counts our packets as sent and as mirrored, and only our address"""
    cyc = pl.adv_cycle("AG7EW", (37,), gap_ms=1.0)
    z = np.tile(cyc, 4) * 0.3
    raw = pl.iq_bytes(z)
    c = pl.adv_check_read(raw, 37)
    assert c["plain"]["packets"] == 4 and c["mirrored"]["packets"] == 0
    assert abs(c["plain"]["dev_hz"] - 250_000) < 30_000
    m = pl.adv_check_read(pl.iq_bytes(np.conj(z)), 37)
    assert m["plain"]["packets"] == 0 and m["mirrored"]["packets"] == 4
    assert "4 packets right as sent" in pl.adv_check_line(c)
    other = pl.adv_cycle("AG7EW", (37,), gap_ms=1.0, addr="C2:00:00:00:00:01")
    assert pl.adv_check_read(pl.iq_bytes(other * 0.3), 37)["plain"]["packets"] == 0


def test_adv_check_sets_the_rx_and_refuses_too_long(monkeypatch):
    import contextlib

    import k6_bench as kb
    seen = {}
    monkeypatch.setattr(pl, "setup", lambda *a, **k: seen.update(k))
    monkeypatch.setattr(pl, "stream", lambda *a, **k: (1.0, 1.0))
    monkeypatch.setattr(pl, "park_rx", lambda *a, **k: seen.update(parked=True))
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)

    class Fake:
        def __init__(self, *a, **k):
            seen["check"] = a

        def start(self):
            pass

        def result(self, ch):
            return None, f"adv check: fake {ch}"
    monkeypatch.setattr(pl, "AdvCheck", Fake)
    pl.main(["adv", "--hz", "440850000", "--seconds", "1", "--gain", "-60", "--rf-off", "--check", "0.5",
             "--channels", "38"])
    assert seen["rx_hz"] == 440850000 and seen["rx_gain"] == pl.ADV_CHECK_GAIN and seen["parked"]
    assert seen["check"][0] == 0.5
    with pytest.raises(SystemExit) as e:
        pl.main(["adv", "--hz", "440850000", "--seconds", "1", "--gain", "-60", "--rf-off", "--check", "5"])
    assert "refusing" in str(e.value)


def test_relay_split_and_levels():
    assert pl.relay_split(-60) == (-60.0, 0.0)
    hw, dig = pl.relay_split(-110)
    assert hw == pl.GAIN_MIN and abs(dig - (-110 - pl.GAIN_MIN)) < 1e-9
    lv = [-90.0] * 15 + [-40.0] * 50 + [-90.0] * 10
    r = pl.relay_levels(lv, 1.5, 6.5)
    assert r["floor_dbfs"] == -90.0 and r["on_dbfs"] == -40.0 and r["carrier_share"] == 1.0


def test_relay_hears_and_decodes_the_repeater(tmp_path, monkeypatch):
    """the whole relay command with the Pluto faked: the 'repeater' (an FM carrier 60 kHz above the
    RX LO) carries a pigfsk packet; relay must write its WAV and decode the packet"""
    from scipy.io import wavfile
    from modem import pigfsk as pg
    rate = 320_000
    pay = pg.test_payload(7, "fast")
    x, _ = pg.transmission([pay], "fast", ident=False)
    wav = tmp_path / "pig.wav"
    wavfile.write(str(wav), pg.FS, (x / np.max(np.abs(x)) * 32000).astype(np.int16))
    calls = []
    monkeypatch.setattr(pl, "setup", lambda *a, **k: calls.append(("setup", k)))
    monkeypatch.setattr(pl, "put", lambda *a, **k: calls.append(("put", a)))
    monkeypatch.setattr(pl, "tx_power", lambda on, uri=None: calls.append(("tx", on)))
    monkeypatch.setattr(pl, "park_rx", lambda uri=None: calls.append(("park",)))
    monkeypatch.setattr(pl, "id_track", lambda: np.zeros(int(0.5 * pl.FS_TRACK)))
    monkeypatch.setattr(pl, "RELAY_PRE_S", 1.0)

    def fake_stream(track, rate_, uri, rf=True, what="", level=None, if_hz=0.0, hz=None, **k):
        calls.append(("stream", float(level[0]), if_hz))
        return len(track) / pl.FS_TRACK, len(track) / pl.FS_TRACK
    monkeypatch.setattr(pl, "stream", fake_stream)

    class FakeReaddev:
        def __init__(self, cmd, stdout=None, stderr=None):
            n = int(cmd[cmd.index("-s") + 1])
            from scipy import signal as sps
            a = np.concatenate([np.zeros(int(1.5 * pg.FS)), x * 3000.0])
            f = sps.resample_poly(a, rate // pg.FS, 1)
            f = np.concatenate([f, np.zeros(max(0, n - len(f)))])[:n] + 60_000.0
            z = np.exp(2j * np.pi * np.cumsum(f) / rate) * 1000.0
            z[: int(0.9 * rate)] = 0                                  # the repeater keys up 0.9 s in
            z = z + 3.0 * (np.random.default_rng(1).standard_normal(n) + 1j * np.random.default_rng(2).standard_normal(n))
            iq = np.empty(2 * n, np.int16)
            iq[0::2], iq[1::2] = np.round(z.real), np.round(z.imag)
            stdout.write(iq.tobytes())

        def communicate(self, timeout=None):
            return b"", b""

    monkeypatch.setattr(pl.subprocess, "Popen", FakeReaddev)
    import k6_bench as kb
    import contextlib
    monkeypatch.setattr(kb, "ptt_lock", contextlib.nullcontext)
    out = tmp_path / "relay.json"
    pl.main(["relay", str(wav), "--hz", "440850000", "--rx-hz", "145750000", "--gains=-60,-100",
             "--decode", "pigfsk:fast", "--out", str(out), "--pause", "0", "--rate", str(rate)])
    r = json.loads(out.read_text())
    assert [s["gain"] for s in r["sends"]] == [-60.0, -100.0]
    assert r["sends"][1]["hw_gain"] == pl.GAIN_MIN
    assert [c for c in calls if c[0] == "stream"][1][1] < 0.5          # -100: digital under -89.75
    for s in r["sends"]:
        assert [p["payload_hex"] for p in s["packets"]] == [pay.hex()]
        assert s["carrier_share"] > 0.9
        assert (tmp_path / s["wav"]).exists()
    assert not list(tmp_path.glob("*.cs16"))
    assert calls[-2:] == [("tx", False), ("park",)]


def test_pigcap_plan_matches_the_module_grid():
    """the cue ID, the lead silent, then chirpcap's 39 slots (-D SLOTS=39), the closing ID"""
    from modem import pigfsk
    full, lev, s0, segs = pl.pigcap_plan()
    ident = pl.id_track()
    assert len(full) == len(lev) and len(segs) == 39
    assert np.all(lev[:len(ident)] == pl.PIGCAP_CUE_LEVEL) and np.all(lev[-len(ident):] == pl.PIGCAP_CUE_LEVEL)
    a = int(round(s0 * pl.FS_TRACK))
    assert np.all(lev[len(ident):a] == 0) and abs(s0 - len(ident) / pl.FS_TRACK - pigfsk.CAP_LEAD_S) < 1e-9
    assert lev[a + 1000] == 1.0 and lev.max() <= pl.PIGCAP_CUE_LEVEL
    assert len(full) / pl.FS_TRACK < 300


def test_pigcap_read_leaves_parts_and_a_report(tmp_path, capsys):
    log = tmp_path / "k6mod.log"
    log.write_text("K6 MOD say chirp start sel=1 30=bff1\nK6 MOD say chirp ready\nK6 MOD say chirp cue t=0001\n"
                   "K6 MOD say chirp s 00 g=00 n=0030 t=0006 rs=7e rm=5c over=0000 at=0003\n"
                   "K6 MOD say c 00 0000 " + "00" * 24 + "\nK6 MOD say chirp done n=01\n")
    pl.pigcap_read(str(log), str(tmp_path / "pigcap1"), "fast", None, wait_s=1.0)
    assert (tmp_path / "pigcap1-00.txt").read_text().startswith("K6 MOD say chirp start")
    rep = json.load(open(tmp_path / "pigcap1.json"))
    assert rep["rows"][0]["slot"] == 0 and rep["rows"][0]["step"] == 0 and rep["rows"][0]["rm_dbm"] == -92
    assert "pigcap (fast)" in capsys.readouterr().out


def test_pigcap_stays_inside_the_standing_2m_channel_rules():
    with pytest.raises(SystemExit):                        # above the standing channel's -3 dB
        pl.main(["pigcap", "--hz", "145750000", "--gain", "-2", "--rf-off"])
    with pytest.raises(SystemExit):                        # 2 m off the standing channel
        pl.main(["pigcap", "--hz", "146520000", "--gain", "-70", "--rf-off"])
    assert pl.check_tx(145_750_000, 0, -70.0, pl.SWEEP_IF) == 145_500_000


def test_send_ssb_puts_one_sideband_on_the_air():
    # send --ssb: a two-tone voice band sent polar (frequency + level) comes out on one side only
    fs = 8000
    t = np.arange(3 * fs) / fs
    x = 0.5 * np.sin(2 * np.pi * 700 * t) + 0.5 * np.sin(2 * np.pi * 1900 * t)
    for side, sign in (("usb", 1), ("lsb", -1)):
        f, level = pl.ssb_track(x, fs, side)
        assert len(f) == len(level) == 3 * pl.FS_TRACK
        assert 0.99 < level.max() <= 1.0
        rate = 96_000
        iq = np.frombuffer(b"".join(pl.iq_chunks(f, rate=rate, chunk=1 << 14, level=level)), np.int16)
        z = (iq[0::2] + 1j * iq[1::2])[rate // 2:-rate // 2]
        s = np.abs(np.fft.fft(z * np.hanning(len(z)))) ** 2
        hz = np.fft.fftfreq(len(z), 1 / rate)

        def p(c):
            return s[np.abs(hz - c) < 20].max()
        want = min(p(sign * 700), p(sign * 1900))
        assert abs(10 * np.log10(p(sign * 700) / p(sign * 1900))) < 1.0
        for c in (-sign * 700, -sign * 1900, 0):    # the other sideband and the carrier
            assert 10 * np.log10(p(c) / want) < -40, (side, c)
