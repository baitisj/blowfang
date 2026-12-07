"""radios/uv21/base: the UV-21 Pro base in C (the plan "Blowfang: from Rust to C, radio by radio",
step 1), in the emulated AT32F421 of test_uv21_port.py. Stage A, "boots".

What must hold before stage B builds on it: the image fits the app area and passes the
bootloader's check; it says its start line on the bootloader's serial setup before it touches
the clock; it runs at 120 MHz from the internal clock with the same clock, flash wait, serial,
timer and vector table setup as the Rust port (sim/uv21/equiv.py's record of it); it drives only
the power latch and the serial pins; the bootloader's command 42 frame resets it at any moment,
half a frame or a broken one never; the power switch turned off lets go of the latch; and it
reports how much stack was never touched."""
import os
import re
import struct
import sys

import pytest

pytest.importorskip("unicorn")
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import test_uv21_bringup as bu  # noqa: E402
import test_uv21_port as tp  # noqa: E402
from sim.uv21 import equiv  # noqa: E402

A = bu.A
# the setup stage A owns, compared with the Rust port's at boot
STAGE_A_PERIPH = ("CRM_CTRL", "CRM_CFG", "FLASH_PSR", "USART1_BAUDR", "USART1_CTRL1",
                  "TMR14_CTRL1", "TMR14_DIV", "TMR14_PR", "NVIC_ISER0", "SCB_VTOR")


@pytest.fixture(scope="module")
def built():
    c = equiv.image_c(key=None)
    assert c is not None
    return c


def booted(built):
    r = tp.Port(*built)
    out = r.run(until="boot done\r\n", limit=50_000_000)
    assert "boot done" in out, out[-300:]
    return r, out


def test_image_fits_and_passes_the_bootloader_check(built):
    image, syms = built
    assert len(image) <= 0xF000
    sp, pc = struct.unpack_from("<II", image)
    assert sp == 0x20004000 and 0x08001000 < pc < 0x08001000 + len(image)
    bu.kdh.packages(image)
    vec = struct.unpack_from("<48I", image)
    assert vec[16 + 27] & ~1 == syms["USART1"] & ~1                     # USART1 is IRQ 27


def test_says_it_started_before_changing_the_clock(built):
    r = tp.Port(*built)
    r.mu.mem_write(0x40021018, struct.pack("<I", 1 << 14))              # APB2EN: USART1 on
    r.mu.mem_write(0x4001380C, struct.pack("<I", 1 << 13 | 1 << 3))    # USART1 CTRL1: UEN, TEN
    out = r.run(until="boot done", limit=50_000_000)
    assert out.index("blowfang uv21 port start\r\n") < out.index("blowfang uv21 port c1 build=")
    assert out.count("port start") == 1
    first_clock = next(i for i, (a, v) in enumerate(r.writes) if a in (0x40021000, 0x40021004))
    first_byte = next(i for i, (a, v) in enumerate(r.writes) if a == 0x40013804)
    assert first_byte < first_clock


def test_boots_at_120_mhz_on_the_internal_clock_and_says_so(built):
    r, out = booted(built)
    assert "sclk_mhz=78 power_sense_ok=1 rx_only=1 nor_read_only=1" in out
    assert not any(v & 1 << 16 for a, v in r.writes if a in (0x40021000, 0x40021004))   # no HEXT
    assert out.count("port start") == 0                                 # (USART1 was off at entry)


def test_clock_serial_timer_and_vectors_match_the_rust_port(built):
    rust = equiv.run_script(*equiv.image_rust(), (("boot",), ("check", "boot")))["segments"][0]
    rec = equiv.Recorder(*built, fast_bus=False)
    rec.run_until_text("boot done\r\n", 5)
    c = rec.checkpoint()
    diff = {k: (hex(rust["periph"][k]), hex(c["periph"][k])) for k in STAGE_A_PERIPH
            if rust["periph"][k] & ~(1 << 25) != c["periph"][k] & ~(1 << 25)}
    assert diff == {}, diff                     # (CRM_CTRL bit 25, PLL lock, is the model's echo)
    assert rust["streams"]["uart"][0].split(" build=")[1] == c["streams"]["uart"][0].split(" build=")[1]


def test_drives_only_the_latch_and_the_serial_pins(built):
    r, _ = booted(built)
    r.run(limit=2_000_000)
    modes = {(p, b): r.pins.mode(p, b) for p in (A, bu.B, bu.C, bu.F) for b in range(16)}
    assert {k for k, m in modes.items() if m == 1} == {bu.LATCH}
    assert {k for k, m in modes.items() if m == 2} == {(A, 9), (A, 10), (A, 13), (A, 14)}   # SWD as left
    assert r.pins.out(*bu.LATCH) == 1 and r.pins.pullup(A, 10)
    assert not r.rf_log and not r.nor_ops and not r.lcd["cmds"]


