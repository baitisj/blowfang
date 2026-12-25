"""radios/uv21/base/tx.c: the UV-21 Pro's transmitter for RAM modules (um_api_t level 2) and the
gate every RF write passes, on the C base in test_uv21_port.py's emulated AT32F421 with a chip
that keeps its registers.

What must hold (Jeff 2026-12-25, "Also let it transmit"): it keys only on the frequency tuned
last and only from 430.010 to 449.990 MHz; the PA word is the factory's low-power byte held to
TX_PA_CAP with the low-power gain, or the PA off with no calibration; a low battery keeps the PA
off by refusing; the keying sequence is the stock order and only GPIO2 (the UHF switch) is ever
driven; while keyed a module's writes to the state, GPIO, PA, frequency and deviation registers
are refused and the tone generator's are not; the mic bit comes on only through the mic open, on
70 cm; the time limit keys down; the first key-up starts the watchdog deadman; tx_off puts the
receiver back; not keyed, every write is the receive-only gate's as before.
SPDX-License-Identifier: MIT"""
import os
import re
import struct
import sys

import pytest

pytest.importorskip("unicorn")
from unicorn import UC_HOOK_MEM_WRITE  # noqa: E402
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1,  # noqa: E402
                               UC_ARM_REG_SP)
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import test_uv21_bringup as bu  # noqa: E402
import test_uv21_port as tp  # noqa: E402
from test_uv21_base import nor_fixture  # noqa: E402
from sim.uv21 import equiv  # noqa: E402

STATE_TX = 0xC3FA
PA_OFF = 0x0022
WDT = 0x40003000


@pytest.fixture(scope="module")
def built():
    c = equiv.image_c(key=None)
    assert c is not None
    return c


class TxPort(tp.Port):
    """the C base with an RF chip that keeps what is written (register 0 reads 0x4829), a battery
    reading of our choosing on ADC channel 1, and the watchdog's writes recorded"""

    def __init__(self, image, syms, batt=3000):
        super().__init__(image, syms)
        self.regs = {}
        self.batt = batt
        self.wdt = []
        self.mu.hook_add(UC_HOOK_MEM_WRITE, self.wdt_w, begin=WDT, end=WDT + 0x0F)

    def wdt_w(self, uc, access, addr, size, value, ud):
        self.wdt.append((addr - WDT, value))

    def rf(self, lv, rise, fall):
        if bu.RF_SCN in rise and self.rf_txn is not None:
            t = self.rf_txn
            if t["addr"] is not None and not t["addr"] & 0x80 and len(t["out"]) >= 24:
                self.regs[t["addr"] & 0x7F] = int("".join(map(str, t["out"][8:24])), 2)
        if bu.RF_SCN in fall:
            self.rf_txn = {"out": [], "addr": None}
        if bu.RF_SCN in rise and self.rf_txn is not None:
            self.rf_log.append(self.rf_txn)
            self.rf_txn = None
        t = self.rf_txn
        if t is None or bu.RF_SCK not in rise:
            return
        if self.pins.mode(*bu.RF_SDA) == 1:
            t["out"].append(lv[bu.RF_SDA])
            if len(t["out"]) == 8:
                t["addr"] = int("".join(map(str, t["out"])), 2)
                a = t["addr"] & 0x7F
                v = 0x4829 if a == 0 else self.regs.get(a, 0)
                self.rf_bits = [(v >> (15 - i)) & 1 for i in range(16)]
        else:
            self.ext[bu.RF_SDA] = self.rf_bits.pop(0) if self.rf_bits else 1

    def mmio(self, uc, access, addr, size, value, ud):
        super().mmio(uc, access, addr, size, value, ud)
        if addr == 0x4001244C and self.adc_osq3 == 1:
            uc.mem_write(addr, struct.pack("<I", self.batt))

    def call(self, fn, *args):
        """fn(args): its return value (R0) and the RF writes it made"""
        n = len(self.rf_log)
        sp = self.mu.reg_read(UC_ARM_REG_SP) - 64
        for reg, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1), args):
            self.mu.reg_write(reg, v & 0xFFFFFFFF)
        self.mu.reg_write(UC_ARM_REG_SP, sp)
        self.mu.reg_write(UC_ARM_REG_LR, 0x08001001)
        self.mu.emu_start(self.syms[fn] | 1, 0x08001000, count=20_000_000)
        self.mu.reg_write(UC_ARM_REG_SP, sp + 64)
        r0 = self.mu.reg_read(UC_ARM_REG_R0)
        w = [(t["addr"] & 0x7F, int("".join(map(str, t["out"][8:24])), 2)) for t in self.rf_log[n:]
             if t["addr"] is not None and not t["addr"] & 0x80 and len(t["out"]) >= 24]
        return (r0 - (1 << 32) if r0 & 0x80000000 else r0), w


