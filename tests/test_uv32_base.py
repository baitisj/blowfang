"""radios/uv32/base: the UV-32 base in C (SURF on the shared receive core), run on the emulated
FT32F072 board of tests/test_uv32_bringup.py with what SURF needs added: an RF chip that takes
writes and answers with a level for the frequency it is tuned to, time that passes (SysTick), a
serial receiver that holds one byte and drops the rest when nobody reads it (as the real one does
with no interrupt), and keys pressed for a while. Checked: it boots and says who it is, SURF draws
and hears, the keys do what the file says, the cable's '?' and command 42 work while SURF runs,
and above all what it never does: no transmit state, no transmit path or lamp pin, no flash
register, no interrupt. Nothing here has run on a radio."""
import os
import struct
import subprocess
import sys

import pytest

unicorn = pytest.importorskip("unicorn")
from unicorn import UC_MEM_WRITE  # noqa: E402

sys.path.insert(0, os.path.dirname(__file__))
sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import test_uv32_bringup as tb  # noqa: E402
import uv21_kdh as kdh  # noqa: E402

ROOT = tb.ROOT
BIN = os.path.join(ROOT, "radios", "uv32", "build", "base.bin")
A, B, C, D, F = tb.A, tb.B, tb.C, tb.D, tb.F
SYST_CVR, U_ISR, U_ICR, U_RDR, AIRCR = tb.SYST_CVR, tb.U_ISR, tb.U_ICR, tb.U_RDR, tb.AIRCR
QUANTUM_US = 10                               # virtual time a look at SysTick costs
FLOOR = -125
# the pins the base may ever drive: the bring-up's, the receive paths, the speaker, the audio select
MAY_DRIVE = {A: {4, 9, 10, 13}, B: set(range(8, 16)), C: {0, 3, 4, 7, 10, 11, 12, 13, 14, 15}, D: set(), F: {6}}
NEVER = ((C, 1), (C, 2), (C, 6))              # the transmit paths and the transmit lamp
# keys as (row, column) of the matrix, 'direct' columns, side keys (keys.c's table)
KEY = {"3": (0, 0), "6": (0, 1), "9": (0, 2), "#": (0, 3), "2": (1, 0), "5": (1, 1), "8": (1, 2), "0": (1, 3),
       "1": (2, 0), "4": (2, 1), "7": (2, 2), "*": (2, 3), "UP": (3, 0), "DOWN": (3, 1), "P2": (3, 2), "P1": (3, 3)}
DIRECT = {"BACK": 0, "OK": 1}
SIDE = {"SIDE_UP": 0, "SIDE_DOWN": 1}
TBG = ((16 >> 3) << 11) | ((48 >> 2) << 5) | (96 >> 3)      # SURF's title bar


@pytest.fixture(scope="module")
def image():
    subprocess.run(["make", "-s", "-C", os.path.join(ROOT, "radios", "uv32"), "base"], check=True)
    return open(BIN, "rb").read()


