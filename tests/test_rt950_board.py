"""The RT-950 Pro SURF image (radios/rt950 `make surf-image`) on the emulated board (sim/rt950):
it boots into dual-chip SURF, both chips work as SURF means them to (chip 0 parked on the
listening frequency, chip 1 sweeping round it), the screen is the UV-21's (frequency up the
tall screen, heat colours, the history strip), a station shows as the longest bar where it is,
the keys tune it (a held # is TUNE, the UV-21's long press), nothing it does is a transmit setting, the fast paths agree with the bus, and
SoapyFang's chip model feeds both chips. MIT

Needs a checkout of the base firmware (jaymart1983/Radtel-RT950-Pro-Firmware at the commit
.github/workflows/rt950.yml pins) at ./jm or $RT950_JM, and arm-none-eabi-gcc; skipped without."""
import os
import time
import shutil
import struct
import sys

import pytest

pytest.importorskip("unicorn")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from sim.rt950 import board as bd  # noqa: E402
from sim.band import Station  # noqa: E402

JM = os.environ.get("RT950_JM") or os.path.join(ROOT, "jm")
BX, BEND, BY, RH, NV = 57, 134, 36, 4, 63    # surf2.c's vertical bars (the UV-21's layout)
VFO_HZ = 146_520_000                    # the base firmware's VFO A with blank settings
RX_STATES = {0x0000, 0x0200, 0xBFF1}    # REG_30: off, the tune strobe, receive (bk4829_set_frequency)


@pytest.fixture(scope="module")
def built():
    if not os.path.isdir(os.path.join(JM, "src")) or not shutil.which("arm-none-eabi-gcc"):
        pytest.skip("no base firmware checkout ($RT950_JM or ./jm) or no arm-none-eabi-gcc")
    return bd.build(JM)


def band():
    return [Station("simplex", VFO_HZ + 200_000, -60, "carrier", width_hz=3000),
            Station("weak", VFO_HZ - 300_000, -112, "carrier", width_hz=3000)]


@pytest.fixture(scope="module")
def surfing(built):
    b = bd.RT950Board(*built, band=band())
    b.run_for(8.0)
    return b


def bars(b):
    """each bin's bar length in pixels, read off the screen: bin i's row (the highest frequency
    at the top), from the axis rightwards to the first black pixel"""
    out = []
    for i in range(NV):
        y, n = BY + RH * (NV - 1 - i) + 1, 0
        while BX + n < BEND and b.pixel(BX + n, y):
            n += 1
        out.append(n)
    return out


def text_at(b, y, n=29):
    """the 8x8 text on the line at y, read back with the image's own font"""
    out = ""
    for c in range(n):
        x = 4 + 8 * c
        cell = [b.pixel(x + k, y + r) for r in range(8) for k in range(8)]
        bg = max(set(cell), key=cell.count)
        rows = [sum(1 << (7 - k) for k in range(8) if cell[8 * r + k] != bg) for r in range(8)]
        g = bytes(rows)
        i = next((j for j in range(95) if b.font[8 * j:8 * j + 8] == g), None)
        out += chr(0x20 + i) if i is not None else "?"
    return out.rstrip()


def test_the_image_fits_and_starts_where_the_bootloader_jumps(built):
    image, syms = built
    assert len(image) < 1012 * 1024
    sp, pc = int.from_bytes(image[0:4], "little"), int.from_bytes(image[4:8], "little")
    assert sp & 0x2FFE0000 == 0x20000000                  # the bootloader's whole app check
    assert bd.APP < pc < bd.APP + len(image) and pc & 1
    assert "rt950_surf2" in syms and "surf2_run" in syms
    assert bd.RT950Board(*built).fast_bus                 # the driver functions the fast path hooks


