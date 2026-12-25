"""The UV-21 Pro's mic-on-PB1 probe (radios/uv21/mod/micpb1.c) on tests/test_uv21_gp0find.py's
emulated M4 and GP0 model, with the mic converter added: code 12 carries a stream only while
REG_30's mic bit is on. What must hold: the control reads flat and the mic variants carry the
stream; the take reads a half-density stream as about 0; every write passes the receive-only
gate (REG_30's transmit bits only with the VCO/PLL bits off; REG_36 never written); everything is
back as found; nothing is written while transmitting. SPDX-License-Identifier: MIT"""
import os
import sys

import pytest

pytest.importorskip("unicorn")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import need_clang  # noqa: E402
import test_uv21_gp0find as g  # noqa: E402

SRC = os.path.join(g.ROOT, "radios", "uv21", "mod", "micpb1.c")
FAST = ["SETTLE_MS=1", "REC=200", "RD=64", "NS=512"]


class MicWorld(g.World):
    def __init__(self, mic=True, **kw):
        super().__init__(wire=("b", 1), **kw)
        self.mic = mic
        self.regs.update({0x18: 0x4525, 0x7D: 0x0000})
        self.start_regs = dict(self.regs)

    def gp0(self):
        if (self.regs[0x34] & 15) == 12 and not (self.mic and self.regs[0x30] & 0x0004):
            return 0 if not self.regs[0x33] & 0x100 else None
        return super().gp0()

    def port_w(self, port):
        def w(uc, off, size, value, st):
            assert port == "b" and off in (0x00, 0x0C), f"GPIO{port}+{off:#x}"
            assert not (value ^ (self.cfgr[port] if off == 0 else 0)) & ~(3 << 2) or off == 0x0C, value
            if off == 0x00:
                self.cfgr[port] = value
        return w

    def fd_write(self, reg, v):
        assert self.regs[0x30] & 0x000E == 0 or not self.regs[0x30] & 0x00F0, "transmit bits with the VCO"
        if reg == 0x30 and v & 0x00F0:
            v &= ~0x000E                         # the gate
        assert reg != 0x36, "REG_36"
        if reg == 0x33:
            v &= ~0x001C
            assert (v ^ self.start_regs[0x33]) & ~0x0101 == 0, f"REG_33 {v:#06x}"
        assert reg in (0x30, 0x33, 0x34, 0x18, 0x7D), f"REG_{reg:02X}"
        self.writes.append((reg, v))
        self.regs[reg] = v


def go(w, extra=()):
    return g.go(w, FAST + list(extra), src=SRC)


@need_clang
def test_the_mic_variants_carry_the_stream_and_the_take_reads_it():
    w = MicWorld()
    ret, said, n = go(w)
    assert ret == 0, said
    v = {s.split()[1]: s for s in said if s.startswith("mp v=")}
    assert " e=0 " in v["v=c"], v
    assert "30=bf01" in v["v=c"] and "30=bf05" in v["v=m"], v
    assert int(v["v=m"].split(" e=")[1].split()[0]) > 100, v
    rec = [s for s in said if s.startswith("mp rec v=m n=200 k=64")]
    assert rec, said
    rest = int(rec[0].split("rest=")[1].split()[0])
    assert abs(rest) <= 4, rec
    assert any(s.startswith("mp p 0000 ") for s in said)
    assert said[-2].endswith(" ok") and said[-1] == "mp end 0"
    assert w.regs == w.start_regs
    assert all(not (r == 0x30 and val & 0x000E and val & 0x00F0) for r, val in w.writes)


@need_clang
def test_no_mic_stream_no_take():
    w = MicWorld(mic=False)
    ret, said, n = go(w)
    assert ret == 0, said
    assert not [s for s in said if s.startswith("mp rec")], said
    assert w.regs == w.start_regs


@need_clang
def test_nothing_is_written_while_transmitting():
    w = MicWorld(r30=0xC1FE)
    ret, said, n = go(w)
    assert ret == -1 and w.writes == []
