"""The UV-21 Pro's GP0 probe (radios/uv21/mod/gp0find.c), a cable RAM module, run on an emulated
Cortex-M4 (tests/test_uv21_fmprobe.py's way) against a model of the BK4829's GP0 and the
AT32F421's four GPIO ports. What must hold: a pin wired to GP0 shows up in the follow test (or
as inverted), and only while GP0 is driven; the codes show the bitstream on that pin; nothing
shows when GP0 reaches no input (the Mini's answer); register 0x33 keeps every bit but 8 and 0;
nothing is written outside receive; every mode and register is back as found at the end.
SPDX-License-Identifier: MIT"""
import os
import sys

import pytest

unicorn = pytest.importorskip("unicorn")
import unicorn.arm_const as A  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, ROOT)
from test_k6_i2s import need_clang  # noqa: E402
from sim.uv21.board import signed  # noqa: E402

SRC = os.path.join(ROOT, "radios", "uv21", "mod", "gp0find.c")
NAMES = [
    "say",
    "ticks",
    "fd_read",
    "fd_write",
    "delay_us",
    "tune",
    "rx_hz",
    "ms",
    "front_end",
]
PORTS = {
    "a": 0x48000000,
    "b": 0x48000400,
    "c": 0x48000800,
    "f": 0x48001400,
}
# modes at boot (FACTS.md "Pins at boot"): PA0/PA1 analog, PA13/14 outputs; PB3/5/6 outputs, PB1
# an unused input; rows PC13/PC14 inputs; PF6 a row input, PF7 an output
MODES = {
    "a": (3 << 0) | (3 << 2) | (1 << 26) | (1 << 28),
    "b": (1 << 6) | (1 << 10) | (1 << 12) | (1 << 0) | (1 << 8),
    "c": (1 << 30),
    "f": (1 << 14),
}


class World:
    """GP0 (register 0x33 bit 8 clear: driven; 0x34's code: 0 the level from 0x33 bit 0, 1 high,
    12-14 a bitstream that changes on every read, 15 a clock) wired to `wire` (e.g. ("b", 1)),
    inverted if inv; an analog pin reads 0 in IDT"""

    def __init__(self, wire=None, inv=False, r30=0xBFF1):
        self.wire, self.inv = wire, inv
        self.regs = {0x30: r30, 0x33: 0xDF00, 0x34: 0x0000}
        self.start_regs = dict(self.regs)
        self.cfgr = dict(MODES)
        self.start_cfgr = dict(MODES)
        self.writes = []
        self.reads = 0

    def gp0(self):
        r33, c = self.regs[0x33], self.regs[0x34] & 15
        if r33 & 0x100:
            return None
        self.reads += 1
        if c == 0:
            return r33 & 1
        if c == 1:
            return 1
        if c in (12, 13, 14):
            return (self.reads * 2654435761 >> 13) & 1
        if c == 15:
            return self.reads & 1
        return 0

    def idt(self, port):
        v = 0x2000 if port == "c" else 0       # a row's pull-up
        if self.wire and self.wire[0] == port:
            pin = self.wire[1]
            if (self.cfgr[port] >> 2 * pin) & 3 == 0:
                lv = self.gp0()
                if lv is None:
                    lv = 0
                v |= (lv ^ self.inv) << pin
        return v

    def port_r(self, port):
        def r(uc, off, size, st):
            if off == 0x00:
                return self.cfgr[port]
            if off == 0x10:
                return self.idt(port)
            return 0
        return r

    def port_w(self, port):
        def w(uc, off, size, value, st):
            assert off == 0x00, f"GPIO{port}+{off:#x} written"
            changed = value ^ self.cfgr[port]
            for b in range(16):
                if (changed >> 2 * b) & 3:
                    old, new = (self.cfgr[port] >> 2 * b) & 3, (value >> 2 * b) & 3
                    assert {old, new} <= {0, 3} or value == self.start_cfgr[port], (port, b, old, new)
            self.cfgr[port] = value
        return w

    def fd_write(self, reg, v):
        assert self.regs[0x30] & 0x000E == 0, "a write while transmitting"
        if reg == 0x33:
            v &= ~0x001C                       # the receive-only gate
            assert (v ^ self.start_regs[0x33]) & ~0x0101 == 0, f"REG_33 {v:#06x}"
        assert reg in (0x33, 0x34), f"REG_{reg:02X}"
        self.writes.append((reg, v))
        self.regs[reg] = v


