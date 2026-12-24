"""gp0diag (c/k6/mod/gp0diag.c) on an emulated Cortex-M0: the receive-only check of why micgp0's
GP0 half read nothing on our K6 (2026-12-24).

The world: the FD6818 drives PB1 only with REG_33 bit 8 clear, following REG_34's low nibble: 0 =
REG_33 bit 0, 13 = the IF stream (random bits), 12 = the mic converter (random bits while
REG_30's MICIN bit is set, else 0). PB1 reads 0 in analog mode. The comparator (CSR, DACCTRL,
DAC1DATA at 0x4001001C) gates TIM3 by GP0's level only when it is on, watches the input the
scenario wires PB1 to, has its DAC on and PB1 is analog; a "missing" comparator reads 0 and does
nothing. TIM3 counts 96 MHz clocks while gated high, or always with SMCR 0; TIM15 runs free.
SPDX-License-Identifier: MIT"""
import os
import random
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_micprobe import build  # noqa: E402

GP0DIAG = os.path.join(ROOT, "c", "k6", "mod", "gp0diag.c")
START = {
    0x30: 0xBFF1,
    0x33: 0xD300,
    0x34: 0x0000,
}
MODER = 0x00000000


def world(comp="works", vip=4, tim3_busy=False, seed=3):
    """-> (mmio, gpiob, model, g): comp "works" (PB1 on input vip), "missing" (reads 0) or "dead"
    (its registers hold what is written, but its output never moves)"""
    rng = random.Random(seed)
    g = {"rcc": {0x18: 0, 0x1C: 2 if tim3_busy else 0}, "comp": {0: 0, 4: 0, 8: 0}, "t3": {}, "t15": {},
         "moder": MODER, "pb": [], "acc": 0.0, "last": None, "c15": 0}

    def cycles(st):
        return st["us"] * 96 + st.get("ns", 0) * 96 // 1000

    def level(regs):
        """GP0's level now (0..1: a stream is half ones)"""
        if regs.get(0x33, 0) & 0x0100:
            return 1.0
        sel = regs.get(0x34, 0) & 15
        if sel == 0:
            return float(regs.get(0x33, 0) & 1)
        if sel == 13 or (sel == 12 and regs.get(0x30, 0) & 4):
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
            dt = now - g["last"]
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
        if sel == 13 or (sel == 12 and regs.get(0x30, 0) & 4):
            return rng.getrandbits(1)
        return 0

    def rcc_r(uc, off, size, st):
        return g["rcc"].get(off, 0)

    def rcc_w(uc, off, size, value, st):
        if off in (0x0C, 0x10) and value:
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


def diag(regs=START, level=18, **kw):
    mmio, gpiob, model, g = world(**kw)
    regs = dict(regs)
    g["regs"] = regs
    lcd = {}
    ret, said, regs, writes = run_k6(regs, src=GP0DIAG, code=build(GP0DIAG), mmio=mmio, gpiob=gpiob, model=model,
                                     level=level, spare=1024, lcd=lcd, live_regs=True, count=400_000_000)
    return ret, said, regs, g, lcd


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
def test_gp0diag_refuses_off_receive_and_with_tim3_busy():
    ret, said, regs, g, lcd = diag(regs={**START, 0x30: 0xC1FA})
    assert ret == -2 and said[-1] == "gd not receiving" and not g["pb"]
    ret, said, regs, g, lcd = diag(tim3_busy=True)
    assert ret == -10 and said[-1] == "gd TIM3 or TIM15 in use"
    assert regs[0x33] == START[0x33] and regs[0x34] == START[0x34] and regs[0x30] == START[0x30]
    assert g["moder"] == MODER
