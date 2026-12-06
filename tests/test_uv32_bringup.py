"""radios/uv32/bringup: the UV-32 bring-up image, run in an emulated FT32F072 board (Unicorn;
STM32F0-style registers and the pins of the WaveX project's hardware notes): a BK4829 on its 3-wire
bus, the SPI flash asleep on its bit-banged pins, the parallel ST7789 panel, the key matrix on the
panel's data lines, and the serial port as the bootloader leaves it. Checked: what it reports, what
it draws, and above all what it never does: no RF register write, no flash register, no SPI flash
command but wake / ID / sleep, no pin driven outside board.h's list, no interrupt enabled."""
import os
import struct
import subprocess

import pytest

unicorn = pytest.importorskip("unicorn")
from unicorn import UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc  # noqa: E402,E501
from unicorn.arm_const import UC_ARM_REG_SP  # noqa: E402

ROOT = os.path.join(os.path.dirname(__file__), "..")
BIN = os.path.join(ROOT, "radios", "uv32", "build", "bringup.bin")
A, B, C, D, F = 0, 1, 2, 3, 5
GPIO = 0x48000000
MODER, PUPDR, IDR, ODR, BSRR, BRR = 0x00, 0x0C, 0x10, 0x14, 0x18, 0x28
RCC_CR, RCC_CFGR, RCC_AHBENR, RCC_APB2ENR = 0x40021000, 0x40021004, 0x40021014, 0x40021018
U_CR1, U_BRR, U_ISR, U_ICR, U_RDR, U_TDR = 0x40013800, 0x4001380C, 0x4001381C, 0x40013820, 0x40013824, 0x40013828
ADC_ISR, ADC_CR, ADC_CHSELR, ADC_DR = 0x40012400, 0x40012408, 0x40012428, 0x40012440
SYST_CSR, SYST_CVR, AIRCR = 0xE000E010, 0xE000E018, 0xE000ED0C
FLASH_REGS = range(0x40022000, 0x40022400)
BREAK = -1                                    # in rx: PTT pressed (a break on the receive line)
# the pins the image may ever drive (output or alternate function), per board.h
MAY_DRIVE = {A: {4, 5, 7, 8, 9, 10, 15}, B: set(range(8, 16)), C: {7, 10, 11, 12, 13, 14, 15}, D: set(), F: {6}}
ROWS, COLS = (12, 13, 14, 15), (2, 3, 4, 5)   # port B
RED, GREEN, BLUE, WHITE = 0xF800, 0x07E0, 0x001F, 0xFFFF


@pytest.fixture(scope="module")
def image():
    subprocess.run(["make", "-s", "-C", os.path.join(ROOT, "radios", "uv32")], check=True)
    return open(BIN, "rb").read()


