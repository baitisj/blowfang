"""c/k6/mod/totk6.c (the K6 base's transmit timeout on the radio, docs/tx-timeout.md) on the
emulated M0: the long ask refused before it keys, the short one keyed and cut at its end by the
base, AG7EW twice before the cut, the timeout put back.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang, run  # noqa: E402
from test_k6_micprobe import build  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "totk6.c")


def go(rx_hz=440_850_000, tot=8):
    tx, settings = {"model_ask": True}, {"tot": tot}
    ret, said, regs, writes = run({0x70: 0x00B4, 0x71: 0x1234}, src=SRC, code=build(SRC), level=21, tx=tx,
                                  settings=settings, rx_hz=rx_hz, count=400_000_000)
    return ret, said, regs, tx, settings


@need_clang
def test_long_ask_refused_short_one_cut_at_its_end():
    ret, said, regs, tx, settings = go()
    assert ret == 0, (ret, said)
    ons = [(a, us) for n, a, us in tx["log"] if n == "tx_on"]
    assert [a for a, _ in ons] == [20000, 6000]
    assert tx["hz"] == [440_850_000]                       # only the short ask keyed
    line = [w for w in said if w.startswith("tk ")][0]
    f = dict(kv.split("=") for kv in line.split()[1:])
    assert f["tot"] == "8" and f["long"] == "-1" and f["ask"] == "0" and f["back"] == "8", line
    assert 6000 <= int(f["cut_ms"]) <= 6100, line
    on70 = [us for r, v, us in tx["w"] if r == 0x70 and v == 0xBC00]
    assert on70 and max(on70) < ons[1][1] + 6_000_000     # the IDs before the cut
    assert settings["tot"] == 8
    assert regs[0x70] == 0x00B4 and regs[0x71] == 0x1234


@need_clang
def test_only_on_70_cm():
    ret, said, regs, tx, settings = go(rx_hz=145_750_000)
    assert ret == -2 and "log" not in tx
