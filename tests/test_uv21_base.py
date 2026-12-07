"""radios/uv21/base: the UV-21 Pro base in C (the plan "Blowfang: from Rust to C, radio by radio",
step 1), in the emulated AT32F421 of test_uv21_port.py. Stages A, "boots", and B, "drivers".

What must hold before stage B builds on it: the image fits the app area and passes the
bootloader's check; it says its start line on the bootloader's serial setup before it touches
the clock; it runs at 120 MHz from the internal clock with the same clock, flash wait, serial,
timer and vector table setup as the Rust port (sim/uv21/equiv.py's record of it); it drives only
the power latch and the serial pins; the bootloader's command 42 frame resets it at any moment,
half a frame or a broken one never; the power switch turned off lets go of the latch; and it
reports how much stack was never touched.

Stage B: its boot is the Rust port's, stream for stream (RF chip, panel, SPI flash, serial, pins,
setup registers), with the fast bus and bit by bit, on a blank SPI flash and on one with a
factory calibration, a settings record and battery thresholds; every register write passes the
receive-only gate; the keys give the Rust port's key numbers and SURF's events; the backlight
goes off when the settings say."""
import os
import re
import struct
import sys

import pytest

pytest.importorskip("unicorn")
from unicorn.arm_const import (UC_ARM_REG_LR, UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,  # noqa: E402
                               UC_ARM_REG_R3, UC_ARM_REG_SP)
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import test_uv21_bringup as bu  # noqa: E402
import test_uv21_port as tp  # noqa: E402
from sim.uv21 import equiv  # noqa: E402

UV21 = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "radios", "uv21")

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
    rust = equiv.rust_record("boot-bitbus-blank")["segments"][0]
    rec = equiv.Recorder(*built, fast_bus=False)
    rec.run_until_text("boot done\r\n", 5)
    c = rec.checkpoint()
    diff = {k: (hex(rust["periph"][k]), hex(c["periph"][k])) for k in STAGE_A_PERIPH
            if rust["periph"][k] & ~(1 << 25) != c["periph"][k] & ~(1 << 25)}
    assert diff == {}, diff                     # (CRM_CTRL bit 25, PLL lock, is the model's echo)
    assert rust["streams"]["uart"][0].split(" build=")[1] == c["streams"]["uart"][0].split(" build=")[1]


BOOT = (("boot",), ("check", "boot"))


def crc16_xmodem(data):
    c = 0
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = (c << 1) ^ 0x1021 if c & 0x8000 else c << 1
    return c & 0xFFFF


def nor_fixture(backlight=1):
    """a made-up SPI flash in the radio's layout (docs/uv21-characteristics.md): a factory
    calibration, a settings sector whose current record (slot 1: the header's first bit still
    set) carries the backlight delay, and battery thresholds"""
    rec = bytearray(range(168))
    rec[16] = backlight
    slot1 = 0x9000 + 16 + 170
    return {0xF000: bytes([230] * 13), 0xF0C0: bytes([0, 114, 115, 116, 117, 118, 119, 120, 121, 122]),
            0xF0D0: bytes([0, 113, 114, 115, 116, 117, 118, 119, 120, 121]),
            0xF0E0: bytes(range(35, 51)), 0xF0F0: bytes(range(10, 26)), 0xF100: bytes(range(2, 18)),
            0xF110: bytes(range(42, 58)), 0xF200: bytes([125, 132, 138, 146, 160, 185]),
            0xF210: bytes([36, 60, 50, 38, 38, 0, 9, 0, 0, 0, 0]),
            0x9000: bytes([0xFE]) + bytes([0xFF] * 15),
            slot1: bytes(rec) + crc16_xmodem(rec).to_bytes(2, "little")}


