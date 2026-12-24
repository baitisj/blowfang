"""gp0diag (c/k6/mod/gp0diag.c) on an emulated Cortex-M0: the receive-only check of why micgp0's
GP0 half read nothing on our K6 (2026-12-24).

The world: the FD6818 drives PB1 only with REG_33 bit 8 clear, following REG_34's low nibble: 0 =
REG_33 bit 0, 13 = the IF stream (random bits), 12 = the mic converter (random bits while
REG_30's MICIN bit is set, else 0). PB1 reads 0 in analog mode. The comparator (CSR, DACCTRL,
DAC1DATA at 0x4001001C) gates TIM3 by GP0's level only when it is on, watches the input the
scenario wires PB1 to, has its DAC on and PB1 is analog; a "missing" comparator reads 0 and does
nothing. TIM3 counts 96 MHz clocks while gated high, or always with SMCR 0; TIM15 runs free.
mic(regs) says when the mic converter streams (default: whenever MICIN is set); the keyed part
(the CW ID, then the variants with the PA off) runs against the harness's transmitter.
SPDX-License-Identifier: MIT"""
import os
import random
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_micprobe import build  # noqa: E402
from test_k6_txrules import morse, spans_of  # noqa: E402

GP0DIAG = os.path.join(ROOT, "c", "k6", "mod", "gp0diag.c")
START = {
    0x30: 0xBFF1,
    0x33: 0xD300,
    0x34: 0x0000,
}
MODER = 0x00000000


def mic_on(regs):
    return bool(regs.get(0x30, 0) & 4)


def world(comp="works", vip=4, tim3_busy=False, seed=3, mic=mic_on, t3=None):
    """-> (mmio, gpiob, model, g): comp "works" (PB1 on input vip), "missing" (reads 0) or "dead"
    (its registers hold what is written, but its output never moves)"""
    rng = random.Random(seed)
    g = {"rcc": {0x18: 0, 0x1C: 2 if tim3_busy else 0}, "comp": {0: 0, 4: 0, 8: 0}, "t3": {}, "t15": {},
         "moder": MODER, "pb": [], "acc": 0.0, "last": None, "c15": 0}
    if t3:                                   # TIM3's registers as something before left them
        g["t3"].update(t3)

    def cycles(st):
        return st["us"] * 96 + st.get("ns", 0) * 96 // 1000

    def level(regs):
        """GP0's level now (0..1: a stream is half ones)"""
        if regs.get(0x33, 0) & 0x0100:
            return 1.0
        sel = regs.get(0x34, 0) & 15
        if sel == 0:
            return float(regs.get(0x33, 0) & 1)
        if sel == 13 or (sel == 12 and mic(regs)):
            return 0.5
        return 0.0

    def watching():
        c = g["comp"]
        return (comp == "works" and c[0] & 1 and (c[0] >> 1) & 7 == vip and (c[0] >> 9) & 3 == 3
                and c[4] & 1 and 0 < c[8] < 127 and (g["moder"] >> 2) & 3 == 3)

    def step(st):
        """TIM3's count brought up to now"""
        now = cycles(st)
        if g["last"] is not None and g["t3"].get(0x00, 0) & 1:
            dt = (now - g["last"]) / (g["t3"].get(0x28, 0) + 1)          # its prescaler
            if g["t3"].get(0x08, 0) == 0:
                g["acc"] += dt
            elif g["t3"].get(0x08) == 0x55 and g["t3"].get(0x18) == 1 and watching():
                g["acc"] += dt * level(g["regs"])
        g["last"] = now

    def model(sel, reads, regs, us):
        if (g["moder"] >> 2) & 3 == 3:
            return 0
        if sel == 0:
            return regs.get(0x33, 0) & 1
        if sel == 13 or (sel == 12 and mic(regs)):
            return rng.getrandbits(1)
        return 0

    def rcc_r(uc, off, size, st):
        return g["rcc"].get(off, 0)

    def rcc_w(uc, off, size, value, st):
        if off in (0x0C, 0x10) and value:
            g.setdefault("resets", []).append((off, value))
            if off == 0x10 and value & 2:
                g["t3"] = {}
            if off == 0x0C and value & (1 << 16):
                g["t15"] = {}
        g["rcc"][off] = value

    def comp_r(uc, off, size, st):
        if comp == "missing":
            return 0
        v = g["comp"].get(off - 0x1C, 0)
        if off == 0x1C and watching() and level(g["regs"]) >= 0.5:
            v |= 1 << 14
        return v

    def comp_w(uc, off, size, value, st):
        assert off in (0x1C, 0x20, 0x24), hex(off)
        assert g["rcc"][0x18] & 1 or value == g["comp"][off - 0x1C], "the comparator written with its clock off"
        step(st)
        g["comp"][off - 0x1C] = value

    def t3_r(uc, off, size, st):
        if off == 0x24:
            step(st)
            return int(g["acc"]) & 0xFFFF
        return g["t3"].get(off, 0)

    def t3_w(uc, off, size, value, st):
        assert g["rcc"][0x1C] & 2, "TIM3 written with its clock off"
        step(st)
        g["t3"][off] = value

    def t15_r(uc, off, size, st):
        if off == 0x24:
            st["ns"] = st.get("ns", 0) + 1500
            st["us"] += st["ns"] // 1000
            st["ns"] %= 1000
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
        assert off in (0x00, 0x0C), hex(off)
        step(st)
        if off == 0x00:
            g["moder"] = value
        g["pb"].append((off, value))
    mmio = [
        (0x40021000, 0x400, rcc_r, rcc_w),
        (0x40010000, 0x400, comp_r, comp_w),
        (0x40000400, 0x400, t3_r, t3_w),
        (0x40014000, 0x400, t15_r, t15_w),
    ]
    return mmio, gpiob, model, g


