"""The UV-21 Pro's AF-state listening module (radios/uv21/mod/afload.c) on an emulated Cortex-M4
(tests/test_uv21_gp0find.py's loader), its peripherals plain memory but the GPIO ports, whose PTT
the test presses. What must hold: it waits armed until PTT; each of the 8 states sets only its own
registers, read back while its sound plays; every state plays the tone and the speech; everything
is put back after each state and at the end, and the receiver is tuned back to SURF's frequency;
it writes only REG_30, 37, 47 and 48, never with the amplifier on, and nothing at all while
transmitting.
SPDX-License-Identifier: MIT"""
import os
import sys

import pytest

unicorn = pytest.importorskip("unicorn")
import unicorn.arm_const as A  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import need_clang  # noqa: E402
import test_uv21_gp0find as g  # noqa: E402
from sim.uv21.board import signed  # noqa: E402

SRC = os.path.join(g.ROOT, "radios", "uv21", "mod", "afload.c")
FAST = [
    "AF_EMU=1",
    "AF_TONE_N=80",
    "AF_CLIP_N=200",
    "AF_WAIT_MS=6000",
]
START = {
    0x30: 0xBFF1,
    0x37: 0x9D1F,
    0x47: 0x6140,
    0x48: 0x826F,
}
TMR1_C4DT = 0x40012C40


class World:
    def __init__(self, r30=0xBFF1):
        self.regs = {**START, 0x30: r30}
        self.start_regs = dict(self.regs)
        self.writes = []
        self.gpio = {}
        self.pb2 = []
        self.tuned = []
        self.amp = False

    def fd_write(self, reg, v):
        assert self.regs[0x30] & 0x000E == 0, "a write while transmitting"
        assert reg in (0x30, 0x37, 0x47, 0x48), f"REG_{reg:02X}"
        assert not self.amp, f"REG_{reg:02X} written with the amplifier on (a pop)"
        self.writes.append((reg, v))
        self.regs[reg] = v


def go(w, ptt_at_ms=(1500, 2000)):
    from modem import uv21mod
    img = signed(uv21mod.build(SRC, FAST))
    mu = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_THUMB | unicorn.UC_MODE_MCLASS)
    ram = 0x20000000
    mu.mem_map(ram, 1 << 16)
    mu.mem_map(0x40000000, 0x30000)
    mu.mem_write(0x40003808, (2).to_bytes(4, "little"))        # SPI2: transmit buffer empty
    mu.mem_map(0xE0000000, 0x10000)
    block, api, stubs, stop, sp0 = ram + 0x1000, ram + 0x100, ram + 0x9000, ram + 0x9F00, ram + 0x8F00
    mu.mem_write(block, img)
    for i in range(len(g.NAMES)):
        mu.mem_write(stubs + 16 * i, b"\x70\x47")
    mu.mem_write(stop, b"\x00\xbf" * 8)
    mu.mem_write(api, (2 | (2 << 16)).to_bytes(4, "little")
                 + b"".join((stubs + 16 * i | 1).to_bytes(4, "little") for i in range(len(g.NAMES))))
    st = {"us": 0, "said": [], "pwm": []}

    def gpio_r(uc, off, size, _):
        if off == 0x10:                                        # GPIOA input: PTT (PA10) low = held
            ms = st["us"] // 1000
            return 0 if ptt_at_ms[0] <= ms < ptt_at_ms[1] else 1 << 10
        return w.gpio.get(off, 0)

    def gpio_w(uc, off, size, value, _):
        if off == 0x418 and value & 4:                         # GPIOB set/clear: PB2, the amplifier
            w.pb2.append((st["us"], 1))
            w.amp = True
        elif off == 0x428 and value & 4:
            w.pb2.append((st["us"], 0))
            w.amp = False
        w.gpio[off] = value
    mu.mmio_map(0x48000000, 0x2000, gpio_r, None, gpio_w, None)

    def on_pwm(uc, access, addr, size, value, _):
        st["pwm"].append((len(st["said"]), value))
    mu.hook_add(unicorn.UC_HOOK_MEM_WRITE, on_pwm, begin=TMR1_C4DT, end=TMR1_C4DT + 3)

    def on_stub(uc, addr, size, _):
        name = g.NAMES[(addr - stubs) // 16]
        r0, r1 = uc.reg_read(A.UC_ARM_REG_R0), uc.reg_read(A.UC_ARM_REG_R1)
        ret = 0
        if name == "delay_us":
            st["us"] += r0
        elif name in ("ms", "ticks"):
            ret = st["us"] // (1000 if name == "ms" else 100)
        elif name == "rx_hz":
            ret = 440_850_000
        elif name == "tune":
            w.tuned.append((r0, r1))
        elif name == "fd_read":
            ret = w.regs.get(r0 & 0x7F, 0)
        elif name == "fd_write":
            w.fd_write(r0 & 0x7F, r1 & 0xFFFF)
        elif name == "say":
            st["said"].append(bytes(uc.mem_read(r0, 80)).split(b"\0")[0].decode())
            assert len(st["said"][-1]) <= 63, st["said"][-1]
        else:
            raise AssertionError(f"called {name}")
        st["us"] += 2
        uc.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)
    mu.hook_add(unicorn.UC_HOOK_CODE, on_stub, begin=stubs, end=stubs + 16 * len(g.NAMES))
    ram_at = (len(img) + 7) & ~7
    mu.reg_write(A.UC_ARM_REG_SP, sp0)
    mu.reg_write(A.UC_ARM_REG_LR, stop | 1)
    mu.reg_write(A.UC_ARM_REG_R0, api)
    mu.reg_write(A.UC_ARM_REG_R1, block + ram_at)
    mu.reg_write(A.UC_ARM_REG_R2, 0x7000 - ram_at)
    entry = 16 + int.from_bytes(img[6:8], "little")
    mu.emu_start((block + entry) | 1, stop, count=400_000_000)
    ret = mu.reg_read(A.UC_ARM_REG_R0)
    return (ret - (1 << 32) if ret >> 31 else ret), st["said"], st["pwm"]