@pytest.mark.parametrize("fast_bus", [True, False], ids=["fast-bus", "bit-by-bit"])
@pytest.mark.parametrize("flash", ["blank", "calibrated"])
def test_boot_is_the_rust_ports_stream_for_stream(built, fast_bus, flash):
    nor = nor_fixture() if flash == "calibrated" else None
    rust = equiv.rust_record("boot-%s-%s" % ("fast" if fast_bus else "bitbus", flash))
    c = equiv.run_script(*built, BOOT, fast_bus=fast_bus, nor=nor)
    seg = c["segments"][0]["streams"]
    assert len(seg["rf"]) == 69 and len(seg["panel"]) == 20 and len(seg["pins"]) == 27
    assert len(seg["nor"]) == (12 if nor else 6)
    assert equiv.compare(rust, c, ("rust", "c")) == []
    assert c["gates"] == []
    applied = "calibration applied=%d" % (nor is not None)
    assert applied in seg["uart"]
    assert abs(rust["segments"][0]["t"] - c["segments"][0]["t"]) < 20e-6     # the same timeline


def call(built, fn, *args):
    """fn(args) on a booted C base, its RF writes recorded"""
    r, _ = booted(built)
    n = len(r.rf_log)
    sp = r.mu.reg_read(UC_ARM_REG_SP) - 64
    for reg, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1), args):
        r.mu.reg_write(reg, v)
    r.mu.reg_write(UC_ARM_REG_SP, sp)
    r.mu.reg_write(UC_ARM_REG_LR, 0x08001001)            # (a return lands in the vectors: stop)
    r.mu.emu_start(built[1][fn] | 1, 0x08001000, count=2_000_000)
    return [(t["addr"], int("".join(map(str, t["out"][8:24])), 2)) for t in r.rf_log[n:]
            if t["addr"] is not None and len(t["out"]) >= 24]


@pytest.mark.parametrize("reg, value, written", [
    (0x30, 0x00FE, 0x00F0),         # VCO on: the transmit bits go
    (0x30, 0xBFF1, 0xBFF1 & ~0xE),
    (0x30, 0x000E, 0x000E),         # VCO off (a local beep): left alone
    (0x36, 0xFFFF, 0x0022),         # the PA bias: always off
    (0x36, 0x0000, 0x0022),
    (0x33, 0xFF1C, 0xFF00),         # GPIO2-4, the transmit switches: never driven
    (0x33, 0xDFFF, 0xDFE3),
    (0x37, 0x1234, 0x1234),         # anything else as it is
])
def test_every_rf_write_passes_the_receive_only_gate(built, reg, value, written):
    assert call(built, "bk_write_reg", reg, value) == [(reg, written)]


def test_boot_drives_the_rust_ports_pins_and_no_others(built):
    r, _ = booted(built)
    r.run(limit=2_000_000)
    outs = {(p, b) for p in (A, bu.B, bu.C, bu.F) for b in range(16) if r.pins.mode(p, b) == 1}
    assert outs == {bu.LATCH, (A, 2), (A, 3), (A, 4), (A, 13), (A, 14), (bu.B, 0), (bu.B, 2),
                    (bu.B, 3), (bu.B, 4), (bu.B, 5), (bu.B, 6), (bu.B, 8), (bu.B, 9), (bu.B, 10),
                    (bu.B, 11), (bu.B, 12), (bu.C, 15), (bu.F, 7)}
    assert r.pins.out(*bu.LATCH) == 1 and r.pins.out(bu.F, 7) == 1     # on, and lit


class Fine(equiv.Recorder):
    """a recorder that can also stop at a wait outside an RF transaction: the stage B base idles
    with no RF traffic, where the Recorder's stop points are (the Rust port is never idle)"""
    def _fast_us(self, uc, address, size, ud):
        super()._fast_us(uc, address, size, ud)
        if self.rf_txn is None:
            self._stop(uc)


def run_keys(image, presses, nor=None):
    """press keys on a booted image: [(key, hold_s, wait_s)]; the console after"""
    r = Fine(*image)
    for a, d in (nor or {}).items():
        r.nor_mem[a:a + len(d)] = d
    r.run_until_text("boot done\r\n", 5)
    r.run_to(r.seconds + 0.5)
    n = len(r.uart)
    for key, hold, wait in presses:
        r.press(key, True)
        r.run_to(r.seconds + hold)
        r.press(key, False)
        r.run_to(r.seconds + wait)
    return r.uart[n:].decode("latin-1")


