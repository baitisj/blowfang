"""The I2S probe module (c/k6/mod/i2sprobe.c) on an emulated Cortex-M0, against a modelled
FD6818 whose GP0 drives the MCU's PB1."""
import os
import shutil
import struct
import sys

import pytest

try:
    import numpy as np
except ImportError:  # the dma tests skip without it
    np = None

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "c", "k6", "mod", "i2sprobe.c")
CAP = os.path.join(ROOT, "c", "k6", "mod", "i2scap.c")
TONE = os.path.join(ROOT, "c", "k6", "mod", "gp0tone.c")
sys.path.insert(0, ROOT)
from modem import k6mod  # noqa: E402

need_clang = pytest.mark.skipif(not (shutil.which("clang") and shutil.which("ld.lld")),
                                reason="needs clang and ld.lld")
NAMES = ["say", "ticks", "fd_read", "fd_write", "delay_us", "tune", "rx_hz", "ms", "key_down",
         "scratch", "tx_on", "tx_off", "tx_pa", "key_poll", "cal_read", "cal_write",
         "fl_read", "fl_prog", "fl_erase", "lcd_text", "lcd_bar", "lcd_wf", "lcd_flush", "led",
         "clock_set", "clock_get", "lcd_glyphs", "setting",
         "sotto_play",
         "msg_mem",
         "help",
         "screen_tap",
         "redraw",
         "cable_read",
         "key_held",
         "battery_mv",
         "lamp",
         "lcd_big",
         "udiv",
         "dec",
         "spk",
         "key_locked",
         "mic",
         "tx_hz",
         "ssb"]
FL_LO, FL_HI, FL_READ_HI = 0x0F0000, 0x100000, 0x200000   # level 5's flash (c/k6/k6_mod.h)
OB_LO, OB_HI = 0x190000, 0x1A0000                         # level 15's outbox (fl_prog, fl_erase too)
REFUSED = (0x30, 0x33, 0x36, 0x37)
# the module transmitter's band lock (pager.rs mod_tx_ranges, level 21)
MOD_TX_RANGES = (
    (144_000_000, 148_000_000),
    (222_000_000, 225_000_000),
    (420_000_000, 450_000_000),
)


def mic_air_ok(hz):
    """c/common/mic.h's transmit gate: the mic converter on with the PA on (API level 20) only keyed
    in 2 m, 1.25 m or 70 cm (144-148, 222-225, 430-450 MHz; Jeff 2026-12-25), 10 kHz in from each
    edge (level 20 images: 70 cm and the 145.750 / 223.440 test channels only)"""
    e = 10_000
    return (430_000_000 + e <= hz <= 450_000_000 - e or 144_000_000 + e <= hz <= 148_000_000 - e
            or 222_000_000 + e <= hz <= 225_000_000 - e)


def mic_pa_ok(v, low):
    """c/common/mic.h mic_pa_ok: REG_36 at most the low power word, field by field (API level 21)"""
    return (not v & 0x40 & ~low and v & 0xFF00 <= low & 0xFF00 and v & 0x38 <= low & 0x38
            and v & 7 <= low & 7)


PERIOD = 400            # samples between modelled DFS edges