@pytest.mark.parametrize("at", [20_000, 60_000, 200_000, 600_000, 2_000_000, 8_000_000])
def test_command_42_resets_at_any_moment(built, at):
    r = tp.Port(*built)
    r.run(limit=at)
    r.serial_in(b"\xaa\x42\x00\x00")                                   # half a frame: nothing
    assert not r.reset_requested
    r.serial_in(b"\x55\x00\x83\xf4\xef")                               # broken off: still nothing
    assert not r.reset_requested
    r.run(limit=50_000)
    r.serial_in(b"\x00\xaa" + tp.KDH_42)                               # after noise, a whole frame
    assert r.reset_requested


def test_command_42_split_across_interrupts_still_resets(built):
    r, _ = booted(built)
    for i, b in enumerate(tp.KDH_42):
        r.serial_in(bytes([b]))
        if r.reset_requested:
            break
        r.run(limit=20_000)
    assert r.reset_requested and i == len(tp.KDH_42) - 1


def test_the_power_switch_turned_off_lets_go_of_the_latch(built):
    r, _ = booted(built)
    r.ext[bu.SENSE] = 1
    r.tmr_step = 1                                                      # 100 us a look at the clock
    t0 = r.tmr
    r.run(limit=5_000)
    assert r.pins.out(*bu.LATCH) == 1 and 0 < r.tmr - t0 < 1500         # not at once (< 150 ms)
    for _ in range(20):
        r.run(limit=500_000)
        if not r.pins.out(*bu.LATCH):
            break
    assert r.pins.out(*bu.LATCH) == 0


def test_it_says_alive_with_the_stack_never_touched(built):
    r, _ = booted(built)
    r.tmr_step = 100
    out = ""
    for _ in range(40):
        out += r.run(limit=2_000_000)
        if "alive base" in out:
            break
    m = re.search(r"alive base stk=([0-9a-f]{4})", out)
    assert m, out[-200:]
    assert int(m.group(1), 16) > 12_000                                 # stage A: almost all of it


def _crm_writes_from_the_bootloaders_clock(built):
    """boot from the bootloader's clock (HICK on, the PLL on and locked, SCLK on it); the clock
    writes in order"""
    r = tp.Port(*built)
    r.mu.mem_write(0x40021000, struct.pack("<I", 0x03000003))           # HICK, PLL on + locked
    r.mu.mem_write(0x40021004, struct.pack("<I", 11 << 18 | 2 | 2 << 2))   # x12 = 48 MHz, on the PLL
    r.run(until="boot done", limit=300_000_000)
    return r, [(a, v) for a, v in r.writes if a in (0x40021000, 0x40021004, 0x40022000, 0x4002102C, 0x40021054)]


def test_from_the_bootloaders_48_mhz_it_leaves_the_pll_before_changing_it(built):
    # the order the AT32F421 needs (radios/uv21/mod/clk120.c, proven on the radio): the system
    # clock to HICK, the PLL off, then its multiplier, then on, locked, and the clock back on it
    r, w = _crm_writes_from_the_bootloaders_clock(built)
    to_hick = next(i for i, (a, v) in enumerate(w) if a == 0x40021004 and v & 3 == 0)
    pll_off = next(i for i, (a, v) in enumerate(w) if a == 0x40021000 and not v & 1 << 24)
    mult = next(i for i, (a, v) in enumerate(w) if a == 0x40021004 and (v >> 18 & 15) == 0xD)
    pll_on = next(i for i, (a, v) in enumerate(w) if i > mult and a == 0x40021000 and v & 1 << 24)
    to_pll = next(i for i, (a, v) in enumerate(w) if i > pll_on and a == 0x40021004 and v & 3 == 2)
    psr = next(i for i, (a, v) in enumerate(w) if a == 0x40022000)
    assert to_hick < pll_off < mult < pll_on < to_pll and psr < to_pll, w
    # and it ends where the Rust port ends from the same start
    rust, wr = _crm_writes_from_the_bootloaders_clock(equiv.image_rust(key=None))
    for addr in (0x40021000, 0x40021004, 0x40022000):
        assert [v for a, v in w if a == addr][-1] == [v for a, v in wr if a == addr][-1], hex(addr)


def test_a_sense_line_reading_off_from_boot_switches_nothing_off(built):
    r = tp.Port(*built)
    r.ext[bu.SENSE] = 1
    out = r.run(until="boot done", limit=50_000_000)
    assert "power_sense_ok=0" in out
    r.tmr_step = 20
    r.run(limit=2_000_000)                                              # well past 200 ms
    assert r.pins.out(*bu.LATCH) == 1