# the key numbers the Rust port said for each key (its keypad table), measured on it before it left
RUST_KEY_ID = {"VM": 0x10, "MENU": 0x0C, "AB": 0x11, "1": 0x01, "4": 0x04, "UP": 0x0E, "7": 0x07,
               "*": 0x0A, "0": 0x00, "EXIT": 0x0D, "#": 0x0B, "2": 0x02, "5": 0x05, "DOWN": 0x0F,
               "8": 0x08, "3": 0x03, "6": 0x06, "9": 0x09, "SIDE1": 0x13, "SIDE2": 0x14, "BAND": 0x12}


def test_every_key_gives_the_rust_ports_key_number(built):
    presses = [(k, 0.15, 0.25) for k in equiv.bd.KEYS]
    ids = [int(x, 16) for x in re.findall(r"key id=([0-9a-f]{2})", run_keys(built, presses))]
    assert ids == [RUST_KEY_ID[k] for k in equiv.bd.KEYS]


# MENU on release, EXIT long only, UP at the press then repeating from 1.5 s held, the middle
# side key tapped then long
SURF_KEYS = (("boot",), ("wait", 1.0), ("check", "surf"),
             ("key", "MENU", 0.15), ("wait", 0.3), ("key", "EXIT", 1.2), ("wait", 0.3),
             ("check", "menu and exit"),
             ("key", "UP", 2.05), ("wait", 0.3), ("check", "up held"),
             ("key", "SIDE2", 0.15), ("wait", 0.3), ("key", "SIDE2", 1.2), ("wait", 0.3),
             ("check", "middle side key"))


def test_surf_gets_taps_long_presses_and_repeats_as_on_the_rust_port(built):
    # SURF (the same C on both images) draws and tunes the same
    rust = equiv.rust_record("surf-keys")
    c = equiv.run_script(*built, SURF_KEYS)
    assert equiv.compare(rust, c, ("rust", "c")) == []
    seg = dict(zip(c["labels"], c["segments"]))
    assert seg["up held"]["streams"]["rf"] and seg["middle side key"]["streams"]["panel"]


# the crystal trim (calibration 0xF216 = 9 in the fixture: +5 ppm), the band switch's modes (key 6
# twice: 2, then 3, which drives the chip's GPIO5/6 too) and the air band (VHF, AM)
CALIBRATED_TUNE = (("boot",), ("wait", 1.0), ("check", "surf"),
                   ("key", "6", 0.15), ("wait", 0.5), ("key", "6", 0.15), ("wait", 0.5),
                   ("check", "front end"),
                   ("key", "SIDE2", 0.3), ("wait", 0.3), ("key", "SIDE2", 0.3), ("wait", 0.3),
                   ("key", "SIDE2", 0.3), ("wait", 1.0), ("check", "air band"))


def test_surf_tunes_as_the_rust_port_with_a_factory_calibration(built):
    rust = equiv.rust_record("surf-calibrated-tune")
    c = equiv.run_script(*built, CALIBRATED_TUNE, nor=nor_fixture())
    assert equiv.compare(rust, c, ("rust", "c")) == []
    rf = [e for seg in c["segments"] for e in seg["streams"]["rf"] if e[0] == "w"]
    tunes = {(e[1], e[2]) for e in rf if e[1] in (0x38, 0x39)}
    assert len(tunes) > 4, tunes