def diag(regs=START, level=18, rx_hz=440_850_000, defs=(), **kw):
    mmio, gpiob, model, g = world(**kw)
    regs = dict(regs)
    g["regs"] = regs
    lcd, tx = {}, {}
    ret, said, regs, writes = run_k6(regs, src=GP0DIAG, code=build(GP0DIAG, defs), mmio=mmio, gpiob=gpiob,
                                     model=model, level=level, spare=1024, lcd=lcd, tx=tx, rx_hz=rx_hz,
                                     live_regs=True, count=1_000_000_000)
    g["tx"] = tx
    return ret, said, regs, g, lcd


def keyed_right(g):
    """keyed once, on and off, AG7EW sent, and the mic bit only ever written with the PA off"""
    log = g["tx"]["log"]
    names = [n for n, *_ in log]
    assert names[0] == "tx_on" and names[-1] == "tx_off" and names.count("tx_on") == 1, names
    assert "AG7EW" in morse(spans_of(g["tx"], log[-1][2]))
    for r, v, us in g["tx"]["w"]:
        if r == 0x30 and v & 4 and log[0][2] <= us <= log[-1][2]:
            pa = [a for n, a, t in log if n == "tx_pa" and t <= us]
            assert pa and not pa[-1], (hex(v), us)


def line(said, head):
    return next(s for s in said if s.startswith(head))


def shares(s):
    return {k: int(v) for k, v in re.findall(r" ([lhim])=(\d+)", s)}


def back_as_found(said, regs, g):
    assert regs[0x30] == START[0x30] and regs[0x33] == START[0x33] and regs[0x34] == START[0x34]
    assert line(said, "gd back 30=") == "gd back 30=bff1 33=d300 34=0000 csr=00000000"
    assert g["rcc"][0x18] == 0 and g["rcc"][0x1C] == 0
    assert g["moder"] == MODER


@need_clang
def test_gp0diag_on_a_working_route_reads_the_streams_and_the_comparator():
    ret, said, regs, g, lcd = diag()
    assert ret == 0 and said[-1] == "gd done"
    assert all(len(s) <= 60 for s in said)
    keyed_right(g)
    assert line(said, "gd key 30=").startswith("gd key 30=c1fa 36=")
    for tag in ("t", "+dac", "+mute", "+sel"):
        k = line(said, f"gd key {tag} ")
        assert 450 < int(re.search(r" m=(\d+)", k).group(1)) < 550, k
        assert int(re.search(r"edges=(\d+)", k).group(1)) > 5000, k
    assert re.search(r"m=0 edges=0 ones=0 ", line(said, "gd key -mic "))
    assert line(said, "gd key t ").endswith(" 30=c1fe") and line(said, "gd key +dac ").endswith(" 30=c3fe")
    assert lcd["frames"][0]["text"][0].startswith("GP0 DIAG")
    for head in ("gd pin if ", "gd pin mic "):
        s = line(said, head)
        edges, ones = (int(x) for x in re.search(r"edges=(\d+) ones=(\d+)", s).groups())
        assert edges > 5000 and 7000 < ones < 13000, s
    assert re.search(r"edges=0 ones=0 ", line(said, "gd pin mic0")), "no mic stream without MICIN"
    assert line(said, "gd pin 30=") == "gd pin 30=bff5 hi=1 lo=0"
    assert line(said, "gd comp csr=") == "gd comp csr=00000609 dacctrl=00000001 dac=00000070"
    c = line(said, "gd comp free=")
    assert c.startswith("gd comp free=1000 ") and c.endswith(" o=0/1"), c
    sh = shares(c)
    assert sh["l"] == 0 and sh["h"] == 1000 and 450 < sh["i"] < 550 and 450 < sh["m"] < 550, c
    for k in range(8):
        sh = shares(line(said, f"gd sel {k} "))
        assert sh["h"] == (1000 if k == 4 else 0), (k, sh)
    for d in (32, 64, 96, 112):
        assert shares(line(said, f"gd dac={d} "))["h"] == 1000
    back_as_found(said, regs, g)