def go(world, defs=(), src=SRC):
    from modem import uv21mod
    img = signed(uv21mod.build(src, ["NS=512", *defs]))
    mu = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_THUMB | unicorn.UC_MODE_MCLASS)
    ram = 0x20000000
    mu.mem_map(ram, 1 << 16)
    block, api, stubs, stop, sp0 = ram + 0x1000, ram + 0x100, ram + 0x9000, ram + 0x9F00, ram + 0x8F00
    mu.mem_write(block, img)
    for i in range(len(NAMES)):
        mu.mem_write(stubs + 16 * i, b"\x70\x47")
    mu.mem_write(stop, b"\x00\xbf" * 8)
    mu.mem_write(api, (2 | (1 << 16)).to_bytes(4, "little")
                 + b"".join((stubs + 16 * i | 1).to_bytes(4, "little") for i in range(len(NAMES))))
    st = {"us": 0, "said": []}
    for name, base in PORTS.items():
        mu.mmio_map(base, 0x400, world.port_r(name), st, world.port_w(name), st)

    def on_stub(uc, addr, size, _):
        name = NAMES[(addr - stubs) // 16]
        r0, r1 = uc.reg_read(A.UC_ARM_REG_R0), uc.reg_read(A.UC_ARM_REG_R1)
        ret = 0
        if name == "delay_us":
            st["us"] += r0
        elif name in ("ms", "ticks"):
            ret = st["us"] // (1000 if name == "ms" else 100)
        elif name == "rx_hz":
            ret = 440_850_000
        elif name == "fd_read":
            ret = world.regs.get(r0 & 0x7F, 0)
        elif name == "fd_write":
            world.fd_write(r0 & 0x7F, r1 & 0xFFFF)
        elif name == "say":
            st["said"].append(bytes(uc.mem_read(r0, 80)).split(b"\0")[0].decode())
            assert len(st["said"][-1]) <= 63, st["said"][-1]
        else:
            raise AssertionError(f"called {name}")
        st["us"] += 2
        uc.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)
    mu.hook_add(unicorn.UC_HOOK_CODE, on_stub, begin=stubs, end=stubs + 16 * len(NAMES))
    ram_at = (len(img) + 7) & ~7
    mu.reg_write(A.UC_ARM_REG_SP, sp0)
    mu.reg_write(A.UC_ARM_REG_LR, stop | 1)
    mu.reg_write(A.UC_ARM_REG_R0, api)
    mu.reg_write(A.UC_ARM_REG_R1, block + ram_at)
    mu.reg_write(A.UC_ARM_REG_R2, 0x7000 - ram_at)
    entry = 16 + int.from_bytes(img[6:8], "little")
    mu.emu_start((block + entry) | 1, stop, count=400_000_000)
    ret = mu.reg_read(A.UC_ARM_REG_R0)
    return (ret - (1 << 32) if ret >> 31 else ret), st["said"], len(img)


def line(said, start):
    return [s for s in said if s.startswith(start)]


SKIP = {
    "a": (1 << 13) | (1 << 14),
    "b": (1 << 3) | (1 << 5) | (1 << 6),
    "c": 0,
    "f": 0,
}


def expected_inputs():
    """every pin in input or analog mode but the RF bus and SWD"""
    out = []
    for p in PORTS:
        m = sum(1 << b for b in range(16) if (MODES[p] >> 2 * b) & 3 in (0, 3)) & ~SKIP[p]
        out.append(f"{p}={m:04x}")
    return " ".join(out)


def back_as_found(w):
    return w.regs == w.start_regs and w.cfgr == w.start_cfgr


@need_clang
def test_a_wired_pin_follows_gp0_and_carries_the_stream():
    w = World(wire=("b", 1))
    ret, said, n = go(w)
    assert ret == 0, said
    assert line(said, "gf inputs") == ["gf inputs " + expected_inputs()], said
    assert line(said, "gf follow") == ["gf follow a=0000 b=0002 c=0000 f=0000"], said
    assert line(said, "gf inv") == ["gf inv a=0000 b=0000 c=0000 f=0000"], said
    assert line(said, "gf ctl follow") == ["gf ctl follow a=0000 b=0000 c=0000 f=0000"], said
    c12 = line(said, "gf code=12 ")[0]
    assert "b=0002" in c12 and "a=0000" in c12, c12
    assert "b=0000" in line(said, "gf code=1 ")[0]                  # a steady high: no edges
    assert "b=0000" in line(said, "gf ctl code=13")[0]
    assert said[-1] == "gf end 0" and back_as_found(w)


@need_clang
def test_an_analog_pin_is_an_input_for_the_run_and_an_inverter_shows():
    w = World(wire=("a", 0), inv=True)
    ret, said, n = go(w)
    assert ret == 0, said
    assert line(said, "gf inv") == ["gf inv a=0001 b=0000 c=0000 f=0000"], said
    assert line(said, "gf follow")[0].startswith("gf follow a=0000")
    assert back_as_found(w)                                        # PA0 analog again


@need_clang
def test_nothing_wired_finds_nothing():
    w = World()
    ret, said, n = go(w)
    assert ret == 0, said
    assert line(said, "gf follow") == ["gf follow a=0000 b=0000 c=0000 f=0000"]
    assert all(" max=0 " in s for s in line(said, "gf code="))
    assert back_as_found(w)


@need_clang
def test_nothing_is_written_while_transmitting():
    w = World(r30=0xC1FE)
    ret, said, n = go(w)
    assert ret == -1 and w.writes == [] and said[-1] == "gf end -1"
