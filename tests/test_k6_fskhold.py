"""c/k6/mod/fskhold.c (REG_70's tone-2 gain against the carrier with the FSK modem holding one bit,
for the USB transceiver's polar SSB; docs/k6-usbvfo.md) on the emulated M0, under the transmit
rules of tests/test_k6_txrules.py, which leaves it out because it keys the chip's FSK modem:
only on 430-450 MHz (or the 145.750 test channel), inside the time it asked for, AG7EW in Morse
first and last, nothing but the modem's and the tone oscillator's registers written while keyed,
tx_off last with REG_70 off, everything put back, and a key press ending it.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_micprobe import build  # noqa: E402
from test_k6_txrules import INV, run  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "fskhold.c")
SRC21 = os.path.join(ROOT, "c", "k6", "mod", "fskhold21.c")
KEYED_REGS = {0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5F, 0x70, 0x71, 0x72}
START = {0x58: 0x1111, 0x59: 0x2222, 0x5A: 0x3333, 0x5B: 0x4444, 0x5C: 0x5555, 0x5D: 0x6666,
         0x70: 0x0000, 0x71: 0x7777, 0x72: 0x8888}


def go(rx_hz=440_850_000, keys=()):
    tx = {}
    ret, said, regs, writes = run(dict(START), src=SRC, code=build(SRC), level=20, tx=tx, rx_hz=rx_hz,
                                  keys=keys, count=400_000_000)
    return ret, said, regs, tx


def morse(w):
    """REG_70 keying (0xBC00 on, 0 off) as text, a gap of 3 units or more between letters"""
    out, sym, on_t = [], "", None
    last = None
    for r, v, us in w:
        if r != 0x70 or v not in (0xBC00, 0):
            continue
        if v == 0xBC00 and on_t is None:
            if last is not None and us - last >= 100_000 and sym:
                out.append(INV.get(sym, "?"))
                sym = ""
            on_t = us
        elif v == 0 and on_t is not None:
            sym += "-" if us - on_t >= 80_000 else "."
            on_t, last = None, us
    if sym:
        out.append(INV.get(sym, "?"))
    return "".join(out)


@need_clang
def test_the_staircase_between_two_ids_and_everything_put_back():
    ret, said, regs, tx = go()
    assert ret == 0, (ret, said)
    log = [(n, a) for n, a, _ in tx["log"]]
    assert log[0] == ("tx_on", 10000) and log[-1][0] == "tx_off"
    t_on = tx["log"][0][2]
    t_off = tx["log"][-1][2]
    assert t_off - t_on < 10_000_000
    keyed = [(r, v, us) for r, v, us in tx["w"] if t_on <= us <= t_off]
    assert {r for r, _, _ in keyed} <= KEYED_REGS
    # AG7EW first and last
    ids = [w for w in keyed if w[0] == 0x70 and w[1] in (0xBC00, 0)]
    half = len(ids) // 2
    assert morse(ids[:half]) == "AG7EW" and morse(ids[half:]) == "AG7EW", (morse(ids[:half]), morse(ids[half:]))
    # the holds, in order, 0 to 127 in steps of 8
    holds = [v & 0x7F for r, v, _ in keyed if r == 0x70 and v & 0xFF80 == 0x0080]
    assert holds == [0] + list(range(0, 128, 8)) + [127, 64], holds
    # REG_70 off at the key-down, and every register as found
    last70 = [v for r, v, us in tx["w"] if r == 0x70 and us <= t_off][-1]
    assert last70 == 0
    assert {r: regs[r] for r in START} == START
    segs = [s for s in said if s.startswith("fh seg ")]
    assert segs[0].startswith("fh seg base ") and segs[-1].startswith("fh seg home ")
    assert len(segs) == 1 + 1 + 17 + 1 + 1
    assert said[-1] == "fh end rc=0"


@need_clang
def test_not_on_an_allowed_frequency():
    for hz in (146_520_000, 162_550_000, 425_000_000):
        ret, said, regs, tx = go(rx_hz=hz)
        assert ret == -2 and "log" not in tx, hz


@need_clang
def test_a_key_ends_it_keyed_down_with_the_oscillator_off():
    ret, said, regs, tx = go(keys=[(3_000_000, 3_500_000)])
    assert ret == -4, (ret, said)
    assert tx["log"][-1][0] == "tx_off"
    t_off = tx["log"][-1][2]
    assert [v for r, v, us in tx["w"] if r == 0x70 and us <= t_off][-1] == 0
    assert {r: regs[r] for r in START} == START
    assert said[-1] == "fh end rc=-4"


def go21(hz):
    tx = {}
    ret, said, regs, writes = run(dict(START), src=SRC21, code=build(SRC21, [("FH_HZ", f"{hz}u")]),
                                  level=21, tx=tx, rx_hz=440_850_000, count=400_000_000)
    return ret, said, regs, tx


@need_clang
def test_the_level_21_build_keys_on_its_own_test_channel():
    for hz in (145_750_000, 223_440_000):
        ret, said, regs, tx = go21(hz)
        assert ret == 0, (hz, ret, said)
        assert tx["hz"] == [hz], tx.get("hz")
        assert {r: regs[r] for r in START} == START


@need_clang
def test_the_level_21_build_refuses_other_frequencies():
    for hz in (146_520_000, 50_200_000, 425_000_000):
        ret, said, regs, tx = go21(hz)
        assert ret == -2 and "log" not in tx, hz


@need_clang
def test_the_rewrite_build_holds_each_way_between_two_ids():
    src = os.path.join(ROOT, "c", "k6", "mod", "fskrw.c")
    tx = {}
    ret, said, regs, writes = run(dict(START), src=src, code=build(src, [("FH_RW_MS", "20u")]),
                                  level=20, tx=tx, rx_hz=440_850_000, count=400_000_000)
    assert ret == 0, (ret, said)
    names = [w.split()[2] for w in said if w.startswith("fh seg ")]
    assert names[2:12] == ["once32", "rw32", "rw32q", "rw32m", "rw64", "alt1m", "alt1q", "alt1",
                           "s5once", "s5rw32"], names
    assert {r: regs[r] for r in START} == START
    assert tx["log"][-1][0] == "tx_off"
    on = [v for r, v, us in tx["w"] if r == 0x70 and v & 0x80 and not v & 0x3F00]
    assert len(on) > 100                                    # rewritten, not just set
    assert set(v & 0x7F for v in on) == {0, 32, 64}             # 0: the modem's start


@need_clang
def test_the_mic_build_opens_the_mic_for_the_staircase():
    src = os.path.join(ROOT, "c", "k6", "mod", "fskmic.c")
    tx = {}
    ret, said, regs, writes = run(dict(START), src=src, code=build(src), level=20, tx=tx,
                                  rx_hz=440_850_000, count=400_000_000,
                                  core={"mv": 7900})
    assert ret == 0, (ret, said)
    names = [w.split()[2] for w in said if w.startswith("fh seg ")]
    assert names[:3] == ["base", "lead", "pre32"] and "post32" in names, names
    assert any(w.startswith("fh mic open rc=") for w in said), said
    assert {r: regs[r] for r in START} == START