class Board:
    """rx: bytes (or BREAK) the PC sends once the image is in its loop. keys: (row, column) pairs
    held down; direct: columns grounded by OK / Back; side: side keys held (0 = PD2, 1 = PF7).
    uart_on=False: the bootloader left the serial port off. adc=False: the converter never
    answers. needs_pa15 / chip as in the dumper's test. The run ends after `idle` polls of an
    empty receive line, or at a reset."""

    def __init__(self, image, rx=(), keys=(), direct=(), side=(), uart_on=True, adc=True, chip=True,
                 needs_pa15=False, rf_id=0x4829, idle=2500):
        self.rx, self.keys, self.direct, self.side = list(rx), set(keys), set(direct), set(side)
        self.adc, self.chip, self.needs_pa15, self.idle_max = adc, chip, needs_pa15, idle
        self.rf = [(i * 0x0101) & 0xFFFF for i in range(128)]
        self.rf[0] = rf_id
        self.uart, self.reset, self.idle, self.t = bytearray(), None, 0, 0xFFFFFF
        self.moder = {p: 0 for p in (A, B, C, D, F)}
        self.moder[A] = 0x28280000 if uart_on else 0x28000000    # PA9/PA10 serial, PA13/PA14 SWD
        self.odr = {p: 0 for p in self.moder}
        self.drove = {p: set() for p in self.moder}
        self.problems = []
        self.rf_bits, self.rf_out, self.rf_addrs = [], [], []
        self.nor_in, self.nor_out, self.nor_cmds, self.nor_frame = [], [], [], []
        self.nor_miso, self.awake, self.pa15_seen = 1, False, False
        self.lcd_cmds, self.lcd_cmd, self.lcd_args, self.win, self.pos = [], None, [], [0, 0, 0, 0], 0
        self.fb = {}
        self.adc_on, self.adc_eoc, self.adc_ch = False, False, 0
        flash = bytearray(b"\xff" * 0x20000)
        flash[0x1000:0x1000 + len(image)] = image
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        mu.mem_map(0x08000000, 0x20000)
        mu.mem_write(0x08000000, bytes(flash))
        mu.mem_map(0x20000000, 0x4000)
        mu.mem_map(0x40000000, 0x30000)
        mu.mem_map(0x48000000, 0x2000)
        mu.mem_map(0xE0000000, 0x100000)
        w = lambda a, v: mu.mem_write(a, struct.pack("<I", v))  # noqa: E731
        w(RCC_CR, 0x03000083)
        w(RCC_CFGR, (10 << 18) | (1 << 15) | (2 << 2) | 2)       # PLL: the 8 MHz oscillator x 12
        w(RCC_AHBENR, 0x00020014)
        w(RCC_APB2ENR, 0x4000 if uart_on else 0)
        w(U_CR1, 0x0D if uart_on else 0)
        w(U_BRR, 833 if uart_on else 0)                          # 96 MHz / 115200
        for p, m in self.moder.items():
            w(GPIO + p * 0x400 + MODER, m)
        mu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self.mmio, begin=0x40000000, end=0x4FFFFFFF)
        mu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self.scs, begin=0xE0000000, end=0xE00FFFFF)
        self.sp, self.pc = struct.unpack_from("<II", image, 0)

    # ---- pins ----

    def out(self, port, bit):                 # driven level, or None when the pin isn't an output
        return (self.odr[port] >> bit) & 1 if (self.moder[port] >> (bit * 2)) & 3 == 1 else None

    def idr(self, port):
        v = 0
        for bit in range(16):
            o = self.out(port, bit)
            v |= (self.level(port, bit) if o is None else o) << bit
        return v

    def level(self, port, bit):               # what an input pin reads
        if port == B and bit in COLS:
            c = COLS.index(bit)
            if c in self.direct:
                return 0
            return 0 if any(k[1] == c and self.out(B, ROWS[k[0]]) == 0 for k in self.keys) else 1
        if (port, bit) == (D, 2):
            return 0 if 0 in self.side else 1
        if (port, bit) == (F, 7):
            return 0 if 1 in self.side else 1
        if (port, bit) == (C, 14):
            return self.rf_sda
        if (port, bit) == (A, 6):
            return self.nor_miso
        return 1 if (port, bit) in ((C, 8), (C, 9)) else 0

    rf_sda = 0

    def pa15_high(self):
        return self.out(A, 15) == 1

    def gpio_write(self, port, off, value):
        before = dict(self.odr)
        if off == MODER:
            for bit in range(16):                 # a pin newly made an output or a peripheral's
                mode = (value >> (bit * 2)) & 3
                if mode in (1, 2) and mode != (self.moder[port] >> (bit * 2)) & 3:
                    self.drove[port].add(bit)
            self.moder[port] = value
        elif off == BSRR:
            self.odr[port] = (self.odr[port] | (value & 0xFFFF)) & ~(value >> 16) & 0xFFFF
        elif off == BRR:
            self.odr[port] &= ~value & 0xFFFF
        elif off == ODR:
            self.odr[port] = value & 0xFFFF
        rose = lambda p, b: not (before[p] >> b) & 1 and (self.odr[p] >> b) & 1  # noqa: E731
        fell = lambda p, b: (before[p] >> b) & 1 and not (self.odr[p] >> b) & 1  # noqa: E731
        if port == C:
            self.rf_edge(rose, fell)
            if rose(C, 12) and self.out(C, 10) == 0:
                self.lcd_byte()
        if port == A:
            self.nor_edge(rose, fell)

    # ---- the RF chip: 8 address bits in, then 16 data bits out (read) or in (write) ----

    def rf_edge(self, rose, fell):
        if fell(C, 15):
            self.rf_bits, self.rf_out = [], []
        if self.out(C, 15) != 0 or not rose(C, 13):
            return
        n = len(self.rf_bits)
        self.rf_bits.append(self.out(C, 14))
        if n < 8:
            if self.out(C, 14) is None:
                self.problems.append("RF address bit with the data line not driven")
            if n == 7:
                addr = int("".join(str(b or 0) for b in self.rf_bits), 2)
                self.rf_addrs.append(addr)
                self.rf_out = [(self.rf[addr & 0x7F] >> i) & 1 for i in range(15, -1, -1)]
        elif self.rf_addrs[-1] & 0x80:
            if self.out(C, 14) is not None:
                self.problems.append("RF data line driven during a read")
            self.rf_sda = self.rf_out[n - 8] if n - 8 < 16 else 0

    # ---- the SPI flash, mode 3: out on the falling edge, in on the rising edge ----

    def nor_edge(self, rose, fell):
        if fell(A, 8):
            self.nor_in, self.nor_out, self.nor_frame = [], [], []
        if rose(A, 8):
            self.nor_miso = 1
        if self.out(A, 8) != 0:
            return
        if fell(A, 5):
            self.nor_miso = self.nor_out.pop(0) if self.nor_out else 1
        if rose(A, 5):
            self.pa15_seen |= self.pa15_high()
            self.nor_in.append(self.out(A, 7) or 0)
            if len(self.nor_in) == 8:
                byte = int("".join(map(str, self.nor_in)), 2)
                self.nor_in = []
                self.nor_frame.append(byte)
                heard = self.chip and (self.pa15_high() or not self.needs_pa15)
                if len(self.nor_frame) == 1:
                    self.nor_cmds.append(byte)
                    if byte == 0xAB and heard:
                        self.awake = True
                    if byte == 0xB9:
                        self.awake = False
                if self.nor_frame[0] == 0x9F and heard and self.awake and len(self.nor_frame) <= 3:
                    v = (0xC4, 0x60, 0x15)[len(self.nor_frame) - 1]
                    self.nor_out = [(v >> i) & 1 for i in range(7, -1, -1)]

    # ---- the panel ----

    def lcd_byte(self):
        if any(self.out(B, b) is None for b in range(8, 16)):
            self.problems.append("LCD write with a data line not driven")
            return
        v = (self.odr[B] >> 8) & 0xFF
        if self.out(C, 11) == 0:
            self.lcd_cmd, self.lcd_args = v, []
            self.lcd_cmds.append([v])
            return
        self.lcd_args.append(v)
        if self.lcd_cmd == 0x2A and len(self.lcd_args) == 4:
            self.win[0], self.win[1] = struct.unpack(">HH", bytes(self.lcd_args))
        elif self.lcd_cmd == 0x2B and len(self.lcd_args) == 4:
            self.win[2], self.win[3] = struct.unpack(">HH", bytes(self.lcd_args))
            self.pos = 0
        elif self.lcd_cmd == 0x2C:
            if len(self.lcd_args) == 2:
                x0, x1, y0, y1 = self.win
                wdt = x1 - x0 + 1
                self.fb[(x0 + self.pos % wdt, y0 + self.pos // wdt)] = self.lcd_args[0] << 8 | self.lcd_args[1]
                self.pos += 1
                self.lcd_args = []
        else:
            self.lcd_cmds[-1].append(v)

    # ---- registers ----

    def scs(self, uc, access, addr, size, value, ud):
        if access == UC_MEM_WRITE:
            if addr == AIRCR:
                self.reset = value
                uc.emu_stop()
            elif addr == SYST_CSR and value & 2:
                self.problems.append("SysTick interrupt enabled")
            elif 0xE000E100 <= addr < 0xE000E180 and value:
                self.problems.append("an interrupt enabled")
        elif addr == SYST_CVR:
            self.t = (self.t - 9600) & 0xFFFFFF                  # 100 us of a 96 MHz clock a look
            uc.mem_write(addr, struct.pack("<I", self.t))

    def mmio(self, uc, access, addr, size, value, ud):
        put = lambda v: uc.mem_write(addr, struct.pack("<I", v)[:size])  # noqa: E731
        port, off = (addr - GPIO) >> 10, (addr - GPIO) & 0x3FF
        if access == UC_MEM_WRITE:
            if addr in FLASH_REGS:
                self.problems.append(f"flash register write {addr:#x}")
            elif addr == U_TDR:
                self.uart.append(value & 0xFF)
            elif addr >= GPIO:
                self.gpio_write(port, off, value)
            elif addr == ADC_CR and self.adc:
                self.adc_on |= bool(value & 1)
                self.adc_eoc |= bool(value & 4)
            elif addr == ADC_CHSELR:
                self.adc_ch = value
            elif addr == ADC_ISR and value & 4:
                self.adc_eoc = False
        elif addr == U_ISR:
            nxt = self.rx[0] if self.rx else None
            put(0xC0 | (0x22 if nxt == BREAK else 0x20 if nxt is not None else 0))
            if nxt is None:
                self.idle += 1
                if self.idle > self.idle_max:
                    uc.emu_stop()
        elif addr == U_RDR:
            v = self.rx.pop(0) if self.rx else 0
            put(0 if v == BREAK else v)
        elif addr >= GPIO and off == IDR:
            put(self.idr(port))
        elif addr >= GPIO and off == ODR:
            put(self.odr[port])
        elif addr == ADC_CR:
            put(1 if self.adc_on else 0)                         # calibration over at once
        elif addr == ADC_ISR:
            put((1 if self.adc_on else 0) | (4 if self.adc_eoc else 0))
        elif addr == ADC_DR:
            put({1 << 17: 1500, 1 << 1: 2600}.get(self.adc_ch, 0))

    def run(self, limit=2_000_000_000):
        self.mu.reg_write(UC_ARM_REG_SP, self.sp)
        self.mu.emu_start(self.pc | 1, 0, count=limit)
        return self.uart.decode("latin-1")

    def lines(self, start):
        return [ln for ln in self.uart.decode("latin-1").splitlines() if ln.startswith(start)]


@pytest.fixture(scope="module")
def plain(image):
    b = Board(image, rx=b"?r")
    return b, b.run()


def kv(line):
    return dict(p.split("=", 1) for p in line.split()[1:] if "=" in p)


def test_it_fits_the_app_area_and_starts_like_an_app(image):
    sp, pc = struct.unpack_from("<II", image, 0)
    assert len(image) <= 0x1E000
    assert sp & 0x2FFE0000 == 0x20000000, "the bootloader's app check"
    assert sp == 0x20002000 and 0x08001000 < pc < 0x08001000 + len(image) and pc & 1
    for word in (0x40022004, 0x40022008, 0x40022010, 0x40022014):   # FLASH_KEYR / OPTKEYR / CR / AR
        assert struct.pack("<I", word) not in image


def test_it_reports_the_board(plain):
    b, text = plain
    assert text.startswith("blowfang uv32 bringup 1\r\n")
    assert kv(b.lines("rf id")[0])["id"] == "4829"
    nor = kv(b.lines("nor")[0])
    assert nor == {"jedec": "c46015", "pa15": "0"}
    ser = kv(b.lines("serial")[0])
    assert ser["ours"] == "0" and ser["brr"] == "0341" and ser["hz"] == str(833 * 115200)
    assert ser["rcc_hz"] == "96000000"
    adc = kv(b.lines("adc")[0])
    assert adc == {"ok": "1", "vref": f"{1500:04x}", "batt": f"{2600:04x}"}
    assert kv(b.lines("keys")[0]) == {"matrix": "0000", "direct": "0", "side": "0", "knob": "3"}
    assert b.lines("end")
    assert not b.problems


def test_help_and_the_rf_register_dump(plain):
    b, text = plain
    assert "? help, i report, r RF registers" in text
    regs = b.lines("rf regs")
    assert len(regs) == 8
    got = [int(x, 16) for ln in regs for x in ln.split(":")[1].split()]
    assert got == b.rf


def test_it_never_writes_an_rf_register(plain):
    b, _ = plain
    assert b.rf_addrs and all(a & 0x80 for a in b.rf_addrs), "every transaction has the read bit set"
    assert len(b.rf_addrs) >= 128 + 2


def test_the_spi_flash_gets_wake_id_sleep_only_and_ends_asleep(plain):
    b, _ = plain
    assert b.nor_cmds and set(b.nor_cmds) == {0xAB, 0x9F, 0xB9}
    assert b.nor_cmds[-1] == 0xB9 and not b.awake
    assert not b.pa15_seen and 15 not in b.drove[A]


def test_it_drives_only_the_boards_pins_and_enables_no_interrupt(plain):
    b, _ = plain
    for port, bits in b.drove.items():
        assert bits <= MAY_DRIVE[port], f"port {'ABCDEF'[port]}: drove {sorted(bits - MAY_DRIVE[port])}"
    assert not b.drove[C] & {0, 1, 2, 3, 4, 5, 6}, "the RF paths, the amplifier and the lamps' neighbours"
    assert b.odr[A] & (1 << 8), "the SPI flash stays deselected"
    assert not b.problems


def test_the_screen(plain):
    b, _ = plain
    cmds = b.lcd_cmds
    flat = [c[0] for c in cmds]
    assert flat[0] == 0x11 and [0x3A, 0x55] in cmds and [0x36, 0xC0] in cmds and 0x21 in flat
    assert flat.index(0x29) > flat.index(0x3A)
    assert len(b.fb) == 240 * 320, "every pixel was drawn"
    assert b.fb[(0, 0)] == RED and b.fb[(239, 0)] == GREEN
    assert b.fb[(0, 319)] == BLUE and b.fb[(239, 319)] == WHITE
    lit = lambda line: sum(1 for x in range(24, 240) for y in range(line * 18, line * 18 + 18) if b.fb[(x, y)])  # noqa: E731
    assert lit(1) and lit(2) and lit(5) and lit(6) and lit(9) and lit(12) and lit(15)
    assert not lit(4) and not lit(8) and not lit(16)
    assert b.odr[A] & (1 << 4), "backlight on"
    assert b.odr[C] & (1 << 7), "the receive lamp shows life"
    assert b.out(C, 10) == 1, "the panel is left deselected"
    assert all(b.out(B, r) is None for r in ROWS), "the key rows float while the panel is idle"


def test_keys(image):
    b = Board(image, keys={(2, 1)}, side={1})
    b.run()
    assert kv(b.lines("keys")[0]) == {"matrix": "0200", "direct": "0", "side": "2", "knob": "3"}
    b = Board(image, keys={(0, 0), (3, 3)}, direct={1})
    b.run()
    k = kv(b.lines("keys")[0])
    assert k["matrix"] == "8001" and k["direct"] == "2" and k["side"] == "0"


def test_a_key_pressed_later_is_printed_and_drawn(image):
    b = Board(image, idle=1500)
    b.run()
    n, fb = len(b.lines("keys")), dict(b.fb)
    b.keys.add((1, 2))
    b.idle, b.idle_max = 0, 1500
    b.mu.emu_start(b.mu.reg_read(unicorn.arm_const.UC_ARM_REG_PC) | 1, 0, count=2_000_000_000)
    new = b.lines("keys")[n:]
    assert new and kv(new[0])["matrix"] == "0040"
    assert any(b.fb[p] != fb[p] for p in fb if 12 * 18 <= p[1] < 13 * 18), "the key line changed"


def test_ptt_reads_as_a_break(image):
    b = Board(image, rx=[BREAK, BREAK])
    text = b.run()
    assert "ptt break n=1" in text and "ptt break n=2" in text


def test_command_42_resets_for_a_hands_free_reflash(image):
    b = Board(image, rx=bytes.fromhex("aa4200000083f4ef"))
    text = b.run()
    assert b.reset == 0x05FA0004
    assert "command 42 seen" in text


def test_r_resets(image):
    b = Board(image, rx=b"R")
    b.run()
    assert b.reset == 0x05FA0004


def test_a_serial_port_left_off_is_set_up(image):
    b = Board(image, uart_on=False)
    text = b.run()
    assert text.startswith("blowfang uv32 bringup 1")
    ser = kv(b.lines("serial")[0])
    assert ser["ours"] == "1" and ser["hz"] == "96000000"
    brr = struct.unpack("<I", b.mu.mem_read(U_BRR, 4))[0]
    assert brr == 96000000 // 115200
    assert {9, 10} <= b.drove[A]


def test_a_dead_converter_does_not_stop_it(image):
    b = Board(image, adc=False)
    b.run()
    assert kv(b.lines("adc")[0]) == {"ok": "0", "vref": "ffff", "batt": "ffff"}
    assert len(b.fb) == 240 * 320 and b.lines("end")


def test_pa15_is_raised_only_if_the_flash_is_silent_without_it(image):
    b = Board(image, needs_pa15=True)
    b.run()
    assert kv(b.lines("nor")[0]) == {"jedec": "c46015", "pa15": "1"}
    assert b.out(A, 15) is None, "PA15 released again"
    assert not b.awake
    b = Board(image, chip=False)
    b.run()
    assert kv(b.lines("nor")[0]) == {"jedec": "ffffff", "pa15": "1"}
    assert b.out(A, 15) is None
