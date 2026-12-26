"""The UV-21 Pro's bass-cut listening module (radios/uv21/mod/voicecut.c) on tests/test_uv21_afload.py's
emulated Cortex-M4. What must hold: it waits armed until PTT; it plays the 5 variants twice each,
each one sample for sample what a model of its chain gives (mu-law, the high-pass in Q14, the
compressor), peaks never past -1 dBFS; the receiver is off (REG_30 = 0) all the while it plays and
switched only with the amplifier off; everything is back as found at the end, the receiver tuned
again; nothing is written while transmitting.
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

SRC = os.path.join(g.ROOT, "radios", "uv21", "mod", "voicecut.c")
FAST = [
    "VC_EMU=1",
    "VC_CLIP_N=400",
    "VC_WAIT_MS=12000",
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
        assert reg in (0x30, 0x47), f"REG_{reg:02X}"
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
        st["pwm"].append((len(st["said"]), value, w.regs[0x30], w.amp))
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




def model(n, count=400):
    """voicecut.c's chain in Python: the clip's first `count` samples through variant n"""
    import re
    src = open(os.path.join(g.ROOT, "radios", "uv21", "mod", "voicecut_clip.h")).read()
    clip = [int(v) for v in re.findall(r"\d+", src.split("{", 1)[1].split("}")[0])][:count]
    hp = {
        2: (13868, -27737, 13868, -27348, 11741, 317),
        3: (13117, -26234, 13117, -25576, 10508, 358),
        4: (13868, -27737, 13868, -27348, 11741, 317),
    }
    f, gmax = hp.get(n), 2031 if n == 4 else 1020
    env = x1 = x2 = y1 = y2 = 0
    out = []
    for u in clip:
        u = ~u & 0xFF
        x = ((((u & 0x0F) << 3) + 0x84) << (u >> 4 & 7)) - 0x84
        x = -x if u & 0x80 else x
        v = x
        if f:
            y = (f[0] * x + f[1] * x1 + f[2] * x2 - f[3] * y1 - f[4] * y2) >> 14
            x2, x1, y2, y1 = x1, x, y1, y
            v = (y * f[5]) >> 8
        e = env - (env >> 9)
        e = max(e, abs(v))
        env = e
        v = (v * ((29000 * 256) // e if e > (29000 * 256) // gmax else gmax)) >> 8
        out.append(1250 + ((max(-32767, min(32767, v)) * 1250) >> 15))
    return out


@need_clang
def test_each_variant_plays_its_chain_twice_with_the_receiver_off():
    w = World()
    ret, said, pwm = go(w)
    assert ret == 1, said
    assert said[0] == "vc ready 30=bff1", said
    assert said[1].startswith("ARM ready name=UV21_VOICE_CUT go=PTT dtmf=-1 cue=0 wait_s="), said
    assert said[2] == "vc go", said
    run = said[:said.index("vc done late=0") + 1]
    lines = [s for s in run if s.startswith("vc n=")]
    assert [s.split()[1] for s in lines] == [f"n={n}" for n in range(1, 6)], said
    playing = [(at, v) for at, v, r30, amp in pwm if amp]
    assert all(r30 == 0 for at, v, r30, amp in pwm if amp), "the receiver on while it plays"
    for n in range(1, 6):
        at = 3 + n - 1                          # samples written after n - 1 "vc n=" lines
        v = [x for a, x in playing if a == at and x != 1250]
        want = [x for x in model(n) if x != 1250]
        assert v == want + want, (n, len(v), len(want))
        assert int(lines[n - 1].split("peak=")[1]) <= 29000
    assert said[-7:] == [said[0]] + lines + [said[-1]], said   # said again at the end
    assert w.regs == w.start_regs
    assert w.tuned == [(440_850_000, 1)]
    assert w.pb2[0][1] == 1 and w.pb2[-1][1] == 0


@need_clang
def test_a_cut_takes_out_the_bass_and_keeps_the_peaks():
    import numpy as np
    plain = np.array(model(1, 7600), float) - 1250
    cut = np.array(model(3, 7600), float) - 1250
    def lo(x):                                  # the share of the energy below 250 Hz
        e = np.abs(np.fft.rfft(x)) ** 2
        return e[: int(len(x) * 250 / 8000)].sum() / e.sum()
    assert lo(plain) > 0.3 and lo(cut) < lo(plain) / 5     # (0.40 and 0.06)
    assert abs(cut).max() <= 1250 * 29000 / 32768 + 2 and abs(plain).max() <= 1250 * 29000 / 32768 + 2


@need_clang
def test_no_ptt_no_sound_and_nothing_left_changed():
    w = World()
    ret, said, pwm = go(w, ptt_at_ms=(10**9, 10**9))
    assert ret == 0, said
    assert "vc go" not in said and said[-1] == "ARM no via=timeout"
    assert w.regs == w.start_regs and all(v == START[r] for r, v in w.writes)


@need_clang
def test_nothing_is_written_while_transmitting():
    w = World(r30=0xC1FE)
    ret, said, pwm = go(w)
    assert ret == -1 and w.writes == []