def radio(built, calibrated=True, batt=3000, hz=440_850_000):
    r = TxPort(*built, batt=batt)
    if calibrated:
        nor = nor_fixture()
        nor[0xF080] = bytes([146] * 5 + [166] * 8)      # the UV-21's low-power UHF row
        for a, d in nor.items():
            r.nor_mem[a:a + len(d)] = d
    out = r.run(until="boot done\r\n", limit=50_000_000)
    assert "boot done" in out, out[-300:]
    if hz:
        r.call("bk_tune", hz, 1)
    return r


@pytest.mark.parametrize("hz", [430_000_000, 430_005_000, 449_995_000, 450_000_000, 446_000_000 - 20_000_000,
                                145_750_000, 223_440_000, 462_000_000])
def test_it_keys_only_inside_70_cm(built, hz):
    r = radio(built, hz=hz)
    ret, w = r.call("tx_on", 5000)
    assert ret == -1 and not w and r.call("tx_keyed")[0] == 0


def test_it_never_keys_before_a_tune(built):
    r = radio(built, hz=0)
    assert r.call("tx_on", 5000) == (-1, [])


def test_a_key_up_is_the_stock_order_at_the_factorys_low_power(built):
    r = radio(built)
    ret, w = r.call("tx_on", 5000)
    assert ret == 0, w
    regs = [a for a, _ in w]
    assert w[0] == (0x36, PA_OFF) and w[1] == (0x30, 0)
    assert regs.index(0x37) < regs.index(0x38) < regs.index(0x30, 2)
    assert (0x37, 0x9D1F) in w and (0x70, 0) in w and (0x51, 0) in w
    i = w.index((0x30, 0x0200))
    assert w[i + 1] == (0x30, STATE_TX)
    assert w[i + 2] == (0x36, 146 << 8 | 0xD7)
    assert w[i + 3][0] == 0x33 and w[i + 3][1] & 0x0404 == 0x0004 and not w[i + 3][1] & 0x0018
    assert r.call("tx_pa_word")[0] == 146 << 8 | 0xD7
    assert all(not (v & 0x0018) for a, v in w if a == 0x33)       # GPIO3/4 never driven


def test_the_cap_holds_whatever_the_table_says(built):
    r = TxPort(*built)
    nor = nor_fixture()
    nor[0xF000] = bytes([250] * 13)
    nor[0xF080] = bytes([240] * 13)
    for a, d in nor.items():
        r.nor_mem[a:a + len(d)] = d
    r.run(until="boot done\r\n", limit=50_000_000)
    r.call("bk_tune", 440_850_000, 1)
    assert r.call("tx_on", 5000)[0] == 0
    assert r.regs[0x36] >> 8 == 150


def test_no_calibration_keys_with_the_pa_off(built):
    r = radio(built, calibrated=False)
    ret, w = r.call("tx_on", 5000)
    assert ret == 0
    assert all(v == PA_OFF for a, v in w if a == 0x36)
    assert all(not (v & 0x001C) for a, v in w if a == 0x33)
    assert r.call("tx_pa", 1)[0] == 0 and r.regs[0x36] == PA_OFF


def test_a_low_battery_refuses_before_anything_moves(built):
    r = radio(built, batt=132 << 4)                    # at the second threshold
    assert r.call("tx_on", 5000) == (-3, [])
    r = radio(built, batt=133 << 4 | 15)
    assert r.call("tx_on", 5000)[0] == 0


@pytest.mark.parametrize("reg", [0x00, 0x30, 0x33, 0x36, 0x37, 0x38, 0x39, 0x40, 0xB6])
def test_while_keyed_a_modules_dangerous_writes_are_refused(built, reg):
    r = radio(built)
    assert r.call("tx_on", 5000)[0] == 0
    assert r.call("bk_write_reg", reg, 0xFFFF)[1] == []
    assert r.call("bk_tx_gate", reg, 0xFFFF)[0] == -1


def test_while_keyed_the_tone_generator_is_the_modules(built):
    r = radio(built)
    assert r.call("tx_on", 5000)[0] == 0
    assert r.call("bk_write_reg", 0x71, 0x1234)[1] == [(0x71, 0x1234)]
    assert r.call("bk_write_reg", 0x70, 0x80C0)[1] == [(0x70, 0x80C0)]


def test_not_keyed_the_receive_only_gate_is_as_before(built):
    r = radio(built)
    assert r.call("bk_write_reg", 0x36, 0xFFFF)[1] == [(0x36, PA_OFF)]
    assert r.call("bk_write_reg", 0x30, 0xBFFF)[1] == [(0x30, 0xBFF1)]
    assert r.call("bk_write_reg", 0x33, 0xFF1C)[1] == [(0x33, 0xFF00)]