@need_clang
def test_gp0diag_shows_and_clears_what_was_left_in_tim3():
    # the first micgp0 take after a boot never saw TIM3 count; gp0diag after a reset did
    ret, said, regs, g, lcd = diag(t3={0x28: 0x03FF, 0x20: 0x0002})
    assert ret == 0
    assert line(said, "gd t3 ") == "gd t3 cr1=0000 smcr=0000 ccer=0002 psc=03ff arr=0000"
    sh = shares(line(said, "gd comp free="))
    assert sh["h"] == 1000 and 450 < sh["i"] < 550, sh
    assert (0x10, 2) in g["resets"] and (0x0C, 1 << 16) in g["resets"]
    # GG_RESET=0, the set-up as it was: the leftover prescaler stops TIM3 (the bench's check)
    ret, said, regs, g, lcd = diag(t3={0x28: 0x03FF}, defs=[("GG_RESET", "0"), ("GD_KEYED", "0")])
    assert ret == 0 and shares(line(said, "gd comp free="))["h"] == 0


@need_clang
def test_gp0diag_tells_a_dead_comparator_from_a_missing_one():
    for comp, csr in (("dead", "00000609"), ("missing", "00000000")):
        ret, said, regs, g, lcd = diag(comp=comp)
        assert ret == 0, comp
        assert int(re.search(r"edges=(\d+)", line(said, "gd pin if ")).group(1)) > 5000
        assert line(said, "gd comp csr=").startswith(f"gd comp csr={csr} "), comp
        c = line(said, "gd comp free=")
        assert c.startswith("gd comp free=1000 ") and shares(c)["h"] == 0 and c.endswith(" o=0/0"), c
        assert all(shares(line(said, f"gd sel {k} "))["h"] == 0 for k in range(8))
        back_as_found(said, regs, g)


@need_clang
def test_gp0diag_finds_pb1_on_another_comparator_input():
    ret, said, regs, g, lcd = diag(vip=6)
    assert ret == 0
    assert shares(line(said, "gd comp free="))["h"] == 0
    assert [k for k in range(8) if shares(line(said, f"gd sel {k} "))["h"] == 1000] == [6]


@need_clang
def test_gp0diag_keyed_finds_what_stops_the_mic_stream():
    # a chip whose stream stops under REG_50's TX mute (one of the things micgp0's take set)
    ret, said, regs, g, lcd = diag(mic=lambda r: bool(r.get(0x30, 0) & 4) and not r.get(0x50, 0) & 0x8000)
    assert ret == 0
    keyed_right(g)
    m = {t: int(re.search(r" m=(\d+)", line(said, f"gd key {t} ")).group(1)) for t in ("t", "+dac", "+mute", "+sel")}
    assert m["t"] > 450 and m["+dac"] > 450 and m["+mute"] == 0 and m["+sel"] == 0, m
    assert regs[0x50] == 0 and regs[0x30] == START[0x30]


@need_clang
def test_gp0diag_keys_only_on_440_850():
    ret, said, regs, g, lcd = diag(rx_hz=446_000_000)
    assert ret == -7 and "log" not in g["tx"] and "gd key ret=-7" in said
    back_as_found(said, regs, g)
    ret, said, regs, g, lcd = diag(defs=[("GD_KEYED", "0")])
    assert ret == 0 and "log" not in g["tx"] and not any(s.startswith("gd key") for s in said)


@need_clang
def test_gp0diag_refuses_off_receive_and_with_tim3_busy():
    ret, said, regs, g, lcd = diag(regs={**START, 0x30: 0xC1FA})
    assert ret == -2 and said[-1] == "gd not receiving" and not g["pb"]
    ret, said, regs, g, lcd = diag(tim3_busy=True)
    assert ret == -10 and said[-1] == "gd TIM3 or TIM15 in use"
    assert regs[0x33] == START[0x33] and regs[0x34] == START[0x34] and regs[0x30] == START[0x30]
    assert g["moder"] == MODER
