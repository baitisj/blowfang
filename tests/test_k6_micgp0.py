"""micgp0 (c/k6/mod/micgp0.c) on an emulated Cortex-M0: the K6's mic read as the FD6818's raw
converter stream on GP0, integrated by a comparator-gated TIM3 (c/k6/mod/gp0gate.h), then by the
beep-pin route for as long again, and its reader (tools/k6_micprobe.py).

The world is tests/test_k6_micprobe.py's mic_world (the bench, the sound on 445.850 MHz, PA11's
capacitors with the mic's tone on the AF pin at select 4) with the KD32F328's comparator, TIM3,
TIM15 and RCC added. The converter's stream is a first-order sigma-delta of 6.5 Mbit/s: its ones
up to any time are floor(S), S the integral of its density, 0.5 plus the mic's tone while the
mic bit is set and the room sounds, plus a little white noise. TIM3 counts 96 MHz clocks while a
bit is high, but only once the comparator watches PB1 (analog, COMP1 input 4, output to TIM3,
the DAC on) and TIM3 is gated by it; the chip drives the stream only with REG_34 = 12, REG_33
bit 8 clear and the mic bit set.
SPDX-License-Identifier: MIT"""
import math
import os
import random
import sys

import pytest

np = pytest.importorskip("numpy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_micprobe import REC_FS, build, mic_world  # noqa: E402

sys.path.insert(0, os.path.join(ROOT, "tools"))
import k6_micprobe as mp  # noqa: E402

MICGP0 = os.path.join(ROOT, "c", "k6", "mod", "micgp0.c")
CLK = 96e6
FB = 6.5e6                                         # the converter's bit rate
TONE_HZ, TONE_A = 1000.0, 0.05                     # the mic's tone, as a share of the stream's density
CSR_ON = 1 | 4 << 1 | 3 << 9
BYTES, PRE = 1300, 200
DEFS = [("MAX_BYTES", f"{BYTES}u"), ("PRE", f"{PRE}u"), ("HOLD_MS", "200u"), ("WAIT_MS", "3000u"),
        ("KEY_WAIT_MS", "60000u"), ("SETTLE_US", "20000u")]
KEYS = ((300_000, 400_000), (30_000_000, 30_100_000))   # PULL CABLE's key, then PLUG CABLE IN's
REGS = {0x18: 0x5805, 0x50: 0x0000}


def gate_world(noise=0.0005, seed=7, tim3_busy=False, offset=0.01):
    """mic_world plus the comparator, TIM3, TIM15 and RCC: -> (w, regs, mmio, gpiob, tune, gp0)"""
    w, regs, mmio, gpiob0, tune, gp0 = mic_world(af_sel=4)
    regs.update(REGS)
    g = {"rcc": {0x18: 0x0000, 0x1C: tim3_busy and 2 or 0}, "comp": {0: 0, 4: 0, 8: 0}, "t3": {}, "t15": {},
         "moder": 0x00000000, "pupdr": 0x00000000, "S": 0.0, "ones": 0, "t": None, "c3": 0, "c15": 0,
         "rng": random.Random(seed), "resets": [], "pb": [], "live": [], "reads": 0}
    w["gate"] = g

    def cycles(st):
        return st["us"] * 96 + st.get("ns", 0) * 96 // 1000

    def stream_on(st):
        r = st["regs"]
        return (r.get(0x34, 0) & 15) == 12 and not r.get(0x33, 0) & 0x0100 and r.get(0x30, 0) & 4

    def watched():
        return (g["comp"][0] == CSR_ON and g["comp"][4] & 1 and g["moder"] >> 2 & 3 == 3
                and g["rcc"][0x18] & 1 and g["rcc"][0x1C] & 2 and g["t3"].get(0x18) == 1
                and g["t3"].get(0x08) == 0x55 and g["t3"].get(0x00, 0) & 1)

    def high_clocks(st):
        """the stream's high time in clocks up to now (it moves only while the chip drives it)"""
        t = cycles(st) / CLK
        if g["t"] is None:
            g["t"] = t
        t0, g["t"] = g["t"], t
        if t > t0 and stream_on(st):
            sounding = w["sound_at"] is not None and st["us"] >= w["sound_at"]
            ds = (0.5 + offset) * (t - t0)
            if sounding:
                k = 2 * math.pi * TONE_HZ
                ds += TONE_A * (math.cos(k * t0) - math.cos(k * t)) / k
            g["S"] += FB * ds + g["rng"].gauss(0, noise * math.sqrt(FB * (t - t0)))
            g["ones"] = max(g["ones"], math.floor(g["S"]))
            g["live"].append(sounding)
        else:
            g["S"] = float(g["ones"])
        return int(g["ones"] * CLK / FB)

    def rcc_r(uc, off, size, st):
        return g["rcc"].get(off, 0)

    def rcc_w(uc, off, size, value, st):
        if off in (0x0C, 0x10) and value:
            g["resets"].append((off, value))
            for name, bit in (("t3", 2 if off == 0x10 else 0), ("t15", 1 << 16 if off == 0x0C else 0)):
                if bit and value & bit:
                    g[name] = {}
        g["rcc"][off] = value

    def comp_r(uc, off, size, st):
        return g["comp"].get(off - 0x1C, 0)

    def comp_w(uc, off, size, value, st):
        assert off in (0x1C, 0x20, 0x24), hex(off)
        assert g["rcc"][0x18] & 1 or value == 0, "the comparator written with its clock off"
        g["comp"][off - 0x1C] = value

    def t3_r(uc, off, size, st):
        if off == 0x24:
            on = watched()
            h = high_clocks(st)
            if not on:
                g["c3"] = h - g["t3"].get("held", 0)
                return g["t3"].get("held", 0)
            return (h - g["c3"]) & 0xFFFF
        return g["t3"].get(off, 0)

    def t3_w(uc, off, size, value, st):
        assert g["rcc"][0x1C] & 2, "TIM3 written with its clock off"
        g["t3"][off] = value

    def t15_r(uc, off, size, st):
        if off == 0x24:
            st["ns"] = st.get("ns", 0) + 1500          # a module spinning on the counter sees time pass
            st["us"] += st["ns"] // 1000
            st["ns"] %= 1000
            g["reads"] += 1
            if not g["t15"].get(0x00, 0) & 1:
                return 0
            return (cycles(st) - g["c15"]) & 0xFFFF
        return g["t15"].get(off, 0)

    def t15_w(uc, off, size, value, st):
        assert g["rcc"][0x18] & (1 << 16), "TIM15 written with its clock off"
        if off == 0x00 and value & 1 and not g["t15"].get(0x00, 0) & 1:
            g["c15"] = cycles(st)
        g["t15"][off] = value

    def gpiob(off, value, st):
        if off == 0x00:
            g["moder"] = value
            g["pb"].append(("moder", value))
        elif off == 0x0C:
            g["pupdr"] = value
            g["pb"].append(("pupdr", value))
        else:
            gpiob0(off, value, st)
    mmio = mmio + [(0x40021000, 0x400, rcc_r, rcc_w), (0x40010000, 0x400, comp_r, comp_w),
                   (0x40000400, 0x400, t3_r, t3_w), (0x40014000, 0x400, t15_r, t15_w)]
    return w, regs, mmio, gpiob, tune, gp0


def ideal_sinad(n, offset=0.01):
    """the model stream's own floor: the same integrate-and-dump at exact 125 us steps, no noise.
    A first-order modulator at 812 bits a sample leaves about 34 dB at this tone (the real
    converter is better: Tyler measured 45.5 dB), so the test asks that the module lose little
    to it, not for the radio's number."""
    t = np.arange(PRE + n + 1) * 125e-6
    k = 2 * np.pi * TONE_HZ
    ones = np.floor(FB * ((0.5 + offset) * t + TONE_A * (1 - np.cos(k * t)) / k))
    s = (2 * np.diff(np.floor(ones * CLK / FB)) - 12000) / 12000
    return mp.peak_tone(s[PRE + 64:], 8000.0)[2]


def gp0_run(defs=DEFS, keys=KEYS, level=16, spare=4096, led=None, settings=None, sound_now=False, **kw):
    w, regs, mmio, gpiob, tune, gp0 = gate_world(**kw)
    if sound_now:                                   # a phone at the mic, playing from the start
        w["sound_at"] = 0
    lcd, tx = {}, {}
    ret, said, regs, writes = run_k6(regs, src=MICGP0, code=build(MICGP0, defs), mmio=mmio, gpiob=gpiob, tune=tune,
                                     model=gp0, level=level, spare=spare, lcd=lcd, tx=tx, keys=keys,
                                     led=led, settings=settings, count=4_000_000_000)
    return w, ret, said, regs, writes, lcd, tx


def takes(said):
    return mp.gp0_runs(mp.say_lines("\n".join("12:00:00 K6 MOD say " + s for s in said)))


@need_clang
def test_micgp0_records_both_routes_and_gp0_reads_the_stream_cleanly():
    w, ret, said, regs, writes, lcd, tx = gp0_run()
    g = w["gate"]
    total = (min(BYTES, 4096 - 68) // 26 * 26) // 2
    assert ret == total, said[-4:]
    assert said[0] == "micgp0 start 30=bff1 18=5805 34=0007 33=9100 rx=1a46d650" and said[-1] == "micgp0 done"
    assert all(len(s) <= 60 for s in said)
    assert "micgp0 keyed 30=c1fa now=c3fe 36=007f 18=f807 7d=1f" in said
    # the mic bit only keyed with the PA off, and everything put back
    for reg, value, us in tx["w"]:
        if reg == 0x30 and value & 4:
            on = [n for n, a, t in tx["log"] if t <= us]
            assert on[-1] == "tx_pa" and [a for n, a, t in tx["log"] if t <= us and n == "tx_pa"][-1] == 0
    assert [regs[r] for r in (0x18, 0x30, 0x33, 0x34, 0x47, 0x48, 0x50)] == \
        [0x5805, 0xBFF1, 0x9100, 0x0007, 0x6040, 0x82DF, 0x0000]
    assert (0x34, 0x000C) in [(r, v) for r, v, _ in tx["w"]] and (0x33, 0x9020) in [(r, v) for r, v, _ in tx["w"]]   # (the TX LED lit)
    assert g["comp"] == {0: 0, 4: 0, 8: 0} and g["rcc"][0x18] == 0 and g["rcc"][0x1C] == 0
    assert (0x10, 2) in g["resets"] and (0x0C, 1 << 16) in g["resets"]
    assert g["moder"] == 0x00000000 and g["pupdr"] == 0 and ("moder", 0x0000000C) in g["pb"]
    assert w["moder"] == 0x28000000 and w["odr"] == 0 and w["amp"] == [False]
    assert [n for n, *_ in tx["log"]].count("tx_on") == 3 and tx["log"][-1][0] == "tx_off"
    assert all(g["live"][len(g["live"]) // 4:]), "the stream was recorded before the sound"
    # the reader: GP0's half carries the tone at the stream's level, clean; PA11's carries it too
    (got, notes), = takes(said)
    y, info = got["g"]
    assert len(y) == total // 2 and info["f"] == 12000 and info["m"] == 1 and info["o"] == 0 and not info["short"]
    n_all = PRE + len(y)                            # the harness charges a ticks() call 4 ms
    assert abs(info["ticks"] - (n_all * 1.25 + 40) * len(y) / n_all) <= 2, info
    assert info["l"] < 400 and info["x"] == 0       # (the PA check's read: 20 us here, about 117 on the radio)
    fs = 8000.0
    f0, amp, sinad = mp.peak_tone(y[64:], fs)
    ceiling = ideal_sinad(len(y))
    assert abs(f0 - TONE_HZ) < 10 and abs(amp - 2 * TONE_A) < 0.1 * 2 * TONE_A and sinad > ceiling - 4, \
        (f0, amp, sinad, ceiling)
    rest = info["rest"] / info["f"]                 # the density's offset, as rest level
    assert abs(rest - 2 * 0.01) < 0.008 and abs(rest + float(np.mean(y)) - 2 * 0.01) < 0.002, (rest, np.mean(y))
    ya, ia = got["a"]
    assert len(ya) == total - total // 2 and ia["f"] == 40000
    fa, _, sa = mp.peak_tone(ya[64:], REC_FS)
    assert abs(fa - TONE_HZ) < 30 and sa > 10, (fa, sa)
    lines = mp.gp0_report(got)
    assert lines[0].startswith("micgp0 g (GP0 stream): n=") and "SINAD" in lines[1]
    assert lines[-1].startswith("micgp0: GP0 ") and "over PA11" in lines[-1]


@need_clang
def test_micgp0_adpcm_gp0_only_take_and_a_lost_line():
    w, ret, said, regs, writes, lcd, tx = gp0_run(defs=DEFS + [("MG_RAW", "0"), ("MG_AB", "0")])
    total = 2 * (min(BYTES, 4096 - 68) // 26 * 26)
    assert ret == total, said[-4:]
    assert not [s for s in said if s.startswith("micgp0 a ")]
    assert (0x47, 0x6440) not in [(r, v) for r, v, _ in tx["w"]]         # no AF select without the PA11 half
    (got, _), = takes(said)
    y, info = got["g"]
    assert set(got) == {"g"} and len(y) == total and info["m"] == 0
    f0, amp, sinad = mp.peak_tone(y[200:], 8000.0)
    assert abs(f0 - TONE_HZ) < 10 and sinad > 15, (f0, sinad)         # (ADPCM's own noise)
    lost = [s for s in said if not s.startswith("p 001a ")]
    (got2, _), = takes(lost)
    assert got2["g"][1]["short"] == 1 and len(got2["g"][0]) == len(y)


@need_clang
def test_micgp0_keygo_records_the_operators_sound_on_one_key():
    # MG_KEYGO: the IC-7100 taken, a phone plays the tones at the mic; one key starts the take, no
    # sound carrier is waited for, the backlight is held on and put back, the LED blinks for the key
    led, settings = [], {"light": 2, "log": []}
    w, ret, said, regs, writes, lcd, tx = gp0_run(defs=DEFS + [("MG_KEYGO", "1")], led=led, settings=settings,
                                                  sound_now=True)
    total = (min(BYTES, 4096 - 68) // 26 * 26) // 2
    assert ret == total, said[-4:]
    assert said[-1] == "micgp0 done"
    assert any(x.startswith("ARM ready name=START_TON go=") for x in said), said[:4]
    assert any(x.startswith("ARM go via=key") for x in said)
    assert 445_850_000 not in w["tunes"], w["tunes"]
    assert [n for n, *_ in tx["log"]].count("tx_on") == 3 and tx["log"][-1][0] == "tx_off"
    assert [(i, v) for _, i, v, _ in settings["log"]] == [(0, -1), (0, 0), (0, 2)] and settings["light"] == 2
    assert any(on for _, on in led) and not led[-1][1]
    assert [regs[r] for r in (0x18, 0x30, 0x33, 0x34, 0x47, 0x48, 0x50)] == \
        [0x5805, 0xBFF1, 0x9100, 0x0007, 0x6040, 0x82DF, 0x0000]
    (got, _), = takes(said)
    f0, _, sinad = mp.peak_tone(got["g"][0][64:], 8000.0)
    assert abs(f0 - TONE_HZ) < 10 and sinad > ideal_sinad(len(got["g"][0])) - 4, (f0, sinad)


@need_clang
def test_micgp0_keygo_on_a_locking_keypad():
    # level 18: the keypad locks itself under a module and then reads as no key. The armed screen
    # says to start the tone and how to unlock; the auto-lock is off for the run and put back; a
    # go that comes late (after the unlock) still takes the whole take
    settings = {"light": 2, "log": [], "lock": 10}
    late = ((20_000_000, 20_100_000), (40_000_000, 40_100_000))
    w, ret, said, regs, writes, lcd, tx = gp0_run(defs=DEFS + [("MG_KEYGO", "1")], keys=late, level=18,
                                                  settings=settings, sound_now=True)
    total = (min(BYTES, 4096 - 68) // 26 * 26) // 2
    assert ret == total and said[-1] == "micgp0 done", said[-4:]
    armed = [f["text"] for f in lcd["frames"] if "ARMED" in f["text"]]
    assert armed and armed[0][:4] == ["START TONE", "ARMED", "PULL CABLE", "THEN HOLD * 3S, KEY"], armed[:1]
    assert any("RECORDING" in f["text"] for f in lcd["frames"])
    locks = [v for _, i, v, _ in settings["log"] if i == 1]
    assert locks == [-1, 0, 10] and settings["lock"] == 10
    assert any(x.startswith("ARM go via=key s=19") or x.startswith("ARM go via=key s=20") for x in said), said


@need_clang
def test_micgp0_nowait_takes_at_once_with_no_key_or_carrier():
    # the bench build (cable in, no hands): no key and no sound carrier, straight to the take
    w, ret, said, regs, writes, lcd, tx = gp0_run(defs=DEFS + [("MG_NOWAIT", "1")], keys=(), sound_now=True)
    total = (min(BYTES, 4096 - 68) // 26 * 26) // 2
    assert ret == total and said[-1] == "micgp0 done", said[-4:]
    assert [n for n, *_ in tx["log"]].count("tx_on") == 3 and tx["log"][-1][0] == "tx_off"
    plug = [f["us"] for f in lcd["frames"] if "PLUG CABLE IN" in " ".join(f["text"])]
    sending = [f["us"] for f in lcd["frames"] if "SENDING" in " ".join(f["text"])]
    assert plug and sending and sending[0] - plug[0] < 1_000_000, (plug, sending)   # no replug key wait
    (got, notes), = takes(said)
    assert got["g"][1]["o"] == 0


@need_clang
def test_micgp0_refusals_leave_everything_as_found():
    # TIM3 in use: refused keyed, the mic bit off again, nothing of the comparator touched
    w, ret, said, regs, writes, lcd, tx = gp0_run(tim3_busy=True)
    g = w["gate"]
    assert ret == -10 and g["comp"] == {0: 0, 4: 0, 8: 0} and g["rcc"][0x1C] == 2 and not g["pb"]
    assert [regs[r] for r in (0x18, 0x30, 0x33, 0x34, 0x50)] == [0x5805, 0xBFF1, 0x9100, 0x0007, 0x0000]
    assert tx["log"][-1][0] == "tx_off" and not [s for s in said if s.startswith("p ")]
    # the PA still on after tx_pa(0): no mic bit at all
    w, regs0, mmio, gpiob, tune, gp0 = gate_world()
    regs0[0x36] = 0x00FF
    tx = {}
    ret, said, regs, writes = run_k6(regs0, src=MICGP0, code=build(MICGP0, DEFS), mmio=mmio, gpiob=gpiob, tune=tune,
                                     model=gp0, level=16, spare=4096, lcd={}, tx=tx, keys=KEYS, count=4_000_000_000)
    assert ret == -5 and not [v for r, v, _ in tx["w"] if r == 0x30 and v & 4]
    # no key at the first prompt, a small scratch, off the bench frequency
    w, ret, said, regs, writes, lcd, tx = gp0_run(keys=(), defs=DEFS[:4] + [("KEY_WAIT_MS", "2000u")])
    assert ret == -7 and said == ["micgp0 start 30=bff1 18=5805 34=0007 33=9100 rx=1a46d650", "micgp0 done"]
    w, ret, said, *_ = gp0_run(spare=512)
    assert ret == -8 and said == []


def test_gp0_report_compares_the_low_end_of_the_two_routes():
    # the phone file's chord, each route with its own low-end loss: the report gives each tone under
    # the route's own 1000 Hz, then GP0's minus PA11's, so the speaker's roll-off cancels
    fs, n = 8000.0, 4000
    t = np.arange(n) / fs
    tones = [100.0, 200.0, 325.0, 1000.0]

    def chord(gains):
        return 0.01 * sum(g * np.sin(2 * np.pi * f * t + 0.3 * i) for i, (f, g) in enumerate(zip(tones, gains)))

    info = {"n": n, "ticks": n * 125 // 100, "f": 12000, "rest": 0, "o": 0, "l": 0, "x": 0, "m": 1, "short": 0}
    got = {"g": (chord([0.5, 0.5, 1.0, 1.0]), dict(info)), "a": (chord([0.25, 0.5, 0.5, 1.0]), dict(info))}
    lines = mp.gp0_report(got, tones=tones)
    assert lines[1].startswith("micgp0 g tones: 100 Hz ") and "(-6.0 dB)" in lines[1]
    assert lines[-1] == ("micgp0 low end, GP0 minus PA11 (each under its own 1000 Hz): "
                         "100 Hz +6.0 dB 200 Hz +0.0 dB 325 Hz +6.0 dB")