def test_tx_pa_keys_the_pa_and_its_switch_together(built):
    r = radio(built)
    assert r.call("tx_pa", 1)[0] == -1                 # not keyed
    assert r.call("tx_on", 5000)[0] == 0
    _, w = r.call("tx_pa", 0)
    assert w[0] == (0x36, PA_OFF) and w[1][0] == 0x33 and w[1][1] & 0x0404 == 0x0400
    _, w = r.call("tx_pa", 1)
    assert w[0] == (0x36, 146 << 8 | 0xD7) and w[1][1] & 0x0404 == 0x0004


def test_tx_off_puts_the_receiver_back(built):
    r = radio(built)
    before = dict(r.regs)
    assert r.call("tx_on", 5000)[0] == 0
    _, w = r.call("tx_off")
    assert w[0] == (0x36, PA_OFF) and w[1] == (0x30, 0)
    assert r.regs[0x36] == PA_OFF and not r.regs[0x33] & 0x001C
    assert r.regs[0x30] == before[0x30] and r.regs[0x38] == before[0x38]
    assert r.regs[0x40] == before.get(0x40, 0) and r.regs[0x37] == 0x9F1F
    assert r.call("tx_keyed")[0] == 0
    assert r.call("bk_write_reg", 0x36, 0xFFFF)[1] == [(0x36, PA_OFF)]


def test_the_time_limit_keys_down(built):
    r = radio(built)
    assert r.call("tx_on", 30_000)[0] == 0              # asks 30 s: held to 15
    r.tmr_step = 10_000                                 # each clock read: 1 s
    polls = 0
    while r.call("tx_poll")[0] == 1:
        polls += 1
        assert polls < 20
    assert 13 <= polls <= 15 and r.regs[0x36] == PA_OFF


def test_the_first_key_up_starts_the_deadman_and_only_unkeyed_clock_reads_reload_it(built):
    r = radio(built)
    assert not r.wdt
    assert r.call("tx_on", 5000)[0] == 0
    assert (0x00, 0x5555) in r.wdt and (0x04, 6) in r.wdt and (0x08, 0xFFF) in r.wdt
    assert r.wdt[-1] == (0x00, 0xCCCC)
    n = len(r.wdt)
    r.call("uptime_ticks")
    assert len(r.wdt) == n                             # keyed: nothing reloads it
    r.call("tx_off")
    r.wdt.clear()
    r.call("uptime_ticks")
    assert r.wdt == [(0x00, 0xAAAA)]


def test_the_mic_comes_on_only_keyed_and_goes_off_with_the_key(built):
    r = radio(built)
    assert r.call("tx_mic_open")[0] == -1              # not keyed
    assert r.call("tx_on", 5000)[0] == 0
    r34 = r.regs.get(0x34, 0)
    ret, w = r.call("tx_mic_open")
    assert ret == 1
    assert r.regs[0x30] == STATE_TX | 0x0004 and r.regs[0x34] & 15 == 12 and not r.regs[0x33] & 0x0100
    _, w = r.call("tx_off")
    assert r.regs[0x34] == r34 and r.regs[0x33] & 0x0100 and not r.regs[0x30] & 0x000E


def test_txcheck_keys_ids_and_reads_the_mic_on_the_emulated_board():
    """radios/uv21/mod/txcheck.c, signed and uploaded to the level-2 base on sim/uv21's board:
    one key-up on 440.850 with the CW ID first and last, the mic open and read with the PA off
    and on, closed, keyed down; every RF write the board saw keeps GPIO3/4 off and REG_36 at the
    idle word or the low-power word"""
    import test_uv21_mod as tm
    from modem import uv21mod
    from sim.uv21.board import KEY, build, signed
    b = tm.radio(build(key=KEY))
    img = signed(uv21mod.build(os.path.join(tm.MOD, "txcheck.c"), ["UNIT_US=2000", "SETTLE_MS=10"]))
    ret, out = tm.upload(b, img)
    assert "tc start level=2 hz=440850000" in out, out[-600:]
    assert "tc on=0" in out and "tc open=1" in out and "tc close keyed=1" in out, out[-600:]
    assert "tc off n=4096" in out and "tc on n=4096" in out, out[-600:]
    assert ret in (0x21, 1)
    for reg, v in b.tx_watch:
        if reg == 0x36:
            assert v == PA_OFF or v & 0xFF == 0xD7 and v >> 8 <= 150, hex(v)
        if reg == 0x33:
            assert not v & 0x0018, hex(v)
    assert b.regs[0x36] == PA_OFF
    assert not (b.regs[0x30] & 0x00F0 and b.regs[0x30] & 0x000E)


