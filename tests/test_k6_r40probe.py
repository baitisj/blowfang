"""The REG_40 probe (c/k6/mod/r40probe.c) on an emulated Cortex-M0: it keys up once on
440.850, primes the all-ones CDCSS word, keeps REG_40's exponent and mantissa within e0 + 1 and
2 m0 of what tx_on left there, toggles at the half periods it says, puts every register back,
identifies before and after, and keys down. SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, START, need_clang, rssi_reg, run  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "r40probe.c")


@need_clang
def test_builds_level_3_small():
    sys.path.insert(0, ROOT)
    from modem import k6mod
    code, entry = k6mod.build(SRC)
    assert k6mod.source_level(SRC) == 3
    assert 24 + len(code) <= 3000, len(code)


@need_clang
def test_probe_stays_bounded_and_puts_back():
    regs = dict(START)
    regs[0x40] = 0x350A                          # tx_on's word on the Mini (exp 5, m 10)
    regs[0x51] = 0x0000
    tx = {}
    ret, said, regs_end, writes = run(regs, src=SRC, level=3, tx=tx, write_us=120,
                                   count=2_000_000_000)
    log, w = tx["log"], tx["w"]
    assert ret == 0, (ret, said)
    assert said[0] == "r40 start rx=440850000"
    assert said[-1].startswith("r40 end rc=0 r40=350a r51=0000"), said[-1]
    assert [n for n, *_ in log].count("tx_on") == 1 and log[-1][0] == "tx_off"
    assert {r for r, *_ in w} <= {0x07, 0x08, 0x40, 0x51, 0x70, 0x71}
    r40 = [v for r, v, _ in w if r == 0x40]
    assert all(v & 0xF000 == 0x3000 for v in r40)
    assert max((v >> 8) & 15 for v in r40) == 6          # e0 + 1, never more
    assert max(v & 255 for v in r40) == 20               # 2 m0
    assert r40[-1] == 0x350A and regs_end[0x40] == 0x350A and regs_end[0x51] == 0
    assert (0x51, 0xA07F) in [(r, v) for r, v, _ in w]
    tog = [s for s in said if s.startswith("r40 tog ")]
    assert [s.split()[2] for s in tog] == ["100", "300", "1000", "2000", "3000", "0"]
    assert any(s.startswith("r40 bus n=200 ms=") for s in said)
    # the MCW ID twice: AG7EW is 14 key-downs of the 800 Hz tone each time
    assert sum(1 for r, v, _ in w if r == 0x70 and v & 0x8000) == 28


@need_clang
def test_refuses_off_channel_busy_or_low_level():
    tx = {}
    ret, *_ = run(START, src=SRC, level=3, tx=tx, rx_hz=446_000_000)
    assert ret == -2 and "log" not in tx
    ret, *_ = run({**START, 0x67: lambda us: rssi_reg(-40)}, src=SRC, level=3, tx=tx)
    assert ret == -6 and "log" not in tx
    ret, *_ = run(START, src=SRC, level=2, tx=tx)
    assert ret == -1 and "log" not in tx
