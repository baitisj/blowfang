"""c/k6/mod/busprobe.c (how fast the FD6818 takes writes, for the USB transceiver's polar SSB,
docs/k6-usbvfo.md) on the emulated M0: its own bit-bang on PB3/PB5/PB6 decoded here as the chip
would (24 bits on SCK's rising edge while SCN is low: address then value, MSB first), landing in
the register file that fd_read reads back. Checks every wait reads back clean, REG_38 and TIM3
are put back, and a TIM3 already running is left alone.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang, run  # noqa: E402
from test_k6_micprobe import build  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "busprobe.c")
SCN, SCK, SDA = 1 << 3, 1 << 5, 1 << 6


def world(tim3_running=False):
    regs = {0x38: 0x1234}
    bus = {"odr": SCN, "bits": 0, "n": 0, "words": 0}
    rcc = {0x1C: 2 if tim3_running else 0, 0x10: 0}
    tim = {0x00: 1 if tim3_running else 0, 0x24: 0}

    def gpiob(off, value, st):
        old = bus["odr"]
        if off == 0x18:
            bus["odr"] = (old | (value & 0xFFFF)) & ~(value >> 16)
        elif off == 0x28:
            bus["odr"] = old & ~value
        else:
            raise AssertionError(f"GPIOB+{off:#x}")
        new = bus["odr"]
        if old & SCN and not new & SCN:
            bus["bits"], bus["n"] = 0, 0
        if not new & SCN and not old & SCK and new & SCK:
            bus["bits"] = (bus["bits"] << 1) | bool(new & SDA)
            bus["n"] += 1
        if not old & SCN and new & SCN and bus["n"] == 24:
            regs[(bus["bits"] >> 16) & 0x7F] = bus["bits"] & 0xFFFF
            bus["words"] += 1

    def rcc_r(uc, off, size, st):
        return rcc.get(off, 0)

    def rcc_w(uc, off, size, value, st):
        rcc[off] = value

    def tim_r(uc, off, size, st):
        if off == 0x24:
            tim[0x24] = (tim[0x24] + 3) & 0xFFFF
        return tim.get(off, 0)

    def tim_w(uc, off, size, value, st):
        tim[off] = value

    mmio = [(0x40021000, 0x400, rcc_r, rcc_w), (0x40000400, 0x400, tim_r, tim_w)]
    return regs, bus, rcc, tim, gpiob, mmio


@need_clang
def test_every_wait_reads_back_and_everything_is_put_back():
    regs, bus, rcc, tim, gpiob, mmio = world()
    ret, said, regs, writes = run(regs, src=SRC, code=build(SRC, [("BP_N", 16), ("BP_T", 16)]),
                                  level=18, gpiob=gpiob, mmio=mmio, live_regs=True)
    assert ret == 0, (ret, said)
    lines = [s for s in said if s.startswith("bp wait=")]
    assert len(lines) == 7, said
    assert all(s.endswith(" bad=0/16") for s in lines), lines
    assert bus["words"] == 7 * 32
    assert any(s.startswith("bp image w_us10=") for s in said), said
    assert said[-1] == "bp end keep=1234 back=1234", said
    assert regs[0x38] == 0x1234
    assert rcc[0x1C] == 0 and tim[0x00] == 0


@need_clang
def test_tim3_in_use_is_left_alone():
    regs, bus, rcc, tim, gpiob, mmio = world(tim3_running=True)
    ret, said, regs, writes = run(regs, src=SRC, code=build(SRC, [("BP_N", 16), ("BP_T", 16)]),
                                  level=18, gpiob=gpiob, mmio=mmio, live_regs=True)
    assert ret == -10
    assert bus["words"] == 0 and regs[0x38] == 0x1234