def test_gpio6_goes_low_when_a_front_end_mode_stops_driving_it(built):
    # key 6 four times: modes 2, 3 (GPIO5/6 by band: UHF, so GPIO6 high), 0, 1 (not driven);
    # then the air band (VHF). GPIO6 must not stay high there (the Rust port left it high)
    script = (("boot",), ("wait", 1.0), ("check", "surf"),
              ("key", "6", 0.15), ("wait", 0.4), ("key", "6", 0.15), ("wait", 0.4),
              ("key", "6", 0.15), ("wait", 0.4), ("key", "6", 0.15), ("wait", 0.4),
              ("key", "SIDE2", 0.3), ("wait", 0.3), ("key", "SIDE2", 0.3), ("wait", 0.3),
              ("key", "SIDE2", 0.3), ("wait", 1.0), ("check", "air band"))
    r = equiv.run_script(*built, script)
    g = [e[2] for seg in r["segments"] for e in seg["streams"]["rf"] if e[0] == "w" and e[1] == 0x33]
    assert g[-1] & 0x40 == 0 and g[-1] & 0x20 == 0, hex(g[-1])


def upload_script():
    """hello.c over the cable, line by line (each answered), a bad line among them, then the run
    and SURF again (the module is signed with the test key: the image must be keyed)"""
    from modem import uv21mod
    from sim.uv21.board import signed
    img = signed(uv21mod.build(os.path.join(UV21, "mod", "hello.c")))
    script = [("boot",), ("wait", 1.0), ("check", "surf")]
    for i, ln in enumerate(uv21mod.lines(img)):
        script += [("line", ln), ("wait", 0.05)]
        if i == 1:
            script += [("line", "um w 0000 zz 0000"), ("wait", 0.05)]
    script += [("wait", 1.5), ("check", "upload and run")]
    return tuple(script)


def test_a_module_upload_and_run_is_the_rust_ports():
    # the same RF, console, panel and pins as the Rust port
    rust = equiv.rust_record("module-upload")
    c = equiv.run_script(*equiv.image_c(), upload_script(), recorder=Fine)    # (keyed, as the Rust one)
    assert equiv.compare(rust, c, ("rust", "c")) == []
    said = c["segments"][-1]["streams"]["uart"]
    assert "um run" in said and any(ln.startswith("um end ") for ln in said), said


@pytest.mark.parametrize("off, length, code, entry", [
    (8, 24 + 64, 64, 0),            # a whole image: runs (the code is "bx lr")
    (4, 24 + 64, 64, 0),            # not 8-aligned
    (8, 24 + 63, 64, 0),            # the length isn't the header's
    (8, 24 + 64, 64, 64),           # the entry past the code
    (8, 24 + 64, 64, 3),            # an odd entry
    (8, 16, 0, 0),                  # no room for a tag
    (12_000, 24 + 64, 64, 0),       # no 256 B of RAM left above it
])
def test_a_module_from_the_air_runs_only_if_it_is_whole(built, off, length, code, entry):
    # umod_run_air runs what the receiver checked in place; it still takes only a whole image
    r, _ = booted(built)
    base = built[1]["arena64"]
    hdr = b"U2M\x01" + struct.pack("<HH", code, entry) + bytes(8)
    r.mu.mem_write(base + off, hdr + b"\x70\x47" * (code // 2) + bytes(8))
    n = len(r.uart)
    sp = r.mu.reg_read(UC_ARM_REG_SP) - 64
    for reg, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2), (0, off, length)):
        r.mu.reg_write(reg, v)
    r.mu.reg_write(UC_ARM_REG_SP, sp)
    r.mu.reg_write(UC_ARM_REG_LR, 0x08001001)
    r.mu.emu_start(built[1]["umod_run_air"] | 1, 0x08001000, count=2_000_000)
    said = r.uart[n:].decode("latin-1")
    whole = (off, length, code, entry) == (8, 24 + 64, 64, 0)
    assert ("run air" in said and "um end 00000000" in said) == whole, said
    assert ("bad air at=" in said) != whole, said   # (its first byte may still be in the UART)


