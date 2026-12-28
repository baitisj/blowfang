"""tools/pluto_sotto/: SOTTO TRX heard and decoded by a program for the Pluto's ARM. No Pluto here: the
same C, built for this machine, gets the converter's samples made from what the module itself sent on
the emulated Cortex-M0 (tests/pluto_sotto_air.py), and its records go through the tool's own reader. The
voice needs the sotto submodule; without it only the reader and the bench rules are tested."""
import io
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import wave

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tests"))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import pluto_bench as pl  # noqa: E402
import pluto_sotto_air as air  # noqa: E402
from pluto_sotto import pluto_sotto as ps  # noqa: E402

HERE = os.path.join(ROOT, "tools", "pluto_sotto")
SOTTO = os.path.join(ROOT, "sotto", "c")
HZ, OFF, RATE = 440_850_000, 50_000, 640_000      # (the lowest rate it takes: a quarter of the Pluto's work)
need_sotto = pytest.mark.skipif(not os.path.exists(os.path.join(SOTTO, "fixed", "sotto_fx_lr.c")) or not shutil.which("cc"),
                                reason="needs the sotto submodule and a C compiler")


@pytest.fixture(scope="session")
def built(tmp_path_factory):
    out = tmp_path_factory.mktemp("pluto_sotto")
    subprocess.run([os.path.join(HERE, "build.sh"), "host"], check=True, env=dict(os.environ, OUT=str(out)))
    return str(out / "pluto_sotto")


def hear(exe, track, rate=RATE, off=OFF, **k):
    """-> {tag: [bodies]} for a track heard by the listener"""
    r = subprocess.run([exe, str(HZ - off), str(rate), str(HZ)], input=b"".join(air.iq(track, rate, off, **k)),
                       capture_output=True, check=True)
    out = {t: [] for t in "LPOSWE"}
    for t, b in ps.records(io.BytesIO(r.stdout)):
        out[t].append(b)
    assert len(out["E"]) == 1 and len(out["O"]) == len(out["S"]) == len(out["W"]) == out["E"][0]["talks"]
    return out


def pcm(wav):
    with wave.open(io.BytesIO(wav)) as w:
        assert (w.getframerate(), w.getnchannels(), w.getsampwidth()) == (8000, 1, 2)
        return np.frombuffer(w.readframes(w.getnframes()), np.int16)


def around(x, before=1.0, after=3.0):
    return np.concatenate([air.quiet(before), x, air.quiet(after)])


@need_sotto
def test_the_modules_own_over(built):
    """one press of PTT, as the module sent it: every packet, both copies, the superframes to the bit,
    the call sign, and what the Pluto measured of the radio"""
    x, sf = air.module_over()
    r = hear(built, around(x), cnr_db=25, err_hz=700)
    assert len(r["O"]) == 1
    t = r["O"][0]
    assert r["S"][0] == sf and t["heard"] == t["superframes"] == len(sf) // 6 == 188
    assert (t["call"], t["packets_good"], t["packets_bad"], t["copies"]) == ("AG7EW", 64, 0, 32)
    assert abs(t["carrier_hz"] - 700) < 30 and abs(t["deviation_hz"] - 3000) < 100
    assert abs(t["level_dbfs"] + 20) < 0.5 and abs(t["over_floor_db"] - 25) < 3
    y = pcm(r["W"][0])
    assert len(y) == 188 * 320 and np.sqrt(np.mean(y.astype(float) ** 2)) > 500


