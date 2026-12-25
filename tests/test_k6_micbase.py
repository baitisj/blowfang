"""c/k6/mod/micbase.c, the hands-free check of the level-20 base mic API after a K6 base flash, on
the emulated core (tests/test_k6_i2s.py's level-20 mic). SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_micprobe import build  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "micbase.c")
REGS = {
    0x30: 0xBFF1,
    0x33: 0xD300,
    0x34: 0x0000,
    0x18: 0x4525,
    0x7D: 0x0000,
}


def go(fn, rx_hz=440_850_000, level=20):
    code = build(SRC)
    core, tx = {"mic_fn": fn}, {}
    ret, said, regs, writes = run_k6(dict(REGS), src=SRC, code=code, level=level, tx=tx, core=core,
                                     rx_hz=rx_hz, spare=4096, count=600_000_000)
    return ret, said, regs, core


def noise(k):
    return 140 + ((k * 7919) % 61) - 30


@need_clang
def test_micbase_passes_on_a_live_stream_and_puts_the_gains_back():
    ret, said, regs, core = go(noise)
    assert ret == 0x20, said
    assert any(s.startswith("mb open=+1") for s in said), said
    assert any(s.startswith("mb off n=4096 rest=+") for s in said), said
    assert any(s.startswith("mb on n=4096") for s in said), said
    assert all(len(s) <= 60 for s in said), said
    assert [e[0] for e in core["mic_log"]] == ["open", "close"]
    assert core["mic_lost"] == 0
    assert (regs[0x18], regs[0x7D]) == (0x4525, 0x0000)


@need_clang
def test_micbase_fails_on_a_flat_stream():
    ret, said, regs, core = go(lambda k: -24000)
    assert ret == 1, said
    assert any(s.startswith("mb FAIL") for s in said), said


@need_clang
def test_micbase_refuses_off_the_bench_frequency_and_below_level_20():
    ret, said, regs, core = go(noise, rx_hz=446_000_000)
    assert ret == -2, said
    ret, said, regs, core = go(noise, level=19)
    assert ret == -1, said