def draw(built, x, y, text, font, fg=0xFFFF, bg=0x0000):
    """text_draw on a booted C base (the string in the arena, SURF not yet in it): the screen
    after, and the width it returned"""
    r, _ = booted(built)
    buf = built[1]["arena64"]
    r.mu.mem_write(buf, text + b"\0")
    sp = r.mu.reg_read(UC_ARM_REG_SP) - 64
    r.mu.mem_write(sp, struct.pack("<ii", bg, font))
    for reg, v in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3),
                      (x & 0xFFFFFFFF, y & 0xFFFFFFFF, buf, fg)):
        r.mu.reg_write(reg, v)
    r.mu.reg_write(UC_ARM_REG_SP, sp)
    r.mu.reg_write(UC_ARM_REG_LR, 0x08001001)
    before = [row[:] for row in r.lfb]
    r.mu.emu_start(built[1]["text_draw"] | 1, 0x08001000, count=20_000_000)
    w = struct.unpack("<i", struct.pack("<I", r.mu.reg_read(UC_ARM_REG_R0)))[0]
    return r.lfb, before, w


LINE = b"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 SURF 439.500 NFM"


@pytest.mark.parametrize("font, cw, rows", [(0, 4, 6), (1, 6, 10), (2, 10, 20)])
def test_text_partly_left_of_the_screen_draws_what_is_on_it(built, font, cw, rows):
    # a line starting 10 characters left of the screen: what shows is the line from its 11th
    # character drawn at 0 (the Rust port's 5x5 lost the right of such a line: its coverage
    # was counted from the first character, off screen)
    lf, _, w = draw(built, -10 * cw, 40, LINE, font)
    ref, _, _ = draw(built, 0, 40, LINE[10:], font)
    assert [row[:128] for row in lf[40:40 + rows]] == [row[:128] for row in ref[40:40 + rows]]
    assert any(c for row in lf[40:40 + rows] for c in row[:128])
    assert w == (min(len(LINE) * 4 + 1, 128 + 10 * cw) if font == 0 else len(LINE) * cw)


@pytest.mark.parametrize("x, y", [(-2 ** 31, 0), (2 ** 31 - 1, 0), (0, 2 ** 31 - 1),
                                  (0, -2 ** 31), (128, 0), (0, 160), (-500, 0)])
@pytest.mark.parametrize("font", [0, 1, 2])
def test_text_off_the_screen_draws_nothing(built, x, y, font):
    lf, before, _ = draw(built, x, y, b"439.500", font)
    assert lf == before


def _backlight_off_after_a_key(image, nor, off_s):
    r = Fine(*image)
    for a, d in (nor or {}).items():
        r.nor_mem[a:a + len(d)] = d
    r.run_until_text("boot done\r\n", 5)
    r.run_to(r.seconds + off_s - 0.5)
    lit = r.pins.out(bu.F, 7)
    r.press("5", True)
    r.run_to(r.seconds + 0.1)
    r.press("5", False)                                  # a key starts it again
    t1 = r.seconds
    while r.pins.out(bu.F, 7) and r.seconds < t1 + 2 * off_s:
        r.run_to(r.seconds + 0.01)
    return lit, r.seconds - t1


# (rust: when the Rust port's backlight went off here, measured on it before it left)
@pytest.mark.parametrize("flash, off_s, rust", [("blank", 10.0, 10.580186), ("backlight 1", 5.0, 5.321202)])
def test_the_backlight_goes_off_when_the_settings_say(built, flash, off_s, rust):
    # 0-4, in 5 s steps; 2 when there is no good settings record. The timer counts SURF's
    # housekeeping rounds (50 ms apart at least; about 54 ms in the emulator), as the Rust port's
    nor = nor_fixture(backlight=1) if flash != "blank" else None
    lit, c = _backlight_off_after_a_key(built, nor, off_s)
    assert lit and off_s <= c < off_s * 1.15, c
    assert abs(c - rust) < 0.02, (c, rust)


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


# stage D on: the 12 KB arena (SURF's state, modules, the receiver) leaves about 3 KB of stack;
# the Rust port leaves 2.3 KB
STACK_SPARE_MIN = 2_400