@need_sotto
def test_the_voice_is_sottos_own_decoder(built, tmp_path):
    """the WAV holds the samples sotto's fixed-point decoder gives for those superframes, lost ones too"""
    exe = str(tmp_path / "dec")
    subprocess.run(["cc", "-O2", "-std=gnu99", "-w", "-DSOTTO_V36", "-DSOTTO_PITCH_THIRD", "-o", exe,
                    os.path.join(SOTTO, "sotto_dec.c"), "-I" + SOTTO]
                   + [os.path.join(SOTTO, "fixed", f + ".c") for f in ("sotto_fx_lr", "sotto_fx_dec", "sotto_fx_vlr", "fx_math", "fx_tables")]
                   + [os.path.join(SOTTO, "sotto_vlr_tables.c"), "-lm"], check=True)
    x, sf = air.module_over(drop=(4, 5, 20, 21))        # packets 3 and 11, both copies of each
    r = hear(built, around(x), cnr_db=25)
    t = r["O"][0]
    assert (t["superframes"], t["heard"], t["packets_good"]) == (188, 176, 60)
    good = bytes(0 if k // 6 in (2, 10) else 1 for k in range(188))
    got = r["S"][0]
    assert all(got[6 * k:6 * k + 6] == (sf[6 * k:6 * k + 6] if g else bytes(6)) for k, g in enumerate(good))
    (tmp_path / "a.bit").write_bytes(got)
    (tmp_path / "a.good").write_bytes(good)
    subprocess.run([exe, "-1200", "a.bit", "a.raw", "a.good"], cwd=tmp_path, check=True)
    assert (tmp_path / "a.raw").read_bytes() == pcm(r["W"][0]).tobytes()


@need_sotto
@pytest.mark.parametrize("k", [dict(swap=True), dict(invert=True), dict(swap=True, invert=True, drop=tuple(range(0, 64, 2)))])
def test_the_other_chip_and_one_copy(built, k):
    """bytes swapped or bits inverted (the BK4829's order, minilink.h), and one copy of each packet lost"""
    x, sf = air.module_over(**k)
    r = hear(built, around(x), cnr_db=20, err_hz=-1500)
    assert r["S"] == [sf] and r["O"][0]["packets_good"] == (32 if "drop" in k else 64)
    assert r["O"][0]["packets_bad"] == 0 and abs(r["O"][0]["carrier_hz"] + 1500) < 40


@need_sotto
def test_the_minis_wide_packets_and_two_talks(built):
    """ML_WIDE, 9 superframes a packet and no call sign; two talks close together stay two"""
    _x, sf = air.module_over()
    a, b = sf[:6 * 40], sf[6 * 60:6 * 90]
    r = hear(built, around(np.concatenate([air.talk(a, wide=True, copies=1), air.quiet(0.4), air.talk(b, wide=True)])), cnr_db=20)
    assert r["S"] == [a, b]
    assert [t["call"] for t in r["O"]] == ["", ""] and [t["copies"] for t in r["O"]] == [0, 4]


@need_sotto
def test_a_hole_in_a_talk_does_not_split_it(built):
    """5 packets in a row lost, both copies, with the carrier up (5 s): one talk with a hole. The K6
    itself would end the talk there (ST_RX_END_LONG_MS)"""
    x, _sf = air.module_over(drop=tuple(range(10, 20)))
    r = hear(built, around(x), cnr_db=20)
    assert [(t["superframes"], t["heard"]) for t in r["O"]] == [(188, 158)]


@need_sotto
def test_noise_level(built):
    """at 12 dB over the noise in 12 kHz every packet is read, at 8 dB more than half, and noise alone
    or a bare carrier with Morse is no talk and no bad packet"""
    x, sf = air.module_over()
    r = hear(built, around(x), cnr_db=12, err_hz=300)
    assert r["O"][0]["packets_good"] == 64 and r["S"] == [sf]
    r = hear(built, around(x), cnr_db=8, err_hz=300)
    assert sum(t["packets_good"] for t in r["O"]) >= 32 and r["E"][0]["packets_bad"] > 0
    m, _ = air.module_over(drop=tuple(range(64)))
    r = hear(built, around(m), cnr_db=20)
    assert not r["O"] and not r["P"]


@need_sotto
def test_the_plutos_rate_and_a_strong_signal(built):
    """2.4 MS/s, as the tool runs it; a signal over the converter's range still reads, and is said"""
    x, sf = air.module_over()
    x = x[:int(4.4 * air.FS)]                           # 5 packets sent: 3 different ones
    r = hear(built, around(x, 0.5), rate=pl.RATE, off=pl.SOTTO_IF, cnr_db=40, level=1.3)
    assert r["S"] == [sf[:6 * 18]] and r["E"][0]["clipped"] > 1000 and max(v["peak"] for v in r["L"]) >= 0.999


@need_sotto
def test_a_real_k6(built):
    """the one recording here of a real K6's modem at 2400 baud (tests/data/k6/air, 2026-11-04, by way of
    the IC-7100): two packets, not the link's, so their check fails, but every bit is as the bench's own
    demodulator reads it"""
    import soundfile as sf

    from modem import fsk
    x, fs = sf.read(os.path.join(ROOT, "tests", "data", "k6", "air", "k6cal-2400-20261104T0928.flac"))
    assert fs == air.FS
    want = fsk.Demodulator("D", 2400, fs, payload=64).demodulate(x)
    assert len(want) == 2
    x = x * 3000 / want[0][3]                           # the audio as a frequency shift: about 3 kHz
    r = hear(built, around(x), cnr_db=30)
    assert [p["good"] for p in r["P"]] == [0, 0] and not r["O"]
    for p, (at, raw, _inv, _amp) in zip(r["P"], want):
        assert abs(p["t"] - 1.0 - at / fs) < 0.01
        assert bytes.fromhex(p["air"]) in (raw, bytes(b ^ 0xFF for b in raw))


@need_sotto
def test_it_gives_up_every_way_to_a_transmitter(built):
    """root on the Pluto could key its transmitter: once it runs, the listener is nobody, can't get back,
    and can open nothing (3 open files at most, and it was started with 3)"""
    src = open(os.path.join(HERE, "pluto_sotto.c")).read()
    code = re.sub(r"/\*.*?\*/", "", src, flags=re.S)
    assert not re.search(r"\b(f?open|openat|socket|system|popen|exec\w+|fork|dlopen|ioctl)\s*\(|/dev|/sys|iio", code)
    assert code.index("lock_down();") < code.index("pthread_create(")
    p = subprocess.Popen([built, str(HZ - OFF), str(RATE), str(HZ)], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    try:
        p.stdin.write(bytes(6 * RATE))                   # 1.5 s
        p.stdin.flush()
        assert p.stdout.read(1) == b"L"                 # it is past its start
        st = open(f"/proc/{p.pid}/status").read()
        assert re.search(r"NoNewPrivs:\s*1", st) and not re.search(r"Uid:.*\b0\b", st)
        assert re.search(r"CapEff:\s*0+\n", st) and re.search(r"CapPrm:\s*0+\n", st)
        assert re.search(r"Max open files\s+3\s+3\s", open(f"/proc/{p.pid}/limits").read())
    finally:
        p.kill()
        p.wait()


def rec(tag, body):
    b = body if isinstance(body, bytes) else json.dumps(body).encode()
    return tag.encode() + struct.pack("<I", len(b)) + b


def test_records_to_files(tmp_path):
    talk = {"t": 2.5, "t_end": 9.0, "call": "AG7EW", "superframes": 100, "heard": 94, "voice_s": 4.0, "packets_good": 30,
            "packets_bad": 2, "copies": 14, "level_dbfs": -52.1, "over_floor_db": 31.0, "carrier_hz": 210, "deviation_hz": 2900}
    s = (rec("L", {"t": 1.0, "level_dbfs": -80, "floor_dbfs": -81, "peak": 1.0, "clipped": 7}) + rec("P", {"t": 2.5, "good": 1})
         + rec("O", talk) + rec("S", b"abcdef") + rec("W", b"RIFFxxxx") + rec("E", {"talks": 1}))
    said, heard = [], []
    assert ps.keep(io.BytesIO(s), str(tmp_path), HZ, 1_000_000_000.0, said.append, heard.append) == {"talks": 1}
    base = tmp_path / "440.8500_20010909T0146425Z"
    assert (tmp_path / (base.name + ".wav")).read_bytes() == b"RIFFxxxx" and heard == [str(base) + ".wav"]
    assert (tmp_path / (base.name + ".sotto")).read_bytes() == b"abcdef"
    assert json.loads((tmp_path / "talks.jsonl").read_text())["utc"] == "2001-09-09T01:46:42.5Z"
    assert "lower --gain" in said[0]
    assert "AG7EW: 4.0 s of voice, 0.2 s of it lost; packets 30 good, 2 bad" in said[1] and "+210 Hz" in said[1]
    assert ps.keep(io.BytesIO(s[:-3]), str(tmp_path / "cut"), HZ, 0.0, said.append) is None      # cut short: no end


def test_only_a_listed_build_goes_onto_the_pluto(tmp_path, monkeypatch):
    """sotto: the same list and the same check as chan, before anything touches the Pluto"""
    b = tmp_path / "pluto_sotto.armhf"
    b.write_bytes(b"\x7fELF not reviewed")
    monkeypatch.setattr(pl, "ssh_run", lambda *a, **k: pytest.fail("it reached the Pluto"))
    monkeypatch.setattr(pl, "setup", lambda *a, **k: pytest.fail("it reached the Pluto"))
    with pytest.raises(SystemExit, match="not in"):
        pl.main(["sotto", str(b), str(tmp_path / "out")])


@need_sotto
def test_the_command(built, tmp_path, monkeypatch, capsys):
    """pluto_bench.py sotto from end to end, with this machine as the Pluto and a file as its receiver:
    the transmitter's LO is never asked for, the talk is on disk, and nothing is left behind"""
    import hashlib
    x, sf = air.module_over()
    x = np.concatenate([air.quiet(0.5), x[int(1.6 * air.FS):int(3.8 * air.FS)], air.quiet(2)])   # 4 packets: 2 different
    (tmp_path / "iq").write_bytes(b"".join(air.iq(x, pl.RATE, pl.SOTTO_IF, cnr_db=30)))
    fake = tmp_path / "bin" / "iio_readdev"
    fake.parent.mkdir()
    fake.write_text(f"#!/bin/sh\necho \"$@\" > {tmp_path}/asked\ncat {tmp_path}/iq\n")
    fake.chmod(0o755)
    (tmp_path / "allowed").write_text(hashlib.sha256(open(built, "rb").read()).hexdigest() + "  this one\n")
    ran, sets = [], []

    def ssh_cmd(uri, remote):
        ran.append(remote)
        ask = tmp_path / "ask"
        ask.write_text("")
        return ["sh", "-c", remote], dict(os.environ, PATH=f"{fake.parent}:{os.environ['PATH']}"), str(ask)
    remote = str(tmp_path / "on_the_pluto")
    for k, v in {"ssh_cmd": ssh_cmd, "setup": lambda rate, **kw: sets.append((rate, kw)), "park_rx": lambda uri: sets.append("parked"),
                 "CHAN_ALLOWED": str(tmp_path / "allowed"), "SOTTO_REMOTE": remote, "SOTTO_CLEAN": "true"}.items():
        monkeypatch.setattr(pl, k, v)
    out = tmp_path / "out"
    pl.main(["sotto", built, str(out), "--seconds", "4"])
    assert sets == [(pl.RATE, {"rx_hz": HZ - 50_000, "rx_gain": 30, "uri": None}), "parked"]
    assert (tmp_path / "asked").read_text().split() == ["-b", str(pl.CHUNK), "cf-ad9361-lpc", "voltage0", "voltage1"]
    assert not os.path.exists(remote) and ran[-1].endswith(f"rm -f {remote}")
    assert [p.read_bytes() for p in out.glob("*.sotto")] == [sf[:72]] and len(list(out.glob("*.wav"))) == 1
    said = capsys.readouterr().out
    assert "AG7EW: 0.5 s of voice, all of it heard; packets 4 good, 0 bad" in said and "1 talks in 4 s" in said
    assert json.loads((out / "sotto.json").read_text())["gain"] == 30