def run(regs, moder=0, i2s_en=(0x31, 1), gp0_gate=True, src=SRC, model=None, spare=1024,
        mmio=(), level=2, tx=None, rx_hz=440_850_000, keys=(), cal=None, tune=None, count=200_000_000, code=None, gpiob=None,
        flash=None, lcd=None, pb_idr=None, led=None, keypad=None, fsk=None, paint=False, clock=None,
        write_us=0, settings=None, read_us=20, live_regs=False, scratch_at=0x6000, calls=None,
        cable=None, core=None):
    """regs: the chip's registers at the start (live_regs: the module's writes go into that dict
    itself, for a receiver model that follows them, e.g. the gain). GP0 drives PB1 only while REG_33 bit 8 is clear
    (else PB1's pull-up reads 1), following REG_34[3:0]: 13 (DFS) toggles every PERIOD reads of
    PB1 once i2s_en's bit is set, 15 (XTAL/2) on every read, others hold 0. gp0_gate: the image
    lets a module change REG_33's GP0 bits (8 and 0); False = an image that refuses REG_33.
    From level 14 a write of REG_30 that changes only bits 9, 2 and 1 lands (bit 2, the mic ADC,
    not while the PA is on: after tx_on or tx_pa(1), which clears it), and tx_on / tx_off leave
    the core's words there (0xC1FA, 0xBFF1); tx_on also lights the red TX LED (REG_33 bit 5
    high and driven) and tx_off puts it out.
    model(sel, reads, regs) -> 0/1 replaces that GP0 model while GP0 drives. spare: the scratch
    RAM the module is given, at RAM + scratch_at (0x6000 leaves room for about 7 KB under the
    stack; a bigger one goes past the API table: put it at 0x10000). mmio: (base, size, read(uc, off, size, st), write(uc, off, size,
    value, st)) for more MCU peripherals. level: the API level the table says. tx: a dict
    for the level-3 transmitter: tx["on_ret"] is what tx_on returns (default 0), tx["cut_us"] keys
    down at the first call from then on (the base's transmit timeout, logged ("tx_off", "cut")),
    tx["model_ask"] models it whole (an ask over settings["tot"] x 15 s refused, a keyed one cut at
    its end), every
    tx_on/tx_off/tx_pa call is logged to tx["log"] as (name, arg, us); tx_pa returns -1 from
    tx["dead_us"] on, and every fd_write to tx["w"] as (reg, value, us) and its time in ns (with
    k6_clock's fraction) to tx["w_ns"]. rx_hz: what rx_hz says.
    keys: (from_us, to_us) spans while key_down and key_poll read 1. cal: a dict for level 4's
    calibration record: cal["flash"] (bytes, default 64 x 0xFF) is what cal_read reads, and each
    cal_write lands there and in cal["writes"] (refused, -1, after the first or while keyed).
    tune(hz, wide, us): called on every api->tune (a receiver model's way to follow the module);
    count: the emulator's instruction limit; code: (bytes, entry) to run instead of building src;
    gpiob(off, value, st): takes the module's GPIOB writes (else a write fails the test).
    flash: a dict for level 5: flash["mem"] (a bytearray, 0x0F0000-0x1FFFFF, default all 0xFF) is
    what fl_read reads and fl_prog / fl_erase change, with the firmware's rules (program and
    erase in 0x0F0000-0x0FFFFF only, and from level 15 in the outbox 0x190000-0x19FFFF too, a
    program inside one page and only clearing bits, never while keyed, at most 32 erases);
    flash["progs"], flash["erases"] and flash["refused"] count the calls; flash["read_us"] (us a
    byte, default 0) is what an fl_read takes; flash["unread"] (addresses) are ones whose reads the
    core refuses.
    lcd: a dict for level 6's screen: lcd["frames"] gets one dict a flush (us, text: six lines,
    bar: six (num, den), wf: the waterfall's rows top first, as bytes, glyphs: level 9's module
    glyphs, six 16-bit columns each), each flush costing 30 ms;
    without it (or below level 6) a screen call fails the test.
    pb_idr(st): GPIOB's input bits other than PB1 (default only PB4 high, a keypad row; a module
    that reads the side keys wants PB14 high too, Side 2 up: tests/test_k6_morse.py). led: a list that gets level 7's led calls as (us, on).
    calls: a list that gets every API call as (name, us), e.g. to check the watchdog's 13 s rule
    (docs/watchdog.md).
    keypad: (from_us, to_us, key) spans of keys held on the real matrix, for a module that scans
    the keypad itself (Aura's KEY_TABLE: 'A'/'B' side 1/2, 'U'/'D' up/down, 'M' menu, 'X' exit,
    'N' band, '0'-'9', '*', '#'): the module's GPIOB row writes (BSRR/BRR) are tracked, the columns
    PC13/PC14/PF6/PB14 read low where a held key's row is driven low (side keys: always), and
    GPIOB bit 2 (the speaker amp) lands in st["odr"]; its changes are logged to keypad_log.
    fsk: a model of the FD6818's FSK modem (tests/test_k6_gw.py): fsk.read(reg, us) gives a register
    read (None: the usual), fsk.write(reg, value, us) sees every write, fsk.key(name, us) every
    tx_on and tx_off (it returns the us they take, or None). With it a module may read the FIFO (REG_5F).
    paint: fill the stack (past the scratch) with 0xCD first, and with lcd, put the most stack the
    module used in lcd["st"]["stack"].
    clock: a dict for level 8's core clock: clock["fix"] = (us, utc ms of day, date, w ms) is the
    fix at that emulated time (None or absent: no clock), kept as the core does (the bound growing
    1 ms in 4 s); each clock_set lands in clock["sets"] as (us, ms, date, w) and becomes the fix.
    read_us: what an fd_read takes (us; the radio's are about 117).
    write_us: what an fd_write takes (us, or a function of (reg, us) giving it); the write lands
    (in tx["w"], the registers) at its end.
    settings: a dict for level 10's setting call, as the core keeps them: settings["light"] the
    backlight's setting (default 2), each call lands in settings["log"] as (us, id, value, save)
    and each save in settings["saves"] (the value saved); settings["refuse_save"] refuses saves.
    cable: a dict for level 18's cable_read: cable["rx"] is a list of (us, bytes) that come in on
    the cable at that emulated time, kept in a 256-byte ring as the core's interrupt does (the
    newest lost when it is full); each call lands in cable["reads"] as (us, bytes taken). Without
    it (or below level 18) cable_read fails the test.
    core: a dict for level 18's other calls: core["mv"] the battery (default 8000); lamp's states
    in core["lamps"] {0 backlight: 1, 1 flashlight: 0} and its changes in core["lamp_log"]
    (us, which, on). key_held reads the keypad spans.
    Returns (ret, said lines, registers at the end, writes)."""
    unicorn = pytest.importorskip("unicorn")
    from unicorn import arm_const as A
    st = {"us": 0, "said": [], "writes": [], "reads": 0, "pin": 0}
    spi = flash                                    # (the cal branch has a local called flash)
    regs = regs if live_regs else dict(regs)
    mu = unicorn.Uc(unicorn.UC_ARCH_ARM, unicorn.UC_MODE_THUMB | unicorn.UC_MODE_MCLASS)
    mu.ctl_set_cpu_model(A.UC_CPU_ARM_CORTEX_M0)
    ram = 0x20000000
    mu.mem_map(ram, 1 << 20)
    base, api, stubs, stop, sp0 = ram + 0x1000, ram + 0x8000, ram + 0x9000, ram + 0x9F00, ram + 0x7F00
    code, entry = code or k6mod.build(src)
    mu.mem_write(base, code)
    for i in range(len(NAMES)):
        mu.mem_write(stubs + 16 * i, b"\x70\x47")
    mu.mem_write(stop, b"\x00\xbf" * 8)
    mu.mem_write(api, (1).to_bytes(2, "little") + level.to_bytes(2, "little")
                 + b"".join((stubs + 16 * i | 1).to_bytes(4, "little") for i in range(len(NAMES))))

    def gpio_read(uc, off, size, _):
        if off == 0x00:
            return moder
        if off == 0x10:
            st["reads"] += 1
            sel = regs.get(0x34, 0) & 15
            if regs.get(0x33, 0) & 0x0100:
                st["pin"] = 1
            elif model:
                st["pin"] = model(sel, st["reads"], regs, st["us"])
            elif sel == 15:
                st["pin"] ^= 1
            elif sel == 13 and regs.get(i2s_en[0], 0) & i2s_en[1]:
                st["pin"] = (st["reads"] // PERIOD) & 1
            else:
                st["pin"] = 0
            return (pb_idr(st) if pb_idr else 0x10) | (st["pin"] << 1)   # PB1 = GP0
        return 0

    def gpio_write(uc, off, size, value, _):
        if gpiob:
            return gpiob(off, value, st)
        if keypad is not None and off in (0x18, 0x28):
            set_ = value & 0xFFFF if off == 0x18 else 0
            clr = (value >> 16) & 0xFFFF if off == 0x18 else value & 0xFFFF
            st["odr"] = (st["odr"] | set_) & ~clr & 0xFFFF
            if (st["odr"] ^ st["spk"][-1][1]) & 4:
                st["spk"].append((st["us"], st["odr"] & 4))
            return
        raise AssertionError(f"module wrote GPIOB+{off:#x}")
    if keypad is not None:
        st["odr"] = 0xFFFF & ~(1 << 2)               # rows idle high, speaker off
        st["spk"] = [(0, 0)]
        st["keypad_log"] = st["spk"]

        def col_low(col):
            for a, b, k in keypad:
                if a <= st["us"] < b:
                    ph, c = KEYPOS[k]
                    if c == col and (ph == 0 or not st["odr"] >> ROWPIN[ph] & 1):
                        return True
            return False
        plain = gpio_read

        def gpio_read(uc, off, size, page):        # noqa: F811
            if off == 0x14:
                return st["odr"]
            v = plain(uc, off, size, page)
            return v | (0 if col_low(3) else 1 << 14) if off == 0x10 else v

        def gpioc_read(uc, off, size, _):
            return (0 if col_low(0) else 1 << 13) | (0 if col_low(1) else 1 << 14) if off == 0x10 else 0

        def gpiof_read(uc, off, size, _):
            return (0 if col_low(2) else 1 << 6) if off == 0x10 else 0

        def no_write(uc, off, size, value, _):
            raise AssertionError(f"module wrote GPIOC/F+{off:#x}")
        mu.mmio_map(0x48000800, 0x400, gpioc_read, None, no_write, None)
        mu.mmio_map(0x48001400, 0x400, gpiof_read, None, no_write, None)
    mu.mmio_map(0x48000400, 0x400, gpio_read, None, gpio_write, None)
    st["regs"] = regs
    for b, n, r, w in mmio:
        mu.mmio_map(b, n, r, st, w, st)

    def mic_close():
        """level 20's mic input closed: REG_30's mic bit, REG_33 bit 8 and REG_34's select back"""
        if core is None or not core.get("mic_open"):
            return 0
        r30, r33, r34 = core["mic_saved"]
        regs[0x34] = (regs.get(0x34, 0) & 0xFFF0) | (r34 & 15)
        regs[0x33] = (regs.get(0x33, 0) & ~0x0100) | (r33 & 0x0100)
        regs[0x30] = (regs.get(0x30, 0) & ~4) | (r30 & 4)
        core["mic_open"] = False
        core.setdefault("mic_log", []).append(("close", st["us"], core["mic_lost"]))
        return core["mic_lost"]

    def ssb_drain(uc):
        """level 21's SSB player (c/common/ssbtx.h): one tick per 125 us since the open, each the
        ring's next pair checked and written to REG_70 / REG_36 (tx["ssb"] logs (us, r70, r36)),
        an empty ring counted dry, the first bad word stopping it (bad = 1)"""
        if core is None or not core.get("ssb_on"):
            return
        ring = core["ssb_ring"]
        head, tail, mask, dry, late, bad = struct.unpack("<6I", bytes(uc.mem_read(ring, 24)))
        due = (st["us"] - core["ssb_t0"]) // 125
        while core["ssb_ticks"] < due and core.get("ssb_on"):
            core["ssb_ticks"] += 1
            if tail == head:
                dry += 1
                continue
            w = struct.unpack("<I", bytes(uc.mem_read(ring + 24 + 4 * (tail & mask), 4)))[0]
            r70, r36 = w >> 16, w & 0xFFFF
            if r70 & 0xFF00 or not mic_pa_ok(r36, (tx or {}).get("pa_low", 0xAAD7)):
                bad, core["ssb_on"] = 1, False
                break
            tail += 1
            regs[0x70], regs[0x36] = r70, r36
            tx.setdefault("ssb", []).append((core["ssb_t0"] + 125 * core["ssb_ticks"], r70, r36))
        uc.mem_write(ring + 4, struct.pack("<I", tail))
        uc.mem_write(ring + 12, struct.pack("<3I", dry, late, bad))

    def ssb_close(uc):
        """ssbtx_stop: the player off, the ring's bad = 2 so a module waiting for room stops"""
        if core is not None and core.get("ssb_on"):
            ssb_drain(uc)
            core["ssb_on"] = False
            uc.mem_write(core["ssb_ring"] + 20, struct.pack("<I", 2))

    def on_stub(uc, addr, size, _):
        name = NAMES[(addr - stubs) // 16]
        if calls is not None:
            calls.append((name, st["us"]))
        r0, r1, r2 = uc.reg_read(A.UC_ARM_REG_R0), uc.reg_read(A.UC_ARM_REG_R1), uc.reg_read(A.UC_ARM_REG_R2)
        ret = 0
        ssb_drain(uc)
        if tx is not None and st.get("keyed") and st["us"] >= tx.get("cut_us", float("inf")):
            # the base's transmit timeout (mod_tx_guard, on any call): keyed down as tx_off does
            if core is not None and core.get("mic_open"):
                ssb_close(uc)
                mic_close()
            st["keyed"], st["pa"] = False, False
            if level >= 14:
                regs[0x30] = 0xBFF1
                regs[0x33] = regs.get(0x33, 0) & ~0x0020
            tx.setdefault("log", []).append(("tx_off", "cut", st["us"]))
            tx["cut_us"] = float("inf")
        if name == "say":
            st["said"].append(bytes(uc.mem_read(r0, 64)).split(b"\0")[0].decode())
            assert len(st["said"][-1]) <= 60, st["said"][-1]
            st["us"] += 5000
        elif name == "ticks":
            st["us"] += 4000                       # 25 calls (6400 samples) per 100 ms window
            ret = (st["us"] // 100) & 0xFFFF
        elif name == "fd_read":
            st["us"] += read_us
            v = fsk.read(r0, st["us"]) if fsk is not None else None
            if v is None:
                assert r0 != 0x5F, "read the FSK FIFO"
                ret = regs.get(r0, 0)
                ret = ret(st["us"]) if callable(ret) else ret
            else:
                ret = v
        elif name == "fd_write":
            st["us"] += write_us(r0, st["us"]) if callable(write_us) else write_us
            st["writes"].append((r0, r1))
            if fsk is not None:
                fsk.write(r0, r1, st["us"])
            if tx is not None:
                tx.setdefault("w", []).append((r0, r1, st["us"]))
                tx.setdefault("w_ns", []).append(st["us"] * 1000 + st.get("ns", 0))
            if r0 == 0x33 and gp0_gate and not (regs.get(0x33, 0) ^ r1) & ~0x0101 & 0xFFFF:
                regs[r0] = r1
            elif (r0 == 0x30 and level >= 14 and not (regs.get(0x30, 0) ^ r1) & ~0x0206 & 0xFFFF
                  and not (r1 & 4 and st.get("pa")
                           and not (level >= 20 and st.get("keyed") and mic_air_ok(st.get("key_hz", rx_hz))))):
                regs[r0] = r1                      # level 14: the audio block enables, no mic with the PA on
                                                   # (level 20: unless the transmit gate takes it)
            elif (r0 == 0x36 and level >= 21 and st.get("keyed") and mic_air_ok(st.get("key_hz", rx_hz))
                  and mic_pa_ok(r1, (tx or {}).get("pa_low", 0xAAD7))):
                regs[r0] = r1                      # level 21: the envelope, at most low power
            elif r0 in REFUSED:
                ret = -1
            else:
                regs[r0] = r1
        elif name == "delay_us":
            st["us"] += r0
        elif name == "tune" and tune is not None:
            tune(r0, r1, st["us"])
            st["us"] += 400                        # band GPIOs, frequency, filter, RX on: ~6 SPI writes
        elif name == "rx_hz":
            ret = rx_hz
        elif name in ("key_down", "key_poll"):
            ret = int(any(a <= st["us"] < b for a, b in keys))
        elif name in ("cal_read", "cal_write"):
            assert cal is not None, f"{name} called"
            flash = cal.setdefault("flash", b"\xff" * 64)
            if r1 > 64:
                ret = -1
            elif name == "cal_read":
                uc.mem_write(r0, flash[:r1])
                ret = r1
            elif cal.get("writes") or (tx and tx.get("log") and tx["log"][-1][0] != "tx_off"):
                ret = -1
            else:
                data = bytes(uc.mem_read(r0, r1))
                cal["flash"] = data + flash[len(data):]
                cal.setdefault("writes", []).append(data)
        elif name in ("fl_read", "fl_prog", "fl_erase"):
            assert spi is not None, f"{name} called"
            mem = spi.setdefault("mem", bytearray(b"\xff" * (FL_READ_HI - FL_LO)))
            for k in ("progs", "erases", "refused"):
                spi.setdefault(k, 0)
            ret = -1
            in_ob = level >= 15 and OB_LO <= r0 < OB_HI
            writable = (FL_LO <= r0 < FL_HI or in_ob) and not st.get("keyed")
            if name == "fl_prog" and in_ob and st.get("keyed") and not st.get("pa", True):
                writable = True                    # level 15: an outbox page keyed with the PA off
            if name == "fl_read":
                if FL_LO <= r0 < FL_READ_HI and r2 <= FL_READ_HI - r0 and r0 not in spi.get("unread", ()):
                    uc.mem_write(r1, bytes(mem[r0 - FL_LO:r0 - FL_LO + r2]))
                    st["us"] += int(r2 * spi.get("read_us", 0))
                    ret = 0
            elif name == "fl_prog":
                if writable and 0 < r2 <= 256 and (r0 & 255) + r2 <= 256:
                    for i, b in enumerate(uc.mem_read(r1, r2)):
                        mem[r0 - FL_LO + i] &= b
                    spi["progs"] += 1
                    ret = 0
            elif writable and r0 % 4096 == 0 and spi["erases"] < 32:
                mem[r0 - FL_LO:r0 - FL_LO + 4096] = b"\xff" * 4096
                spi["erases"] += 1
                ret = 0
            if ret:
                spi["refused"] += 1
        elif name in ("tx_on", "tx_off", "tx_pa"):
            assert tx is not None, f"{name} called"
            tx.setdefault("log", []).append((name, r0, st["us"]))
            if name == "tx_on" and tx.get("model_ask"):
                # the base's transmit timeout (docs/tx-timeout.md): an ask over KM_SET_TOT's limit
                # refused before it keys; else keyed down at the ask's end (the next call after it)
                tot_ms = 15000 * (settings or {}).get("tot", 8)
                tx["on_ret"] = -1 if r0 > tot_ms else 0
                if not tx["on_ret"]:
                    tx["cut_us"] = tx["dead_us"] = st["us"] + 1000 * r0
            if name == "tx_on" and not tx.get("on_ret", 0):
                st["keyed"] = True
                st["key_hz"] = st.get("tx_hz") or rx_hz    # level 21: tx_hz's, else rx_hz
                tx.setdefault("hz", []).append(st["key_hz"])
            elif name == "tx_off":
                st["keyed"] = False
            if fsk is not None and name != "tx_pa":
                st["us"] += fsk.key(name, st["us"]) or 0   # (tx_on takes 1.4-1.9 s on the radio)
            if level >= 14:                        # the core's REG_30 words, and the PA's state
                if name == "tx_on" and tx.get("on_ret", 0) == 0:
                    regs[0x30], st["pa"] = 0xC1FA, True
                    # the red TX LED: the driver drives REG_33's GPIO5 high (fd6818.rs set_tx_led), so
                    # a REG_33 value read before tx_on is stale once keyed (2026-12-24, micgp0)
                    regs[0x33] = (regs.get(0x33, 0) & ~0x2000) | 0x0020
                elif name == "tx_off":
                    if core is not None and core.get("mic_open"):
                        ssb_close(uc)              # level 21: and the SSB player before it
                        mic_close()                # level 20: tx_off closes the mic input
                    regs[0x30], st["pa"] = 0xBFF1, False
                    regs[0x33] = regs.get(0x33, 0) & ~0x0020
                elif st["us"] < tx.get("dead_us", float("inf")):
                    st["pa"] = bool(r0)
                    if r0 and not (level >= 20 and st.get("keyed") and mic_air_ok(st.get("key_hz", rx_hz))):
                        regs[0x30] = regs.get(0x30, 0) & ~4
            if name == "tx_on":
                ret = tx.get("on_ret", 0)
            elif name == "tx_pa" and st["us"] >= tx.get("dead_us", float("inf")):
                ret = -1                           # the core's time limit keyed down
        elif name in ("lcd_text", "lcd_bar", "lcd_wf", "lcd_flush", "lcd_glyphs", "lcd_big"):
            need = {"lcd_glyphs": 9, "lcd_big": 18}.get(name, 6)
            assert lcd is not None and level >= need, f"{name} called (level {level})"
            scr = lcd.setdefault("scr", {"text": [""] * 6, "bar": [(0, 0)] * 6, "wf": (0, 0, 0), "gl": (0, 0),
                                         "big": 0})
            if name == "lcd_big" and 1 <= r0 <= 4:
                scr["big"] = scr["big"] | (1 << r0) if r1 else scr["big"] & ~(1 << r0)
            if name == "lcd_text" and 0 <= r0 < 6:
                # (latin-1: a module's glyph bytes 0x80 + k come through as chr(0x80 + k), and
                # below level 9 the firmware shows '?' for them, as for any byte outside 0x20-0x7E)
                t = bytes(uc.mem_read(r1, 21)).split(b"\0")[0].decode("latin-1") if r1 else ""
                t = "".join(c if " " <= c <= "~" or (level >= 9 and 0x80 <= ord(c) < 0x88) else "?" for c in t)
                scr["text"][r0] = t
            elif name == "lcd_glyphs":
                scr["gl"] = (r0, max(0, min(8, r1 if r1 < 1 << 31 else 0)) if r0 else 0)
            elif name == "lcd_bar" and 0 <= r0 < 6:
                scr["bar"][r0] = (min(r1, r2), r2)
            elif name == "lcd_wf":
                rows = max(0, min(30, r1 if r1 < 1 << 31 else 0)) if r0 else 0
                scr["wf"] = (r0, rows, r2 % rows if rows else 0)
            elif name == "lcd_flush":
                ptr, rows, head = scr["wf"]
                wf = [bytes(uc.mem_read(ptr + 16 * ((head + i) % rows), 16)) for i in range(rows)]
                gp, gn = scr["gl"]
                gl = [struct.unpack("<6H", bytes(uc.mem_read(gp + 12 * k, 12))) for k in range(gn)]
                lcd.setdefault("frames", []).append({"us": st["us"], "text": list(scr["text"]),
                                                     "bar": list(scr["bar"]), "wf": wf, "glyphs": gl,
                                                     "big": scr.get("big", 0)})
                st["us"] += 30000
        elif name in ("clock_set", "clock_get"):
            assert level >= 8 and clock is not None, f"{name} called (level {level})"
            if name == "clock_set":
                clock.setdefault("sets", []).append((st["us"], r0, r1, r2))
                clock["fix"] = (st["us"], r0, r1, r2)
                ret = 1
            elif clock.get("fix") is None:
                ret = -1
            else:
                t, ms, date, w = clock["fix"]
                e = (st["us"] - t) // 1000
                vals = ((ms + e) % 86_400_000, date, w + e // 4000)
                for ptr, v in zip((r0, r1, r2), vals):
                    if ptr:
                        uc.mem_write(ptr, int(v).to_bytes(4, "little"))
        elif name == "setting":
            assert level >= 10 and settings is not None, f"setting called (level {level})"
            v = r1 - (1 << 32) if r1 & 0x80000000 else r1
            settings.setdefault("log", []).append((st["us"], r0, v, r2))
            saves = settings.setdefault("saves", [])
            if r0 == 1 and level >= 18 and (v <= 0 or 5 <= v <= 120):   # KM_SET_LOCK (level 18)
                if v >= 0:
                    settings["lock"] = v
                ret = settings.setdefault("lock", 10)
            elif r0 == 4 and "tot" in settings and v != 0 and v <= 8:   # KM_SET_TOT, 15 s steps
                if v > 0:
                    settings["tot"] = v
                ret = settings["tot"]
            elif r0 != 0 or v > 7:                 # KM_SET_LIGHT, KM_LIGHT_MAX
                ret = -1
            else:
                if v >= 0:
                    settings["light"] = v
                ret = settings.setdefault("light", 2)
            if r2 and ret >= 0:
                if settings.get("refuse_save") or len(saves) >= 4:   # (keyed, KM_SET_SAVES)
                    ret = -1
                else:
                    saves.append(settings.setdefault("light", 2))   # the record: light (and lock)
        elif name == "led":
            assert level >= 7, "led called below level 7"
            if led is not None:
                led.append((st["us"], r0))
        elif name == "sotto_play":
            assert level >= 11, f"sotto_play called (level {level})"
            r3 = uc.reg_read(A.UC_ARM_REG_R3)
            sp = uc.reg_read(A.UC_ARM_REG_SP)
            from_p = int.from_bytes(bytes(uc.mem_read(sp, 4)), "little")
            from_s = uc.mem_read(from_p, 16).split(b"\0", 1)[0].decode("latin1") if from_p else ""
            sc_lo, sc_hi = ram + scratch_at, ram + scratch_at + spare
            if r2 != 0xA9:
                ret = -2
            elif r1 > 0 and (r0 < sc_lo or r0 + 6 * r1 > sc_hi):
                ret = -1
            else:
                sf = bytes(uc.mem_read(r0, 6 * r1)) if r1 else b""
                if core is not None:
                    core["play"] = {"sf": sf, "n": r1, "codec": r2, "flags": r3, "from": from_s}
                ret = 0
        elif name == "cable_read":
            assert level >= 18 and cable is not None, f"cable_read called (level {level})"
            ring = cable.setdefault("ring", bytearray())
            rx = cable.setdefault("rx", [])
            while rx and rx[0][0] <= st["us"]:
                ring += rx.pop(0)[1][:max(0, 256 - len(ring))]
            got = bytes(ring[:r1])
            del ring[:len(got)]
            if got:
                uc.mem_write(r0, got)
            cable.setdefault("reads", []).append((st["us"], got))
            st["us"] += 5 + 2 * len(got)
            ret = len(got)
        elif name == "key_held":
            # level 18: keypad spans (from_us, to_us, key) give the key and how long it is held
            assert level >= 18, f"key_held called (level {level})"
            span = next(((a, k) for a, b, k in (keypad or ()) if a <= st["us"] < b), None)
            ch = span[1] if span else ""
            ret = ord(ch) if ch else 0
            if r0:
                held_ms = (st["us"] - span[0]) // 1000 if span else 0
                uc.mem_write(r0, int(held_ms).to_bytes(4, "little"))
        elif name == "battery_mv":
            assert level >= 18, f"battery_mv called (level {level})"
            ret = (core or {}).get("mv", 8000)
        elif name == "lamp":
            assert level >= 18 and core is not None, f"lamp called (level {level})"
            lamps = core.setdefault("lamps", {0: 1, 1: 0})
            v = r1 - (1 << 32) if r1 & 0x80000000 else r1
            if r0 not in (0, 1):
                ret = -1
            else:
                if v >= 0:
                    lamps[r0] = int(v > 0)
                    core.setdefault("lamp_log", []).append((st["us"], r0, int(v > 0)))
                ret = lamps[r0]
        elif name == "spk":
            # level 18: core["spk"] logs ("open" | "close", us) and ("play", us, samples)
            assert level >= 18 and core is not None, f"spk called (level {level})"
            log = core.setdefault("spk", [])
            n = r2 if r2 < 1 << 31 else -1
            is_open = core.get("spk_open", False)
            if r0 == 0 and not is_open and not (tx or {}).get("on"):
                core["spk_open"] = True
                log.append(("open", st["us"]))
                st["us"] += 30000
                ret = 0
            elif r0 == 1 and is_open and r1 and n >= 0:
                log.append(("play", st["us"], struct.unpack(f"<{n}h", bytes(uc.mem_read(r1, 2 * n)))))
                st["us"] += n * 1_000_000 // 16000
                ret = int(any(a <= st["us"] < b for a, b in keys))
            elif r0 == 2:
                if is_open:
                    log.append(("close", st["us"]))
                    st["us"] += 20000
                core["spk_open"] = False
                ret = 0
            else:
                ret = -1
        elif name == "mic":
            # level 20 (op 0, 8 kHz) and level 22 (op 3, 16 kHz): the mic input. core["mic_fn"](k)
            # is sample k from the open (default 0); core["mic_log"] logs ("open" | "open_16k" |
            # "close", us, ret); core["mic_lost"] the samples a full ring dropped. Keyed only; -4
            # with the PA on outside the transmit gate
            assert level >= 20 and core is not None, f"mic called (level {level})"
            n = r2 if r2 < 1 << 31 else -1
            log = core.setdefault("mic_log", [])
            if r0 in (0, 3):
                if (r0 == 3 and level < 22) or not st.get("keyed") or core.get("mic_open") or not r1 or n <= 0:
                    ret = -1
                elif st.get("pa") and not mic_air_ok(st.get("key_hz", rx_hz)):
                    ret = -4
                elif n < 16 or n & (n - 1):
                    ret = -3
                else:
                    core.update(mic_open=True, mic_16k=(r0 == 3), mic_t0=st["us"], mic_taken=0,
                                mic_ring=n, mic_lost=0,
                                mic_saved=(regs.get(0x30, 0), regs.get(0x33, 0), regs.get(0x34, 0)))
                    regs[0x34] = (regs.get(0x34, 0) & 0xFFF0) | 12
                    regs[0x33] = regs.get(0x33, 0) & ~0x0100
                    regs[0x30] = regs.get(0x30, 0) | 4
                    ret = 1
                log.append(("open_16k" if r0 == 3 else "open", st["us"], ret))
            elif r0 == 1:
                ret = 0
                if core.get("mic_open") and r1 and n > 0:
                    dt = st["us"] - core["mic_t0"]
                    due = dt * 16 // 1000 if core.get("mic_16k") else dt // 125
                    waiting = due - core["mic_taken"]
                    if waiting > core["mic_ring"]:
                        core["mic_lost"] += waiting - core["mic_ring"]
                        core["mic_taken"] = due - core["mic_ring"]
                        waiting = core["mic_ring"]
                    ret = min(n, waiting)
                    fn = core.get("mic_fn") or (lambda k: 0)
                    k0 = core["mic_taken"]
                    uc.mem_write(r1, struct.pack(f"<{ret}h", *(max(-32768, min(32767, int(fn(k))))
                                                             for k in range(k0, k0 + ret))))
                    core["mic_taken"] += ret
                    st["us"] += 2 + ret // 8
            elif r0 == 2:
                ssb_close(uc)                      # level 21: the player rides the mic's interrupt
                ret = mic_close()
            else:
                ret = -1
        elif name == "tx_hz":
            # level 21: the next tx_on's frequency, inside the module band lock (pager.rs mod_tx_ranges)
            assert level >= 21, f"tx_hz called (level {level})"
            if st.get("keyed"):
                ret = -2
            elif any(a <= r0 <= b for a, b in MOD_TX_RANGES):
                st["tx_hz"], ret = r0, 0
            else:
                ret = -1
        elif name == "ssb":
            # level 21: the polar SSB player. op 0 opens on the ring at r1 (r2 slots): keyed inside
            # the gate with the mic open, else -1; -2 open already; -3 the ring. op 1 closes.
            assert level >= 21 and core is not None, f"ssb called (level {level})"
            if r0 == 0:
                if not (st.get("keyed") and core.get("mic_open") and mic_air_ok(st.get("key_hz", rx_hz))
                        and r1):
                    ret = -1
                elif core.get("ssb_on"):
                    ret = -2
                elif r2 < 16 or r2 & (r2 - 1):
                    ret = -3
                else:
                    uc.mem_write(r1, struct.pack("<6I", 0, 0, r2 - 1, 0, 0, 0))
                    core.update(ssb_on=True, ssb_ring=r1, ssb_t0=st["us"], ssb_ticks=0)
                    ret = 0
            elif r0 == 1:
                ssb_close(uc)
            else:
                ret = -1
        elif name == "key_locked":
            # level 19: core["locked"] (default False) is the keypad lock's state
            assert level >= 19 and core is not None, f"key_locked called (level {level})"
            lk = core.get("locked")                        # or a function of the time in us
            ret = int(bool(lk(st["us"]) if callable(lk) else lk))
        elif name == "udiv":
            assert level >= 18, f"udiv called (level {level})"
            ret = r0 // r1 if r1 else 0
        elif name == "dec":
            assert level >= 18, f"dec called (level {level})"
            w = r2 - (1 << 32) if r2 & 0x80000000 else r2
            txt = str(r1).rjust(max(1, min(10, w)), "0").encode() + b"\0"
            uc.mem_write(r0, txt)
            ret = r0 + len(txt) - 1
        elif name == "ms":
            ret = st["us"] // 1000
        elif name == "scratch":
            ret = ram + scratch_at
            uc.mem_write(r0, spare.to_bytes(4, "little"))
        uc.reg_write(A.UC_ARM_REG_R0, ret & 0xFFFFFFFF)
    mu.hook_add(unicorn.UC_HOOK_CODE, on_stub, begin=stubs, end=stubs + 16 * len(NAMES))
    mu.reg_write(A.UC_ARM_REG_R0, api)
    mu.reg_write(A.UC_ARM_REG_SP, sp0)
    mu.reg_write(A.UC_ARM_REG_LR, stop | 1)
    low = ram + 0x6000 + (spare + 3 & ~3 if scratch_at == 0x6000 else 0)
    if paint:
        mu.mem_write(low, b"\xCD" * (sp0 - low))
    mu.emu_start(base + entry | 1, stop, count=count)
    r = mu.reg_read(A.UC_ARM_REG_R0)
    if paint:
        mem = bytes(mu.mem_read(low, sp0 - low))
        st["stack"] = sp0 - low - next((i for i, b in enumerate(mem) if b != 0xCD), sp0 - low)
    if lcd is not None:
        lcd["st"] = st                             # the run's state: us, odr, spk, ...
    return (r - (1 << 32) if r & 0x80000000 else r), st["said"], regs, st["writes"]


# Aura's keypad (src/device/keypad.rs at edf3b98): key -> (scan phase, column); phase 0 drives no
# row (the side keys), phases 1-5 drive PB0, PB4, PB10, PB11, PB9 low
KEYPOS = {k: (i // 4, i % 4) for i, k in enumerate("_A_B78#9450612*3MUXDVW_N") if k != "_"}
ROWPIN = [None, 0, 4, 10, 11, 9]

START = {0x34: 0x0000, 0x35: 0x0000, 0x33: 0xd300, 0x31: 0x0000, 0x04: 0x0000,
         0x67: (174 - 120) << 1}


def windows(said, tag):
    out = {}
    for ln in said:
        if ln.startswith(tag) and " e=" in ln:
            f = dict(kv.split("=") for kv in ln.split()[2:])
            out[ln.split(" 34=")[0]] = {k: int(v, 16 if k == "34" else 10) for k, v in f.items()}
    return out


@need_clang
def test_builds_fits_level_2():
    code, entry = k6mod.build(SRC)
    assert entry == 0 and k6mod.source_level(SRC) == 2
    assert 16 + len(code) + 8 <= 4096, len(code)


@need_clang
def test_finds_the_frame_clock_and_restores():
    ret, said, regs, writes = run(START)
    assert said[0].startswith("i2s start rssi=-120")
    assert said[1] == "i2s 31=0000 33=d300 34=0000 35=0000 04=0000"
    assert said[2] == "i2s 24=0000 25=0000 26=0000 27=0000 28=0000"
    assert said[3] == "pb moder=00000000 pupdr=00000000 idr=0012"
    assert "i2s 33 d300 -> d200" in said
    assert len([s for s in said if s.startswith("r")]) == 16
    sweep = windows(said, "sel")
    assert len(sweep) == 16
    assert sweep["sel f"]["e"] > 1000 and all(sweep[f"sel {s:x}"]["e"] == 0 for s in range(15))
    en = [ln for ln in said if ln.startswith("en 31 34=000d")]
    assert en, said
    w = {k: int(v, 16 if k == "34" else 10) for k, v in (kv.split("=") for kv in en[0].split()[2:])}
    assert w["34"] == 0x000d and abs(w["e"] - w["n"] // PERIOD) <= 1 and w["t"] >= 1000
    d = said[said.index(en[0]) + 1]
    assert d.startswith("d ") and set(d.split()[1:]) == {str(PERIOD)}
    assert ret == w["e"]
    assert said[-1] == f"i2s done 34=0000 31=0000 33=d300 best={ret}"
    assert regs[0x34] == 0 and regs[0x31] == 0 and regs[0x04] == 0 and regs[0x33] == 0xd300
    assert {r for r, _ in writes} <= {0x34, 0x31, 0x04, 0x33}
    assert {v for r, v in writes if r == 0x33} == {0xd200, 0xd300}
    # only GP0's nibble ever changes
    assert all(v & 0xFFF0 == 0x0000 for r, v in writes if r == 0x34)


@need_clang
def test_no_writes_unless_safe():
    ret, said, regs, writes = run(START, moder=0x4)          # PB1 an output
    assert ret == -4 and writes == [] and "not an input" in said[-1]
    ret, said, regs, writes = run(START, gp0_gate=False)    # 6473ca7: REG_33 refused
    assert ret == -5 and writes == [(0x33, 0xd200)] and "REG_33 bit 8" in said[-1]
    assert regs[0x33] == 0xd300
    base = [ln for ln in said if ln.startswith("base")][0]   # the pull-up: high, no edges
    assert " e=0 " in base and base.split(" n=")[1].split()[0] == base.split(" h=")[1].split()[0]


def cap_model(sel, reads, regs, us):
    """12: a clock, 3 samples a half period; 13: one high sample in 32 (a frame pulse); with
    REG_31 bit 0 a 64-sample frame; 14: 5 high, 7 low; 15: every sample; 9: every 20,000"""
    if sel == 12:
        return (reads // 3) & 1
    if sel == 13:
        return 1 if reads % (64 if regs.get(0x31, 0) & 1 else 32) == 0 else 0
    if sel == 14:
        return 1 if reads % 12 < 5 else 0
    if sel == 15:
        return reads & 1
    if sel == 9:
        return (reads // 20000) & 1
    return 0


@need_clang
def test_cap_builds_fits_level_2():
    code, entry = k6mod.build(CAP)
    assert entry == 0 and k6mod.source_level(CAP) == 2
    assert 16 + len(code) + 8 + 256 <= 4096, len(code)     # room for a 64-word capture at least


@need_clang
def test_cap_run_lengths():
    ret, said, regs, writes = run(START, src=CAP, model=cap_model, spare=1424)
    assert ret == 356, said
    assert said[0].startswith("cap start 33=d300 words=356 caps=")
    by = {}
    tag = None
    for ln in said[1:]:
        if ln.startswith("cap ") and " runs=" in ln:
            tag = ln.split()[1]
            by[tag] = [ln]
        elif tag:
            by[tag].append(ln)
    assert set(by) >= {"12", "13", "14", "15", "13+"}
    assert by["12"][1] == " hi 3:" + str(int(by["12"][1].split(":")[1])) and by["12"][2].startswith(" lo 3:")
    assert by["13"][1].startswith(" hi 1:") and by["13"][2].startswith(" lo 31:")
    assert by["13+"][2].startswith(" lo 32:")             # 63 low samples count as 32+
    assert by["14"][1].startswith(" hi 5:") and by["14"][2].startswith(" lo 7:")
    assert by["15"][1].startswith(" hi 1:") and by["15"][2].startswith(" lo 1:")
    assert " max=1/31" in by["13"][0]
    slow = [ln for ln in said if ln.startswith("slow 09")][0]
    assert " e=" in slow and int(slow.split(" e=")[1].split()[0]) > 2
    d = said[said.index(slow) + 1]
    assert set(d.split()[1:]) == {"20000"}
    assert said[-1] == "cap done 34=0000 31=0000 33=d300"
    assert regs[0x33] == 0xd300 and regs[0x34] == 0 and regs[0x31] == 0
    assert {r for r, _ in writes} <= {0x34, 0x31, 0x33}


@need_clang
def test_cap_refused_on_old_image():
    ret, said, regs, writes = run(START, src=CAP, model=cap_model, spare=1424, gp0_gate=False)
    assert ret == -5 and "PR #68" in said[-1] and regs[0x33] == 0xd300


def rssi_reg(dbm):
    return (dbm + 174) << 1


def tone_model(sel, reads, regs, us):
    """a carrier from 3 s to 8 s: code 11 then toggles every 3650 reads (the sign of a tone);
    off it, and code 9 always, every 40,000; code 13 is half ones"""
    if sel == 11 and 3_000_000 <= us < 8_000_000:
        return (reads // 3650) & 1
    if sel in (9, 11):
        return (reads // 40000) & 1
    if sel == 13:
        return reads & 1
    return 0


@need_clang
def test_tone_follows_the_carrier():
    regs = {**START, 0x67: lambda us: rssi_reg(-50 if 3_000_000 <= us < 8_000_000 else -105)}
    ret, said, regs, writes = run(regs, src=TONE, model=tone_model, spare=2128)
    assert said[0] == "tone start floor=-105 words=375"
    assert "tone waiting for a carrier" in said
    cyc = [ln for ln in said if ln.startswith("c ") and " 11 e=" in ln]
    on = [ln for ln in cyc if "rssi=-50" in ln]
    assert len(cyc) == ret and ret > 4 and len(on) == ret - 2, said
    g = [ln for ln in said if ln.startswith("c 3 11 g")][0]
    assert set(g.split()[4:]) == {"3650"}
    dens = [ln for ln in said if ln.startswith("c 0 13 d")]
    assert dens and set(" ".join(dens).replace("c 0 13 d", "").split()) == {"128"}
    assert said[-1] == f"tone done cycles={ret}"
    assert regs[0x33] == 0xd300 and regs[0x34] == 0
    assert {r for r, _ in writes} <= {0x34, 0x33}


FM = os.path.join(ROOT, "c", "k6", "mod", "gp0fm.c")


def fm_model():
    """code 13: a first-order sigma-delta of 0.5 + 0.35 sin(2 pi 17 kHz t) while the carrier is
    up (3 s on), 50% otherwise; t = PB1 reads / 24 MHz"""
    import math
    st = {"acc": 0.0}

    def model(sel, reads, regs, us):
        if sel != 13:
            return 0
        d = 0.5
        if us >= 3_000_000:
            d += 0.35 * math.sin(2 * math.pi * 17000 * reads / 24e6)
        st["acc"] += d
        if st["acc"] >= 1:
            st["acc"] -= 1
            return 1
        return 0
    return model


@need_clang
def test_fm_records_the_if():
    regs = {**START, 0x67: lambda us: rssi_reg(-21 if us >= 3_000_000 else -103)}
    ret, said, regs, writes = run(regs, src=FM, model=fm_model(), spare=256)
    assert ret == 256 and said[0].startswith("fm start floor=-103 bytes=256 cal caps=10 t=")
    assert said[1] == "fm waiting for a carrier"
    for k in range(2):
        rows = [ln for ln in said if ln.startswith(f"x {k} ")]
        assert len(rows) == 11 and all(len(r) <= 60 for r in rows)
        data = bytes.fromhex("".join(r.split()[3] for r in rows))
        assert len(data) == 256 and max(data) <= 128
        x = [v - 64 for v in data]
        zc = sum(1 for a, b in zip(x, x[1:]) if (a < 0) != (b < 0))
        # 256 outputs of 256 reads at 24 MHz = 2.73 ms of 17 kHz: about 93 crossings
        assert 80 <= zc <= 105, zc
    assert said[-1] == "fm done"
    assert regs[0x33] == 0xd300 and regs[0x34] == 0


@need_clang
def test_raw_records_the_bitstream():
    """gp0raw: the same run, but each capture holds the raw samples, first in bit 31 of each
    little-endian word"""
    raw = os.path.join(ROOT, "c", "k6", "mod", "gp0raw.c")
    regs = {**START, 0x67: lambda us: rssi_reg(-21 if us >= 3_000_000 else -103)}
    ret, said, regs, writes = run(regs, src=raw, model=fm_model(), spare=1600)
    assert ret == 1600 and said[0].startswith("fm start floor=-103 bytes=1600")
    rows = [ln for ln in said if ln.startswith("x 1 ")]
    data = bytes.fromhex("".join(r.split()[3] for r in rows))
    words = [int.from_bytes(data[i:i + 4], "little") for i in range(0, len(data), 4)]
    bits = [(w >> (31 - b)) & 1 for w in words for b in range(32)]
    assert len(bits) == 12800 and 0.4 < sum(bits) / len(bits) < 0.6
    dens = [sum(bits[i:i + 256]) - 128 for i in range(0, len(bits), 256)]
    zc = sum(1 for a, b in zip(dens, dens[1:]) if (a < 0) != (b < 0))
    # 12800 reads at 24 MHz = 0.53 ms of 17 kHz: about 18 crossings
    assert 14 <= zc <= 22, (zc, dens)
    assert said[-1] == "fm done" and regs[0x33] == 0xd300 and regs[0x34] == 0
    assert {r for r, _ in writes} <= {0x34, 0x33}


DMA_SRC = os.path.join(ROOT, "c", "k6", "mod", "gp0dma.c")


def k6_clock(read_ns=500, rcc_apb2=0):
    """RCC, TIM14 and TIM17 as on the K6, on the run's own time (st["us"]): TIM17 counts 96 MHz
    cycles while it runs, TIM14 100 us ticks. Each counter read moves time on by read_ns, so a
    module spinning on them sees time pass. -> (mmio, rcc, tim)"""
    rcc = {0x14: 0x14, 0x18: rcc_apb2}
    tim = {}

    def tick(st):
        st["ns"] = st.get("ns", 0) + read_ns
        st["us"] += st["ns"] // 1000
        st["ns"] %= 1000

    def cycles(st):
        return st["us"] * 96 + st.get("ns", 0) * 96 // 1000

    def rcc_r(uc, off, size, st):
        return rcc.get(off, 0)

    def rcc_w(uc, off, size, value, st):
        rcc[off] = value

    def tim_r(uc, off, size, st):
        if off == 0x24:
            tick(st)
            if tim.get(0x00, 0) & 1:
                return (cycles(st) - tim["c0"]) & 0xFFFF
            return tim.get("held", 0)
        return tim.get(off, 0)

    def tim_w(uc, off, size, value, st):
        assert rcc[0x18] & (1 << 18), "TIM17 written with its clock off"
        if off == 0x00 and value & 1 and not tim.get(0x00, 0) & 1:
            tim["c0"] = cycles(st) - tim.get("held", 0)
        elif off == 0x00 and not value & 1 and tim.get(0x00, 0) & 1:
            tim["held"] = (cycles(st) - tim["c0"]) & 0xFFFF
        tim[off] = value

    def t14_r(uc, off, size, st):
        assert off == 0x24, hex(off)
        tick(st)
        return (st["us"] // 100) & 0xFFFF

    def t14_w(uc, off, size, value, st):
        raise AssertionError("module wrote TIM14")
    mmio = [(0x40021000, 0x400, rcc_r, rcc_w), (0x40014800, 0x400, tim_r, tim_w),
            (0x40002000, 0x400, t14_r, t14_w)]
    return mmio, rcc, tim


def dma_bench(f_if=17000.0, dev=4000.0, f_tone=1000.0, rcc_apb2=0, ccr1=0, dma_hz=5.71e6):
    """RCC, TIM14, TIM17 and DMA channel 1 as on the K6 (run 7): the channel runs flat out at
    dma_hz whenever it and TIM17 are on with a DMA request enabled, whatever the ARR. Each read
    of CNDTR1 then moves it on by half an output's worth of transfers, writing GPIOB IDR bytes
    (PB4 high, PB1 a first-order sigma-delta of an FM IF) into the ring (f_if: Hz, or a
    function of (times, the chip's registers) giving Hz); TIM17's counter follows
    the DMA's time at 96 MHz; TIM14's (100 us ticks) moves 7 us a read"""
    import numpy as np
    rcc = {0x14: 0x14 | (1 if ccr1 else 0), 0x18: rcc_apb2}
    tim, dma = {}, {0x08: ccr1}
    sim = {"t": 0.0, "acc": 0.0, "phase": 0.0, "written": 0, "us14": 0.0, "L": 64}

    def rcc_r(uc, off, size, st):
        return rcc.get(off, 0)

    def rcc_w(uc, off, size, value, st):
        rcc[off] = value

    def tim_r(uc, off, size, st):
        if off == 0x24:
            return int(sim["t"] * 96e6) & 0xFFFF
        return tim.get(off, 0)

    def tim_w(uc, off, size, value, st):
        assert rcc[0x18] & (1 << 18), "TIM17 written with its clock off"
        tim[off] = value

    def t14_r(uc, off, size, st):
        assert off == 0x24, hex(off)
        sim["us14"] += 7
        return int(sim["us14"] / 100) & 0xFFFF

    def t14_w(uc, off, size, value, st):
        raise AssertionError("module wrote TIM14")

    def produce(uc, n):
        fs = dma_hz
        t = sim["t"] + np.arange(n) / fs
        ft = f_tone(t) if callable(f_tone) else f_tone
        fi = f_if(t, sim["st"]["regs"]) if callable(f_if) else f_if
        ph = sim["phase"] + 2 * np.pi * np.cumsum(fi + dev * np.sin(2 * np.pi * ft * t)) / fs
        d = 0.5 + 0.3 * np.sin(ph)
        acc = sim["acc"] + np.cumsum(d)
        bits = np.diff(np.floor(np.concatenate(([sim["acc"]], acc)))).astype(np.uint8)
        sim["t"] += n / fs
        sim["phase"] = ph[-1]
        sim["acc"] = acc[-1] - np.floor(acc[-1])
        return bytes((0x10 | (bits << 1)).tolist())

    def dma_r(uc, off, size, st):
        sim["st"] = st
        if not rcc[0x14] & 1:
            return 0x37                   # what the K6 reads with the DMA's clock off (run 8)
        if off == 0x0C and dma.get(0x08, 0) & 1 and tim.get(0x00, 0) & 1 and \
                tim.get(0x0C, 0) & 0x300:
            ring, n = dma[0x14], dma[0x0C]
            step = 32
            data = produce(uc, step)
            rsz = sim["rsz"]
            pos = rsz - n
            first = min(step, rsz - pos)
            uc.mem_write(ring + pos, data[:first])
            if first < step:
                uc.mem_write(ring, data[first:])
            n -= step
            while n <= 0:
                n += rsz
            dma[0x0C] = n
            sim["written"] += step
        return dma.get(off, 0)

    def dma_w(uc, off, size, value, st):
        assert rcc[0x14] & 1, "DMA written with its clock off"
        if off == 0x04:
            return
        dma[off] = value
        if off == 0x08 and value & 1:
            assert dma[0x10] == 0x48000410 and dma[0x0C] in (512, 1024)
            sim["rsz"] = dma[0x0C]
            assert value & 0xFFE == (3 << 12 | 1 << 7 | 1 << 5) & 0xFFE, hex(value)
    mmio = [(0x40021000, 0x400, rcc_r, rcc_w), (0x40014800, 0x400, tim_r, tim_w),
            (0x40020000, 0x400, dma_r, dma_w), (0x40002000, 0x400, t14_r, t14_w)]
    return mmio, rcc, tim, dma, sim


def dma_build_small(tmp_path):
    w = tmp_path / "gp0dma_small.c"
    w.write_text(f'#define BLK 940u\n#define NBLK 6\n#include "{DMA_SRC}"\n')
    return str(w)


@need_clang
@pytest.mark.parametrize("spare,ring", [(1100, 1024), (800, 512)])
def test_dma_demodulates_on_the_mcu(tmp_path, spare, ring):
    mmio, rcc, tim, dma, sim = dma_bench()
    regs = {**START, 0x67: lambda us: rssi_reg(-21 if us >= 3_000_000 else -103)}
    ret, said, regs, writes = run(regs, src=dma_build_small(tmp_path), spare=spare, mmio=mmio)
    assert ret == 3, said
    rr = [ln for ln in said if ln.startswith("R ")]
    assert rr == ["R 00000000 00000015 0000 0000 0000 0000 00000000 00000000",
                  "R 00040000 00000015 0000 0000 0000 0000 00000000 00000000"], rr
    said = [ln for ln in said if ln not in rr]
    assert said[0] == f"dma start floor=-103 ring={ring}"
    pr = said[1].split()
    assert pr[0] == "p" and len(pr) == 7 and pr[1] == pr[2] == "0" and int(pr[3]) > 0, said[1]
    assert "dma waiting for a carrier" in said and said[-1] == "dma done"
    runs = [ln.split()[1] for ln in said if ln.startswith("r ")]
    assert runs == ["64", "32", "128"] * 2
    for L, nb in (("64", 6), ("32", 2), ("128", 2)):
        bl = [dict(kv.split("=") for kv in ln.split()[3:]) for ln in said
              if ln.startswith(f"b {L} ")][1:]          # the carrier pass
        assert len(bl) == nb, said
        for b in bl:
            assert "lost" not in b and 5650 <= int(b["ks"]) <= 5770, (L, b)
            assert 16700 <= int(b["if"]) <= 17300, (L, b)
            assert 0 <= int(b["idle"]) <= 100
            if L != "32":
                assert 3000 <= int(b["dev"]) <= 5000, (L, b)
                assert 850 <= int(b["tone"]) <= 1150, (L, b)
    assert all(len(ln) <= 60 for ln in said)
    # everything put back: clocks, timer, channel, chip registers
    assert rcc[0x18] == 0 and rcc[0x14] == 0x14
    assert tim[0x00] == 0 and tim[0x0C] == 0 and dma[0x08] == 0
    assert regs[0x33] == 0xd300 and regs[0x34] == 0
    assert {r for r, _ in writes} <= {0x34, 0x33}


@need_clang
def test_dma_leaves_a_busy_timer_alone(tmp_path):
    for apb2, ccr1 in ((1 << 18, 0), (0, 1)):
        mmio, rcc, tim, dma, sim = dma_bench(rcc_apb2=apb2, ccr1=ccr1)
        ret, said, regs, writes = run(START, src=dma_build_small(tmp_path), spare=1100, mmio=mmio)
        assert ret == -7 and "busy" in said[-1] and not writes and not tim
        assert rcc[0x18] == apb2 and dma[0x08] == ccr1 and rcc[0x14] == 0x14 | ccr1


@need_clang
def test_sweep_follows_the_tone(tmp_path):
    """gp0sweep: blocks while the carrier lasts; a tone stepping from 500 to 2000 Hz"""
    mmio, rcc, tim, dma, sim = dma_bench(f_tone=lambda t: np.where(t < 0.025, 500.0, 2000.0))
    w = tmp_path / "gp0sweep_small.c"
    w.write_text(f'#define BLK 940u\n#define MAXB 6u\n#include '
                 f'"{os.path.join(ROOT, "c", "k6", "mod", "gp0sweep.c")}"\n')
    regs = {**START, 0x6F: 0x1a63,
            0x67: lambda us: rssi_reg(-21 if us >= 3_000_000 else -103)}
    ret, said, regs, writes = run(regs, src=str(w), spare=1100, mmio=mmio)
    assert ret == 6, said
    said = [ln for ln in said if not ln.startswith("R ")]
    assert said[0] == "sweep start floor=-103 blk=940" and said[1] == "sweep waiting for a carrier"
    bl = [dict(kv.split("=") for kv in ln.split()[2:]) for ln in said if ln.startswith("s ")]
    assert len(bl) == 6 and all(b["af"] == "35" and "lost" not in b for b in bl)
    assert 400 <= int(bl[1]["tone"]) <= 600, bl
    for b in bl[4:]:
        assert 1850 <= int(b["tone"]) <= 2150, bl
        assert 2500 <= int(b["rms"]) <= 3000, bl
        assert 16800 <= int(b["if"]) <= 17200, bl
    assert said[-1] == "sweep done" and rcc[0x18] == 0 and dma[0x08] == 0
    assert regs[0x33] == 0xd300 and regs[0x34] == 0