def test_it_says_alive_with_room_left_on_the_stack(built):
    from sim.uv21.board import UV21Board
    b = UV21Board(*built)
    out = b.run(until=r"alive surf[^\n]*\n", limit=200_000_000)
    m = re.search(r"alive surf s=000a stk=([0-9a-f]{4}) bat_adc=\d+ bars=\d", out)
    assert m, out[-300:]
    assert int(m.group(1), 16) > STACK_SPARE_MIN, int(m.group(1), 16)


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
    # and it ends where the Rust port ended from the same start (measured on it before it left)
    for addr, rust in ((0x40021000, 0x01000003), (0x40021004, 0x20348002), (0x40022000, 0x153)):
        assert [v for a, v in w if a == addr][-1] == rust, hex(addr)


def test_a_sense_line_reading_off_from_boot_switches_nothing_off(built):
    r = tp.Port(*built)
    r.ext[bu.SENSE] = 1
    out = r.run(until="boot done", limit=50_000_000)
    assert "power_sense_ok=0" in out
    r.tmr_step = 20
    r.run(limit=2_000_000)                                              # well past 200 ms
    assert r.pins.out(*bu.LATCH) == 1


def test_the_shared_bk4829_bus_on_the_host_under_sanitizers(tmp_path):
    """c/common/bk4829.c built for the host with ASan and UBSan (the plan's stand-in for Rust's
    checks), against a model of the chip's end of the bus"""
    import shutil
    import subprocess
    cc = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
    if not cc:
        pytest.skip("no host C compiler")
    src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "c", "common")
    exe = str(tmp_path / "bk4829_host")
    subprocess.run([cc, "-std=c99", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wconversion",
                    "-Wno-sign-conversion", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-o", exe, os.path.join(src, "bk4829_host.c"),
                    os.path.join(src, "bk4829.c")], check=True)
    out = subprocess.run([exe, "30", "00FE", "30", "000E", "36", "FFFF", "33", "FF1C", "40", "ABCD",
                          "B0", "00FE", "1B6", "FFFF"],      # (bit 7 and up: still the gated registers)
                         check=True, capture_output=True, text=True).stdout.split("\n")
    assert out[:7] == ["w 30 00f0", "w 30 000e", "w 36 0022", "w 33 ff00", "w 40 abcd",
                       "w 30 00f0", "w 36 0022"]
    assert out[7:10] == ["r 00 4829", "id 4829 us 52", "w 37 1234"]
    assert out[10] == "write us 50"
    # GPIO5 out low, GPIO6 out high, GPIO3 (a transmit switch) never driven
    assert out[11:17] == ["r 33 ff00", "w 33 df00", "r 33 df00", "w 33 9f40", "r 33 9f40",
                          "w 33 9740"], out


def test_the_power_switch_waits_200_ms_even_with_many_looks_a_tick(built):
    # (review, stage B: "armed" was marked by an odd tick, so two looks in one even tick read as
    # 0xFFFFFFFF ticks of "off" and powered off at once)
    r, _ = booted(built)
    r.tmr_step = 0                                     # the clock stands still: every look, one tick
    r.tmr = (r.tmr | 1) + 1                            # an even one
    r.ext[bu.SENSE] = 1
    r.run(limit=400_000)
    assert r.pins.out(*bu.LATCH) == 1


@pytest.mark.parametrize("flash", ["blank", "calibrated"])
def test_power_off_switches_the_rf_chip_off_as_the_rust_port_does(built, flash):
    # audio muted, the volume word (the calibration's wide volume, else 25), PA off, GPIO3-6 low,
    # then the latch drops
    nor = nor_fixture() if flash == "calibrated" else None
    tails = [equiv.rust_record("power-" + flash)["segments"][-1]["streams"]["rf"][-10:]]
    r = equiv.run_script(*built, equiv.POWER_OFF, nor=nor)
    assert r["stats"]["halted"] and r["stats"]["latch"] == 0
    tails.append(r["segments"][-1]["streams"]["rf"][-10:])
    assert tails[0] == tails[1], tails
    assert ("w", 0x48, 0x826F if nor else 0x819F) in tails[1]
