"""chirp1 (docs/k6-chirp.md): the chirp packets and their offline receiver (modem/chirp.py), and the
K6 module that records them, chirpcap, on an emulated Cortex-M0 with PA11's converter modelled
(tests/test_k6_micprobe.py's af_world). Generated signals only.
SPDX-License-Identifier: MIT"""
import json
import math
import os
import re
import sys

import pytest

np = pytest.importorskip("numpy")
pytest.importorskip("scipy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_i2s import rssi_reg  # noqa: E402
import test_k6_micprobe as tm  # noqa: E402

from modem import chirp, k6mod  # noqa: E402

CHIRPCAP = os.path.join(ROOT, "c", "k6", "mod", "chirpcap.c")
CHIRPCAP_LIN = os.path.join(ROOT, "c", "k6", "mod", "chirpcap_lin.c")


# ---- the packets and the receiver ----

def test_a_symbol_is_a_cyclic_shift_and_the_packet_has_its_parts():
    fs = 9600
    f0 = chirp.sweep("up", 0, fs)
    f5 = chirp.sweep("up", 5, fs)
    assert len(f0) == round(chirp.T * fs) and f0.min() >= chirp.F0 and f0.max() < chirp.F0 + chirp.BW
    k = int(round(5 / chirp.N * len(f0)))
    assert np.allclose(f5[: len(f0) - k], f0[k:], atol=chirp.BW / len(f0) * 1.01)
    syms = chirp.symbols(7)
    assert len(syms) == chirp.PRE_UP + 2 + chirp.DOWN + chirp.DATA
    assert syms[chirp.PRE_UP:chirp.PRE_UP + 2] == [("up", s) for s in chirp.SYNC]
    assert chirp.data_symbols(7) == chirp.data_symbols(7) != chirp.data_symbols(8)
    assert all(0 <= s < chirp.N for s in chirp.data_symbols(3))


def test_the_tracks_stay_inside_the_channel_and_the_rf_chirp_sweeps_the_carrier():
    fm = chirp.packet("fm", 1)
    assert abs(np.max(np.abs(fm)) - chirp.FM_DEV) < 1
    fmo = chirp.packet("fmo", 1)
    assert abs(np.mean(fmo) - chirp.LIN_OFF) < 60
    rf = chirp.packet("rf", 1)
    assert rf.min() >= chirp.F0 - 1 and rf.max() <= chirp.F0 + chirp.BW + 1


def test_the_plan_and_the_track_agree_with_the_grid():
    pl = chirp.plan()
    assert len(pl) == 48 and {st for _, st, _ in pl} == set(chirp.STEPS) | {None}
    pl2 = chirp.plan(lin=True)
    assert len(pl2) == 48 and {k for _, _, k in pl2} == {"fmo", "rf"}
    track, level, segs = chirp.slots_track(rounds=1, fs=8000)
    assert len(track) == len(level) == 12 * int(chirp.SLOT_S * 8000)
    silent = [s for s in segs if s[2] is None][0]
    a = int(silent[0] * 8000)
    assert not level[a:a + 8000].any()
    first = segs[0]
    a = int(first[0] * 8000)
    assert level[a + 100] == pytest.approx(1.0) and level[a - 10] == 0
    s3 = segs[3]
    assert level[int(s3[0] * 8000) + 100] == pytest.approx(10 ** (s3[2] / 20))


def fm_receive(seed, cn0, fs_out=7900.0, kind="fm", lin=False, cfo=0.0, at=0.45, seconds=2.0, rng=None):
    """a capture as the K6 would make it: the packet at `at` s, white noise at C/N0 (dB-Hz) in a
    12.5 kHz channel, then an ideal FM discriminator (or, lin, a real mix at the K6's frequency),
    the audio's 300-3000 Hz, resampled to fs_out"""
    from scipy.signal import firwin, lfilter, resample_poly
    rng = rng or np.random.default_rng(seed)
    fs = 48000
    tr = chirp.packet(kind, seed, fs)
    n = int(seconds * fs)
    a0 = int(at * fs)
    f = np.zeros(n)
    on = np.zeros(n)
    f[a0:a0 + len(tr)] = tr
    on[a0:a0 + len(tr)] = 1
    x = on * np.exp(1j * 2 * np.pi * np.cumsum(f + cfo) / fs)
    n0 = 10 ** (-cn0 / 10)
    x = x + np.sqrt(n0 * fs / 2) * (rng.standard_normal(n) + 1j * rng.standard_normal(n))
    x = lfilter(firwin(255, 6250, fs=fs), 1, x)
    if lin:
        y = np.real(x * np.exp(1j * rng.uniform(0, 2 * np.pi)))
    else:
        y = np.concatenate([[0.0], np.angle(x[1:] * np.conj(x[:-1])) * fs / (2 * np.pi)])
    y = lfilter(firwin(511, [300, 3000], pass_zero=False, fs=fs), 1, y)
    return resample_poly(y, int(fs_out), fs) if fs_out == int(fs_out) else resample_poly(y, 79, 480)


@pytest.mark.parametrize("kind,lin,cn0", [("fm", False, 50), ("fmo", True, 55), ("rf", True, 45)])
def test_the_receiver_reads_a_strong_packet_of_every_kind(kind, lin, cn0):
    for seed in (2, 9):
        y = fm_receive(seed, cn0, kind=kind, lin=lin, cfo=6.0 if lin else 0.0)
        d = chirp.decode(y, 7900.0, kind)
        assert d["sync_ok"] and chirp.errors(d["got"], seed) == 0, (kind, seed, d)
        assert abs(d["start"] / 7900.0 - 0.45) < 0.03
        if kind == "fmo":
            gap = (d["offsets"][0] - d["offsets"][1]) % chirp.N
            assert len(d["offsets"]) == 2 and abs(min(gap, chirp.N - gap) - 16) <= 2


def test_the_receiver_fails_on_noise_alone():
    rng = np.random.default_rng(4)
    bad = 0
    for seed in range(4):
        d = chirp.decode(rng.standard_normal(15800), 7900.0)
        bad += chirp.errors(d["got"], seed)
    assert bad > 30


def test_the_lines_round_trip_through_the_reader():
    """the module's line format, built here from samples, comes back as the same samples"""
    x = (2000 * np.sin(2 * np.pi * 1000 * np.arange(960) / 7900)).astype(int)
    code = ima_encode(list(x))
    lines = ["chirp start sel=1 30=bff1 43=3028 47=6040 48=82df", "chirp ready", "chirp cue t=1234",
             "chirp s 00 g=02 n=03c0 t=04b0 rs=7e rm=5c over=0000 at=0003"]
    for i in range(0, len(code), 24):
        lines.append(f"c 00 {i:04x} " + code[i:i + 24].hex())
    lines += ["chirp done n=01"]
    head, caps = chirp.captures(chirp.say_lines("\n".join("12:00:00 K6 MOD say " + s for s in lines)))
    assert head["sel"] == "1" and len(caps) == 1
    c = caps[0]
    assert c["slot"] == 0 and c["n"] == 960 and c["rs"] == -0x7e and c["rm"] == -0x5c and c["short"] == 0
    assert c["fs"] == pytest.approx(960 / 0.12)
    assert np.corrcoef(c["x"][50:], x[50:] / 4)[0, 1] > 0.95
    lost = [ln for ln in lines if not ln.startswith("c 00 0018 ")]
    _, caps2 = chirp.captures(lost)
    assert caps2[0]["short"] == 1 and len(caps2[0]["x"]) == 960


def test_split_parts_read_back_as_the_whole_log(tmp_path):
    """a run's log is too big to come back from the bench inbox in one file: split keeps only
    chirpcap's lines, a slot's lines together, and the parts (in any order) read as the log"""
    code = ima_encode([0] * 96)
    lines = ["chirp start sel=4 30=bff1 43=3028 47=6040 48=82df", "K6 RATE x", "chirp ready", "chirp cue t=1234"]
    for k in range(5):
        lines.append(f"chirp s {k:02x} g=02 n=0060 t=000c rs=7e rm=5c over=0000 at=0003")
        lines += [f"c {k:02x} {i:04x} " + code[i:i + 24].hex() for i in range(0, len(code), 24)]
    lines.append("chirp done n=05")
    parts = chirp.split(chirp.say_lines("\n".join("K6 MOD say " + s for s in lines)), per=2)
    assert len(parts) == 3 and "K6 RATE" not in "".join(parts)
    assert parts[0].startswith("chirp start sel=4") and "chirp done" in parts[2]
    assert all(f"chirp s {k:02x}" in parts[k // 2] for k in range(5))
    head, caps = chirp.captures(chirp.say_lines(parts[2] + parts[0] + parts[1]))
    assert head["sel"] == "4" and sorted(c["slot"] for c in caps) == list(range(5))
    for i, t in enumerate(parts):
        (tmp_path / f"r-{i:02d}.txt").write_text(t)
    assert chirp.main(["report"] + [str(tmp_path / f"r-{i:02d}.txt") for i in (1, 0, 2)]
                      + ["--json", str(tmp_path / "r.json")]) == 0
    assert len(json.load(open(tmp_path / "r.json"))["slots"]) == 5


def ima_encode(xs):
    """the module's coder, in Python (the reader's test)"""
    pred, index, out = 0, 0, []
    for x in xs:
        step = chirp.IMA_STEPS[index]
        d, q, c = x - pred, step >> 3, 0
        if d < 0:
            c, d = 8, -d
        if d >= step:
            c, d, q = c | 4, d - step, q + step
        if d >= step >> 1:
            c, d, q = c | 2, d - (step >> 1), q + (step >> 1)
        if d >= step >> 2:
            c, q = c | 1, q + (step >> 2)
        pred = max(-32768, min(32767, pred - q if c & 8 else pred + q))
        index = max(0, min(88, index + (2 * (c & 3) + 2 if c & 4 else -1)))
        out.append(c)
    return bytes(out[i] | out[i + 1] << 4 for i in range(0, len(out) - 1, 2))


def test_the_report_counts_errors_per_step(monkeypatch):
    monkeypatch.setattr(chirp, "STEPS", (0, -20))
    rng = np.random.default_rng(1)
    caps = []
    for k, st, kind in chirp.plan(rounds=2):
        cn0 = {0: 60, -20: 30, None: None}[st]
        y = fm_receive(k, cn0, rng=rng) if cn0 else rng.standard_normal(15800) * 300
        caps.append({"slot": k, "x": y, "fs": 7900.0, "rm": -90, "rs": -120, "over": 0, "short": 0})
    rep = chirp.report(caps, rounds=2)
    rows = {r["step"]: r for r in rep["rows"]}
    assert rows[0]["ser_blind"] == 0 and rows[0]["ser_genie"] == 0 and rows[0]["sync_blind"] == 2
    assert rows[-20]["ser_genie"] > 0.5 and rows[None]["ser_genie"] > 0.5
    assert abs(rep["t_pkt"] - 0.45) < 0.02
    assert "fm | 0 | 2 | 0% | 0% | 2/2" in chirp.table(rep)


# ---- the module ----

DEFS = [("SLOTS", "3u"), ("SLOT_MS", "1500u"), ("LEAD_MS", "400u"), ("CAP_BYTES", "240u"), ("PRE", "600u"),
        ("QUIET_WAIT_MS", "5000u"), ("CUE_WAIT_MS", "20000u"), ("CUE_HOLD_MS", "500u")]
# the upload's tail, then (after a quiet second and the floor's second) the cue
TAIL_US, CUE_US = (0, 600_000), (3_000_000, 4_200_000)
WORLD = {"floor": lambda us: -125, "cue": -95}


def rssi_at(us):
    if TAIL_US[0] <= us < TAIL_US[1]:
        return rssi_reg(-60)
    if CUE_US[0] <= us < CUE_US[1]:
        return rssi_reg(WORLD["cue"])
    return rssi_reg(WORLD["floor"](us))


def cap_run(src=CHIRPCAP, defs=DEFS, spare=4096, cue=True, keys=(), cue_us=None, tune=None):
    global CUE_US
    old = CUE_US
    if not cue:
        CUE_US = (10**12, 10**12)
    elif cue_us:
        CUE_US = cue_us
    try:
        if src == CHIRPCAP_LIN:
            w, regs, mmio, gpiob, tune, gp0 = tm.mic_world(af_sel=4)
            regs[0x67] = rssi_at
            ret, said, regs, writes = run_k6(regs, src=src, code=tm.build(src, defs), mmio=mmio, gpiob=gpiob,
                                             tune=tune, model=gp0, level=4, spare=spare, keys=keys,
                                             count=4_000_000_000)
            return w, ret, said, regs, writes
        w, mmio = tm.af_world(carrier_after=0, tone_mv=60.0)
        amp, gpiob = tm.af_amp()
        regs = {**tm.AF_REGS, 0x30: 0xBFF1, 0x43: 0x3028, 0x36: 0x0000, 0x67: rssi_at}
        ret, said, regs, writes = run_k6(regs, src=src, code=tm.build(src, defs), mmio=mmio, gpiob=gpiob, level=4,
                                         spare=spare, keys=keys, tune=tune, count=4_000_000_000)
        w["amp"] = amp
        return w, ret, said, regs, writes
    finally:
        CUE_US = old


def test_the_grid_in_the_module_is_the_grid_in_the_plan():
    src = open(CHIRPCAP).read()

    def val(name):
        return int(re.search(rf"#define {name} (\d+)u", src).group(1))
    assert val("SLOTS") == len(chirp.plan()) == len(chirp.plan(lin=True))
    assert val("SLOT_MS") == chirp.SLOT_S * 1000 and val("LEAD_MS") == chirp.LEAD_S * 1000
    assert val("CAP_BYTES") * 2 / 7900 > chirp.PKT_AT + len(chirp.symbols(0)) * chirp.T + 0.25
    assert k6mod.source_level(CHIRPCAP) == k6mod.source_level(CHIRPCAP_LIN) == 4


@need_clang
def test_chirpcap_fits_with_its_capture():
    for src in (CHIRPCAP, CHIRPCAP_LIN):
        code = k6mod.build(src)[0]
        assert len(code) + 24 + 68 + 8016 <= 11_776, len(code)


@need_clang
def test_chirpcap_waits_for_the_cue_records_every_slot_and_puts_everything_back():
    w, ret, said, regs, writes = cap_run()
    assert ret == 3, said[-3:]
    assert said[0] == "chirp start sel=1 30=bff1 43=3028 47=6040 48=b3a8"
    assert said[1] == "chirp ready" and said[2].startswith("chirp cue t=") and said[-1] == "chirp done n=03"
    assert all(len(s) <= 60 for s in said)
    slots = [s for s in said if s.startswith("chirp s ")]
    assert [s[8:10] for s in slots] == ["00", "01", "02"]
    assert len([s for s in said if s.startswith("c 01 ")]) == 240 // 24
    assert (0x47, 0x6140) in writes and (0x47, 0x6040) in writes and regs[0x47] == 0x6040 and regs[0x48] == 0xB3A8
    assert w["moder"] == 0x28000000 and w["odr"] == 0 and w["ospeed"] == 0 and w["amp"] == [False]
    # the slots keep the grid from the cue's end: each starts SLOT_MS after the last (the module's
    # own clock), not after the last one's dump
    head, caps = chirp.captures(said)
    assert len(caps) == 3 and all(c["over"] == 0 and c["short"] == 0 for c in caps)
    assert all(c["rm"] == -125 for c in caps)
    # the 1 kHz tone on the AF pin comes back from the lines
    x = caps[0]["x"][40:]
    fs = tm.AF_FS[1] * 90 / 200
    spec = np.abs(np.fft.rfft(x * np.hanning(len(x))))
    f = np.fft.rfftfreq(len(x), 1 / fs)
    assert abs(f[int(np.argmax(spec[3:])) + 3] - 1000) < 40


@need_clang
def test_chirpcap_takes_its_cue_over_its_own_floor(monkeypatch):
    """chirp1fm (11-30): the K6's RSSI with nothing on air read -101 to -111 dBm, over the fixed
    -112 threshold, and the module started its grid on noise. The cue is now 8 dB over the
    floor's highest reading, rising after the wait starts"""
    monkeypatch.setitem(WORLD, "floor", lambda us: -101 if (us // 50_000) % 2 else -111)
    monkeypatch.setitem(WORLD, "cue", -85)
    w, ret, said, regs, writes = cap_run()
    assert ret == 3, said[-3:]
    m = re.fullmatch(r"chirp cue t=([0-9a-f]{4}) fl=([0-9a-f]{2}) th=([0-9a-f]{2})", said[2])
    assert m, said[2]
    assert int(m.group(2), 16) == 101 and int(m.group(3), 16) == 93
    assert abs(int(m.group(1), 16) - 4200) < 30
    # a carrier already up when the wait starts is not the cue: it must fall and rise again
    w, ret, said, regs, writes = cap_run(cue_us=(2_000_000, 4_200_000))
    assert ret == -4 and "chirp no cue" in said


@need_clang
def test_chirpcap_on_another_channel_tunes_there_first():
    """pigcap (docs/pigfsk.md): -D CAP_HZ=145750000 records a repeater's 2 m output; the module
    tunes there (wide) before it waits for the upload's tail, and records as on the pager's channel"""
    tunes = []
    w, ret, said, regs, writes = cap_run(defs=DEFS + [("CAP_HZ", "145750000u")],
                                         tune=lambda hz, wide, us: tunes.append((hz, wide)))
    assert ret == 3, said[-3:]
    assert tunes and tunes[0] == (145_750_000, 1)
    assert said[1] == "chirp ready" and said[-1] == "chirp done n=03"
    tunes.clear()
    w, ret, said, regs, writes = cap_run(tune=lambda hz, wide, us: tunes.append((hz, wide)))
    assert ret == 3 and not tunes


@need_clang
def test_chirpcap_gives_up_without_a_cue_and_on_a_key():
    w, ret, said, regs, writes = cap_run(cue=False)
    assert ret == -4 and said[-2:] == ["chirp no cue", "chirp done n=00"] and regs[0x47] == 0x6040
    # every 10 s of the wait: the floor, the threshold and the highest reading (-dBm, hex)
    waits = [s for s in said if s.startswith("chirp w ")]
    assert len(waits) == 1 and re.fullmatch(r"chirp w fl=7d th=70 hi=7d", waits[0]), waits
    w, ret, said, regs, writes = cap_run(keys=((2_500_000, 2_600_000),))
    assert ret == -6 and said[-1] == "chirp done n=00"
    w, ret, said, regs, writes = cap_run(spare=1024)
    assert ret == -8 and said == []


@need_clang
def test_chirpcap_lin_records_the_baseband_with_the_mic_bits_and_takes_them_off():
    w, ret, said, regs, writes = cap_run(src=CHIRPCAP_LIN)
    assert ret == 3, said[-3:]
    assert said[0].startswith("chirp start sel=4 ")
    assert [v for r, v, _, _ in w["bus"]] == [0xBFF7, 0xBFF1]
    assert (0x47, 0x6440) in writes and regs[0x47] == 0x6040
    assert regs[0x30] == 0xBFF1