def test_mictones_arms_waits_for_one_key_and_hears_the_tones():
    """radios/uv21/mod/mictones.c, the cable-out tone take, on sim/uv21's board: it arms (the ARM
    ready line, nothing keyed while it waits), a key pressed and let go is the go, then each key-up
    stays inside 70 cm at the idle or low-power PA word, and the Goertzel bins hear the two tones
    a first-order sigma-delta stream on PB1 carries (1 kHz at -10.5 dB, 300 Hz at -14 dB of full
    scale) at their levels, though the reader's samples come at 6,900 a second, not 8,000 (the radio measured 6,926), and
    well above the bins between them; a key after the take ends it with the results said again"""
    import math
    import test_uv21_mod as tm
    from unicorn import UC_HOOK_MEM_READ
    FS, CYCCNT = 6900, 0xE0001004
    from modem import uv21mod
    from sim.uv21.board import KEY, UV21Board, build, signed
    from test_uv21_surf import until

    class MicBoard(UV21Board):
        """PB1 the mic converter's stream, timed by the reads: the base reads it mic_per times a
        sample, and here those reads come at FS samples a second, not the 8,000 the base aims
        for (the emulator's clock stands still while it reads, so the cycle counter follows the
        reads too)"""
        reads = 0
        acc = 0.0

        def per(self):
            return struct.unpack("<I", self.mu.mem_read(self.syms["mic_per"], 4))[0] or 16

        def cyccnt(self, uc, access, addr, size, value, ud):
            uc.mem_write(CYCCNT, struct.pack("<I", int(self.reads * 120e6 / (self.per() * FS)) & 0xFFFFFFFF))

        def level(self, port, bit):
            if (port, bit) != (bu.B, 1):
                return super().level(port, bit)
            t = self.reads / (self.per() * FS)
            self.reads += 1
            u = 0.3 * math.sin(2 * math.pi * 1000 * t) + 0.2 * math.sin(2 * math.pi * 300 * t)
            y = 1.0 if self.acc >= 0 else -1.0
            self.acc += u - y
            return 1 if y > 0 else 0

    b = MicBoard(*build(key=KEY), band=[tm.Station("a", 439_500_000, -70)])
    b.mu.hook_add(UC_HOOK_MEM_READ, b.cyccnt, begin=CYCCNT, end=CYCCNT + 3)
    b.run(until="boot done", limit=300_000_000)
    b.ext[(bu.A, 10)] = 1                                # PTT up (the cable's idle line)
    img = signed(uv21mod.build(os.path.join(tm.MOD, "mictones.c"),
                               ["UNIT_US=2000", "SETTLE_MS=10", "KU_N=2", "BLK_ID=1", "BLK=1", "GAP_MS=100",
                                "WAIT_S=600", "DONE_S=120"]))
    lines = uv21mod.lines(img)
    for ln in lines[:-1]:
        assert tm.send(b, ln)[0].startswith("um ok")
    got, out = tm.send(b, lines[-1])
    assert got == "um run"
    m, more = until(b, r"ARM ready name=UV21_MIC_TONES go=ANY[^\r\n]*\r?\n", 10)
    out += more
    assert m, out[-400:]
    n_watch = len(b.tx_watch)
    m, more = until(b, r"ARM go|um end", 2, chunk=20_000)  # no go on its own
    out += more
    assert not m, out[-400:]
    assert not m and not [w for w in b.tx_watch[n_watch:] if w[0] == 0x30 and w[1] & 0x0002]
    b.tap("5", 0.15)
    m, more = until(b, r"mt done ku=2 blocks=2", 120)
    out += more
    assert m, out[-800:]
    assert "ARM go via=key" in out
    b.tap("5", 0.15)
    m, more = until(b, r"um end ([0-9a-f]{8})", 30)
    out += more
    assert m and int(m.group(1), 16) == 0x77, out[-800:]
    for reg, v in b.tx_watch:
        if reg == 0x36:
            assert v == PA_OFF or v & 0xFF == 0xD7 and v >> 8 <= 150, hex(v)
    tone = re.findall(r"mt tone 200=(\S+) 300=(\S+) 450=(\S+) 700=(\S+) 1000=(\S+)", out)[-1]
    ref = re.findall(r"mt ref 275=(\S+) 425=(\S+) 625=(\S+) 875=(\S+) 1525=(\S+)", out)[-1]
    t = dict(zip((200, 300, 450, 700, 1000), map(float, tone)))
    assert re.findall(r"mt ku=1 rest=\S+ ac=\S+ n=1600 fs=(\d+)", out)[-1] in ("6899", "6900", "6901"), out[-800:]
    assert abs(t[1000] - 20 * math.log10(0.3)) < 1.0 and abs(t[300] - 20 * math.log10(0.2)) < 1.0, (tone, ref)
    assert max(map(float, ref)) < t[300] - 30, (tone, ref)