class Radio(tb.Board):
    """signals: {hz: dBm} on the air. script: (seconds, what, arg) in time order: ("rx", bytes) the
    PC sends them at 115200 baud, ("press", name) / ("release", name) a key, ("signal", (hz, dBm))
    a carrier comes up. The run ends at
    `seconds` of the radio's own time, or at a reset."""

    def __init__(self, image, signals=None, script=(), seconds=3.0, rf_id=0x4829):
        super().__init__(image, rf_id=rf_id, idle=1 << 60)
        self.signals, self.script, self.end_us = dict(signals or {}), list(script), int(seconds * 1e6)
        self.now_us, self.cvr = 0, 0xFFFFFF
        self.arrivals, self.holding, self.overrun, self.dropped = [], None, False, 0
        self.rf_writes, self.rf_wbits, self.tunes = [], [], []
        self.speaker, self.rx_ids = [], []

    # ---- time, and what happens at a time ----

    def scs(self, uc, access, addr, size, value, ud):
        if access != UC_MEM_WRITE and addr == SYST_CVR:
            self.now_us += QUANTUM_US
            self.cvr = (self.cvr - 96 * QUANTUM_US) & 0xFFFFFF
            uc.mem_write(addr, struct.pack("<I", self.cvr))
            while self.script and self.script[0][0] * 1e6 <= self.now_us:
                t, what, arg = self.script.pop(0)
                if what == "signal":
                    self.signals[arg[0]] = arg[1]
                elif what == "rx":
                    start = max(self.now_us, self.arrivals[-1][0] if self.arrivals else 0)
                    self.arrivals += [(start + 87 * (i + 1), b) for i, b in enumerate(arg)]
                else:
                    self.key(arg, what == "press")
            if self.now_us >= self.end_us:
                uc.emu_stop()
            return
        super().scs(uc, access, addr, size, value, ud)

    def key(self, name, down):
        for table, held in ((KEY, self.keys), (DIRECT, self.direct), (SIDE, self.side)):
            if name in table:
                (held.add if down else held.discard)(table[name])

    # ---- the serial receiver: one byte held, the rest dropped until it is read ----

    def uart_take(self):
        while self.arrivals and self.arrivals[0][0] <= self.now_us:
            _, b = self.arrivals.pop(0)
            if self.holding is None:
                self.holding = b
            else:
                self.overrun, self.dropped = True, self.dropped + 1

    def mmio(self, uc, access, addr, size, value, ud):
        put = lambda v: uc.mem_write(addr, struct.pack("<I", v)[:size])  # noqa: E731
        if addr == U_ISR and access != UC_MEM_WRITE:
            self.uart_take()
            put(0xC0 | (0x20 if self.holding is not None else 0) | (0x08 if self.overrun else 0))
        elif addr == U_RDR and access != UC_MEM_WRITE:
            put(self.holding or 0)
            self.holding = None
        elif addr == U_ICR and access == UC_MEM_WRITE:
            if value & 8:
                self.overrun = False
        else:
            super().mmio(uc, access, addr, size, value, ud)

    # ---- the RF chip: writes kept, the level by the frequency it is tuned to ----

    def level(self, port, bit):
        if (port, bit) == (A, 13):
            return 1
        return super().level(port, bit)

    def rssi(self):
        hz = (self.rf[0x39] << 16 | self.rf[0x38]) * 10
        dbm = max([FLOOR + (hz // 25000) % 3] + [d for f, d in self.signals.items() if abs(f - hz) <= 6000])
        return (dbm + 174) * 2

    def rf_edge(self, rose, fell):
        if fell(C, 15):
            self.rf_wbits = []
        if self.out(C, 15) == 0 and rose(C, 13):
            n = len(self.rf_bits)
            if n == 7:                           # the address byte completes on this edge
                addr = int("".join(str(b or 0) for b in self.rf_bits + [self.out(C, 14)]), 2)
                if addr == 0x80 | 0x67:
                    self.rf[0x67] = self.rssi()
            if n >= 8 and not self.rf_addrs[-1] & 0x80:
                self.rf_wbits.append(self.out(C, 14) or 0)
                if len(self.rf_wbits) == 16:
                    reg, v = self.rf_addrs[-1], int("".join(map(str, self.rf_wbits)), 2)
                    self.rf_writes.append((reg, v))
                    if reg != 0:
                        self.rf[reg] = v
                    if reg == 0x39:
                        self.tunes.append((self.rf[0x39] << 16 | self.rf[0x38]) * 10)
                        self.rx_ids.append((self.out(C, 0), self.out(C, 3)))
        super().rf_edge(rose, fell)

    def gpio_write(self, port, off, value):
        # the panel's bus is most of what the image does (data on port B, then WR low and high on
        # PC12), so those three writes take a short way; it does what the board model would
        if off == tb.BSRR and port == B:
            self.odr[B] = (self.odr[B] | (value & 0xFFFF)) & ~(value >> 16) & 0xFFFF
            return
        if port == C and value == 1 << 12 and off in (tb.BSRR, tb.BRR):
            rise = off == tb.BSRR and not self.odr[C] & 0x1000
            self.odr[C] = self.odr[C] | 0x1000 if off == tb.BSRR else self.odr[C] & ~0x1000
            if rise and not self.odr[C] & 0x400 and (self.moder[C] >> 20) & 3 == 1:
                self.lcd_fast()
            return
        before = self.out(C, 4)
        super().gpio_write(port, off, value)
        if port == C and self.out(C, 4) != before:
            self.speaker.append((self.now_us, self.out(C, 4)))

    def lcd_fast(self):
        if (self.moder[B] >> 16) & 0xFFFF != 0x5555 or (self.moder[C] >> 22) & 3 != 1:
            return self.lcd_byte()                # a line not driven: the board model says so
        v = self.odr[B] >> 8
        if self.lcd_cmd == 0x2C and self.odr[C] & 0x800:             # a pixel's byte
            if self.lcd_args:
                x0, x1, y0, y1 = self.win
                wdt = x1 - x0 + 1
                self.fb[(x0 + self.pos % wdt, y0 + self.pos // wdt)] = self.lcd_args[0] << 8 | v
                self.pos += 1
                self.lcd_args = []
            else:
                self.lcd_args.append(v)
            return
        self.lcd_byte()

    # ---- what was drawn ----

    def px(self, x, y):
        return self.fb.get((x, y))

    def colours(self, x0, y0, w, h):
        return {self.fb.get((x, y)) for y in range(y0, y0 + h) for x in range(x0, x0 + w)}

    def png(self, path):
        from PIL import Image
        im = Image.new("RGB", (240, 320))
        for (x, y), c in self.fb.items():
            if x < 240 and y < 320:
                im.putpixel((x, y), ((c >> 11) << 3, ((c >> 5) & 63) << 2, (c & 31) << 3))
        im.save(path)


def said(r, start):
    return [ln for ln in r.uart.decode("latin-1").splitlines() if ln.startswith(start) and "surf ram" not in ln]


@pytest.fixture(scope="module")
def quiet(image):
    """ten seconds of an empty band, then '?' from the cable"""
    r = Radio(image, script=[(10.5, "rx", b"?")], seconds=11.5)
    r.run()
    return r


def test_it_fits_and_starts_like_an_app(image):
    sp, pc = struct.unpack_from("<II", image, 0)
    assert len(image) <= 0x1E000
    assert sp & 0x2FFE0000 == 0x20000000, "the bootloader's app check"
    assert sp == 0x20001000 and 0x08001000 < pc < 0x08001000 + len(image) and pc & 1
    for word in (0x40022004, 0x40022008, 0x40022010, 0x40022014):   # FLASH_KEYR / OPTKEYR / CR / AR
        assert struct.pack("<I", word) not in image
    sizes = subprocess.run(["llvm-size", "-A", os.path.join(ROOT, "radios", "uv32", "build", "base.elf")],
                           capture_output=True, text=True, check=True).stdout
    used = {ln.split()[0]: (int(ln.split()[1]), int(ln.split()[2])) for ln in sizes.splitlines()
            if ln.startswith((".data", ".bss"))}
    for size, addr in used.values():                                # clear of the bootloader's jump table
        assert addr >= 0x20001010 and addr + size <= 0x20004000


def test_it_boots_and_says_who_it_is(quiet):
    r = quiet
    assert r.reset is None and not r.problems
    text = r.uart.decode("latin-1")
    lines = text.splitlines()
    assert lines[0].startswith("blowfang uv32 base 1 build=")
    assert "clock mhz=96 rx_only=1 interrupts=0 nor=asleep" in lines[1]
    assert said(r, "rf") == ["rf id=4829 start=4829 xtal=8"] and "boot done" in lines
    assert said(r, "surf ")[0].startswith("surf 70cm 439.500")
    # what tools/uv21_kdh.py identify looks for: at boot, in the alive line, and when asked with '?'
    assert kdh.our_image(lines[0].encode())[0] == "uv32"
    alive = said(r, "blowfang uv32 base 1 alive")
    assert len(alive) == 1 and kdh.our_image(alive[0].encode()) == ("uv32", "blowfang uv32 base 1")
    assert int(tb.kv(alive[0][len("blowfang uv32 base 1 "):])["stk"], 16) > 0x800   # stack never touched
    assert lines[-1].startswith("blowfang uv32 base 1 build=")      # the answer to '?'
    assert len(said(r, "blowfang uv32 base 1 build=")) == 2


def test_what_it_never_does(quiet):
    r = quiet
    for port, bits in r.drove.items():
        assert bits <= MAY_DRIVE[port], f"port {port}: drove {sorted(bits - MAY_DRIVE[port])}"
    for port, bit in NEVER:
        assert r.out(port, bit) is None and bit not in r.drove[port]
    assert r.nor_cmds == [] and r.out(A, 8) is None                 # the SPI flash is left asleep
    # the RF chip: the PA only ever off, the receiver's states only, no transmit switch on its GPIOs
    assert {v for reg, v in r.rf_writes if reg == 0x36} == {0x0022}
    assert {v for reg, v in r.rf_writes if reg == 0x30} <= {0x0000, 0x0200, 0xBFF1}
    assert all(not v & 0x001C for reg, v in r.rf_writes if reg == 0x33)
    assert not any(a & 0x80 == 0 and a & 0x7F == 0x50 for a in r.rf_addrs)   # (no transmit audio set-up)


def test_the_chip_is_started_by_its_id(image, quiet):
    start = [w for w in quiet.rf_writes[:70]]
    assert start[:3] == [(0x00, 0x8000), (0x00, 0x0000), (0x37, 0x9D1F)]
    assert (0x3F, 0x0000) in start
    r = Radio(image, rf_id=0x4819, seconds=1.0)                     # no words for a 4819 yet: it says so
    r.run()
    assert said(r, "rf") == ["rf id=4819 start=none xtal=8"]
    assert (0x37, 0x9D1F) not in r.rf_writes and r.rf_writes[0][0] != 0x00


def test_surf_sweeps_the_band_on_the_right_path(quiet):
    r = quiet
    assert len(r.tunes) > 200
    assert min(r.tunes) > 430_000_000 and max(r.tunes) < 450_000_000
    assert set(r.rx_ids) == {(0, 1)}                                # UHF: PC3 high, PC0 low
    assert all(level == 0 for _, level in r.speaker), "nothing to hear: the amplifier stays off"


def test_the_screen(quiet, tmp_path):
    r = quiet
    assert set(r.fb) == {(x, y) for x in range(240) for y in range(320)}   # every dot written, none outside
    assert TBG in r.colours(0, 0, 240, 12) and 0xFFFF in r.colours(0, 0, 240, 12)   # the title, text on it
    assert 0xFFFF in r.colours(2, 14, 100, 22)                      # the frequency, 10x20
    strip = r.colours(101, 42, 136, 252)                            # the history strip: sweeps of an
    assert 0x0065 in strip and strip <= {0x0065, 0x00E9, 0x0841}    # empty band, the rest none yet
    assert r.colours(99, 42, 1, 252) == {((40 >> 3) << 11) | ((40 >> 2) << 5) | (40 >> 3)}   # the divider
    out = os.environ.get("UV32_SCREEN_PNG")
    if out:
        r.png(out)


def test_a_signal_shows_and_plays(image):
    hz = 439_500_000                                                # SURF's middle at start
    r = Radio(image, signals={hz: -70, 441_000_000: -80}, seconds=8.0)
    r.run()
    assert not r.problems
    # the squelch opens and the amplifier comes on. It stays on but for SURF's own looks away: the
    # wake channel every 1.5 s (a few tens of ms) and the full sweep every 5 s (about a second)
    spans = [(t0, t1) for (t0, on), (t1, _) in zip(r.speaker, r.speaker[1:] + [(r.now_us, 0)]) if on]
    assert spans and max(t1 - t0 for t0, t1 in spans) >= 1_200_000, "the squelch opened: amplifier on"
    first = min(t0 for t0, t1 in spans if t1 - t0 >= 1_200_000)
    assert sum(t1 - t0 for t0, t1 in spans if t0 >= first) >= 0.7 * (r.now_us - first)
    assert r.out(C, 7) == r.speaker[-1][1]                          # and the receive lamp with it
    assert (0x47, 0x6140) in r.rf_writes                            # FM audio on
    mid = 42 + 4 * 31                                               # the middle bin's rows
    bar = r.colours(37, mid, 60, 4) - {0}
    assert bar, "a bar on the middle bin"
    assert r.colours(37, 42 + 4 * 5, 60, 4) <= {0, 0xFFFF} | r.colours(37, 42 + 4 * 6, 60, 4)


def test_the_keys(image):
    script = [(2.0, "press", "OK"), (2.2, "release", "OK"),         # MENU: say the bar's frequency
              (2.6, "press", "UP"), (2.7, "release", "UP"),
              (3.2, "press", "OK"), (3.4, "release", "OK"),
              (3.8, "press", "*"), (4.0, "release", "*"),
              (4.4, "press", "P1"), (4.6, "release", "P1"),        # the next band
              (5.2, "press", "DOWN"), (6.4, "release", "DOWN"),     # held: repeats
              (7.0, "press", "OK"), (7.2, "release", "OK"),
              (7.6, "press", "5"), (7.6, "press", "6"), (7.9, "release", "5"), (7.9, "release", "6"),
              # a second key brushed while one is held: the first is not taken twice
              (8.4, "press", "*"), (8.7, "press", "5"), (8.9, "release", "5"), (9.2, "release", "*"),
              # OK let go as * goes down, with no scan between that sees no key: both count
              (9.8, "press", "OK"), (10.0, "release", "OK"), (10.0, "press", "*"), (10.2, "release", "*")]
    r = Radio(image, script=script, seconds=10.8)
    r.run()
    assert not r.problems and r.reset is None
    sel = said(r, "sel ")
    assert sel[0].startswith("sel 439.5000") and sel[1].startswith("sel 439.5250")
    assert "mode SQL+W" in said(r, "mode ")
    gmrs = float(sel[2].split()[1])                                 # P1 went to the next band
    assert 465.1375 - 0.0125 * 12 <= gmrs <= 465.1375 - 0.0125 * 5  # one press, then repeats
    assert len(sel) == 4                                            # two keys at once did nothing
    assert said(r, "mode ") == ["mode SQL+W", "mode MON-W", "mode MON+W"]


def test_the_cable_while_surf_runs(image):
    """a waiting kdh.probe sends command 42 every 50 ms: the base resets within a few of them,
    though its polls come late and its receiver drops most of each frame"""
    frame = bytes(kdh.kdh_frame(kdh.CMD_BOOT, 0))
    script = [(2.0 + 0.05 * i, "rx", frame) for i in range(20)]
    r = Radio(image, script=script, seconds=4.0)
    r.run()
    assert r.reset == 0x05FA0004
    assert r.now_us < 2.5e6, "within ten frames"
    assert r.dropped > 0, "the test means little unless bytes were lost"
    assert said(r, "bootloader: command 42 seen, resetting")
    r = Radio(image, script=[(2.0, "rx", b"\xAA"), (2.5, "rx", b"T\x42")], seconds=3.2)   # not a frame
    r.run()
    assert r.reset is None


def test_the_cw_wake(image):
    """a carrier comes up on the bench's wake channel, off the screen: SURF's looks there hear it"""
    r = Radio(image, script=[(3.0, "signal", (440_850_000, -50))], seconds=7.0)
    r.run()
    assert not r.problems
    wake = said(r, "uv32 wake")
    assert wake and tb.kv(wake[0])["hz"] == f"{440_850_000:08x}"
    assert 440_850_000 in r.tunes