def test_boots_into_surf_on_the_chip_that_owns_2m(surfing):
    """2 m is chip 0's (VHF, PB0): it sweeps and listens; chip 1 only takes the CW wake's looks on
    440.850, with its own path (PE12); neither ever reads off its bands, HF's PE13 stays low"""
    b = surfing
    assert b.fast_bus and b.fast_lcd
    swept = {v for c, a, v, rw in b.rf_log if c == 0 and a == 0x38 and rw == "w"}
    assert len(swept) > 30                                # chip 0 sweeps
    c1 = {v for c, a, v, rw in b.rf_log if c == 1 and a == 0x38 and rw == "w"}
    assert (440_850_000 // 10) & 0xFFFF in c1 and len(c1) <= 2   # chip 1: the wake's looks (and the boot's VFO)
    assert b.tuned_hz() == VFO_HZ
    assert b.odr[bd.B] & 1 and not (b.odr[bd.E] >> 13) & 1
    assert b.lcd["madctl"] is not None and any(bars(b))


def test_the_other_chip_goes_back_to_standby_after_each_wake_look(surfing):
    """one chip receives at a time, as the stock firmware's relay switch has it: left receiving on
    440.850 after a wake look, chip 1 ran beside chip 0, and chip 0's settled level read -72 dBm on
    2 m and the airband on the radio (2026-11-30); chip 1 alone on 70 cm read a -119 floor"""
    b = surfing
    st = [v for c, a, v, rw in b.rf_log if c == 1 and a == 0x30 and rw == "w"]
    on, off = st.count(0xBFF1), st.count(0x0000)
    assert on >= 3                                        # the wake's looks ran
    assert off >= on - 1                                  # each one ended in standby (the last may be mid-look)
    if st[-1] == 0x0000:
        assert not (b.odr[bd.E] >> 12) & 1                # and chip 1's receive path off


def top(b):
    h = bars(b)
    i = max(range(NV), key=lambda j: h[j])
    assert h[i] > 3 * (sorted(h)[NV // 2] + 1), h       # well above the floor's bars
    return i


def test_a_station_is_the_tallest_bar_on_its_side(surfing, built):
    """+200 kHz: above the middle (a higher bin); mirrored to -200 kHz: below it, as far out (the
    bins are a lens, not a linear scale: surf_core.inc's off[]). The lens's reads sit on the
    channel raster, so they are not mirror images in Hz: at -200 kHz the nearest reads are 13 kHz
    either side (146.3065, 146.333), where a 3 kHz carrier's skirt is only ~7 dB over the floor
    and its bar sat right on the threshold (6 px in CI, 7 here; the same on main). A 25 kHz FM
    channel (+-12.5 kHz) puts the mirrored station inside those reads, as a real one would be"""
    right = top(surfing)
    b = bd.RT950Board(*built, band=[Station("simplex", VFO_HZ - 200_000, -60, "carrier", width_hz=12_500)])
    b.run_for(8.0)
    left = top(b)
    assert right > 31 > left
    assert abs((right - 31) - (31 - left)) <= 1


def test_keys_tune_the_listener(built):
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    hz = b.tuned_hz()
    b.tap("UP")
    b.run_for(0.6)
    assert b.tuned_hz() > hz
    up = b.tuned_hz()
    b.tap("DOWN")
    b.run_for(0.6)
    assert b.tuned_hz() < up


def test_a_tap_is_one_step_and_a_hold_repeats(built):
    """the keypad's debounce and repeat count scans, which the base firmware makes every 20 ms;
    SURF asks for keys at every sweep step, so the glue paces the scans (a 150 ms tap stepped
    twice before, and would have made a tap of # a long press)"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    moves = []
    for hold in (0.15, 0.15, 0.45, 1.0):
        hz = b.tuned_hz()
        b.tap("UP", hold)
        b.run_for(hold + 0.4)
        moves.append(b.tuned_hz() - hz)
    step = moves[0]
    assert step > 0 and moves[1:3] == [step, step]         # under the 600 ms repeat: one step
    assert moves[3] >= 3 * step                             # held a second: repeats


def test_the_screen_is_the_uv21s_surf(surfing):
    """the title, the bars by frequency up the screen, the history strip moving"""
    b = surfing
    assert text_at(b, 2).startswith("SURF 2m 10k") and text_at(b, 2).endswith("FM")
    strip = [b.pixel(136, BY + RH * k + 1) for k in range(NV)]
    assert len(set(strip)) > 2                              # heat colours in the newest column
    assert b.pixel(135, BY) == 0 and b.pixel(134, BY)       # the divider


def history(b):
    """each bin's history strip, newest column first (x 136 on, 104 columns), once two looks
    50 ms apart agree (no draw half done)"""
    def look():
        return [[b.pixel(136 + c, BY + RH * (NV - 1 - i) + 1) for c in range(104)] for i in range(NV)]
    a = look()
    for _ in range(100):
        b.run_for(0.05)
        n = look()
        if n == a:
            return a
        a = n
    raise AssertionError("the strip never held still")


def test_the_history_strip_is_unchanged_after_up_down_up_down(built):
    """the UV-21's drift (Jeff, 2026-12-04: "push up-down-up-down ... and notice that the bars
    drift"), here too: each move remapped the stored columns, and the roundings on the lens's
    uneven bins added up. Now each column keeps the middle it was read on, so back on that
    middle the strip is exactly as it was, shifted by the columns pushed meanwhile"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(12.0)
    before = history(b)
    for _ in range(3):
        for k in ("UP", "DOWN"):
            b.tap(k)
            b.run_for(0.3)
    after = history(b)
    best = None
    for p in range(1, 60):
        bad = [(i, c) for i in range(NV) for c in range(104 - p) if before[i][c] != after[i][c + p]]
        if best is None or len(bad) / (NV * (104 - p)) < best[2]:
            best = (p, bad, len(bad) / (NV * (104 - p)))
    assert best[0] < 40 and not best[1], (best[0], sorted({i for i, _ in best[1]}))


def test_a_short_pound_steps_and_a_held_one_is_tune(built):
    """the UV-21's Single / Long: # tapped is the next step on its release; held, it is TUNE only
    (no step first), and Back leaves TUNE"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    assert "10k" in text_at(b, 2)
    b.tap("#", 0.15)
    b.run_for(0.6)
    assert "12.5k" in text_at(b, 2)
    b.tap("#", 1.0)
    b.run_for(1.4)
    assert text_at(b, 2) == "TUNE"
    b.tap("BACK")
    b.run_for(0.8)
    assert "12.5k" in text_at(b, 2)                         # (no step on the way into TUNE)


def tx_selects(b):
    """V3T (PB1), SW3T (PE14), U3T (PE7): the transmit selects, all low in receive as stock's relay
    switch has them; the base firmware's main.c left PE7 high (its rung 5: that kills reception)"""
    return b.odr[bd.B] >> 1 & 1, b.odr[bd.E] >> 14 & 1, b.odr[bd.E] >> 7 & 1


def test_nothing_is_a_transmit_setting(built):
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    assert tx_selects(b) == (0, 0, 0)
    amp = b.odr[bd.B] >> 8 & 1
    b.press("PTT")                                         # held through keys and a minute of SURF
    for k in ("UP", "#", "DOWN", "OK", "ABC"):
        b.tap(k)
        b.run_for(0.4)
    b.run_for(2.0)
    b.press("PTT", False)
    for c in b.chips:
        assert set(c.states) <= RX_STATES, [hex(v) for v in c.states]
    assert tx_selects(b) == (0, 0, 0) and b.odr[bd.B] >> 8 & 1 == amp
    assert not any(op[0] in (0x02, 0x20, 0xD8, 0xC7) for op in b.flash_ops)   # no SPI flash write
    assert not b.flash_ctrl_writes                          # nor the MCU's own flash


def test_the_fast_bus_writes_what_the_bit_level_bus_writes(built):
    """the first 250 register writes (later ones follow the clock: the bit-level bus is slower),
    chip by chip, from the driver's bit-banged bus decoded
    edge by edge, and from the fast path at its register functions"""
    def writes(fast):
        b = bd.RT950Board(*built, band=band(), fast_bus=fast)
        while sum(1 for e in b.rf_log if e[3] == "w") < 250:
            b.step(1_000_000)
        return [e[:3] for e in b.rf_log if e[3] == "w"][:250]
    slow, fast = writes(False), writes(True)
    assert slow == fast


def test_soapyfang_feeds_both_chips(built, surfing):
    from sim.rt950.soapy import SoapyRT950Board
    from sim.soapyfang.sources import SyntheticSource
    src = SyntheticSource(band(), rate=1_200_000, center_hz=VFO_HZ)
    b = SoapyRT950Board(*built, source=src)
    try:
        b.run_for(8.0)
    finally:
        b.close()
    assert b.window_misses == 0                             # the sweep stays in the window
    assert abs(top(b) - top(surfing)) <= 1                  # where the RSSI arithmetic puts it


def test_the_workbench_page_serves_surf(built):
    """python3 -m sim.rt950's page on the synthetic 2 m band: the screen, the state with both chips,
    SoapyFang's panel, a key that tunes, and no PTT key to press"""
    import json
    import threading
    import urllib.error
    from http.server import ThreadingHTTPServer
    import urllib.request
    from sim.rt950 import workbench as wbm
    from sim.soapyfang.sources import SyntheticSource
    src = SyntheticSource(rate=1_200_000, center_hz=VFO_HZ)
    wb = wbm.RT950Workbench(src, built=built)
    srv = ThreadingHTTPServer(("127.0.0.1", 0), wbm.handler(wb))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    url = f"http://127.0.0.1:{srv.server_address[1]}"
    get = lambda p: urllib.request.urlopen(url + p, timeout=30).read()
    post = lambda p, body: urllib.request.urlopen(urllib.request.Request(
        url + p, json.dumps(body).encode(), {"Content-Type": "application/json"}), timeout=30)
    try:
        page = get("/").decode()
        assert "RT-950" in page and 'id="sf"' in page and 'data-key="PTT"' not in page
        assert get("/api/screen.png")[:8] == b"\x89PNG\r\n\x1a\n"
        s = json.loads(get("/api/state"))
        assert s["tuned_hz"] == VFO_HZ and s["sweep_hz"] and not s["error"]
        assert {st["name"] for st in s["stations"]} >= {"calling", "repeater A"}   # the 2 m band
        assert json.loads(get("/api/soapyfang"))["tuned_hz"] == VFO_HZ
        post("/api/key", {"key": "UP", "action": "tap"})
        t = time.time()
        while json.loads(get("/api/state"))["tuned_hz"] == VFO_HZ and time.time() - t < 30:
            time.sleep(0.2)
        assert json.loads(get("/api/state"))["tuned_hz"] > VFO_HZ
        with pytest.raises(urllib.error.HTTPError):
            post("/api/key", {"key": "PTT", "action": "tap"})
    finally:
        srv.shutdown()
        srv.server_close()
        wb.stop()


def test_the_power_switch_turns_it_off_in_surf(built):
    """the off switch (PE0 high) is the base firmware's 50 Hz poll in its scheduler, which doesn't
    run while SURF loops: the glue polls it, so SURF powers down by releasing the PB9 latch as the
    base firmware does (Jeff 2026-11-30: the switch did nothing in SURF)"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    assert (b.odr[bd.B] >> 9) & 1, "the power latch should be held while SURF runs"
    b.ext[(bd.E, 0)] = 1                    # the knob to OFF
    b.run_for(0.5)
    assert not (b.odr[bd.B] >> 9) & 1


def cable_in(b, text):
    """bytes from the cable, as the base firmware's UART4 interrupt leaves them: in its CPS ring"""
    head = struct.unpack("<H", b.mu.mem_read(b.syms["cps_rx_head"], 2))[0]
    for ch in text.encode():
        b.mu.mem_write(b.syms["cps_rx_buf"] + head, bytes([ch]))
        head = (head + 1) & 255
    b.mu.mem_write(b.syms["cps_rx_head"], struct.pack("<H", head))


def test_surf_talks_on_the_cable_and_takes_keys_from_it(built):
    """a release build: SURF's lines reach UART4 (the battery, both chips, the registers), and a
    "k<c>" line from the cable is a key (the bench steps SURF without anyone at the radio)"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(3.0)
    out = b.uart.decode("ascii", "replace")
    assert "bat 7." in out and "diag 146.5200" in out and "reg 0 30=bff1" in out
    hz = b.tuned_hz()
    cable_in(b, "kU\nkS\n")
    b.run_for(0.5)
    assert b.tuned_hz() > hz
    assert "scope " in b.uart.decode("ascii", "replace")[len(out):]


def test_the_cable_pokes_receive_pins_and_gain_registers_only(built):
    """the bench's pokes (port/jm_glue.c): the GPIO dump, a receive pin high, a register read and
    a gain write each answer with a line; a transmit relay pin, REG_30 and the synthesizer don't"""
    b = bd.RT950Board(*built, band=band())
    b.run_for(2.0)
    n = len(b.uart)
    cable_in(b, "p?\npE131\nr167\nw11303BE\npE141\nw13000BFF\nw1381234\n")
    b.run_for(0.5)
    out = b.uart[n:].decode("ascii", "replace")
    assert out.count("gpio ") == 4 and "gpio B " in out
    assert "pin E13=1 was 0" in out
    assert "rd 1 67=" in out
    assert "wr 1 13=03BE" in out
    assert out.count("refused") == 3


def test_the_receive_state_is_ferrites(surfing):
    """after SURF's first tune, both chips hold stock's REG_1C / REG_43 / REG_48 and the antenna
    input pins are stock's receive state (PA7 high, PC5 low), each one flippable over the cable"""
    b = surfing
    n = len(b.uart)
    cable_in(b, "p?\nr01C\nr11C\nr043\nr143\nr048\nr148\npA70\npC51\nw11C0F80\n")
    b.run_for(0.5)
    out = b.uart[n:].decode("ascii", "replace")
    for c in "01":
        assert f"rd {c} 1C=07C0" in out and f"rd {c} 43=3028" in out and f"rd {c} 48=B2BF" in out, out
    assert "pin A7=0 was 1" in out and "pin C5=1 was 0" in out
    assert "wr 1 1C=0F80" in out


def test_the_noise_hunt_pokes(surfing):
    """"d1" stills the screen (no LCD writes until "d0"); PC12 and PB9 flip like the receive pins"""
    b = surfing
    n = len(b.uart)
    cable_in(b, "d1\n")
    b.run_for(0.3)
    f = b.frames
    b.run_for(2.0)
    assert b.frames == f
    cable_in(b, "pC120\nd0\n")
    b.run_for(2.0)
    assert b.frames > f
    out = b.uart[n:].decode("ascii", "replace")
    assert "lcd quiet" in out and "pin C12=0 was 1" in out and "lcd on" in out, out


def test_the_settle_pokes(surfing):
    """"t0": chip 0 hopped away and back before each wait, one read after it, on its own
    frequency"""
    b = surfing
    n = len(b.uart)
    cable_in(b, "t0\ns10\ns13\ns3\n")
    b.run_for(1.0)
    ln = [x for x in b.uart[n:].decode("ascii", "replace").splitlines() if x.startswith("settle ")]
    assert ln, b.uart[n:]
    f = ln[0].split()
    assert f[1] == "0" and [w.split(":")[0] for w in f[3:]] == ["1", "2", "3", "5", "7", "10", "15", "20", "30", "50"]
    assert all(-160 < int(w.split(":")[1]) < 0 for w in f[3:])
    out = b.uart[n:].decode("ascii", "replace")                  # and "s<ms>" sets SURF's sweep wait
    assert "settle_us 10000" in out and "settle_us 3000" in out and "poke refused" in out