def regs(line):
    return {int(k, 16): int(v, 16) for k, v in (f.split("=") for f in line.split()[2:])}


@need_clang
def test_each_state_sets_only_its_registers_and_everything_comes_back():
    w = World()
    ret, said, pwm = go(w)
    assert ret == 1, said
    assert said[0] == "af ready 30=bff1 37=9d1f 47=6140 48=826f", said
    assert said[1].startswith("ARM ready name=UV21_AF_TEST go=PTT dtmf=-1 cue=0 wait_s="), said
    assert said[2] == "af go", said
    run = said[:said.index("af done late=0") + 1]
    states = [s for s in run if s.startswith("af n=")]
    assert [s.split()[1] for s in states] == [f"n={n}" for n in range(1, 9)], said
    base = {**START, 0x47: 0x6040}
    want = {
        1: {},
        2: {0x47: 0x6042},
        3: {0x30: 0xBDF1},
        4: {0x47: 0x0000, 0x48: 0x0000},
        5: {0x47: 0x0000, 0x48: 0x0000, 0x30: 0xBDF1},
        6: {0x30: 0x0000},
        7: {0x30: 0x0000, 0x37: 0x9D10},
        8: {},
    }
    for n, s in enumerate(states, 1):
        assert regs(s) == {**base, **want[n]}, (n, s)
    assert run[-1] == said[-1] == "af done late=0", said
    assert said[-10:] == [said[0]] + states + [said[-1]], said      # said again at the end
    assert w.regs == w.start_regs
    assert w.tuned == [(440_850_000, 1)]
    assert w.pb2 and w.pb2[0][1] == 1 and w.pb2[-1][1] == 0


@need_clang
def test_every_state_plays_the_tone_and_the_speech():
    w = World()
    ret, said, pwm = go(w)
    idx = [i for i, s in enumerate(said) if s.startswith("af n=")][:8]
    for k, i in enumerate(idx):
        v = [x for at, x in pwm if at == i + 1]     # written while that state's line was the last
        assert len(v) >= 80 + 200, (k + 1, len(v))
        dev = max(abs(x - 1250) for x in v)
        assert 500 <= dev <= 1250, (k + 1, dev)


@need_clang
def test_no_ptt_no_sound_and_nothing_left_changed():
    w = World()
    ret, said, pwm = go(w, ptt_at_ms=(10**9, 10**9))
    assert ret == 0, said
    assert not [s for s in said if s.startswith("af go")]
    assert w.regs == w.start_regs


@need_clang
def test_nothing_is_written_while_transmitting():
    w = World(r30=0xC1FE)
    ret, said, pwm = go(w)
    assert ret == -1 and w.writes == []
