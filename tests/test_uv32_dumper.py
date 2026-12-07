"""radios/uv32/dumper: the one-page UV-32 dumper, run in an emulated FT32F072 (Unicorn; STM32F0-style
registers, as the WaveX project's hardware notes give them), read back by tools/uv21_kdh.py, and
checked to read only: no flash register, no SPI command but RELEASE FROM POWER-DOWN, JEDEC ID, READ
and DEEP POWER-DOWN, no pin of ports B, C, D or F touched, the serial port and the clocks left as
the bootloader set them, PA15 raised only when the chip doesn't answer without it."""
import hashlib
import os
import struct
import subprocess
import sys

import pytest

unicorn = pytest.importorskip("unicorn")
from unicorn import UC_ARCH_ARM, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB, Uc  # noqa: E402,E501
from unicorn.arm_const import UC_ARM_REG_SP  # noqa: E402

ROOT = os.path.join(os.path.dirname(__file__), "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import uv21_kdh as kdh  # noqa: E402

BIN = os.path.join(ROOT, "radios", "uv32", "build", "dumper.bin")
GPIOA = 0x48000000
MODER, PUPDR, BSRR, AFRL, BRR = 0x00, 0x0C, 0x18, 0x20, 0x28
U_ISR, U_ICR, U_RDR, U_TDR = 0x4001381C, 0x40013820, 0x40013824, 0x40013828
S_SR, S_DR = 0x40013008, 0x4001300C
AIRCR = 0xE000ED0C
# as the bootloader leaves port A: PA9/PA10 the serial port (AF1), PA13/PA14 SWD
MODER0 = 0x28280000
AFRH0 = 0x00000110


@pytest.fixture(scope="module")
def image():
    subprocess.run(["make", "-s", "-C", os.path.join(ROOT, "radios", "uv32")], check=True)
    return open(BIN, "rb").read()


class Radio:
    """an FT32F072 with 128 KB of stock-looking flash, the dumper written over app page 0, a 128 KB
    SPI flash (JEDEC 20 40 11, CS PA8) asleep in deep power-down until it gets 0xAB (MISO pulled
    high: all FF) and asleep again after 0xB9, and the serial port the bootloader left running.
    needs_pa15: the chip answers only while PA15 is an output driven high. Every peripheral write
    is recorded; the run ends when the dumper waits for a byte and none is left, or resets."""

    def __init__(self, image, rx=b"", chip=True, needs_pa15=False):
        self.flash = bytearray(hashlib.sha256(b"stock").digest() * 4096)
        self.flash[0x1000:0x1400] = image + b"\xff" * (0x400 - len(image))
        self.rom = bytes((i * 7 + 3) & 0xFF for i in range(0x2FA0))
        self.info = bytes(range(0x10, 0x80))             # 0x1FFFF7A0-0x1FFFF80F
        self.spiflash = bytes((i * 13 + 5) & 0xFF for i in range(1 << 17))
        self.rx = bytearray(rx)
        self.uart, self.writes, self.spi_cmds = bytearray(), [], []
        self.cs, self.cmd, self.resp, self.awake = 1, [], 0xFF, False
        self.chip, self.needs_pa15 = chip, needs_pa15
        self.moder, self.odr, self.idle, self.reset = MODER0, 0, 0, None
        self.pa15_seen = False
        mu = self.mu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        mu.mem_map(0x08000000, 0x20000)
        mu.mem_write(0x08000000, bytes(self.flash))
        mu.mem_map(0x1FFFC000, 0x4000)
        mu.mem_write(0x1FFFC800, self.rom)
        mu.mem_write(0x1FFFF7A0, self.info)
        mu.mem_map(0x20000000, 0x4000)
        mu.mem_map(0x40000000, 0x30000)
        mu.mem_map(0x48000000, 0x2000)
        mu.mem_map(0xE0000000, 0x100000)
        mu.mem_write(GPIOA + MODER, struct.pack("<I", MODER0))
        mu.mem_write(GPIOA + 0x24, struct.pack("<I", AFRH0))
        mu.hook_add(UC_HOOK_MEM_READ | UC_HOOK_MEM_WRITE, self.mmio, begin=0x40000000, end=0x4FFFFFFF)
        mu.hook_add(UC_HOOK_MEM_WRITE, self.scb, begin=0xE0000000, end=0xE00FFFFF)

    def pa15_high(self):
        return (self.moder >> 30) & 3 == 1 and bool(self.odr & (1 << 15))

    def answers(self):
        return self.chip and self.awake and (self.pa15_high() or not self.needs_pa15)

    def scb(self, uc, access, addr, size, value, ud):
        if addr == AIRCR:
            self.reset = value
            uc.emu_stop()

    def mmio(self, uc, access, addr, size, value, ud):
        put = lambda v: uc.mem_write(addr, struct.pack("<I", v)[:size])  # noqa: E731
        if access == UC_MEM_WRITE:
            self.writes.append((addr, value))
            if addr == U_TDR:
                self.uart.append(value & 0xFF)
                self.idle = 0
            elif addr == GPIOA + MODER:
                self.moder = value
            elif addr == GPIOA + BSRR:
                self.odr |= value & 0xFFFF
                if value & (1 << 8):
                    self.cs, self.cmd = 1, []
            elif addr == GPIOA + BRR:
                self.odr &= ~value
                if value & (1 << 8):
                    self.cs = 0
            elif addr == S_DR:
                assert size == 1, "the SPI data register takes bytes (8-bit frames)"
                assert self.cs == 0, "SPI byte with CS high"
                assert (self.moder >> 10) & 0x3F == 0x2A, "SPI byte before PA5-PA7 are the SPI port"
                self.pa15_seen |= self.pa15_high()
                self.cmd.append(value & 0xFF)
                c = self.cmd
                if len(c) == 1:
                    self.spi_cmds.append(c[0])
                    if c[0] == 0xAB and self.chip and (self.pa15_high() or not self.needs_pa15):
                        self.awake = True
                    if c[0] == 0xB9:
                        self.awake = False
                if not self.answers():
                    self.resp = 0xFF
                elif c[0] == 0x9F:
                    self.resp = (0, 0x20, 0x40, 0x11)[len(c) - 1] if len(c) <= 4 else 0
                elif c[0] == 0x03:
                    self.resp = 0 if len(c) <= 4 else self.spiflash[(len(c) - 5) % len(self.spiflash)]
                else:
                    self.resp = 0
        else:
            if addr == U_ISR:
                put(0xC0 | (0x20 if self.rx else 0))
                self.idle += 1
                if self.idle > 3 and not self.rx:        # waiting for a byte, and none is left
                    uc.emu_stop()
            elif addr == U_RDR:
                put(self.rx.pop(0) if self.rx else 0)
                self.idle = 0
            elif addr == S_SR:
                put(3)
            elif addr == S_DR:
                put(self.resp)

    def run(self, limit=400_000_000):
        sp, pc = struct.unpack_from("<II", self.flash, 0x1000)
        self.mu.reg_write(UC_ARM_REG_SP, sp)
        self.mu.emu_start(pc | 1, 0, count=limit)
        return bytes(self.uart)

    def dump(self):
        return kdh.assemble(kdh.parse_frames(self.run())[0])


@pytest.fixture(scope="module")
def two_passes(image):
    r = Radio(image, rx=b"DD")                           # the boot taste, then two passes
    return r, r.run()


def test_fits_one_page_with_a_vector_table(image):
    assert len(image) <= 1024
    sp, pc = struct.unpack_from("<II", image)
    assert sp == 0x20002000 and 0x08001000 < pc < 0x08001400 and pc & 1
    assert sp & 0x2FFE0000 == 0x20000000                 # the bootloader's test before it starts an app
    count, pkgs = kdh.packages(image, "uv32")            # the flash tool takes it as it is
    assert count == 2 and [n for n, _ in pkgs] == [0] and pkgs[0][1][:len(image)] == image


def test_no_flash_unlock_keys_or_flash_registers_in_the_image(image):
    words = {struct.unpack_from("<I", image, o)[0] for o in range(0, len(image) - 3, 2)}
    assert not words & {0x45670123, 0xCDEF89AB}          # FLASH_KEYR keys
    assert not any(0x40022000 <= w < 0x40022400 for w in words)


def test_reads_everything_back_twice(two_passes):
    r, raw = two_passes
    frames, bad = kdh.parse_frames(raw)
    assert bad == 0
    d = kdh.assemble(frames)
    assert d["banner"] == "blowfang uv32 dumper 2" and d["radio"] == "uv32"
    assert len(d["passes"]) == 2 and not d["partial"]
    for p in d["passes"]:
        g = kdh.regions(p, "uv32")
        assert g["flash"] == bytes(r.flash) and g["spi"] == r.spiflash and p["jedec"] == 0x114020
    s = kdh.summary(d, bad)
    assert s["complete"] and s["page0_is_dumper"] and s["flash_kb"] == 128 and s["radio"] == "uv32"
    assert s["spi_jedec"] == "20 40 11" and s["bootloader_sha256"] == hashlib.sha256(r.flash[:0x1000]).hexdigest()
    assert "extras" not in s and not d["extras"]         # not asked for: nothing outside the flash is read


def test_the_boot_taste_wakes_the_chip_reads_256_bytes_and_puts_it_back_to_sleep(image):
    r = Radio(image)
    d = r.dump()
    assert not d["passes"] and not d["partial"] and len(d["tastes"]) == 1
    assert [(m, j) for m, j, _ in d["tastes"][0]] == [(3, 0x114020)]     # answered: no PA15 try
    assert d["tastes"][0][0][2] == r.spiflash[:256]
    assert r.spi_cmds == [0xAB, 0x9F, 0x03, 0xB9] and not r.awake
    assert not r.pa15_seen and r.moder >> 30 == 0


def test_a_chip_that_needs_pa15_is_read_with_it_raised_and_pa15_is_given_back(image):
    r = Radio(image, rx=b"D", needs_pa15=True)
    d = r.dump()
    assert [(m, j) for m, j, _ in d["tastes"][0]] == [(3, 0xFFFFFF), (0x13, 0x114020)]
    assert len(d["passes"]) == 1 and d["passes"][0]["spi"] == r.spiflash
    assert r.pa15_seen and r.moder >> 30 == 0 and not r.awake            # an input again, chip asleep


def test_no_chip_tastes_as_ff_both_ways_and_a_t_tastes_again(image):
    r = Radio(image, rx=b"T", chip=False)
    d = r.dump()
    assert len(d["tastes"]) == 2
    s = kdh.summary(d, 0)
    assert [(t["mode"], t["answered"], t["all_ff"]) for t in s["taste"]] == [(3, False, True), (0x13, False, True)]
    assert r.moder >> 30 == 0


def test_only_reads(two_passes):
    r, _ = two_passes
    assert not [a for a, _ in r.writes if 0x40022000 <= a < 0x40022400], "flash register written"
    assert set(r.spi_cmds) == {0xAB, 0x9F, 0x03, 0xB9}
    for base in (0x48000400, 0x48000800, 0x48000C00, 0x48001400):   # ports B, C, D, F: RF chip,
        assert not [a for a, _ in r.writes if base <= a < base + 0x400]   # screen, keys, GPS, Bluetooth
    moders = [v for a, v in r.writes if a == GPIOA + MODER]
    keep = ~((0xFF << 10) | (3 << 16)) & 0xFFFFFFFF              # all but PA5-PA8
    assert moders and all(v & keep == MODER0 & keep for v in moders)   # serial pins, SWD, PA15 as found
    assert all((v >> 10) & 0x3F == 0x2A and (v >> 16) & 3 == 1 for v in moders)   # PA5-7 AF, PA8 out
    assert not [v for a, v in r.writes if a == GPIOA + BSRR and v & ~(1 << 8)]
    assert not [v for a, v in r.writes if a == GPIOA + BRR and v & ~(1 << 8)]
    assert not [a for a, _ in r.writes if a == GPIOA + 0x24]         # AFRH: PA9/PA10 stay the serial port
    # the clock tree (RCC_CR, CFGR, CFGR2/3) and the serial port's settings are never written
    assert {a for a, _ in r.writes if 0x40021000 <= a < 0x40021400} == {0x40021014, 0x40021018}
    assert {a for a, _ in r.writes if 0x40013800 <= a < 0x40013C00} <= {U_ICR, U_TDR}
    assert r.reset is None


def test_x_sends_the_memory_outside_the_flash_and_only_then(image):
    r = Radio(image, rx=b"X")
    d = r.dump()
    assert d["extras_done"] and d["extras"] == {0x1FFFF7A0: r.info, 0x1FFFC800: r.rom}
    s = kdh.summary(d, 0)
    assert s["extras"] == [{"addr": "0x1fffc800", "bytes": 0x2FA0}, {"addr": "0x1ffff7a0", "bytes": 0x70}]
    assert r.info.hex() not in str(s)                    # sizes only: the unique ID is in there


def test_r_resets_the_chip_so_the_bootloader_listens_again(image):
    r = Radio(image, rx=b"R")
    r.run()
    assert r.reset == 0x05FA0004                         # SYSRESETREQ


def test_the_flash_mode_frame_resets_it_too(image):
    """a waiting kdh.probe sends the bootloader's command 42 every 50 ms: the first one resets the
    dumper (its command byte is 0x42), a later one finds the bootloader, so the next image goes on
    with no power cycle. Nothing else in the frame, or in the CPS ident, does anything"""
    frame = kdh.kdh_frame(kdh.CMD_BOOT, 0)
    assert frame[:2] == b"\xAA\x42"
    r = Radio(image, rx=frame)
    r.run()
    assert r.reset == 0x05FA0004
    r = Radio(image, rx=b"\xAA")
    r.run()
    assert r.reset is None


def test_a_d_asks_for_another_pass(image):
    r = Radio(image, rx=b"DDD")
    assert [p["n"] for p in r.dump()["passes"]] == [1, 2, 3]
