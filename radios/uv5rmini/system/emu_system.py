#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run a BLOWFANG system image for the Mini in the pi32v2-isa simulator, from the bootloader's
hand-off on: a trial image with the system behind its core, the cable loader's success record
in RAM, no key held.

    python3 emu_system.py --isa PATH/TO/pi32v2-isa --core-elf core.elf --elf system.elf \
        --flash trial-with-system.flash [--panel radio|both|none] [--rf ok|absent] [--short] [--echo]

What must happen: the trial's entry sees the record and enters the core; the core finds the
system image valid and starts it; the system sets the RF chip up for receive and tunes it to
440.850 MHz, draws its screen, reads the display's ID back, and says one report line on the
cable. The run then presses keys (one of the matrix, one direct key, both PTTs, two keys at
once), asks for the report with "BFID", holds UP until the image has stepped to a frequency
where the model's chip hears a signal (the level must go up, the squelch open, the speaker
come on), steps DOWN off it (the speaker must go off), turns monitor on with MENU, asks for
the screen with "BFSG" (the lines it says, decoded with tools/screen_grab.py, must be the
panel model's glass pixel for pixel), turns monitor off and tunes to 162.550 MHz over the
cable (the band pin must follow), asks for the short measuring line, goes back with EXIT,
turns the power knob off and on, and sends "BFUP": the system must answer, leave the request
record and reset the chip. The reset is then followed with the same RAM: the trial's entry
must take the request, and the core must come up in update mode and answer the flasher's ping.

THE RF CHIP IS KEYED ONLY THROUGH THE IMAGE'S GATE (system/rf.c, image 6 on), and the model
fails the run at once on anything outside the gate's rules: the transmit state (0xC3FA, the
microphone's converter off; any other transmit value never) written without the step before
it, off 430 to 450 MHz, with the amplifier not idle, the paths, the band pin, PR0 or the
audio not as the stock firmware keys up, a tone already on or the deviation not the stock
one; keyed for more than 30 s; the frequency, the deviation or any state but idle written
while keyed; the amplifier's register with anything but its idle value or, keyed, a bias of
1 to the low-power bias the settings flash's calibration has for that frequency (0x20 when it
has none there) with the stock low power gain; receive again after an over with the deviation
or the sub-audio register (0x40, 0x52) not as they were before it; the amplifier's register
with any bias at all while the battery reads under 6.31 V (Jeff's rule, 2026-12-07: a low
battery keys with the amplifier off only); the UHF transmit path's pin high except keyed with
the amplifier on, the VHF one ever; the speaker switched on while keyed; PR0 high at any
receive. Not keyed, the rules are image 5's: the state only idle and the two receive values.
--tx runs mod/txtest.c along the gate's edges (with --batt-raw 580, a battery a count under
6.31 V: every over with the amplifier asked must be refused, -3, and the ones without it
go as ever; 581 is the first reading that keys the amplifier), --link an over of the K6 link (mod/linkrx.c:
the packet must be the link's, twice, and the over must end with AG7EW in Morse),
--sweep the link's power sweep from its seventeenth step on: it must end with the step that
reaches the image's most, the calibration's low-power bias, and never pass it,
--ble-link the same over stepped from inside the Bluetooth module's loop (mod/ble.c with its
stand-in controller: the watchdog must be fed all the way through it), and with
--ble-link-frames 7 seven frames waiting in its pipe at once, which must go out as an over of
five packets and one of two, each with the call sign once,
--batt the battery's divider read by mod/batt.c through the chip's converter,
--cal the factory's calibration read from the settings flash by mod/cal.c (the flash's model
takes its ID and its read command and fails the run on any other), and
--tx-hang a module that hangs keyed with the amplifier on: the watchdog ends it, and the image
must put PR0 low and reset the chip before anything else when it is back, and
--saver the screensaver (mod/saver.c built with -D SS_MHZ=48): the backlight off and the panel
asleep while the cable is still answered, a key wakes it (the panel and the light back, the
press not taken by the image), and a second run is woken by BFMX.

The board models added to the core's harness (core/emu_core.py, which this file uses) are
written from the same facts as the system image: the RF chip's three-wire bus (PC1, PA10,
PC0) and its registers as far as the image uses them, the key matrix (columns PA6..PA9, rows
PC2..PC5), the panel's answers to a read, and timer 2. --panel says how the panel answers a
read through SPI1: as the radio did (radio, both) or not at all (none). They check the image
against our reading of the board; the radio has the last word.

Time: the timer counts one tick (21.3 us on the radio) for every --tick-instr instructions,
and a wait the image asks of tick_delay_us passes at once. So the order of things is the
radio's, and how long they take is not."""
import math
import argparse
import re
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "core"))
sys.path.insert(0, str(HERE.parents[2] / "tools"))
sys.path.insert(0, str(HERE.parent / "tools"))
import screen_grab  # noqa: E402  (tools/screen_grab.py: the shared screen-grab lines, decoded)
import mini_mod  # noqa: E402  (tools/mini_mod.py: a module's image, its signature, its cable lines)
import emu_core as ec  # noqa: E402
from emu_core import Fail, Reset, GO_ON, mi  # noqa: E402

RF_REGS = {0x00: 0x4829, 0x30: 0xBFF1}    # 0x30 as a radio that ran N39 before showed it
PANEL_ID = 0x83760F                 # what this radio's panel answers to command 0x04 (2026-12-06; the
                                    # UV-21's ST7735S says 7C 89 F0, the same with every bit turned over)


START_HZ = 440_850_000
STATION_HZ = 441_000_000            # the model's chip hears a signal here: six 25 kHz steps up
LEVEL_FLOOR, LEVEL_STATION = 0x06C, 0x0E4     # register 0x67: -120 and -60 dBm
SCAN_LO = 440_800_000               # --scan's segment: sixteen 25 kHz bins from here
SCAN_LINE = re.compile(r"(F\d |S\d |N |H |X |T |Z |R\d |uscan )")
T2_CON, T2_CNT, T2_PRD = 0x1E0600, 0x1E0604, 0x1E0608
ADC_CON, ADC_RES = 0x1E3100, 0x1E3104     # the chip's 10-bit converter: bits 8-11 the channel, bit 7 "done"
ADC_PB3, BATT_RAW = 6, 731                # the battery's divider on PB3, and what the radio read on its charger
TX_BATT_MIN_MV = 6310                     # system/rf.h RF_TX_BATT_MIN_MV: under it the amplifier stays off


def batt_mv(raw):
    """system/cal.h BATT_MV: the converter's ten bits in millivolts, the stock firmware's scale"""
    return raw * 87 // 8
# The settings flash's calibration block for these runs (made-up numbers in the factory's
# places, platform/setflash.h): the amplifier's bias at full and at low power, sixteen bytes a
# band; the battery's six thresholds; the microphone's gain and the crystal's trim
CAL_AT, CAL_END = 0xF000, 0xF280
# (as on the radio, the two UHF tables are filled for thirteen places and 0 behind)
CAL = {0xF000: bytes(range(200, 213)) + bytes(3), 0xF010: bytes(range(180, 196)),
       0xF080: bytes(range(100, 113)) + bytes(3), 0xF090: bytes(range(90, 106)),
       0xF200: bytes([140, 145, 155, 165, 183, 205]), 0xF210: bytes([0x10]), 0xF216: bytes([9])}
TICK_HZ = 46875
CORE_CRC_INSTR_PER_BYTE = 60       # the core's checksum of the system image before it starts it
IMAGE_LEVEL = 8                     # the image's module level (mod/mini_mod.h MM_LEVEL): modules say it
# forms only in the image's classic Bluetooth controller (system/bt.c, JieLi btctrler.a: SSP
# authentication and the classic ACL handler); no run here starts the controller, and the
# simulator stops with "has no model" if one ever runs (one a line)
SYS_UNRUN = frozenset((
    "btbclr",
    "callns.r",
    "syscall",
    # (image 13) no instruction: the coverage walk decodes arena_rx's jump table, whose entries
    # (0x01E4E9xx) read as this form; the simulator still stops if it ever runs
    "msub.mem2.hh.i.u",
    # (image 14, arena.c built -Oz) the same table's entries now read as this form too
    "madd.mem2.hh.i.u",
))
TX_STATE, TX_LO, TX_HI, TX_MAX_MS, TX_PA_MAX = 0xC3FA, 430_000_000, 450_000_000, 30_000, 0x20
# mod/linkrx.c's power sweep (its PA_SWEEP), and where --sweep's build starts in it (LINK_PA_FIRST)
PA_SWEEP = [0, 1, 2, 4, 8, 12, 16, 24] + list(range(32, 249, 8)) + [255]
SWEEP_FIRST = 16


def cal_pa_low(nor, hz):
    """the low-power bias a settings flash's calibration has for hz, as the image is to take it
    (system/cal.c): 0 where the place is not filled or the low power is over the full power"""
    mhz = hz // 1_000_000
    if mhz >= 400:
        i, t = min((mhz - 400) // 10, 15), 0
    elif 130 <= mhz < 300:
        i, t = min((mhz - 130) // 3, 15), 0x10
    else:
        return 0
    low, full = nor.data[0xF080 + t + i], nor.data[0xF000 + t + i]
    return 0 if low in (0x00, 0xFF) or full == 0xFF or low > full else low
CHAT_TIME0 = 1796700000         # the chat case's build time (mod/chat.c -D CHAT_TIME0)
CHAT_LINE = "hi Mini"           # and the line it types (-D CHAT_SELF)
MORSE = {".-": "A", "--.": "G", "--...": "7", ".": "E", ".--": "W"}


def link_parse(air):
    """64 bytes off the air as the K6 link's packet (c/k6/mod/minilink.h: PN9 over all of it,
    CRC-16/CCITT-FALSE in the last two bytes, the call in bytes 46 to 50) -> (type, sequence,
    data), or None"""
    s, p = 0x1FF, bytearray(air)
    for i in range(64):
        p[i] ^= s & 0xFF
        for _ in range(8):
            s = (s >> 1) | (((s ^ (s >> 5)) & 1) << 8)
    c = 0xFFFF
    for x in p[:62]:
        c ^= x << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    if p[0] != 0xAB or p[3] > 40 or c != int.from_bytes(p[62:64], "big") or bytes(p[46:51]) != b"AG7EW":
        return None
    return p[1], p[2], bytes(p[4:4 + p[3]])


def rt_call(b):
    """a Ragtime packed call sign (radix 40, 3 characters a 16-bit group, ended by a group with
    an end mark) -> (call, bytes taken), or (None, 0)"""
    abc = "?ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/-"
    out = ""
    for at in range(0, len(b) - 1, 2):
        g = b[at] << 8 | b[at + 1]
        for d in (g // 1600, g // 40 % 40, g % 40):
            if d == 0:
                return out or None, at + 2
            if d > 38:
                return None, 0
            out += abc[d]
    return None, 0


def rt_records(f):
    """a Ragtime broadcast frame (0xA0, records: type, LEB128 length, call, 3-byte seq, 4-byte
    time, body) -> [(type, call, seq, time, body)], or None when it does not parse"""
    if not f or f[0] != 0xA0:
        return None
    out, at = [], 1
    while at < len(f):
        if at + 2 > len(f):
            return None
        typ, n, at = f[at], f[at + 1] & 0x7F, at + 2
        if f[at - 1] & 0x80:
            n, at = n | f[at] << 7, at + 1
        rec, at = f[at:at + n], at + n
        call, k = rt_call(rec)
        if len(rec) != n or not call or len(rec) < k + 7:
            return None
        out.append((typ, call, int.from_bytes(rec[k:k + 3], "big"), int.from_bytes(rec[k + 3:k + 7], "big"),
                    bytes(rec[k + 7:])))
    return out


def ht_decode(b):
    """Ragtime's text table 0 (canonical Huffman codes sent inverted, MSB first; ESC = a raw byte
    behind it, EMPTY or a short tail ends it), the table read out of mod/hamtext.h -> str"""
    src = (HERE.parent / "mod" / "hamtext.h").read_text()
    phrases = re.findall(r'^    "((?:[^"\\]|\\.)*)",$', src[src.index("ht_phrases"):src.index("ht_bits")], re.M)
    bits = [int(x) for x in re.findall(r"\d+", src[src.index("ht_bits[HT_SYMBOLS] = {") + 23:].split("};")[0])]
    order = sorted(range(len(bits)), key=lambda k: (bits[k], k))
    codes, nxt, prev = {}, 0, None
    for k in order:                     # canonical: the next value, shifted left at each longer length
        if prev is not None:
            nxt = (nxt + 1) << (bits[k] - bits[prev])
        codes[(bits[k], nxt)] = k
        prev = k
    out, v, n, at = "", 0, 0, 0
    stream = "".join(f"{x:08b}" for x in b)
    while at < len(stream):
        v, n, at = v << 1 | (1 - int(stream[at])), n + 1, at + 1
        sym = codes.get((n, v))
        if sym is None:
            if n > max(bits):
                break
            continue
        v = n = 0
        if sym == 138:                  # EMPTY
            break
        if sym == 137:                  # ESC
            if len(stream) - at < 8:
                break
            out, at = out + chr(int(stream[at:at + 8], 2)), at + 8
        else:
            out += phrases[sym - 95] if sym >= 95 else chr(0x20 + sym)
    return out


def start_table():
    """The RF chip's start values and their order, read from the public firmware's driver
    (fw/src/mini_rf.c gives the stock firmware's own): the facts system/rf.c is written from,
    so a slip in its table shows here."""
    src = (HERE.parent / "fw" / "src" / "mini_rf.c").read_text()
    body = src[src.index("initial[] = {"):]
    body = body[:body.index("};")]
    return [(int(a, 16), int(b, 16)) for a, b in re.findall(r"\{0x([0-9a-f]+),0x([0-9a-f]+)\}", body)]


class Watchdog(Exception):
    """the watchdog's time ran out: the chip restarts, RAM stays"""


class FftBlock:
    """The chip's FFT block (mod/hw_fft.h) as far as mod/ssblive.h uses it: 128 complex points,
    forward, in place. Its sums are mod/ssblive_core.h's sl_fft_sw to the bit, so that what the
    module sends can be held against the same arithmetic on the PC. It is busy for BUSY
    instructions, and done shows in bit 7 until bit 6 clears it."""

    CON, CADR, BUSY = 0x102000, 0x102004, 200

    def __init__(self, cpu, mem):
        self.cpu, self.mem, self.since, self.runs, self.bad = cpu, mem, None, 0, []
        self.sin = [min(32767, round(32768 * math.sin(math.pi * i / 64))) for i in range(33)]
        mem.read_hooks[self.CON] = self.con

    def con(self):
        v = self.mem.reg(self.CON)
        if not v & 1 or v & 0x40:
            self.since = None
            return v
        if self.since is None:
            self.since = self.cpu.steps
            self.run()
        return v | (0x80 if self.cpu.steps - self.since >= self.BUSY else 0)

    def run(self):
        at = self.mem.reg(self.CADR)
        cfg, src, dst = struct.unpack("<III", self.mem.read(at, 12))
        if cfg != 128 << 16 | 1 | 5 << 4 | 6 << 8 or src != dst or src & 7:
            self.bad.append(f"the FFT block was given {cfg:#x} {src:#x} {dst:#x}")
            return
        self.runs += 1
        x = list(struct.unpack("<256i", self.mem.read(src, 1024)))
        z = [(x[2 * i], x[2 * i + 1]) for i in (int(f"{k:07b}"[::-1], 2) for k in range(128))]

        def mul(a, w):
            return (a >> 15) * w + (((a & 0x7FFF) * w) >> 15)

        n = 2
        while n <= 128:
            h = n // 2
            for k in range(h):
                a = k * (128 // n)
                wr = self.sin[32 - a] if a <= 32 else -self.sin[a - 32]
                wi = -(self.sin[a] if a <= 32 else self.sin[64 - a])
                for i in range(k, 128, n):
                    (ar, ai), (br, bi) = z[i], z[i + h]
                    tr, ti = mul(br, wr) - mul(bi, wi), mul(br, wi) + mul(bi, wr)
                    z[i], z[i + h] = (ar + tr, ai + ti), (ar - tr, ai - ti)
            n *= 2
        self.mem.write(dst, struct.pack("<256i", *[v for c in z for v in c]))


class Clock:
    """Timer 2: a tick for every `instr` instructions once it counts, and the waits the image
    asks of tick_delay_us handed over at once, some at each read of the count (at most half
    the counter's range, as the image's polling must see every turn of it)."""

    def __init__(self, cpu, mem, instr):
        self.cpu, self.mem, self.instr = cpu, mem, instr
        self.t0, self.warp, self.owed, self.waits = None, 0, 0, []

    def ticks(self):
        if self.t0 is None:
            return 0
        return (self.cpu.steps - self.t0) // self.instr + self.warp

    def ms(self):
        return self.ticks() * 1000 // TICK_HZ

    def count(self):
        if not self.mem.reg(T2_CON) & 1:
            return self.mem.reg(T2_CNT)
        if self.t0 is None:
            self.t0 = self.cpu.steps
        give = min(self.owed, 30000)
        self.owed -= give
        self.warp += give
        return self.ticks() & 0xFFFF

    def delay(self, us):
        self.waits.append(us)
        self.owed += us * 3 // 64 + 1

    def restart(self):
        """the chip restarted: the timer is off until the image starts it again"""
        self.t0, self.warp, self.owed = None, 0, 0


class RfChip:
    """The RF chip's bus: chip select low, eight address bits taken on the clock's rising edge
    (bit 7 set = read), then sixteen data bits; a read's bits change on the falling edge.
    Behind it the registers, as far as the image uses them, and the rules it must keep: the
    chip is never keyed (see the top of this file), and receive is entered the way the stock
    firmware does it."""

    def __init__(self, mem, present):
        self.mem, self.present = mem, present
        self.frames, self.writes, self.tunes = [], [], []
        self.regs = dict(RF_REGS)           # as the firmware before left it
        self.speaker_on = 0
        self.n = None
        self.clock = None                   # the timer's clock, for the transmitter's times
        self.keyed = None                   # an over while it is keyed
        self.overs = []                     # every over: ms, hz, pa, how long, packets, tone keying
        self.fifo, self.fsk_done = [], None
        self.pa_steps = []                  # [first, last] instruction of every stretch with the amplifier on
        self.pa_most = lambda hz: TX_PA_MAX  # the amplifier's most on hz (the harness: from the calibration)
        self.batt_low = lambda: False       # the battery under the gate's mark (the harness: from its reading)
        self.rx_kept, self.after_over = None, False   # 0x40 and 0x52 as receive last left them

    def ms(self):
        return self.clock.ms() if self.clock else 0

    def key_down(self, why):
        k, self.keyed = self.keyed, None
        if k:
            k["ms"] = self.ms() - k["t"]
            k["why"] = why
            self.after_over = why != "reset"
            if k["tone"] and k["tone"][-1][1] is None:
                k["tone"][-1][1] = self.ms()

    def check_time(self):
        if self.keyed and self.ms() - self.keyed["t"] > TX_MAX_MS + 50:
            raise Fail(f"RF chip: keyed for more than {TX_MAX_MS} ms")

    def release(self):
        self.mem.low_inputs.discard(("C", 0))
        self.mem.high_inputs.discard(("C", 0))

    def hz(self):
        return (self.regs.get(0x38, 0) | self.regs.get(0x39, 0) << 16) * 10

    def hears(self):
        return self.regs.get(0x30) == 0xBFF1 and abs(self.hz() - STATION_HZ) < 12_500

    def value(self, reg):
        self.check_time()
        if reg == 0x00:
            return RF_REGS[0]
        if reg == 0x0C and self.fsk_done is not None:      # the modem's interrupt: its packet is out
            return 1 if self.ms() >= self.fsk_done else 0
        if reg == 0x67:
            return 0 if self.regs.get(0x30) != 0xBFF1 else (LEVEL_STATION if self.hears() else LEVEL_FLOOR)
        if reg == 0x0C:
            return 0x0002 if self.hears() else 0
        if reg == 0x65:
            return 0x12 if self.hears() else 0x45
        if reg == 0x63:
            return 0x03 if self.hears() else 0x60
        return self.regs.get(reg, 0)

    def write(self, reg, v, step=0):
        self.writes.append((reg, v))
        self.check_time()
        k = self.keyed
        if reg == 0x30:
            if v not in (0x0000, 0x0200, 0xBFF1, TX_STATE):
                raise Fail(f"RF chip: its state register written {v:#06x}: only idle, receive and the gate's "
                           f"transmit state are allowed")
            if k and v != 0x0000:
                raise Fail(f"RF chip: keyed, its state register written {v:#06x}: only idle keys down")
            if v == 0x0000 and self.regs.get(0x30) == 0xBFF1:
                self.rx_kept = (self.regs.get(0x40, 0), self.regs.get(0x52, 0))
            if k:
                if self.regs.get(0x36) != 0x0022:
                    raise Fail("RF chip: keyed down with the amplifier still on")
                self.key_down("idle")
            pr0 = self.mem.rtc[ec.R3_PR_OUT] & 1
            if v == TX_STATE:
                if self.regs.get(0x30) != 0x0200:
                    raise Fail("RF chip: keyed without the step before it (0x0200)")
                if not TX_LO <= self.hz() <= TX_HI:
                    raise Fail(f"RF chip: keyed on {self.hz()} Hz, outside {TX_LO} to {TX_HI}")
                if self.regs.get(0x36) != 0x0022 or self.regs.get(0x33, 0) & 0x3838 != 0x0020 or pr0:
                    raise Fail(f"RF chip: keyed with the amplifier at {self.regs.get(0x36, 0):#06x}, the path pins at "
                               f"{self.regs.get(0x33, 0):#06x}, PR0 {pr0}: not the stock key-up")
                if self.mem.driven.get(("C", 7)) != 1:
                    raise Fail("RF chip: keyed with the band pin low (the stock firmware keys up with it high)")
                if self.regs.get(0x47) != 0x6042 or self.mem.driven.get(("B", 8)) or self.mem.driven.get(("B", 9)):
                    raise Fail("RF chip: keyed with the receive audio or the speaker on")
                if self.regs.get(0x70, 0) or self.regs.get(0x40, 0) & 0x0FFF != 1290 or self.regs.get(0x51, 0):
                    raise Fail("RF chip: keyed with a tone on, sub-audio on or the deviation not the stock 1290")
                self.keyed = {"t": self.ms(), "hz": self.hz(), "pa": 0, "pkts": [], "tone": [], "ms": None}
                self.overs.append(self.keyed)
            if v == 0xBFF1:
                if self.regs.get(0x30) != 0x0200:
                    raise Fail("RF chip: receive switched on without the step before it (0x0200)")
                if self.regs.get(0x33, 0) & 0x3838 != 0x0020:
                    raise Fail(f"RF chip: receive with its path pins at {self.regs.get(0x33, 0):#06x}")
                if self.mem.driven.get(("C", 7)) != (1 if self.hz() < 300_000_000 else 0):
                    raise Fail(f"RF chip: receive on {self.hz()} Hz with the band pin on the other band")
                if self.regs.get(0x43) not in (0x3028, 0x4048):
                    raise Fail("RF chip: receive with neither the wide filter's value nor the narrow one")
                if pr0 or self.regs.get(0x36) != 0x0022:
                    raise Fail("RF chip: receive with PR0 high or the amplifier not idle")
                if self.after_over and (self.regs.get(0x40, 0), self.regs.get(0x52, 0)) != self.rx_kept:
                    raise Fail(f"RF chip: receive again after an over with 0x40 {self.regs.get(0x40, 0):#06x} and 0x52 "
                               f"{self.regs.get(0x52, 0):#06x}, not as they were before it "
                               f"({self.rx_kept[0]:#06x}, {self.rx_kept[1]:#06x})")
                self.after_over = False
                self.tunes.append(self.hz())
        if reg == 0x36 and v != 0x0022:
            # the key-up's bias (1 to the radio's most) with the stock gain byte D7, then (image 11)
            # an envelope: bias 0 up to it, and (image 12) the driver gains at or under D7's
            top = k.get("pa_on") if k else None
            gain_ok = (v & 0xC0 == 0xC0 and v & 0x38 <= 0x10) if top else v & 0xFF == 0xD7
            if not k or not gain_ok or not ((0 <= v >> 8 <= top) if top else (1 <= v >> 8 <= self.pa_most(self.hz()))):
                raise Fail(f"RF chip: the power amplifier's register written {v:#06x}"
                           + (" while keyed" if k else ""))
            if self.batt_low():
                raise Fail(f"RF chip: the power amplifier's register written {v:#06x} with the battery under "
                           f"{TX_BATT_MIN_MV} mV")
            if not top:
                k["pa"] = k["pa_on"] = v >> 8
                self.pa_steps.append([step, None])
        if reg == 0x36 and v == 0x0022 and self.pa_steps and self.pa_steps[-1][1] is None:
            self.pa_steps[-1][1] = step
        if reg == 0x33 and v & 0x1818:
            if v & 0x1808 or not k or not k["pa"]:
                raise Fail(f"RF chip: its pins written {v:#06x}: a transmit path switched in"
                           + (" with the amplifier off" if k else " without the gate"))
        if k and reg in (0x38, 0x39, 0x40, 0x37):
            raise Fail(f"RF chip: register {reg:#04x} written while keyed")
        if k and reg == 0x70 and v & 0x8000 != self.regs.get(0x70, 0) & 0x8000:
            if v & 0x8000:                      # tone 1 on: a Morse element begins
                k["tone"].append([self.ms(), None, self.regs.get(0x71, 0)])
            elif k["tone"]:
                k["tone"][-1][1] = self.ms()
        if reg == 0x5F:
            self.fifo.append(v)
        if reg == 0x59:
            if v & 0x8000:
                self.fifo = []
            if v & 0x0800 and not self.regs.get(0x59, 0) & 0x0800:
                if not k:
                    raise Fail("RF chip: the modem told to send while not keyed")
                k["pkts"].append((self.ms(), b"".join(bytes([w & 0xFF, w >> 8]) for w in self.fifo),
                                  {r: self.regs.get(r) for r in (0x58, 0x72, 0x5A, 0x5B, 0x5C, 0x5D, 0x70)}))
                # the chip's preamble and sync, then the FIFO, at REG_72's baud rate
                self.fsk_done = self.ms() + (len(self.fifo) * 16 + 20 * 8 + 32) * 1000 * 10324 // (
                    max(self.regs.get(0x72, 0), 1) * 1000)
            if not v & 0x0800:
                self.fsk_done = None
        if reg == 0x00:
            if v == 0x8000:                     # the reset: every register at its start value
                self.key_down("reset")
                if self.pa_steps and self.pa_steps[-1][1] is None:
                    self.pa_steps[-1][1] = step
                self.regs = {0x31: 0x0001, 0x33: 0xFF00, 0x40: 0x3516}
                self.fsk_done = None
            return
        self.regs[reg] = v

    def pin(self, name, pin, level, step):
        if (name, pin) in (("B", 9), ("B", 8)) and level == 1 and self.keyed:
            raise Fail("the speaker or the audio power switched on while keyed")
        if (name, pin) == ("B", 9) and level == 1:
            if self.regs.get(0x47) != 0x6142 or self.mem.driven.get(("B", 8)) != 1:
                raise Fail("the speaker switched on before the chip's audio and the audio power")
            self.speaker_on += 1
        if (name, pin) == ("B", 8) and level == 0 and self.mem.driven.get(("B", 9)) == 1:
            raise Fail("the audio power switched off with the speaker still on")
        if (name, pin) == ("C", 1):
            if level == 0:
                self.n, self.addr, self.val, self.left = 0, 0, 0, 0
            elif self.n is not None:
                if self.n != 24:
                    raise Fail(f"RF bus: chip select let go after {self.n} clocks")
                self.frames.append((self.addr, self.val))
                if not self.addr & 0x80 and self.present:
                    self.write(self.addr, self.val, step)
                self.n = None
                self.release()
            return
        if (name, pin) != ("A", 10) or self.n is None or level is None:
            return
        data = self.mem.driven.get(("C", 0))
        if level == 1:
            self.n += 1
            if self.n <= 8:
                if data is None:
                    raise Fail("RF bus: an address bit with the data line not driven")
                self.addr = (self.addr << 1) | data
                if self.n == 8 and self.addr & 0x80:
                    self.val = self.value(self.addr & 0x7F)
                    self.shift, self.left = self.val, 16
            elif self.addr & 0x80:
                if data is not None:
                    raise Fail("RF bus: the data line is driven while the chip answers")
            else:
                if data is None:
                    raise Fail("RF bus: a data bit with the data line not driven")
                self.val = ((self.val << 1) | data) & 0xFFFF
        elif self.left and self.present:
            self.release()
            (self.mem.high_inputs if self.shift & 0x8000 else self.mem.low_inputs).add(("C", 0))
            self.shift = (self.shift << 1) & 0xFFFF
            self.left -= 1


def panel_stream(cmd, lcd=None):
    """What the panel sends after a read command: (idle bits, data bits), as the radio showed
    it through SPI1 (system images 1 and 2, 2026-12-06). "Read ID": one idle bit, 24 bits. The
    one-byte reads: no idle bit, and what was written comes back as written. "Read memory": nine
    idle bits, then three bytes a pixel, red, green, blue, each colour's six bits in a byte's top
    bits; red's and blue's sixth bit is green's lowest (F800 reads F8 00 00, 07E0 reads 04 FC
    04, 001F reads 00 00 F8), and the read goes round inside the window. `lcd` is the panel
    model, for what was written into it."""
    def said(c, default):
        for v, args in reversed(lcd.cmds if lcd else []):
            if v == c and args:
                return args[0]
        return default

    def bits(value, n):
        return [(value >> (n - 1 - k)) & 1 for k in range(n)]

    if cmd == 0x04:
        return 1, bits(PANEL_ID, 24)
    if cmd == 0xDA:
        return 0, bits(PANEL_ID >> 16, 8)
    if cmd == 0x0B:
        return 0, bits(said(0x36, 0xA8), 8)
    if cmd == 0x0C:
        return 0, bits(said(0x3A, 0x05), 8)
    if cmd == 0x0A:
        return 0, bits(0x9C, 8)                 # booster on, sleep out, normal mode, display on
    if cmd == 0x2E:
        out = []
        if lcd:
            x0, x1, y0, y1 = lcd.win
            pixels = [lcd.fb.get((x, y)) for y in range(y0, y1 + 1) for x in range(x0, x1 + 1)]
        else:
            pixels = PROBE_PIXELS
        for px in pixels * 2:                   # round the window again
            if px is None:
                raise Fail("read memory: a pixel that was never written")
            r, g, b = px >> 11, (px >> 5) & 0x3F, px & 0x1F
            for six in ((r << 1) | (g & 1), g, (b << 1) | (g & 1)):
                out += bits(six << 2, 8)
        return 9, out
    raise Fail(f"panel: read command {cmd:#04x} is not one the model knows")


PROBE_PIXELS = [0xF800, 0x07E0, 0x001F]     # what the image writes before it reads memory back
RADIO_SAID = {0x04: "41BB07FF", 0x0B: "A8FF", 0x0C: "05FF", 0x0A: "9CFF", 0x2E: "007C0000027E0200007C7C"}


def spi_answer(cmd, nbytes, wiring, two_lines, lcd=None):
    """The bytes SPI1 clocks in after `cmd`: the idle bits read 0, then the data, then ones.
    On two data lines SPI1 clocks in what its input pin PB2 sees: ones on the radio, the same
    answer on a board ("both") where the panel's line reaches PB2 as well. "none" answers
    nothing."""
    if wiring == "none" or (two_lines and wiring != "both"):
        return [0xFF] * nbytes
    idle, data = panel_stream(cmd, lcd)
    stream = ([0] * idle + data + [1] * (8 * nbytes))[:8 * nbytes]
    return [int("".join(map(str, stream[k:k + 8])), 2) for k in range(0, len(stream), 8)]


class PanelRead:
    """The panel's answers to a read.

    By hand, SPI1 switched off: a command byte on PB1, taken on PB0's rising edge with the
    data/command line low; then the panel drives its data line from the next falling edge on.
    The radio gives no answer to that (wiring "radio", and "none"), for a reason not known; a
    board "both" answers on PB1 and PB2, and its input register shows its outputs.

    Through SPI1 switched to receive (emu_core's spi1_read): spi_answer() above, a byte at a
    time."""
    HAND = (0x04, 0xDA)

    def __init__(self, mem, wiring):
        self.mem, self.wiring = mem, wiring
        self.pins = [("B", 1), ("B", 2)] if wiring == "both" else []
        mem.in_shows_outputs = wiring == "both"
        self.reads = []
        self.n = None
        self.spi_at, self.spi_left, self.spi_reads = None, [], []

    def release(self):
        for p in (("B", 1), ("B", 2)):
            self.mem.low_inputs.discard(p)
            self.mem.high_inputs.discard(p)

    def pin(self, name, pin, level, step):
        if name != "B":
            return
        mem = self.mem
        if pin == 5:
            if level == 0 and not mem.reg(ec.SPI1_CON) & 1:
                self.n, self.cmd, self.bits, self.clocks = 0, 0, [], 0
            elif level != 0 and self.n is not None:
                if self.n:                      # (selected and let go without a clock: the pin test)
                    self.reads.append((self.cmd, self.clocks))
                self.n = None
                self.release()
            return
        if pin != 0 or self.n is None or level is None:
            return
        if mem.reg(ec.SPI1_CON) & 1:
            raise Fail("the display's clock pin worked by hand while SPI1 is on")
        data = mem.driven.get(("B", 1))
        if level == 1:
            self.n += 1
            if self.n <= 8:
                if data is None:
                    raise Fail("panel: a command bit with PB1 not driven")
                self.cmd = (self.cmd << 1) | data
                if self.n == 8:
                    if (mem.rtc[ec.R3_PR_OUT] >> 1) & 1:
                        raise Fail("panel: the command byte was sent with the data/command line high")
                    if self.cmd not in self.HAND:
                        raise Fail(f"panel: command {self.cmd:#04x} sent by hand, only ID reads are expected")
                    idle, data = panel_stream(self.cmd)
                    self.bits = [0] * idle + data
            else:
                self.clocks += 1
        elif self.n >= 8 and self.bits:
            if data is not None:
                raise Fail("panel: PB1 is still driven when the panel starts to answer")
            self.release()
            bit = self.bits.pop(0)
            for p in self.pins:
                (mem.high_inputs if bit else mem.low_inputs).add(p)

    def spi_read(self, con):
        """a byte for SPI1 in receive, after the last command the display code's way"""
        mem = self.mem
        two = bool(con & 0x8)
        how = "two lines" if two else ("one line" if con & 0x10 else "other edge")
        if mem.driven.get(("B", 5)) != 0:
            raise Fail("SPI1 receives with the panel unselected")
        if not (mem.rtc[ec.R3_PR_OUT] >> 1) & 1:
            raise Fail("SPI1 receives with the data/command line low")
        if self.spi_at != len(mem.lcd.cmds):
            self.spi_at = len(mem.lcd.cmds)
            self.spi_left = spi_answer(mem.lcd.cmd, 400 if mem.lcd.cmd == 0x2E else 16, self.wiring, two, mem.lcd)
            self.spi_reads.append([mem.lcd.cmd, 0, how])
        elif self.spi_reads[-1][2] != how:
            raise Fail("SPI1's receive set-up changed in the middle of a read")
        self.spi_reads[-1][1] += 1
        return self.spi_left.pop(0) if self.spi_left else 0xFF


def screen_text(lcd):
    rows, problem = lcd.half_art()
    if problem:
        raise Fail("screen: " + problem)
    return "\n".join(rows) + "\n"


def main():
    global BATT_RAW
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--isa", required=True, type=Path)
    ap.add_argument("--core-elf", required=True, type=Path, help="the trial core (build/core-trial/core.elf)")
    ap.add_argument("--elf", required=True, type=Path, help="the system image (build/system-trial/system.elf)")
    ap.add_argument("--flash", required=True, type=Path, help="mini_image.py trial ... --stamp 1, with the system joined")
    ap.add_argument("--panel", choices=["radio", "both", "none"], default="radio",
                    help="radio: as measured on the radio; both: a board whose panel answers every read, on PB1 and "
                         "PB2; none: nothing answers")
    ap.add_argument("--rf", choices=["ok", "absent"], default="ok")
    ap.add_argument("--short", action="store_true", help="the first report, then straight to BFUP")
    ap.add_argument("--echo", action="store_true", help="the cable brings the radio's own bytes back to it")
    ap.add_argument("--screens", type=Path, default=HERE / "screens")
    ap.add_argument("--screens-out", type=Path, help="write the screens seen instead of comparing")
    ap.add_argument("--chip-key", type=lambda x: int(x, 0), default=mi.CHIP_KEY)
    ap.add_argument("--tick-instr", type=int, default=32, help="instructions a tick of timer 2")
    ap.add_argument("--modules", type=Path, help="a folder with hello.m5u and hang.m5u (tools/mini_mod.py build): "
                                                 "RAM modules are sent over the cable")
    ap.add_argument("--module-key", help="the 32 hex digits the image in --flash was keyed with (tools/mini_image.py "
                                         "key); without it the image must refuse every module")
    ap.add_argument("--wdt-con", type=lambda x: int(x, 0), default=0x1D,
                    help="the watchdog's register as the image finds it (the radio says 0x1C, 4 s; the "
                         "default here is 8 s, not the 4 s of a module's run, so that putting it back shows)")
    ap.add_argument("--surf", type=Path, help="mod/surf.c built with -D SURF_RUN_S=3: after the first report this "
                                              "module runs (SURF on the real image), then BFUP; needs --module-key "
                                              "and sets --short. With --screens-out its last screen is written as "
                                              "sys5-surf.png")
    ap.add_argument("--surf-stay", type=Path, help="with --surf: mod/surf.c as it is built for the radio (it runs "
                                                   "until it is told to stop), loaded after --surf's run; BFMX "
                                                   "on the cable must end it")
    ap.add_argument("--stripes", type=Path, help="mod/stripes.c built: after the first report (and SURF) it runs, "
                                                 "key 2 is pressed, and it must say and return that pick; needs "
                                                 "--peek and --module-key and sets --short. With --screens-out "
                                                 "its screen is written as sys5-stripes.png")
    ap.add_argument("--peek", type=Path, help="mod/stripes.c built with -D STRIPES_PEEK -D MM_KEEP_ARENA: loaded "
                                              "after --stripes, it must find the pick that one left in the arena")
    ap.add_argument("--scan", type=Path, help="mod/scan.c built and set up with tools/mini_scan.py for 440.8-441.2 "
                                              "MHz at 25 kHz and two seconds: after the first report (and the "
                                              "modules before) the K6's fast sweep runs on the real image and "
                                              "must find the model's signal; needs --module-key and sets --short")
    ap.add_argument("--ble", type=Path, help="mod/ble.c built with -D BLE_DRY -D BLE_SECONDS=2: after the first "
                    "report it runs its queue, timers and interrupts round a stand-in for JieLi's controller, "
                    "and returns 0 with every interrupt put back")
    ap.add_argument("--ble-kbd", action="store_true", help="the --ble module was built with -D BT_KBD too (the "
                    "keyboard host, with or without -D BT_SERIAL): it opens the keyboard (scanning, stand-in), "
                    "closes it at the end, and says the keyboard's lines")
    ap.add_argument("--tx", type=Path, help="mod/txtest.c built --level 4 -D TXTEST_SIM: after the first report "
                    "it walks the transmit gate's edges (see the top of this file); needs --module-key and sets "
                    "--short")
    ap.add_argument("--link", type=Path, help="mod/linkrx.c built --level 3 -D LINK_PING=1 -D LINK_SECONDS=9: one "
                    "over of the K6 link, the packet twice and AG7EW in Morse; needs --module-key and sets --short")
    ap.add_argument("--sweep", type=Path, help="mod/linkrx.c built --level 4 -D LINK_PING=40 -D LINK_PA_SWEEP=1 "
                    f"-D LINK_PA_FIRST={SWEEP_FIRST} -D LINK_PING_S=1 -D LINK_SECONDS=14: the power sweep from that "
                    "step on, an over a step, ending with the step that reaches the image's most; needs "
                    "--module-key and sets --short")
    ap.add_argument("--ble-link", type=Path, help="mod/ble.c built --level 3 -D BLE_DRY -D BLE_LINK -D BLE_LINK_SELF "
                    "-D BLE_SECONDS=8: the pipe's frame goes out as one over of the K6 link from inside the "
                    "Bluetooth module's own loop, and the watchdog is fed all the way; needs --module-key and "
                    "sets --short")
    ap.add_argument("--chat", type=Path, help="mod/chat.c built --level 4 -D CHAT_TIME0=%d -D CHAT_SELF='\"%s\\n\"' "
                    "-D CHAT_SECONDS=4 -D CHAT_SELF_AT=300 -D CHAT_SELF_MS=20: it types its line, sends it as a "
                    "Ragtime Text (table 0) with a Hello in front, two pieces in one over of the link, and ends; needs "
                    "--module-key and sets --short" % (CHAT_TIME0, CHAT_LINE))
    ap.add_argument("--chat-gear", action="store_true", help="the --chat module was built with "
                    "-D CHAT_SELF='\"\\x01%s\\n\"': it shifts up one gear (4800 baud, link.h LINK_GEAR) "
                    "before it types, and its over goes out at that rate" % CHAT_LINE)
    ap.add_argument("--ble-link-frames", type=int, default=1, help="the frames the module was built to find in "
                    "its pipe (-D BLE_LINK_SELF=n, with -D BLE_SECONDS=20 for 7): they must go out five an over")
    ap.add_argument("--batt", type=Path, help="mod/batt.c built: the battery's divider read through the chip's "
                    "converter (the model answers 731 on PB3's channel and a rail on the others), said in one "
                    "line, and the converter's control register put back; needs --module-key and sets --short")
    ap.add_argument("--btsym", type=Path, help="mod/btimg.c built --level 5 -D BTIMG_SYMS_ONLY: every controller "
                    "function a host needs found by api->bt->sym in the image's code, and a name it lacks refused, "
                    "said in one line; needs --module-key and sets --short")
    ap.add_argument("--cal", type=Path, help="mod/cal.c built: the settings flash's ID and the calibration block "
                    "0xF000 to 0xF27F, read twice through SPI1 and said sixteen bytes a line; needs --module-key "
                    "and sets --short")
    ap.add_argument("--hsenc", type=Path, help="mod/hsenc.c built with -D HS_MS=200: the headset chain without "
                    "Bluetooth (CVSD round trip, slim sotto 1200) after the first report; its frames must be "
                    "the PC twin's (--hsenc-lines)")
    ap.add_argument("--hsenc-lines", type=Path, help="what mod/host/hsenc_host.c --ms 200 printed: the module's "
                    "'hs sf' and 'hs end' lines")
    ap.add_argument("--batt-raw", type=int, default=BATT_RAW, help="what the converter answers for the battery, "
                    "of 1023 (731, our radio on its charger; 580 is 6.307 V, a count under the gate's 6.31 V: "
                    "the image must refuse every over that asks the amplifier)")
    ap.add_argument("--no-cal", action="store_true", help="a settings flash with nothing in the calibration's "
                    "places (all 0xFF): the image must keep the amplifier's most at 0x20")
    ap.add_argument("--tx-hang", type=Path, help="mod/hang.c built --level 3 -D HANG_KEYED_SIM: the last module of "
                    "the run hangs keyed, the watchdog ends it, and the image must come back with the chip reset "
                    "first; needs --module-key and sets --short")
    ap.add_argument("--saver", type=Path, help="mod/saver.c built --level 4 -D SS_MHZ=48: dark until UP is "
                    "pressed, then again until BFMX; needs --module-key")
    ap.add_argument("--apps", type=Path, help="mod/appdata.c built --level 7 (image 10): hello and it kept as apps "
                    "in the settings flash's upper megabyte (the flash model takes writes there only), data "
                    "behind it, the list, runs from the cable and from the launcher (MENU held, DOWN, MENU), "
                    "MENU held stopping a module, an app taken away; needs --modules and --module-key and sets "
                    "--short. With --screens-out the launcher is written as sys10-launcher.txt")
    ap.add_argument("--nor-dirty", action="store_true", help="with --apps: the upper megabyte is not blank, so "
                    "nothing may be kept there")
    ap.add_argument("--arm", type=Path, help="mod/armgo.c built: the armed-test helper (c/common/arm.h) takes the "
                    "screen, says its ready line, flashes the backlight, takes no go from MENU and its go from "
                    "UP; needs --module-key and sets --short. Its armed screen is screens/mod-armgo.txt (with "
                    "--screens-out, written there)")
    ap.add_argument("--settings", type=Path, help="mod/settings.c built (image 14): the SETTINGS app over the "
                    "cable; UP (auto-lock 10 -> 15 s), MENU, DOWN (saver 10 -> 5 min), EXIT: its line says "
                    "saved, the preferences record is in the settings flash (slot 0's second sector) behind the "
                    "store's mark; needs --module-key and sets --short")
    ap.add_argument("--busprobe", type=Path, help="mod/busprobe.c built --level 6 -D BP_MHZ=48u -D BP_N=8u -D BP_T=8u: the "
                    "modules' own bus writer (mod/bus_fast.h) at every wait, each word read back right")
    ap.add_argument("--ssb-fast", type=Path, help="mod/fmssb.c built with -D FS_FAST from the clip in --ssb-seq: two "
                    "overs under the chip model's rules, and every write of the clip in its order")
    ap.add_argument("--ssb-seq", type=Path, help="with --ssb-fast: the header the clip was built from")
    ap.add_argument("--ssb-live", type=Path, help="mod/fmssb.c built with -D FS_LIVE: SSB made by the module while it "
                    "sends it, the FFTs on the chip's block; every write as in --ssb-writes")
    ap.add_argument("--ssb-writes", type=Path, help="with --ssb-live: the bytes mini_ssblive.py writes gave for the clip")
    ap.add_argument("--steps", type=int, default=120_000_000)
    ap.add_argument("--stall", type=int, default=20_000_000)
    o = ap.parse_args()
    BATT_RAW = o.batt_raw
    if o.surf and not o.module_key:
        ap.error("--surf needs --module-key")
    if o.surf_stay and not o.surf:
        ap.error("--surf-stay needs --surf")
    if bool(o.stripes) != bool(o.peek) or (o.stripes and not o.module_key):
        ap.error("--stripes needs --peek and --module-key")
    if o.scan and not o.module_key:
        ap.error("--scan needs --module-key")
    if o.ble and not o.module_key:
        ap.error("--ble needs --module-key")
    if o.ble_kbd and not o.ble:
        ap.error("--ble-kbd goes with --ble")
    if not 1 <= o.ble_link_frames <= 9:
        ap.error("--ble-link-frames 1..9")
    # the Bluetooth link's frames go out five an over (mod/link.h LINK_MANY_PKTS): the last
    # packet's number and the packets of each over
    ble_overs = [(min(a + 5, o.ble_link_frames), min(5, o.ble_link_frames - a))
                 for a in range(0, o.ble_link_frames, 5)]
    # the module runs a keyed image must take (one a line: branches add to it)
    needs_key = (
        ("--tx", o.tx),
        ("--link", o.link),
        ("--sweep", o.sweep),
        ("--ble-link", o.ble_link),
        ("--chat", o.chat),
        ("--batt", o.batt),
        ("--btsym", o.btsym),
        ("--cal", o.cal),
        ("--tx-hang", o.tx_hang),
        ("--hsenc", o.hsenc),
        ("--saver", o.saver),
        ("--apps", o.apps),
        ("--arm", o.arm),
        ("--settings", o.settings),
        ("--busprobe", o.busprobe),
        ("--ssb-fast", o.ssb_fast),
        ("--ssb-live", o.ssb_live),
    )
    if any(on for _, on in needs_key) and not o.module_key:
        names = [flag for flag, _ in needs_key]
        ap.error(", ".join(names[:-1]) + " and " + names[-1] + " need --module-key")
    if bool(o.hsenc) != bool(o.hsenc_lines):
        ap.error("--hsenc and --hsenc-lines go together")
    # the runs that go straight to their module after the first report (one a line)
    o.short = o.short or any(bool(m) for m in (
        o.surf,
        o.stripes,
        o.scan,
        o.ble,
        o.tx,
        o.link,
        o.sweep,
        o.ble_link,
        o.chat,
        o.batt,
        o.btsym,
        o.cal,
        o.tx_hang,
        o.hsenc,
        o.saver,
        o.apps,
        o.arm,
        o.settings,
        o.busprobe,
        o.ssb_fast,
        o.ssb_live,
    ))
    if bool(o.ssb_fast) != bool(o.ssb_seq):
        ap.error("--ssb-fast and --ssb-seq go together")
    if bool(o.ssb_live) != bool(o.ssb_writes):
        ap.error("--ssb-live and --ssb-writes go together")
    if o.apps and not o.modules:
        ap.error("--apps needs --modules (hello.m5u)")
    if o.nor_dirty and not o.apps:
        ap.error("--nor-dirty goes with --apps")
    o.sfc_mode, o.cs_pa13, o.held, o.slow = 0, False, False, False
    sys.path.insert(0, str(o.isa / "tools" / "llvm"))
    import sim
    from pi32v2isa.oracle import read_exec

    image = bytearray(o.flash.read_bytes())
    before = bytes(image)
    chip = ec.FlashChip(image, 0x28, 0x40)
    cpu = ec.make_machine(sim, chip, o)
    mem = cpu.mem
    core_exe = read_exec(o.core_elf.read_bytes())
    mem.loading = True
    core = cpu.load_elf(o.core_elf.read_bytes())
    mem.loading = False
    sys_exe = read_exec(o.elf.read_bytes())
    syssym = {n: v for n, v, *_ in sys_exe["symbols"] if n}
    funcs = sorted((v, s, n) for exe in (core_exe, sys_exe) for n, v, s, b, t, *_ in exe["symbols"] if t == 2 and n)
    if ec.coverage(cpu, sim, core_exe) or ec.coverage(cpu, sim, sys_exe, SYS_UNRUN):
        print("FAILED: instructions without a model")
        return 1

    mem.p33[0x80] = o.wdt_con
    rf = RfChip(mem, o.rf == "ok")
    panel = PanelRead(mem, o.panel)
    clock = Clock(cpu, mem, o.tick_instr)
    rf.clock = clock
    mem.lcd.clock = clock.ms                # the panel's times round a module's sleep in
    mem.on_pin = lambda *a: (rf.pin(*a), panel.pin(*a))
    mem.spi1_read = panel.spi_read
    mem.read_hooks[T2_CNT] = clock.count
    fft = FftBlock(cpu, mem) if o.ssb_live else None
    # the converter: switched on (bit 4) it has always finished, with the battery's number on
    # PB3's channel and a rail on every other; found as the radio's image leaves it
    mem.regs[ADC_CON] = 0xFF00
    mem.read_hooks[ADC_CON] = lambda: mem.reg(ADC_CON) | (0x80 if mem.reg(ADC_CON) & 0x10 else 0)
    mem.read_hooks[ADC_RES] = lambda: BATT_RAW if mem.reg(ADC_CON) >> 8 & 15 == ADC_PB3 else 0x3FF
    batt_low = batt_mv(BATT_RAW) < TX_BATT_MIN_MV
    rf.batt_low = lambda: batt_low
    nor_parts = dict({} if o.no_cal else CAL)
    if o.nor_dirty:
        nor_parts[0x150000] = b"\x00"            # one byte written by someone else: not ours
    mem.nor = ec.SettingsFlash(nor_parts, writable=(0x100000, 0x200000) if o.apps or o.settings else None)
    pa_most = lambda hz: cal_pa_low(mem.nor, hz) or TX_PA_MAX  # noqa: E731
    rf.pa_most = pa_most

    def boot(result):
        """the bootloader's hand-off after a restart that left `result` in the record"""
        head = mi.enc(bytes(chip.mem[mi.BIN_AT:mi.BIN_AT + 32]), 0xFFFF)
        mem.write(ec.BOOT_HEAD, head)
        mem.write(ec.BOOT_ARG, struct.pack("<IIIHH8s", ec.BOOT_HEAD, mi.SFC_BASE, ec.MAPPED, o.chip_key, 0x1234,
                                           bytes(range(0xB0, 0xB8))))
        cpu.R[0], cpu.sp, cpu.pc, cpu.ssp = ec.BOOT_ARG, ec.BOOT_SP, mi.ENTRY, None

    rec = bytearray(80)
    struct.pack_into("<HH", rec, 4, 0x5A02, 0x5A04)
    struct.pack_into("<H", rec, 0, mi.crc16(bytes(rec[2:])))
    mem.write(ec.UPDATA_PARM_AT, bytes(rec))
    boot(0x5A02)

    seen = {}
    sys_entry = ec.word(mem, core["trial_base"] + 0xC004)
    sys_crc = ec.word(mem, core["trial_base"] + 0xC00C) & 0xFFFF     # the head's body CRC: the report's icrc
    if sys_entry != syssym["_start"]:
        print(f"FAILED: the image's entry {sys_entry:#x} is not the system ELF's _start: wrong --flash or --elf")
        return 1
    cpu.hooks = {
        core["sfc_resume"]: lambda c: (c.mem.sfc_resume(), setattr(c, "pc", c.rets)),
        core["lcd_wait"]: lambda c: (mem.lcd.wait(c.R[0]), c.R.__setitem__(0, min(c.R[0], 1)), GO_ON)[2],
        syssym["lcd_wait"]: lambda c: (mem.lcd.wait(c.R[0]), c.R.__setitem__(0, min(c.R[0], 1)), GO_ON)[2],
        syssym["tick_delay_us"]: lambda c: (clock.delay(c.R[0]), GO_ON)[1],
        core["_start"]: lambda c: (seen.setdefault("core", []).append(mem.read(ec.UPDATA_PARM_AT, 8)), GO_ON)[1],
        sys_entry: lambda c: (seen.__setitem__("entry", (c.R[0], c.steps, len(chip.ops), mem.spi_use,
                                                         ec.word(mem, core["core_state"]))), GO_ON)[1],
    }

    out = bytearray()
    lines, grabbed, glass, late, bus_ops = [], [], {}, [], []

    def on_tx(data):
        out.extend(data)
        while b"\r\n" in out:
            line, _, rest = bytes(out).partition(b"\r\n")
            del out[:len(line) + 2]
            text = line.decode("ascii", "replace")
            if text.startswith("scr "):
                grabbed.append(text)            # the screen grab's lines: checked as a whole below
                continue
            print(f"   radio: {text}   (at {cpu.steps}, {clock.ms()} ms)", flush=True)
            if o.scan and SCAN_LINE.match(text):   # the sweep's lines: as many as its time gives, checked below
                scan_lines.append(text)
                continue
            m = re.search(r" ms=(\d+)", text)
            if m:                               # the image's clock against the timer's
                if not text.startswith("fms "):     # (mod/fmssb.c's is its own time from the key-up)
                    late.append(clock.ms() - int(m.group(1)))
                text = text.replace(m.group(0), " ms=*")
            m = re.search(r" bop=(\d+)", text)
            if m and int(m.group(1)):           # a register read as the image timed it: this clock's
                bus_ops.append(int(m.group(1)))
                text = text.replace(m.group(0), " bop=*")
            if text.startswith("runs "):        # the hello module's last line: what it drew is still there
                module_glass.append(dict(mem.lcd.fb))
            lines.append(text)

    scan_lines = []
    uart = ec.Uart(mem, on_tx, o.echo)
    mem.uart = uart
    bad, shots = [], {}

    def shot(name):
        try:
            shots[name] = screen_text(mem.lcd)
        except Fail as e:
            bad.append(f"{name}: {e}")

    spi_id = "".join(f"{b:02X}" for b in spi_answer(0x04, 4, o.panel, False))

    now = {"mod": 0}                    # what the report's mod= must say from here on in the script

    def report(key, ptt, hz=START_HZ, mon=0):
        tail = (f"wd=1C mod={now['mod']} key={key:02X} ptt={ptt} lcdfault=0 bat={BATT_RAW} mv={batt_mv(BATT_RAW)} cal=1 "
                f"nor={mem.nor.JEDEC.hex().upper()} pam={pa_most(hz if o.rf == 'ok' else 0):02X} icrc={sys_crc:04X}")
        if o.rf != "ok":
            return f"BFSY 16 rf=FFFF r30=FFFF spi={spi_id} hz=0 lv=000 sq=0 mon={mon} tune=0 tkf=0 bus=3C bop=0 ms=* " + tail
        on = hz == STATION_HZ
        return (f"BFSY 16 rf=4829 r30=BFF1 spi={spi_id} hz={hz} lv={LEVEL_STATION if on else LEVEL_FLOOR:03X} "
                f"sq={int(on)} mon={mon} tune=1 tkf=0 bus=02 bop=* ms=* " + tail)

    for cmd, said in RADIO_SAID.items():
        if bytes(spi_answer(cmd, len(said) // 2, "radio", False)).hex().upper() != said:
            print(f"FAILED: the model's answer to read command {cmd:#04x} is not what the radio said ({said})")
            return 1

    hold = lambda: [lv for _, p, n, lv in mem.pin_events if (p, n) == ("B", 10)]  # noqa: E731
    pins = lambda port, pin: [lv for _, p, n, lv in mem.pin_events if (p, n) == (port, pin)]  # noqa: E731
    near = STATION_HZ - 25_000
    send = lambda text: (lambda: uart.queue.extend(text.encode() + b"\r\n"))  # noqa: E731

    # ---- RAM modules: the images, and the stages that send one line by line
    key = bytes.fromhex(o.module_key) if o.module_key else None
    other_key = bytes(range(0x50, 0x60))
    hello = hang = levels = None
    if o.modules:
        hello = (o.modules / "hello.m5u").read_bytes()
        hang = (o.modules / "hang.m5u").read_bytes()
        levels = (o.modules / "levels2.m5u").read_bytes()         # mod/levels.c built with -D LV_S=2
    module_glass = []                    # the panel as hello left it, at its last line
    hello_says = [
        re.compile(r"hello from a RAM module: abi 1 level %d ram" % IMAGE_LEVEL + r" 00010[0-9a-f]{3} \+88\d{3}$"),
        "rf 4829 hz 440850000 rssi2 -240 keys 0ff w30 -1 w30rx 0" if o.rf == "ok" else
        "rf ffff hz 0 rssi2 163 keys 0ff w30 -1 w30rx -1",
        "tuned 162550000 rssi2 -240" if o.rf == "ok" else "tuned 162550000 rssi2 163",
        re.compile(r"runs 42 took \d+ ram0 00$"),
    ]

    def load(img, *answers):
        """the stages that send `img` and ask for its run; `answers`: the lines that must follow"""
        out, sent = [], 0
        for ln in mini_mod.lines(img)[:-1]:
            if ln.startswith("BFML"):
                want = f"BFSY 16 ml {len(img):05X} ok"
            else:
                sent = min(sent + mini_mod.CHUNK, len(img))
                want = f"BFSY 16 md {sent:05X} ok"
            out.append((send(ln), want, None))
        for k, want in enumerate(answers):
            out.append((send("BFMR") if not k else None, want, None))
        return out

    def run_hello(serial, with_key):
        out = load(mini_mod.sign(hello, with_key, serial), f"BFSY 16 mod run {serial:08X}", *hello_says,
                   "BFSY 16 mod end 00005AFE")
        now["mod"] = 2
        return out + [(None, report(0xFF, 0), None)]

    def refused(img, code):
        out = load(img, f"BFSY 16 mod no {code}")
        now["mod"] = 3
        return out

    # the run: (what to do, the line that must come next) or (what to do, a test of the pins)
    hang_test = bool(hello and key and not o.short)
    tx_hang = bool(o.tx_hang)            # the run ends in the watchdog too: a module that hangs keyed
    # the watchdog's register: 4 s from the start (image 13), and back to what the image found
    WD_4S = [("and", 0xEF), ("write", 0), ("write", 0x0C), ("or", 0x10)]
    wd_back = [("and", 0xEF), ("write", 0), ("write", o.wdt_con & 0x2F)] + ([("or", 0x10)] if o.wdt_con & 0x10 else [])
    script = [(None, report(0xFF, 0), "boot")]
    surf_glass = []
    if o.surf:
        # SURF (mod/surf.c, the UV-21's SURF on this glass) for three seconds by its own clock:
        # its start line, its end line, the frequency it was on (440,850 kHz) as its return
        now["mod"] = 2
        script += load(mini_mod.sign(o.surf.read_bytes(), key, 500), "BFSY 16 mod run 000001F4",
                       re.compile(r"surf 70cm 440\.850 25k$"), re.compile(r"end sw=\d+$"),
                       "BFSY 16 mod end 0006BA12")
        script += [(lambda: surf_glass.append(mem.lcd.art()), report(0xFF, 0), None)]
    if o.surf_stay:
        # the same SURF with no end of its own (what stays on the radio as its screen): BFMX on
        # the cable is the only thing that ends it, at its next poll
        script += load(mini_mod.sign(o.surf_stay.read_bytes(), key, 501), "BFSY 16 mod run 000001F5",
                       re.compile(r"surf 70cm 440\.850 25k$"))
        script += [(send("BFMX"), re.compile(r"end sw=\d+$"), None),
                   (None, "BFSY 16 mod end 0006BA12", None),
                   (None, report(0xFF, 0), None)]
    stripes_glass = []
    if o.stripes:
        # the stripe test (mod/stripes.c): its screen, then it waits for a key with no end of
        # its own; key 2 down, and it says the pick and returns it. The same source built to
        # peek, loaded after it, finds that pick in the arena's last words: the image leaves
        # the arena alone between two modules.
        now["mod"] = 2
        script += load(mini_mod.sign(o.stripes.read_bytes(), key, 510), "BFSY 16 mod run 000001FE",
                       "stripes: 1-4 the sharpest text, 0 none; waiting for the key")
        # while it waits: the cable's report (the arena says 5, a module runs; the watchdog's
        # register is the module's 4 s), the measuring line, and the screen, which is the module's
        script += [(send("BFID"), re.sub(r"wd=.. mod=.", "wd=1C mod=5", report(0xFF, 0)), None),
                   (send("BFRS"), f"BFSY 16 rx hz={START_HZ} lv={LEVEL_FLOOR:03X} no=45 gl=60 sq=0 ms=*", None),
                   (lambda: (glass.update(mem.lcd.fb), uart.queue.extend(b"BFSG\r\n")),
                    lambda: bool(grabbed) and grabbed[-1].startswith("scr e "), None)]
        script += [(lambda: (stripes_glass.append(mem.lcd.art()), mem.keys.add((3, 2))), "pick 2", None),
                   (lambda: mem.keys.clear(), "BFSY 16 mod end 00000002", None),
                   (None, report(0xFF, 0), None)]
        script += load(mini_mod.sign(o.peek.read_bytes(), key, 511), "BFSY 16 mod run 000001FF", "peek test 1 pick 2",
                       "BFSY 16 mod end 00000002")
        script += [(None, report(0xFF, 0), None)]
    scan_glass = []
    if o.scan:
        # the K6's fast sweep (mod/scan.c) over sixteen bins round the model's signal for two
        # seconds: it returns the signals on its list, one
        now["mod"] = 2
        script += load(mini_mod.sign(o.scan.read_bytes(), key, 520), "BFSY 16 mod run 00000208",
                       "BFSY 16 mod end 00000001")
        script += [(lambda: scan_glass.append(screen_text(mem.lcd)), report(0xFF, 0), None)]
    if o.ble:
        # Bluetooth (mod/ble.c) with a stand-in for the controller: two seconds of its task's
        # queue, a timer and a wake, then the shutdown message, and back with interrupts off.
        # Its "ble irq" lines show icfg: the core left both gates (0x300) shut, the module runs
        # with both open, and the check at the end of this run finds them shut again
        now["mod"] = 2
        state = r" t=\d+ posts=\d+ wakes=[01] fold=0 ev=0 evt=00000000 last=00000000 heap=0 irq=00000000$"
        gates = r"ble irq n=0 rx=0 evn=0 icfg=[0-9a-f]{5}%s[0-9a-f]{2} was=[0-9a-f]{5}[048c][0-9a-f]{2} ipm=0 lock=0 "
        gates += r"on=0000 pend=0000 fin=0 ck=0$"
        script += load(mini_mod.sign(o.ble.read_bytes(), key, 530), "BFSY 16 mod run 00000212",
                       re.compile("ble up" + state), re.compile("ble adv" + state),
                       re.compile(gates % "[37bf]"),
                       *(["kbd st=1 why=00", "kbd st=0 why=00"] if o.ble_kbd else []),
                       # (the stand-in's advertising start is a message: none without the service)
                       re.compile(r"ble dry msgs [12] ticks 1$" if o.ble_kbd else r"ble dry msgs 2 ticks 1$"),
                       re.compile(r"ble end t=2\d\d\d posts=\d+ wakes=%s fold=0 ev=0 evt=00000000 last=00000000 heap=0 "
                                  r"irq=00000000$" % ("[01]" if o.ble_kbd else "1")),
                       re.compile(gates % "[0-9a-f]"),
                       "ble rc 0 at 00000000 qfull 0 sem 1",
                       "ble links 0 disc 0 writes 0 bytes 0 sent 0 drop 0 back 0 kept 0 bye 0",
                       *(["kbd st=0 bonded=0 why=00 adv=0 reports=0 keys=0 in=0 rep=0 rssi=0"] if o.ble_kbd else []),
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.tx:
        # the transmit gate's edges (mod/txtest.c): what it says is what the gate answered, and
        # the model's own rules run under it; the overs are checked after the run
        now["mod"] = 2
        script += load(mini_mod.sign(o.tx.read_bytes(), key, 540), "BFSY 16 mod run 0000021C",
                       "tx out -1 -1 -1",
                       "tx a on=0 r30=c3fa r36=0022 w=-1 -1 -1 -1 -1 -1 -1 0 again=-2 down=1 after=bff1",
                       ("tx b on=-3 r36=0022 r33=0020 off r30=bff1 r36=0022 r33=0020" if batt_low else
                        f"tx b on=0 r36={pa_most(START_HZ):02x}d7 r33=0030 off r30=bff1 r36=0022 r33=0020"),
                       f"tx c on={-3 if batt_low else 0} hop=bff1 tune=bff1",
                       ("tx g on=-3 w=-1 -1 -1 -1 -1 r36=0022 off=-1" if batt_low else
                        f"tx g on=0 w=0 0 0 -1 -1 r36={pa_most(START_HZ):02x}d7 off=-1"),
                       "tx d tot=2 1 -1 max=1",
                       f"tx f most={pa_most(START_HZ):02x} bat={BATT_RAW} r40=34d0 r52=e123",
                       "tx e keyed, returning",
                       "BFSY 16 mod end 00007E57")
        script += [(None, report(0xFF, 0), None)]
    if o.link:
        # one over of the K6 link (mod/linkrx.c with a ping): three seconds in, the channel
        # clear, it keys with the amplifier off, sends its packet twice, identifies and listens
        now["mod"] = 2
        script += load(mini_mod.sign(o.link.read_bytes(), key, 550), "BFSY 16 mod run 00000226",
                       f"link start level={IMAGE_LEVEL} ping=01 pa=00",
                       f"link tx D q=01 r=0 bat={BATT_RAW}/{BATT_RAW}",
                       "link end rx=00 tx=01 bad=00 sync=0000 spur=0000 idle=0000",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    # the sweep's steps from where its build starts: up to the image's most, which ends it
    most = pa_most(START_HZ)
    sweep = []
    for at in range(SWEEP_FIRST, len(PA_SWEEP)):
        sweep.append((at + 1, min(PA_SWEEP[at], most)))
        if PA_SWEEP[at] >= most:
            break
    if o.sweep:
        # the power sweep (mod/linkrx.c -D LINK_PA_SWEEP): an over a step, the step in its data
        # and on its line, and no over behind the one that reached the image's most
        now["mod"] = 2
        script += load(mini_mod.sign(o.sweep.read_bytes(), key, 555), "BFSY 16 mod run 0000022B",
                       f"link start level={IMAGE_LEVEL} ping=28 pa=00",
                       *[f"link tx D q={q:02x} r=0 bat={BATT_RAW}/{BATT_RAW} pa={pa:02x}" for q, pa in sweep],
                       f"link end rx=00 tx={len(sweep):02x} bad=00 sync=0000 spur=0000 idle=0000",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.ble_link:
        # the same over from inside the Bluetooth module (mod/ble.c with the stand-in controller
        # and a frame of its own in the pipe): its loop steps the over between the controller's
        # turns, so the watchdog's feed is the loop's to keep up; the model's four seconds end
        # the run if it does not (on the radio, 2026-12-07, they did)
        now["mod"] = 2
        state = r" t=\d+ posts=\d+ wakes=[01] fold=0 ev=0 evt=00000000 last=00000000 heap=0 irq=00000000$"
        gates = r"ble irq n=0 rx=0 evn=0 icfg=[0-9a-f]{5}%s[0-9a-f]{2} was=[0-9a-f]{5}[048c][0-9a-f]{2} ipm=0 lock=0 "
        gates += r"on=0000 pend=0000 fin=0 ck=0$"
        script += load(mini_mod.sign(o.ble_link.read_bytes(), key, 560), "BFSY 16 mod run 00000230",
                       re.compile("ble up" + state), re.compile("ble adv" + state),
                       re.compile(gates % "[37bf]"),
                       "ble link on 440850000 level 3",
                       *[f"ble link tx q={q:02x} r=0 bat={BATT_RAW}/{BATT_RAW} n={n}" for q, n in ble_overs],
                       re.compile(r"ble dry msgs 2 ticks 1$"),
                       re.compile("ble end" + state),
                       re.compile(gates % "[0-9a-f]"),
                       f"ble link rx=0 bad=0 tx={len(ble_overs)} kiss in={o.ble_link_frames} out=0 dropped=0 again=0 "
                       f"sync=0000 pkts={o.ble_link_frames}",
                       "ble rc 0 at 00000000 qfull 0 sem 1",
                       "ble links 0 disc 0 writes 0 bytes 0 sent 0 drop 0 back 0 kept 0 bye 0",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.chat:
        # the chat module (mod/chat.c): it types its own line, sends it on Enter as a Ragtime
        # frame (a Hello and the Text in table 0, 40 bytes) cut into two pieces, both in one over of the
        # link (each twice, AG7EW in Morse), and ends by itself once the over is done
        now["mod"] = 2
        script += load(mini_mod.sign(o.chat.read_bytes(), key, 590), "BFSY 16 mod run 0000024E",
                       re.compile(r"chat start call=AG7EW-5 gear=2400 pa=00 time0=%d seq0=\d+ bat=%d$"
                                  % (CHAT_TIME0, BATT_RAW)),
                       *(["chat gear 3 4800"] if o.chat_gear else []),
                       re.compile(r"chat tx n=1 len=%d frame=40 pcs=2 seq=\d+$" % len(CHAT_LINE)),
                       f"chat over r=0 pkts=2 pa=00 bat={BATT_RAW}/{BATT_RAW}",
                       "chat end tx=1 rx=0 overs=1 pkts=0 bad=0 frames=0 drop=0",
                       "BFSY 16 mod end 00010000")
        script += [(None, report(0xFF, 0), None)]
    if o.batt:
        # the battery (mod/batt.c): sixteen conversions on PB3's channel, one line, and the
        # converter's control register as it was found
        now["mod"] = 2
        script += load(mini_mod.sign(o.batt.read_bytes(), key, 570), "BFSY 16 mod run 0000023A",
                       f"batt raw={BATT_RAW} n8={BATT_RAW >> 2} mv={batt_mv(BATT_RAW)} min={BATT_RAW} max={BATT_RAW} n=16",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.busprobe:
        # the modules' own bus writer: every wait from slow to none, each word right, and the
        # frequency register as it was (the image's receive goes on)
        now["mod"] = 2
        script += load(mini_mod.sign(o.busprobe.read_bytes(), key, 575), "BFSY 16 mod run 0000023F",
                       re.compile(r"bp mhz=48 image us=\d+$"),
                       *[re.compile(r"bp mhz=48 wait=%d us10=\d+ bad=0/8$" % w)
                         for w in (120, 60, 30, 20, 12, 8, 4, 2, 1, 0)],
                       "bp end",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.ssb_fast:
        # SSB voice with its writes on the module's own bus (mod/fmssb.c -D FS_FAST): checked,
        # two overs, none of the clip's writes late; the clip itself is compared after the run
        now["mod"] = 2
        script += load(mini_mod.sign(o.ssb_fast.read_bytes(), key, 576), "BFSY 16 mod run 00000240",
                       re.compile(r"fms start hz=440850000 "),
                       re.compile(r"fms bus us=\d+ mhz=48$"),
                       re.compile(r"fms fast wait=\d+ us10=\d+$"),
                       re.compile(r"fms key rc=0 "),
                       re.compile(r"fms play t=\d+$"),
                       re.compile(r"fms rekey rc=0 t=\d+$"),
                       re.compile(r"fms end rc=0 late=0 ms=\*$"),
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.ssb_live:
        # SSB made on the radio (mod/ssblive.h): the FFT block right, a block's cost said, two
        # overs with nothing late and the next block always made in time
        now["mod"] = 2
        script += load(mini_mod.sign(o.ssb_live.read_bytes(), key, 577), "BFSY 16 mod run 00000241",
                       re.compile(r"fms start hz=440850000 "),
                       re.compile(r"fms bus us=\d+ mhz=48$"),
                       re.compile(r"fms fast wait=\d+ us10=\d+$"),
                       re.compile(r"fms live hw=1 err=0 us=\d+ sw=\d+ bus=\d+ room=\d+$"),
                       re.compile(r"fms key rc=0 "),
                       re.compile(r"fms play t=\d+$"),
                       re.compile(r"fms live blocks=\d+ dry=0 low=\d+$"),
                       re.compile(r"fms rekey rc=0 t=\d+$"),
                       re.compile(r"fms live blocks=\d+ dry=0 low=\d+$"),
                       re.compile(r"fms end rc=0 late=0 ms=\*$"),
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    arm_seen = {}
    if o.arm:
        # the armed-test helper (mod/armgo.c on c/common/arm.h, docs/armed-tests.md): it tunes to
        # the bench channel, draws its armed screen over the whole glass, says its ready line and
        # waits with the backlight flashing; MENU pressed and let go is not the go (held, it would
        # be the launcher's), UP pressed and let go is, and the backlight is put back as found
        now["mod"] = 2
        mark = {"t": 0}

        def at(f):
            return lambda: (mark.update(t=clock.ms()), f())

        def after(ms):
            return lambda: clock.ms() - mark["t"] >= ms

        def armed():
            arm_seen["screen"] = screen_text(mem.lcd)
            arm_seen["b7"] = len(pins("B", 7))

        script += load(mini_mod.sign(o.arm.read_bytes(), key, 580), "BFSY 16 mod run 00000244",
                       "ARM ready name=ARMGO go=UP dtmf=1 cue=0 wait_s=1800")
        script += [(at(armed), after(1500), None),
                   (at(lambda: (arm_seen.update(flips=len(pins("B", 7)) - arm_seen["b7"]),
                                mem.keys.add((0, 3)))), after(80), None),
                   (at(lambda: mem.keys.clear()), after(400), None),
                   (at(lambda: mem.keys.add((0, 2))), after(80), None),
                   (lambda: mem.keys.clear(), re.compile(r"ARM go via=key s=[12]$"), None),
                   (None, "armgo end rc=1", None),
                   (None, "BFSY 16 mod end 00000001", None),
                   (None, report(0xFF, 0), None)]
    if o.settings:
        # image 14's preferences through the SETTINGS app (mod/settings.c on c/common/prefs_menu.h):
        # the defaults read back (auto-lock 10 s, saver 30 s: image 15), UP sets 15 s at once, MENU
        # goes to the saver's row, DOWN sets 20 s, MENU to the transmit timeout's (image 16), UP
        # sets 45 s, EXIT stores them once
        now["mod"] = 2
        smark = {"t": 0}

        def sat(f):
            return lambda: (smark.update(t=clock.ms()), f())

        def safter(ms):
            return lambda: clock.ms() - smark["t"] >= ms

        script += load(mini_mod.sign(o.settings.read_bytes(), key, 590), "BFSY 16 mod run 0000024E")
        for k in (
                2,
                3,
                1,
                3,
                2,
                0,
        ):
            script += [(sat(lambda: None), safter(400), None),
                       (sat(lambda k=k: mem.keys.add((0, k))), safter(100), None),
                       (lambda: mem.keys.clear(), lambda: True, None)]
        script += [(None, "settings lock=15 saver=20 tot=45 saved", None),
                   (None, "BFSY 16 mod end 00000001", None),
                   (None, report(0xFF, 0), None)]
    if o.btsym:
        # module level 5 (image 8): the controller's call table (mod/btimg.c, the names only)
        now["mod"] = 2
        script += load(mini_mod.sign(o.btsym.read_bytes(), key, 575), "BFSY 16 mod run 0000023F",
                       "btimg syms n=48/48 none=0 flash=1",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.cal:
        # the calibration (mod/cal.c): the settings flash's ID, the block twice, sixteen bytes a line
        now["mod"] = 2
        block = bytes(mem.nor.data[CAL_AT:CAL_END])
        script += load(mini_mod.sign(o.cal.read_bytes(), key, 580), "BFSY 16 mod run 00000244",
                       "cal id=" + mem.nor.JEDEC.hex(),
                       *[f"cal {CAL_AT + at:04x} {block[at:at + 16].hex()}" for at in range(0, len(block), 16)],
                       f"cal end n={len(block)} same=1 sum={sum(block) & 0xFFFF:04x}",
                       "BFSY 16 mod end 00000000")
        script += [(None, report(0xFF, 0), None)]
    if o.hsenc:
        # the headset chain without Bluetooth (mod/hsenc.c): its superframes as the PC twin wrote
        # them, bit for bit, then its times (the model's clock, not the radio's)
        now["mod"] = 2
        want = [ln.strip() for ln in o.hsenc_lines.read_text().splitlines() if ln.startswith("hs ")]
        n_sf = int(re.search(r"sf=(\d+)", want[-1]).group(1))
        script += load(mini_mod.sign(o.hsenc.read_bytes(), key, 590), "BFSY 16 mod run 0000024E",
                       re.compile(r"hs start len=200 state=\d+ ram=\d+$"),
                       *want,
                       re.compile(r"hs time blocks=26 dec=\d+/\d+ slim=\d+/\d+ us load=\d+%$"),
                       f"BFSY 16 mod end {n_sf:08X}")
        script += [(None, report(0xFF, 0), None)]
    saver_seen = []
    if o.saver:
        # the screensaver (mod/saver.c at 48 MHz): dark (the backlight's pin low, the panel's
        # display off and sleep in) while the cable's report still comes; UP wakes it: the
        # panel's sleep out and display on, the light, and only once the key is let go its line
        # and its end (1), and the image did not step: the report still names 440.850. A
        # second run is ended by BFMX (2).
        now["mod"] = 2
        lit = lambda: pins("B", 7)[-1:] == [1]  # noqa: E731
        start = re.compile(r"ss start mhz=48 got=48000 loops=\d+ bus=ok id=4829 bat=%d sq=0 mon=0 bl=1$" % BATT_RAW)
        wake = r"ss wake why=%s s=\d+ bat=%d opens=0 clk=48000 regs=0 key=%s$"
        dark = lambda: not lit() and mem.lcd.asleep_at is not None  # noqa: E731
        script += load(mini_mod.sign(o.saver.read_bytes(), key, 600), "BFSY 16 mod run 00000258", start)
        script += [(lambda: (saver_seen.append(("dark", dark())), uart.queue.extend(b"BFID\r\n")),
                    re.sub(r"wd=.. mod=.", "wd=1C mod=5", report(0xFF, 0)), None),
                   (lambda: (saver_seen.append(("dark2", dark())), mem.keys.add((0, 2))),
                    lambda: lit() and mem.lcd.asleep_at is None, None),
                   (lambda: mem.keys.clear(), re.compile(wake % ("key", BATT_RAW, "[0-9a-f]{3}")), None),
                   (None, "BFSY 16 mod end 00000001", None),
                   (None, report(0xFF, 0), None)]
        script += load(mini_mod.sign(o.saver.read_bytes(), key, 601), "BFSY 16 mod run 00000259", start)
        script += [(lambda: saver_seen.append(("dark3", dark())), lambda: True, None),
                   (send("BFMX"), re.compile(wake % ("stop", BATT_RAW, "0ff")), None),
                   (None, "BFSY 16 mod end 00000002", None),
                   (lambda: saver_seen.append(("lit", lit())), report(0xFF, 0), None)]
    apps_said = {}
    if o.apps:
        # image 10's apps in the settings flash (system/store.c): kept from the cable (a module,
        # then its data behind it), listed, run by "BFMA n" again and again (the serial does not
        # matter), run from the launcher, stopped by MENU held, taken away
        hello_s = mini_mod.sign(hello, key, 700)
        appd = mini_mod.sign(o.apps.read_bytes(), key, 701)
        data = bytes((i * 7 + 3) & 0xFF for i in range(3000))
        blob = mini_mod.data_blob(data, key, 702)
        appd_says = f"appdata n={len(data)} sum={sum(data):08x} tail={data[-3:].hex()}"

        def keep(img, slot, name, want):
            return load(img) + [(send(f"BFMS {slot}" + (f" {name}" if name else "")), want, None)]

        def listed(*names):
            return f"BFSY 16 apps " + " ".join(f"{i}={names[i - 1] if i <= len(names) else '-'}" for i in range(1, 8))

        def press(k):
            return lambda: mem.keys.add(k)

        script += [(send("BFMQ"), listed(), None)]
        if o.nor_dirty:
            script += keep(hello_s, 1, "hello", "BFSY 16 ms 1 no -7")
            script += [(send("BFMQ"), listed(), None)]
        else:
            script += keep(hello_s, 1, "hello", f"BFSY 16 ms 1 ok {len(hello_s):06X}")
            script += keep(appd, 2, "appdata", f"BFSY 16 ms 2 ok {len(appd):06X}")
            script += keep(blob, 2, None, f"BFSY 16 ms 2 ok {len(blob):06X}")
            script += keep(blob, 2, None, "BFSY 16 ms 2 no -12")          # data there already
            script += keep(blob, 3, None, "BFSY 16 ms 3 no -10")          # no app for it
            script += keep(mini_mod.sign(hello, other_key, 703), 4, "bad", "BFSY 16 ms 4 no -4")
            script += [(send("BFMQ"), listed("HELLO", "APPDATA"), None)]
            now["mod"] = 2
            for _ in range(2):
                script += [(send("BFMA 1"), "BFSY 16 app 1 HELLO", None), (None, "BFSY 16 mod run 000002BC", None)]
                script += [(None, w, None) for w in hello_says]
                script += [(None, "BFSY 16 mod end 00005AFE", None), (None, report(0xFF, 0), None)]
            t_ap = [0]
            script += [(send("BFMA 5"), "BFSY 16 app 5 no -10", None),
                       (send("BFMA 2"), "BFSY 16 app 2 APPDATA", None),
                       (None, "BFSY 16 mod run 000002BD", None),
                       (None, appd_says, None),
                       (send("BFMX"), f"BFSY 16 mod end {len(data):08X}", None),
                       (None, report(0xFF, 0), None),
                       # image 14: no key for 10 s (the HELLO run) has auto-locked the keypad, without
                       # a line on the cable; STAR held 3 s unlocks it, said, and a second with all
                       # keys up lets the next press through
                       (lambda: mem.keys.add((3, 0)), "BFSY 16 keylock unlocked", None),
                       (lambda: (mem.keys.clear(), t_ap.__setitem__(0, clock.ms())), lambda: clock.ms() - t_ap[0] >= 1000, None),
                       # MENU held a second: the launcher (0 ARENA, 1 HELLO, 2 APPDATA, the first app chosen)
                       (press((0, 3)), report(0x03, 0), None),
                       (None, report(0x03, 0), "launcher"),
                       (lambda: mem.keys.clear(), report(0xFF, 0), None),
                       # DOWN to APPDATA, MENU let go runs it; MENU held a second stops it, and the
                       # launcher is back
                       (lambda: mem.keys.add((0, 1)), report(0x01, 0), None),
                       (lambda: mem.keys.clear(), report(0xFF, 0), None),
                       (lambda: mem.keys.add((0, 3)), report(0x03, 0), None),
                       (lambda: mem.keys.clear(), report(0xFF, 0), None),
                       (None, "BFSY 16 app 2 APPDATA", None),
                       (None, "BFSY 16 mod run 000002BD", None),
                       (None, appd_says, None),
                       (press((0, 3)), f"BFSY 16 mod end {len(data):08X}", None),
                       (None, report(0x03, 0), "launcher2"),
                       (lambda: mem.keys.clear(), report(0xFF, 0), None),
                       # EXIT let go: back to 0 ARENA; MENU let go there is monitor again
                       (lambda: mem.keys.add((0, 0)), report(0x00, 0), None),
                       (lambda: mem.keys.clear(), report(0xFF, 0), "home"),
                       (lambda: mem.keys.add((0, 3)), report(0x03, 0), None),
                       (lambda: mem.keys.clear(), report(0xFF, 0, START_HZ, 1), None),
                       (send("BFMO0"), report(0xFF, 0), None),
                       (send("BFMZ 1"), "BFSY 16 mz 1 ok", None),
                       (send("BFMQ"), listed("-", "APPDATA"), None),
                       (send("BFMA 1"), "BFSY 16 app 1 no -10", None)]
            now["mod"] = 3
            script += [(send("BFID"), report(0xFF, 0), None)]
            apps_said.update(data=data)
    if hello and not key:
        # an image without a key takes the lines and refuses the module, whatever signed it
        script += refused(mini_mod.sign(hello, other_key, 100), -5)
        script += [(send("BFID"), report(0xFF, 0), None)]
    if hello and key and not o.short:
        script += run_hello(100, key)
        # again, as it is: its serial is not newer. Signed with another key. One bit of it turned
        # over on the way (the line's own check), and then asked to run with a part missing.
        script += refused(mini_mod.sign(hello, key, 100), -6)
        script += refused(mini_mod.sign(hello, other_key, 200), -4)
        good = mini_mod.lines(mini_mod.sign(hello, key, 300))
        flipped = good[1][:12] + ("0" if good[1][12] != "0" else "1") + good[1][13:]
        now["mod"] = 1                   # refused for now, and still loading: the rest may yet come
        script += [
            (send(good[0]), f"BFSY 16 ml {len(hello):05X} ok", None),
            (send(flipped), "BFSY 16 md 00000 no", None),
            (send(good[1]), f"BFSY 16 md {mini_mod.CHUNK:05X} ok", None),
            (send(good[1]), f"BFSY 16 md {mini_mod.CHUNK:05X} ok", None),       # said twice: taken once
            (send(good[3]), f"BFSY 16 md {mini_mod.CHUNK:05X} no", None),       # out of order
            (send("BFMR"), "BFSY 16 mod no -1", None),
            (send("BFID"), report(0xFF, 0), None),
        ]
        # the level module: a line a second with what the model's chip reads, its own screen
        # (still on the glass when the image says the module's end), two seconds by the timer
        lv = re.compile(rf"lv t=\d n=\d+ min={LEVEL_FLOOR:03x} avg={LEVEL_FLOOR:03x} max={LEVEL_FLOOR:03x} "
                        r"no=45 gl=60 sq=0$")
        t_levels = []
        now["mod"] = 2
        script += load(mini_mod.sign(levels, key, 350), "BFSY 16 mod run 0000015E",
                       "levels: hz 440850000 seconds 2")
        script += [(lambda: t_levels.append(clock.ms()), lv, None), (None, lv, None),
                   (None, "BFSY 16 mod end 00000002", None),
                   (lambda: t_levels.append(clock.ms()), report(0xFF, 0), None)]
        script[-2] = script[-2][:2] + ("levels",)
    if not o.short:
        t_up = [0]
        script += [
            (lambda: mem.keys.add((2, 1)), report(0x21, 0), "key"),
            (lambda: (mem.keys.clear(), mem.low_inputs.add(("C", 5))), report(0xD3, 0), None),
            (lambda: (mem.low_inputs.discard(("C", 5)), mem.low_inputs.update({("A", 4), ("A", 12)})),
             report(0xFF, 3), "ptt"),
            (lambda: (mem.low_inputs.discard(("A", 4)), mem.low_inputs.discard(("A", 12)),
                      mem.keys.update({(0, 0), (3, 2)})), report(0xFE, 0), "many"),
            (lambda: mem.keys.clear(), report(0xFF, 0), None),
            # the global keypad lock (image 11, c/common/keylock.c): STAR held alone 3 s locks;
            # while locked a key reads as none (BFID's report: no key); held again 3 s unlocks
            # (a flip's keys are dropped until every key is up, as a hand lets go: each press below
            # comes after 1 s with all keys up: the screen drawn at a flip takes the first ~330 ms)
            (lambda: mem.keys.add((3, 0)), report(0x30, 0), None),
            (None, "BFSY 16 keylock locked", None),
            (None, report(0xFF, 0), None),
            (lambda: (mem.keys.clear(), t_up.__setitem__(0, clock.ms())), lambda: clock.ms() - t_up[0] >= 1000, None),
            (lambda: (mem.keys.add((2, 1)), uart.queue.extend(b"BFID\r\n")), report(0xFF, 0), None),
            (lambda: (mem.keys.clear(), t_up.__setitem__(0, clock.ms())), lambda: clock.ms() - t_up[0] >= 1000, None),
            (lambda: mem.keys.add((3, 0)), "BFSY 16 keylock unlocked", None),
            (lambda: (mem.keys.clear(), t_up.__setitem__(0, clock.ms())), lambda: clock.ms() - t_up[0] >= 1000, None),
            (lambda: mem.keys.add((2, 1)), report(0x21, 0), None),
            (lambda: mem.keys.clear(), report(0xFF, 0), None),
            (lambda: uart.queue.extend(b"\x70BFID\r\n"), report(0xFF, 0), None),
            # UP held: one step at the press, then more by themselves, up to the model's signal
            (lambda: mem.keys.add((0, 2)), report(0x02, 0, START_HZ + 25_000), None),
            (None, lambda: rf.tunes[-1:] == [STATION_HZ], None),
            (lambda: mem.keys.clear(), report(0xFF, 0, STATION_HZ), "open"),
            (None, lambda: pins("B", 9)[-1:] == [1], None),
            # DOWN, off the signal: the speaker goes off
            (lambda: mem.keys.add((0, 1)), report(0x01, 0, near), None),
            (lambda: mem.keys.clear(), report(0xFF, 0, near), None),
            (None, lambda: pins("B", 9)[-1:] == [0], None),
            # MENU pressed and let go: monitor (image 10: as it is let go; held a second, the
            # launcher), the speaker on with no signal
            (lambda: mem.keys.add((0, 3)), report(0x03, 0, near, 0), None),
            (lambda: mem.keys.clear(), report(0xFF, 0, near, 1), "mon"),
            (None, lambda: pins("B", 9)[-1:] == [1], None),
            # the screen: what the panel holds must come back, pixel for pixel
            (lambda: (glass.update(mem.lcd.fb), uart.queue.extend(b"BFSG\r\n")),
             lambda: bool(grabbed) and grabbed[-1].startswith("scr e "), None),
            (lambda: uart.queue.extend(b"BFMO0\r\n"), report(0xFF, 0, near, 0), None),
            (None, lambda: pins("B", 9)[-1:] == [0], None),
            # over the cable to the other band, and the short line for measuring
            (lambda: uart.queue.extend(b"BFTU162550000\r\n"), report(0xFF, 0, 162_550_000), None),
            (lambda: uart.queue.extend(b"BFRS\r\n"),
             f"BFSY 16 rx hz=162550000 lv={LEVEL_FLOOR:03X} no=45 gl=60 sq=0 ms=*", None),
            (lambda: uart.queue.extend(b"BFTU999\r\nBFTU700000000\r\nBFID\r\n"), report(0xFF, 0, 162_550_000), None),
            (lambda: mem.keys.add((0, 0)), report(0x00, 0), None),
            (lambda: mem.keys.clear(), report(0xFF, 0), None),
            (lambda: mem.low_inputs.discard(("B", 11)), lambda: hold()[-1:] == [0], None),
            (lambda: mem.low_inputs.add(("B", 11)), lambda: hold()[-1:] == [1], None),
        ]
    if hang_test:
        # a module that never returns: the watchdog must end it (the run goes on below)
        script += load(mini_mod.sign(hang, key, 400), "BFSY 16 mod run 00000190",
                       "hang: looping with no poll; the watchdog ends this")
        script += [(None, lambda: False, None)]
    elif tx_hang:
        # the same, keyed with the amplifier on: the watchdog ends it (the run goes on below)
        script += load(mini_mod.sign(o.tx_hang.read_bytes(), key, 560), "BFSY 16 mod run 00000230",
                       "hang: keyed, looping with no poll; the watchdog ends this")
        script += [(None, lambda: False, None)]
    else:
        script += [(lambda: uart.queue.extend(b"BFUP"), "BFSY 16 restart", None)]

    wdt_ms = lambda: 1 << (mem.p33.get(0x80, 0) & 15)  # noqa: E731
    played = {"said": 0}

    def play(script, steps):
        """Run the image through `script`. Returns (how it ended, the error or None)."""
        ended, err = "limit", None
        stage, since, start = 0, cpu.steps, cpu.steps
        said = played["said"]
        try:
            while cpu.steps - start < steps:
                for _ in range(2000):
                    cpu.step()
                rf.check_time()
                if mem.p33.get(0x80, 0) & 0x10 and cpu.steps - mem.wdt_fed > wdt_ms() * TICK_HZ // 1000 * o.tick_instr:
                    raise Watchdog()
                act, want, name = script[stage] if stage < len(script) else (None, None, None)
                if want is None:
                    if cpu.steps - since > o.stall:
                        raise Fail("no reset after the restart line")
                    continue
                if callable(want):
                    done = want()
                else:
                    done = len(lines) > said
                    if done and (not want.match(lines[said]) if hasattr(want, "match") else lines[said] != want):
                        raise Fail(f"stage {stage}: the radio said {lines[said]!r}, expected "
                                   f"{getattr(want, 'pattern', want)!r}")
                    said += done
                if done:
                    if name:
                        shot(name)
                    stage += 1
                    since = cpu.steps
                    if stage < len(script) and script[stage][0]:
                        script[stage][0]()
                elif cpu.steps - since > o.stall:
                    raise Fail(f"stage {stage}: nothing for {o.stall} instructions (waiting for "
                               f"{getattr(want, 'pattern', want)!r})")
        except Reset as e:
            ended = "reset" if not e.args else "?"
        except Watchdog:
            ended = "watchdog"
            if stage != len(script) - 1:
                ended, err = "error", f"stage {stage}: the watchdog ran out ({wdt_ms()} ms without a feed)"
        except (Fail, RuntimeError) as e:
            ended, err = "error", str(e)
        played["said"] = said
        if len(lines) > said and not err:
            ended, err = "error", f"the radio said more than was expected: {lines[said:][:3]}"
        return ended, err

    def stop(err):
        print("STOP:", err)
        last = []
        for pc in cpu.trace[-400:]:
            f = ec.func_at(funcs, pc).split("+")[0]
            if not last or last[-1] != f:
                last.append(f)
        print("   last functions:", " > ".join(last[-24:]))
        bad.append(err)

    def request_record():
        left = mem.read(ec.UPDATA_PARM_AT, 80)
        want_rec = bytearray(80)
        struct.pack_into("<HH", want_rec, 4, 0x5AB1, 0x5A04)
        struct.pack_into("<H", want_rec, 0, mi.crc16(bytes(want_rec[2:])))
        print(f"   record after the reset: {left[:8].hex()}")
        if left != bytes(want_rec):
            bad.append("the request record is not as the core expects it")

    def watchdog_gaps(what, most=250_000):
        clears = [s for s, op, addr, v in mem.p33_ops if op == "or" and addr == 0x80 and v == 0x40]
        gaps = [b - a for a, b in zip(clears, clears[1:])]
        worst = max(range(len(gaps)), key=gaps.__getitem__) if gaps else None
        print(f"   watchdog: {len(clears)} clears, largest gap {max(gaps) if gaps else None} instructions"
              + (f" (from {clears[worst]})" if gaps else ""))
        # the longest stretch is one 2 KB piece of the core's checksum over the system image, about
        # 57 instructions a byte. (Up to image 2 the core took the whole image in one piece: 392,000
        # instructions for image 2, 477,000 for image 3, and growing with every image.)
        if not gaps or max(gaps) > most:
            bad.append(f"{what}: the watchdog went unfed for more than {most:,} instructions")

    ended, err = play(script, o.steps)
    print(f"system: ended by {ended} after {cpu.steps} instructions, pc {cpu.pc:#x} in {ec.func_at(funcs, cpu.pc)}")
    if err:
        stop(err)

    # ---- the system's run
    lcd = mem.lcd
    lit = [s for s, p, n, lv in mem.pin_events if (p, n, lv) == ("B", 7, 1)]
    print(f"   entry: {seen.get('entry')}, core entries {[r.hex() for r in seen.get('core', [])]}")
    # (SURF's first screen, every pixel of the glass and all its text, is one stretch between
    # two feeds: the bound there is a second by the timer, of the four its watchdog gives it)
    # the module runs whose longest stretch between two watchdog feeds may be a second (one a line)
    long_run = any((
        o.surf,
        o.stripes,
        o.scan,
        o.ble,
        o.ble_link,
        o.chat,
        o.hsenc,
    ))
    watchdog_gaps("the run", TICK_HZ * o.tick_instr if long_run
                  else 250_000)
    if o.rf != "ok":
        print("   RF frames:", [f"{a:02x}:{v:04x}" for a, v in rf.frames])
    print(f"   RF bus: {len(rf.frames)} frames; panel reads by hand: {panel.reads}, "
          f"through SPI1: {panel.spi_reads[:2]} and {max(len(panel.spi_reads) - 2, 0)} more")
    print(f"   display: {mem.spi1_bytes} bytes on SPI1, {lcd.pixels} pixels, display first on at {lcd.first_on_step}, "
          f"backlight at {lit[:1]}, problems {lcd.problems}, stray {lcd.stray}")
    print(f"   UART: {uart.sent} bytes out, {uart.received} in, BAUD writes {uart.bauds}; PB10 {hold()}")
    named = {ec.P33_CON, ec.P33_DAT, ec.SPI1_CON, ec.SPI1_BAUD, ec.SPI1_BUF, ec.PORT_FLAG}
    others = sorted(w for w in mem.reg_writes if w not in named and not ec.UT <= w < ec.UT + 0x40
                    and not any(b <= w < b + 0x40 for b in ec.PORTS))
    print("   other registers written:", " ".join(f"{w:#x}={mem.reg(w):#x}" for w in others))
    got = seen.get("entry")
    if not got:
        bad.append("the core did not start the system image")
    else:
        if got[0] != core["boot_info"] or got[4] != 2:
            bad.append(f"at the system's entry r0 is {got[0]:#x} and core_state {got[4]}, not boot_info and 2")
        if got[2] or got[3]:
            bad.append("the core used the flash before it started the system")
    if len(seen.get("core", [])) != 1 or seen["core"][0][6:8] != b"\x01\xbf":
        bad.append("the core was not entered once, with the reason 'updated' in the record")
    if ended != ("watchdog" if hang_test or tx_hang else "reset") and not err:
        bad.append(f"the run ended by {ended}, not by " + ("the watchdog in the module that hangs"
                                                           if hang_test or tx_hang else "the system's reset"))
    if chip.ops or mem.spi_use or bytes(chip.mem) != before:
        bad.append("the system touched the internal flash")
    if mem.reg(ADC_CON) != 0xFF00:
        bad.append(f"the converter's control register was left at {mem.reg(ADC_CON):#x}, not as found")
    # the settings flash: the image's reads at every start of it (the ID, the four bias tables
    # twice), the calibration module's once, and nothing else
    at_start = [(0x9F, None, 3)] + [(0x03, at, 16) for at in (0xF000, 0xF010, 0xF080, 0xF090) for _ in range(2)]
    if not (o.apps or o.settings):                     # image 14: the preferences, behind the calibration
        at_start.append((0x03, 0x101000, 6))
    module = [(0x9F, None, 3)] + [(0x03, CAL_AT, CAL_END - CAL_AT)] * 2 if o.cal else []
    # (with --apps the store's own traffic is checked by the flash model: writes only inside the
    # upper megabyte, each behind a write enable; its reads are left out here)
    reads, starts = [r for r in mem.nor.reads
                     if not ((o.apps or o.settings) and (r[0] in (0x05, 0x06, 0x20, 0x02) or (r[1] or 0) >= 0x100000))], 0
    while reads:
        if reads[:len(at_start)] == at_start:
            reads, starts = reads[len(at_start):], starts + 1
        elif module and reads[:len(module)] == module:
            reads, module = reads[len(module):], []
        else:
            break
    if mem.nor.selected:
        bad.append("the settings flash was left selected")
    # image 15: lock 15 s, the saver's image-14 minutes kept (10), PF, the saver at 20 s (2),
    # image 16: the transmit timeout at 45 s (3)
    if o.settings and bytes(mem.nor.data[0x101000:0x101006]) != bytes.fromhex("0f0a50460203"):
        bad.append(f"the preferences record reads {bytes(mem.nor.data[0x101000:0x101006]).hex()}, not 0f0a PF 02 03")
    if o.settings and mem.nor.data[0x100000:0x100004] != b"BFST":
        bad.append("the store's mark is not at 0x100000 after the preferences were stored")
    if o.apps:
        # what the store wrote: its mark, the two apps' places erased, the heads and packages
        changes = mem.nor.changes
        print(f"   settings flash: {len(changes)} erases and writes, all in {min(a for _, a, _ in changes or [(0, 0, 0)]):#x}"
              f"..{max(a + n for _, a, n in changes or [(0, 0, 0)]):#x}")
        if o.nor_dirty and changes:
            bad.append("the store wrote to a settings flash whose upper megabyte was not blank")
        if not o.nor_dirty:
            d = mem.nor.data
            if d[0x100000:0x100004] != b"BFST":
                bad.append("the store's mark is not at 0x100000")
            app2 = 0x100000 + 2 * 0x20000
            at = app2 + 0x100 + len(mini_mod.sign(o.apps.read_bytes(), key, 701))
            if bytes(d[at + 16:at + 16 + 3000]) != apps_said.get("data"):
                bad.append("the data is not behind app 2's module in the settings flash")
    if reads or module or not starts:
        bad.append(f"the settings flash's reads are not the image's at each start{' and the module once' if o.cal else ''}: "
                   f"{mem.nor.reads}")
    if (o.ble or o.ble_link) and getattr(cpu, "icfg", 0) & 0x300:
        bad.append(f"after the Bluetooth module icfg is {cpu.icfg:#x}: an interrupt gate was left open")
    table = start_table()
    if len(table) != 34:
        bad.append(f"the public firmware's start table was read as {len(table)} values, not 34")
    ran = bool(hello and key and not o.short)          # hello ran: it tunes away, the image tunes back
    if o.rf != "ok":
        if rf.writes or any(not a & 0x80 for a, _ in rf.frames):
            bad.append("the image wrote to an RF chip that did not give a BK4829's ID")
        want_tunes, want_band, want_audio = [], [], [0]
    else:
        if rf.writes[:2 + len(table)] != [(0x00, 0x8000), (0x00, 0x0000)] + table:
            bad.append("the RF chip was not reset and given the stock start table, value for value, in order")
        ups = [START_HZ + 25_000 * k for k in range(1, 7)]
        # hello arms the receiver again where it is (register 0x30's two receive values, a module's
        # from image 5 on), tunes away and the image tunes back; after the level module the image
        # tunes again
        away = [START_HZ, 162_550_000, START_HZ, START_HZ] if ran else []
        want_tunes = [START_HZ] if o.short else [START_HZ] + away + ups + [STATION_HZ - 25_000, 162_550_000, START_HZ]
        if o.stripes:
            want_tunes = want_tunes + [START_HZ] * 2   # the image tunes back after each of the two modules
        if o.ble:
            want_tunes = want_tunes + [START_HZ]       # and after the Bluetooth module
        if o.tx:
            # the gate test's own moves: three tunes outside the band and back; the receiver armed
            # again after each of its six overs, with the hop behind the third and a tune behind
            # the fourth; and the image's tune behind the module
            # (two fewer with a low battery: the two overs it refuses never leave receive)
            want_tunes = want_tunes + [146_520_000, 429_987_500, 450_012_500] + [START_HZ] * (8 if batt_low else 11)
        if o.link:
            # the link: its own tune, the receiver armed again after its over and tuned by the
            # link to listen, and the image's tune behind the module
            want_tunes = want_tunes + [START_HZ] * 4
        if o.sweep:
            # the sweep the same, with two for every over
            want_tunes = want_tunes + [START_HZ] * (2 + 2 * len(sweep))
        if o.batt:
            want_tunes = want_tunes + [START_HZ]       # the image's tune behind the battery module
        if o.arm:
            want_tunes = want_tunes + [START_HZ] * 2   # the helper's tune to the bench channel, the image's behind it
        if o.settings:
            want_tunes = want_tunes + [START_HZ]       # the image's tune behind the SETTINGS app
        if o.busprobe:
            want_tunes = want_tunes + [START_HZ]       # and behind the bus probe
        if o.ssb_fast or o.ssb_live:
            want_tunes = want_tunes + [START_HZ] * 5   # its two tunes, the receiver after each over, the image's
        if o.btsym:
            want_tunes = want_tunes + [START_HZ]       # and behind the call table's module
        if o.cal:
            want_tunes = want_tunes + [START_HZ]       # and behind the calibration module
        if o.hsenc:
            want_tunes = want_tunes + [START_HZ]       # and behind the headset chain
        if o.saver:
            want_tunes = want_tunes + [START_HZ] * 2   # and behind each of the screensaver's two runs
        if o.ble_link:
            # the Bluetooth link the same: the link armed when the module is up, again after its
            # over and when the link is put away, and the image's tune behind the module
            want_tunes = want_tunes + [START_HZ] * (2 + 2 * len(ble_overs))
        if o.chat:
            want_tunes = want_tunes + [START_HZ] * 5    # the chat module's one over, the same way, and its gear put in
        if o.scan and not err:
            # the sweep's moves: the sixteen bins, the floors' reads up to ten steps past them
            # and the refine's narrow steps round a signal; the image's tune back the last
            k = len(want_tunes)
            mine = rf.tunes[k - 1:-1] if not (o.surf or o.stripes) else [t for t in rf.tunes if t != START_HZ]
            print(f"   scan: {len(mine)} moves, {min(mine, default=0)} to {max(mine, default=0)} Hz, "
                  f"{len(set(mine))} frequencies")
            if (len(mine) < 40 or rf.tunes[-1] != START_HZ or min(mine) < SCAN_LO - 50_000
                    or max(mine) > SCAN_LO + 26 * 25_000 or len(set(mine)) < 16):
                bad.append("the scan did not sweep its segment and leave the image to tune back")
            want_tunes = rf.tunes
        if o.surf and not err:
            # SURF's own tunes: all inside its window round the start (+-1 MHz and half an outer bin; a CW wake look is
            # on the start itself), the image's tune back after it the last. Few of them: this
            # clock counts instructions, and the first screen's pixels take most of the three
            # seconds here (the radio's processor is many times quicker than 1.5 million a second)
            mine = rf.tunes[1:-1]
            print(f"   SURF: {len(mine)} tunes, {min(mine, default=0)} to {max(mine, default=0)} Hz, "
                  f"{len(set(mine))} frequencies")
            if (len(mine) < 5 or rf.tunes[0] != START_HZ or rf.tunes[-1] != START_HZ
                    or min(mine) < START_HZ - 1_100_000 or max(mine) > START_HZ + 1_100_000 or len(set(mine)) < 5):
                bad.append("SURF did not sweep inside its window and leave the image to tune back")
            want_tunes = rf.tunes
            # built for image 5 (level 2 in its head) SURF hops: the chip's state goes to idle only
            # in the image's own tunes, one at the start (and one in the chip's setup before it)
            # and one after each module
            idle = sum(1 for r, v in rf.writes if (r, v) == (0x30, 0))
            mods = 1 + bool(o.surf_stay) + 2 * bool(o.stripes)
            print(f"   SURF: level {o.surf.read_bytes()[12]}, the chip's state written idle {idle} times, {mods} modules")
            if o.surf.read_bytes()[12] >= 2 and idle != 2 + mods:
                bad.append("SURF built for image 5 did not hop: the chip's state went to idle inside its run")
        want_band = [1, 0] if o.short else [1, 0] + ([1, 0] if ran else []) + [1, 0]
        if o.tx or o.link or o.sweep or o.ble_link or o.chat or tx_hang or o.ssb_fast or o.ssb_live:
            # (keyed, the band pin is high as the stock firmware has it, and low again to
            # receive on 70 cm: the chip model checks it at every key-up and every receive)
            want_band = pins("C", 7)
        want_audio = [0] if o.short else [0, 1, 0, 1, 0]
        if o.apps:
            # the apps' run alone: hello twice from the store (away to the weather channel and back,
            # the band pin with it), the image's tune behind each run of appdata, and the monitor
            # once on and off
            runs = 0 if o.nor_dirty else 1
            want_tunes = [START_HZ] + [START_HZ, 162_550_000, START_HZ] * 2 * runs + [START_HZ] * 2 * runs
            want_band = [1, 0] + [1, 0] * 2 * runs
            want_audio = [0, 1, 0] if runs else [0]
        if rf.regs.get(0x47) != 0x6042:
            bad.append("the chip's receive audio was left on at the end")
    if rf.tunes != want_tunes:
        bad.append(f"the receiver was tuned to {rf.tunes}, not {want_tunes}")
    if pins("C", 7) != want_band:
        bad.append(f"PC7 (the band switch, high for VHF) went {pins('C', 7)}, not {want_band}")
    for pin, what in ((8, "audio power"), (9, "speaker amplifier")):
        if pins("B", pin) != want_audio:
            bad.append(f"PB{pin} ({what}) went {pins('B', pin)}, not {want_audio}")
    if (mem.rtc[ec.R3_PR_OUT] & 1 or mem.rtc[ec.R3_PR_DIR] & 1) and not tx_hang:
        bad.append("PR0 (high while the stock firmware transmits) is not an output driven low")
    if any(op != "and" and a == ec.R3_PR_DIR and v & 1 for _, op, a, v in mem.p33_ops):
        bad.append("PR0 was made an input at some point")
    # PR0 goes high only inside the gate, between the amplifier's register going on and off
    pr0_up = [st for st, op, a, v in mem.p33_ops if op != "and" and a == ec.R3_PR_OUT and v & 1]
    if any(not any(a <= st and (b is None or st <= b) for a, b in rf.pa_steps) for st in pr0_up):
        bad.append("PR0 was driven high outside a keyed stretch with the amplifier on")
    if len(pr0_up) != len(rf.pa_steps):
        bad.append(f"PR0 went high {len(pr0_up)} times for {len(rf.pa_steps)} stretches with the amplifier on")
    if o.ssb_fast:
        # what the chip got of the clip: REG_70 (0x80 | gain) and, every FS_ENV_DIV-th write,
        # REG_36 (bias << 8 | gains), in the header's order with nothing between
        head = o.ssb_seq.read_text()

        def nums(name):
            return [int(v) for v in re.findall(r"\d+", head[head.index("{", head.index(name)):].split("}")[0])]

        div = int(re.search(r"FS_ENV_DIV (\d+)", head).group(1))
        env, clip = nums("FS_ENV["), nums("FS_SEQ[")
        want = [(0x36, env[i // div]) if i % div == 0 else (0x70, 0x80 | g) for i, g in enumerate(clip)]
    if o.ssb_live:
        want = [(0x36, v) if i % 8 == 0 else (0x70, 0x80 | v) for i, v in enumerate(o.ssb_writes.read_bytes())]
        bad += fft.bad
        print(f"   ssb: {fft.runs} runs of the FFT block")
    if o.ssb_fast or o.ssb_live:
        got = [(a, v & 0xFF) for a, v in rf.writes]
        k = len(want) // 2                     # built with -D FS_SPLIT= half the clip
        for part in (want[:k], want[k:]):
            if not any(got[i:i + len(part)] == part for i in range(len(got) - len(part) + 1)):
                bad.append(f"the SSB clip's {len(part)} writes did not reach the chip in their order")
        print(f"   ssb: {len(want)} writes of the clip, {len(rf.overs)} overs, "
              + ", ".join(f"pa {x['pa']} {x['ms']} ms" for x in rf.overs))
    if rf.overs and not (o.tx or o.link or o.sweep or o.ble_link or o.chat or tx_hang or o.ssb_fast or o.ssb_live):
        bad.append(f"the chip was keyed {len(rf.overs)} times in a run with no transmit test")
    if mem.reg(T2_CON) != 0xC9 or mem.reg(T2_PRD) != 0xFFFF:
        bad.append(f"timer 2 is not counting the crystal over 512 through all 16 bits (CON {mem.reg(T2_CON):#x})")
    # the image's own tune takes the chip's state through idle (once more in the chip's setup)
    # and waits 30 ms; a module's hop (image 5 on) does neither
    # (an over takes it through idle twice more, at key-up and at key-down; once when the
    # watchdog came instead of the key-down)
    full = (sum(1 for r, v in rf.writes if (r, v) == (0x30, 0)) - (1 if rf.present else 0)
            - sum(2 if k["ms"] is not None else 1 for k in rf.overs))
    if clock.waits.count(30000) != full:
        bad.append(f"not one 30 ms wait for every tune ({full}): waits {sorted(set(clock.waits))}")
    print(f"   RF chip: {len(rf.writes)} writes, tuned {rf.tunes}; the image's clock against the timer's: "
          f"{min(late, default=None)} to {max(late, default=None)} ms late over {len(late)} lines")
    # (this clock counts instructions at 1.5 million a second: the radio's processor is many
    # times quicker, and there the same read is a quarter of a millisecond)
    print(f"   bus: a register read took {sorted(set(bus_ops))} us by the image's own timing on this clock")
    if o.rf == "ok" and (not bus_ops or max(bus_ops) > 3000 or min(bus_ops) < 20):
        bad.append(f"the image's quick bus: a register read timed at {sorted(set(bus_ops))} us")
    # a report's "ms" is read a little before its line is out: some ms late, never a turn of the
    # timer (1398 ms) or more, which would be a turn the image's polling missed
    if not late or min(late) < 0 or max(late) > 400:
        bad.append("the image's clock does not follow the timer")
    if hang_test and (len(t_levels) != 2 or not 2000 <= t_levels[1] - t_levels[0] <= 3000):
        bad.append(f"the level module's two seconds took {t_levels[1:] and t_levels[1] - t_levels[0]} ms by the timer")
    wd_reads = [a for _, a in mem.p33_reads]
    runs = sum(1 for x in lines if " mod run " in x)
    if set(wd_reads) - {0x80} or len(wd_reads) != sum(1 for x in lines if " wd=" in x) + 1:
        bad.append(f"P33 was read {len(wd_reads)} times: not the watchdog's register once a report and "
                   f"once at the start")
    # (image 13) the watchdog set to 4 s once at the start, only its supervisor feeding it from
    # there (docs/watchdog.md), and put back as found before the update core
    wd_set = [(op, v) for _, op, a, v in mem.p33_ops if a == 0x80 and (op, v) != ("or", 0x40)]
    ends = sum(1 for x in lines if " mod end " in x)
    if runs != ends + (1 if hang_test or tx_hang else 0) or wd_set != WD_4S + ([] if hang_test or tx_hang else wd_back):
        bad.append(f"the watchdog was not set to 4 s once at the start and put back as found before the "
                   f"update core: {wd_set[:10]}")
    if mem.p33.get(0x80, 0) & 0x3F != (0x1C if hang_test or tx_hang else o.wdt_con):
        bad.append(f"the watchdog's register was left at {mem.p33.get(0x80, 0):#04x}")
    spi_want = [[0x04, 4, "one line"]]
    grab_run = not o.short or bool(o.stripes)                            # (the stripe test's run grabs its screen)
    rows_read = [[0x2E, 386, "one line"]] * 128 if grab_run else []      # the screen grab: a read a row
    if panel.reads or panel.spi_reads != spi_want + rows_read:
        bad.append(f"the panel was not read through SPI1 as planned (its ID, then the grab's rows): "
                   f"{panel.reads} {panel.spi_reads[:4]} ({len(panel.spi_reads)} reads)")
    if grab_run and not err:
        try:
            w, h, fmt, px = screen_grab.grab("\n".join(grabbed))
            size = sum(len(x) + 2 for x in grabbed)
            print(f"   screen grab: {len(grabbed)} lines, {size} characters on the cable, {w} x {h}, format {fmt}")
            want_px = {y: [glass.get((32 + x, y)) for x in range(128)] for y in range(128)}
            if (w, h, fmt) != (128, 128, 1):
                bad.append(f"the screen grab says {w} x {h}, format {fmt}")
            elif o.panel == "none":
                pass                            # nothing answers: whatever it read, it said it whole
            elif px != want_px:
                rows = [y for y in range(128) if px[y] != want_px[y]]
                bad.append(f"the screen grab differs from the panel in rows {rows[:8]}")
            elif len({v for r in px.values() for v in r}) != 2 and not o.stripes:
                bad.append("the grabbed screen is not text in two colours")
        except screen_grab.Bad as e:
            bad.append(f"the screen grab: {e}")
    if ran and not err:
        # what hello drew: the image's text, a red bar over the top, a strip of 32 colours
        fb = module_glass[0] if module_glass else {}
        strip = [(i << 11) | (31 - i) for i in range(32)]
        if (any(fb.get((32 + x, y)) != 0xF800 for x in range(128) for y in range(8))
                or any(fb.get((32 + 48 + i, 118 + r)) != strip[i] for i in range(32) for r in range(4))
                or fb.get((32 + 47, 118)) != 0 or fb.get((32 + 80, 121)) != 0
                or 0xFFFF not in {fb.get((32 + x, 20)) for x in range(128)}):
            bad.append("the module's drawing is not on the panel as it drew it")
        if len(module_glass) != 1:
            bad.append("the module's last line was not seen once")
    if lcd.problems or lcd.stray:
        bad.append(f"display: {lcd.problems or 'bytes with the panel unselected'}")
    if o.arm:
        f = (o.screens_out or o.screens) / "mod-armgo.txt"
        if o.screens_out and "screen" in arm_seen:
            o.screens_out.mkdir(parents=True, exist_ok=True)
            f.write_text(arm_seen["screen"])
        elif not f.exists() or f.read_text() != arm_seen.get("screen"):
            bad.append("the armed screen is not screens/mod-armgo.txt")
        if arm_seen.get("flips", 0) < 2 or pins("B", 7)[-1:] != [1]:
            bad.append(f"the backlight did not flash while armed ({arm_seen.get('flips')} changes in 1.5 s) "
                       f"or was not put back lit ({pins('B', 7)[-1:]})")
    if o.saver and (not saver_seen or not all(ok for _, ok in saver_seen) or lcd.sleeps != 2):
        bad.append(f"screensaver: dark/lit as seen {saver_seen}, the panel put to sleep {lcd.sleeps} times (2 wanted)")
    if not lit or lcd.first_on_step is None or lit[0] < lcd.first_on_step:
        bad.append("the backlight came on before the display did")
    if hold() != ([1] if o.short else [1, 0, 1]):
        bad.append(f"PB10 went {hold()}: not held, and let go only while the knob was off")
    if len(uart.bauds) != 1:
        bad.append("the cable's baud rate was set more than once")
    if not hang_test and not tx_hang:
        request_record()

    def morse_of(tone):
        """the tone's keying as text: elements of one unit and three, gaps of three between letters"""
        if not tone or any(b is None for _, b, _ in tone):
            return None
        unit = min(b - a for a, b, _ in tone)
        text, sym = "", ""
        for i, (a, b, _) in enumerate(tone):
            sym += "-" if b - a > 2 * unit else "."
            if i + 1 == len(tone) or tone[i + 1][0] - b > 2 * unit:
                text += MORSE.get(sym, "?")
                sym = ""
        return text

    if o.tx and not err:
        # the gate test's overs as the chip saw them: seven, all on 440.850; the first down at the
        # 300 ms it asked, the second with the amplifier at the image's most, the fifth there too
        # (image 11: its bias stepped down and back, an envelope), the sixth at the transmit timeout
        # the module set (15 s: PREF_TOT),
        # the last ended by the image behind the module. With a low battery the three that ask
        # the amplifier (the second, third and fifth) never key: four, all with it off
        want = [0, 0, 0, 0] if batt_low else [0, pa_most(START_HZ), 1, 0, pa_most(START_HZ), 0, 0]
        tx = rf.overs[:len(want)]
        print("   gate test: overs " + ", ".join(f"{k['ms']} ms pa {k['pa']:#x}" for k in tx)
              + (f" (the battery {batt_mv(BATT_RAW)} mV, under {TX_BATT_MIN_MV}: none with the amplifier)" if batt_low else ""))
        if (len(tx) != len(want) or any(k["hz"] != START_HZ for k in tx) or [k["pa"] for k in tx] != want
                or not 290 <= tx[0]["ms"] <= 330 or not 14_980 <= tx[-2]["ms"] <= 15_030
                or tx[-1]["ms"] is None or tx[-1]["ms"] > 500 or (batt_low and rf.pa_steps)):
            bad.append("the gate test's overs are not as planned: " + ("four" if batt_low else "seven") + " on 440.850, "
                       "300 ms, " + ("none with the amplifier on" if batt_low else "the amplifier's most") + ", 15 s, and "
                       "the last ended by the image")

    # (an over's packets: their numbers and data)
    links = (([("the link", [(1, b"MINI PING 01")], 0)] if o.link else [])
             + ([(f"the sweep's step {pa:#04x}", [(q, b"MINI PA   %02x" % pa)], pa) for q, pa in sweep] if o.sweep else [])
             + ([(f"the Bluetooth link's over {i + 1}", [(q, b"PING %02d" % q) for q in range(last - n + 1, last + 1)], 0)
                 for i, (last, n) in enumerate(ble_overs)] if o.ble_link else [])
             + ([("the chat line's over", None, 0)] if o.chat else []))
    if links and not err:
        # a link's over: on 440.850 with the amplifier off, the link's packet twice (plain FSK
        # at 2400 baud behind a long preamble, a data packet with the call in it), then AG7EW in
        # Morse on an 800 Hz tone, and down inside the 8 s it asked (the Bluetooth link's over of
        # several packets: each twice, one behind the other, inside the 9.9 s it asks for those)
        mine = rf.overs[(4 if batt_low else 7) if o.tx else 0:][:-1 if tx_hang else None]
        if len(mine) != len(links):
            bad.append(f"the links keyed {len(mine)} over(s), not one each ({len(links)})")
        for (what, pkts, pa), k in zip(links, mine):
            # (on the air: 64 bytes of 0x55, 44 of them from the FIFO, the sync, the packet)
            got = [link_parse(air[48:]) if len(air) == 112 and air[:48] == b"\x55" * 44 + bytes([0x07, 0x6B, 0x3E, 0x36])
                   else None for _, air, _ in k["pkts"]]
            sets = [r for _, _, r in k["pkts"]]
            ident = morse_of(k["tone"])
            print(f"   {what}: {k['ms']} ms, pa {k['pa']}, packets {got}, modem {sets[:1]}, "
                  f"Morse {ident!r} on tone word {sorted({w for _, _, w in k['tone']})}")
            most = 9900 if o.ble_link or o.chat else 8000
            if k["hz"] != START_HZ or k["pa"] != pa or not k["ms"] or k["ms"] > most:
                bad.append(f"{what}'s over is not on 440.850 with the amplifier at {pa:#04x}, inside {most} ms")
            if pkts is None:
                # the chat line: link packets 0 and 1 twice each, carrying the frame's two
                # plain-KISS pieces (frame number 0; index << 4 | 2); put back together they
                # are a Ragtime frame of a Hello and a table-0 Text from AG7EW-5 with the line
                ok = len(got) == 4 and None not in got and [(t, q) for t, q, _ in got] == [(1, 0), (1, 0), (1, 1), (1, 1)]
                ok = ok and got[0] == got[1] and got[2] == got[3]
                frame = got[0][2][2:] + got[2][2][2:] if ok else b""
                ok = ok and got[0][2][:2] == b"\x00\x02" and got[2][2][:2] == b"\x00\x12"
                recs = rt_records(frame) if ok else None
                print(f"   chat frame: {len(frame)} bytes, records {recs}")
                ok = (bool(recs) and len(recs) == 2 and recs[0][:2] == (0x01, "AG7EW-5") and recs[0][4] == b"\x00\x00\x01"
                      and recs[1][:2] == (0x10, "AG7EW-5") and recs[1][4][:1] == b"\x00"
                      and ht_decode(recs[1][4][1:]) == CHAT_LINE
                      and recs[0][2] == recs[1][2] and CHAT_TIME0 <= recs[1][3] <= CHAT_TIME0 + 10)
                if not ok:
                    bad.append(f"{what} did not carry the line as a Ragtime Hello + table-0 Text in two pieces: {got}")
            elif got != [(1, seq, data) for seq, data in pkts for _ in range(2)]:
                bad.append(f"{what}'s over did not carry its data packet(s) twice each: {got}")
            # the K6's modem settings; the chat module's 2400 gear sends its data at gain 0x40
            # (3 kHz) where the link's own is 0x60 (link.h LINK_GEAR)
            gain = 0x00C0 if pkts is None else 0x00E0
            rate = 0xC195 if pkts is None and o.chat_gear else 0x60CB      # (--chat-gear: 4800 baud)
            if any(r != {0x58: 0x00E9, 0x72: rate, 0x5A: 0x5555, 0x5B: 0x5555, 0x5C: 0x5625, 0x5D: 0x6F00, 0x70: gain}
                   for r in sets):
                bad.append(f"{what}'s modem settings are not the K6's: {sets[:1]}")
            if ident != "AG7EW" or {w for _, _, w in k["tone"]} != {8260}:
                bad.append(f"{what}'s over did not end with AG7EW in Morse at 800 Hz: {ident!r}")

    if o.surf and not err:
        # SURF's last screen, still on the glass when the image said the module's end: the whole
        # glass written, the title bar's blue across the top row, the frequency's tall white
        # digits, the yellow pointer at the middle bin (mod/surf.c's layout)
        art = surf_glass[0] if surf_glass else []
        flat = [c for row in art for c in row]
        tall = sum(1 for row in art[9:29] for c in row[:92] if c == 0xFFFF)
        print(f"   SURF's screen: {len(flat)} pixels, {flat.count(None)} never written, {len(set(flat))} colours, "
              f"{tall} white in the frequency's rows")
        if o.screens_out and len(flat) == 128 * 128 and None not in flat:
            o.screens_out.mkdir(parents=True, exist_ok=True)
            screen_grab.png(o.screens_out / "sys5-surf.png", dict(enumerate(art)), 3, 128, 128)
        if (len(flat) != 128 * 128 or None in flat or set(art[0]) != {0x118C} or not 300 <= tall <= 900
                or art[75][20] != 0xFE40):
            bad.append("SURF's screen is not its layout: the title bar, the frequency's digits, the middle's pointer")

    if o.scan and not err:
        # what the sweep said: the floors, sweeps, the model's signal found on its frequency at
        # its level (-60 dBm) and kept as an over until the end, the summary with bins a
        # second, and every move a quick one (register 0x30's two receive values, hop)
        said_scan = "\n".join(scan_lines)
        new = re.findall(r"^N (\d+\.\d+) (-?\d+) ", said_scan, re.M)
        z = re.search(r"^Z sw=(\d+) bins=(\d+) ms=(\d+) bps=(\d+) hot=(\d+)$", said_scan, re.M)
        mv = re.search(r"^uscan fast=(\d+) slow=(\d+) level=%d$" % IMAGE_LEVEL, said_scan, re.M)
        print(f"   scan: {len(scan_lines)} lines, new {new}, {z.group(0) if z else None}, {mv.group(0) if mv else None}")
        if not re.search(r"^F0 -1[12]\d q-1[12]\d:( -?\d+){8}$", said_scan, re.M):
            bad.append("the scan did not say its floors")
        if new != [("%.3f" % (STATION_HZ / 1e6), "-60")] and new != [("%.3f" % (STATION_HZ / 1e6), "-61")]:
            bad.append(f"the scan did not find the model's one signal on its frequency: {new}")
        if not z or int(z.group(1)) < 3 or int(z.group(2)) != 16 * int(z.group(1)) or z.group(5) != "1":
            bad.append("the scan's summary is not sweeps of sixteen bins with one signal")
        if not mv or int(mv.group(1)) < 40 or mv.group(2) != "0":
            bad.append("the scan did not move the quick way every time")
        if not re.search(rf"^T {STATION_HZ / 1e6:.3f} n\d+ t\d+ -6[01] d\d+$", said_scan, re.M):
            bad.append("the scan's list does not end with the signal")
        # its screen when it ended: the first line is the bins a second of the last sweep, which
        # this clock makes its own (something must be written there); the three under it are the
        # signal, its level and what ends the run, kept in sys5-scan.txt with the first left blank
        g = (scan_glass[0] if scan_glass else "").splitlines()
        kept = ["." * 64] * 15 + g[15:]
        f = (o.screens_out or o.screens) / "sys5-scan.txt"
        if o.screens_out and len(g) == 64:
            o.screens_out.mkdir(parents=True, exist_ok=True)
            f.write_text("\n".join(kept) + "\n")
        elif len(g) != 64 or not f.exists() or f.read_text().splitlines() != kept:
            bad.append("the scan's screen under its first line is not sys5-scan.txt")
        if not any("#" in row for row in g[:15]):
            bad.append("the scan's screen has no first line")

    if o.stripes and not err:
        # the stripe test's screen as it waited: all of the glass written, the blue title band,
        # the four yellow numbers down the left edge, and text in each sample's rows
        art = stripes_glass[0] if stripes_glass else []
        flat = [c for row in art for c in row]
        numbers = [sum(1 for row in art[31 + 25 * b:45 + 25 * b] for c in row[1:11] if c == 0xFFE0) for b in range(4)]
        text = [sum(1 for row in art[30 + 25 * b:50 + 25 * b] for c in row[14:] if c) for b in range(4)]
        print(f"   the stripe test's screen: {len(flat)} pixels, {flat.count(None)} never written, the numbers' "
              f"yellow {numbers}, lit pixels in the samples {text}")
        if o.screens_out and len(flat) == 128 * 128 and None not in flat:
            o.screens_out.mkdir(parents=True, exist_ok=True)
            screen_grab.png(o.screens_out / "sys5-stripes.png", dict(enumerate(art)), 3, 128, 128)
        if (len(flat) != 128 * 128 or None in flat or set(art[0]) != {0x118C} or min(numbers) < 15
                or min(text) < 400 or text[0] != text[1] or text[2] != text[3]):
            bad.append("the stripe test's screen is not its layout: the title band, four numbers, four samples")

    names = {"boot": "sys5-boot", "key": "sys5-key", "ptt": "sys5-ptt", "many": "sys5-many", "open": "sys5-open",
             "mon": "sys5-mon", "levels": "sys5-levels", "launcher": "sys10-launcher", "launcher2": "sys10-launcher",
             "home": "sys10-home"}
    if o.panel == "radio" and o.rf == "ok":
        for k, text in shots.items():
            f = (o.screens_out or o.screens) / (names[k] + ".txt")
            if o.screens_out:
                o.screens_out.mkdir(parents=True, exist_ok=True)
                f.write_text(text)
            elif not f.exists() or f.read_text() != text:
                bad.append(f"the screen at '{k}' is not {f.name}")
        launcher = {"launcher", "launcher2", "home"}      # the apps' run's own (--apps)
        if not o.short and set(shots) != set(names) - launcher and not err:
            bad.append("not every screen was seen")
        if o.apps and not o.nor_dirty and not launcher <= set(shots) and not err:
            bad.append("the launcher's screens were not seen")

    # ---- the module that hangs: the watchdog restarted the chip, RAM stays. The record the
    # image left must bring it back up, once; it says which module was ended, takes another
    # module, and goes to the update core when asked.
    if hang_test and not bad:
        left = mem.read(ec.UPDATA_PARM_AT, 80)
        want_rec = bytearray(80)
        struct.pack_into("<HH", want_rec, 4, 0x5AB2, 0x5A04)
        struct.pack_into("<IH", want_rec, 40, 400, 0xA500)
        struct.pack_into("<H", want_rec, 0, mi.crc16(bytes(want_rec[2:])))
        print(f"watchdog: the record in RAM {left[:8].hex()}, serial {struct.unpack_from('<I', left, 40)[0]}")
        if left != bytes(want_rec):
            bad.append("the 'again' record of the module that hangs is not as the core expects it")
        mem.power_on()
        mem.p33[0x80] = 0x1C                      # the worst case: the reset leaves the register as it was
        clock.restart()
        uart = ec.Uart(mem, on_tx, o.echo)
        mem.uart = uart
        seen.clear()
        del lines[:], late[:], module_glass[:]
        played["said"] = 0
        tunes_before, writes_before = len(rf.tunes), len(rf.writes)
        boot(0x5AB2)
        start = cpu.steps
        now["mod"] = 4
        again = [(None, report(0xFF, 0), None), (None, "BFSY 16 mod hung 00000190", None),
                 (send("BFID"), report(0xFF, 0), None)]
        again += run_hello(7, key)                 # a lower serial than before: the count starts anew
        again += [(lambda: uart.queue.extend(b"BFUP"), "BFSY 16 restart", None)]
        ended, err = play(again, 30_000_000)
        print(f"again: ended by {ended} after {cpu.steps - start} instructions; core entries "
              f"{[r.hex() for r in seen.get('core', [])]}, system entered: {'entry' in seen}, tuned "
              f"{rf.tunes[tunes_before:]}")
        if err:
            stop(err)
        watchdog_gaps("after the watchdog")
        if ended != "reset" and not err:
            bad.append(f"after the watchdog the run ended by {ended}, not by the system's reset")
        if len(seen.get("core", [])) != 1 or seen["core"][0][6:8] != b"\x03\xbf":
            bad.append("after the watchdog the core was not entered once, with the reason 'again' in the record")
        if "entry" not in seen or seen["entry"][4] != 2:
            bad.append("after the watchdog the core did not start the system image again")
        if rf.tunes[tunes_before:] != [START_HZ, START_HZ, 162_550_000, START_HZ]:
            bad.append(f"after the watchdog the receiver was tuned to {rf.tunes[tunes_before:]}")
        wd_set = [(op, v) for _, op, a, v in mem.p33_ops if a == 0x80 and (op, v) != ("or", 0x40)]
        if wd_set != WD_4S + WD_4S or mem.p33.get(0x80, 0) & 0x3F != 0x1C:
            bad.append(f"after the watchdog its register was not set to 4 s at the start and put back as found "
                       f"(4 s) before the update core: {wd_set[:12]}, left at {mem.p33.get(0x80, 0):#04x}")
        if rf.writes[writes_before:writes_before + 2] != [(0x00, 0x8000), (0x00, 0x0000)]:
            bad.append("after the watchdog the RF chip was not reset first")
        if mem.lcd.problems or mem.lcd.stray or hold() != [1] or pins("B", 9) != [0]:
            bad.append("after the watchdog: the display, the power hold or the speaker pin is not as at a start")
        if chip.ops or mem.spi_use or bytes(chip.mem) != before:
            bad.append("the system touched the internal flash")
        request_record()

    # ---- the module that hangs keyed: the watchdog restarted the chip; the RF chip and PR0 were
    # not restarted with it (the worst case: both as the module left them), so the chip is
    # still on the air until the image is back, and the first things it does there are PR0 low
    # and the chip's reset
    if tx_hang and not bad:
        k = rf.keyed
        pr_out, pr_dir = mem.rtc[ec.R3_PR_OUT], mem.rtc[ec.R3_PR_DIR]
        before_ms = clock.ms() - k["t"] if k else None
        print(f"watchdog: keyed for {before_ms} ms with pa {k and k['pa']:#x}, PR0 {pr_out & 1}")
        if not k or k["pa"] != TX_PA_MAX or not pr_out & 1:
            bad.append("the module that hangs keyed was not keyed with the amplifier on when the watchdog came")
        mem.power_on()
        mem.rtc[ec.R3_PR_OUT] |= pr_out & 1         # PR0 alone: still an output, still high
        mem.rtc[ec.R3_PR_DIR] &= 0xFE | (pr_dir & 1)
        mem.p33[0x80] = 0x1C
        clock.restart()
        rf.clock = None                            # (the timer is off: the model's times stop here)
        panel.spi_at = None                        # (a new panel model's count of commands: its next read is a new one)
        uart = ec.Uart(mem, on_tx, o.echo)
        mem.uart = uart
        seen.clear()
        del lines[:], late[:]
        played["said"] = 0
        tunes_before, writes_before = len(rf.tunes), len(rf.writes)
        boot(0x5AB2)
        start = cpu.steps
        now["mod"] = 4
        again = [(None, report(0xFF, 0), None), (None, "BFSY 16 mod hung 00000230", None),
                 (lambda: uart.queue.extend(b"BFUP"), "BFSY 16 restart", None)]
        ended, err = play(again, 30_000_000)
        resets = [st for st, op, a, v in mem.p33_ops if op == "and" and a == ec.R3_PR_OUT and not v & 1]
        back = (rf.pa_steps[-1][1] or 0) - start
        print(f"again: ended by {ended} after {cpu.steps - start} instructions; PR0 low at {resets[:1]}, the chip "
              f"reset {back} instructions ({back * 1000 // (TICK_HZ * o.tick_instr)} ms) after the restart")
        if err:
            stop(err)
        if ended != "reset" and not err:
            bad.append(f"after the watchdog the run ended by {ended}, not by the system's reset")
        if rf.writes[writes_before:writes_before + 2] != [(0x00, 0x8000), (0x00, 0x0000)] or rf.keyed:
            bad.append("after the watchdog the RF chip was not reset first")
        if not resets or mem.rtc[ec.R3_PR_OUT] & 1 or rf.pa_steps[-1][1] is None or resets[0] > rf.pa_steps[-1][1]:
            bad.append("after the watchdog PR0 was not driven low before the chip's reset")
        # keyed 4 s at most before the watchdog, and the way back: under two seconds more, plus
        # the core's checksum of the system image before it starts it (core/core_main.c: about
        # 57 instructions a byte; image 8's 118 KB are 6.7 million, some 0.3 s at the radio's
        # ~24 MIPS). PR0 (checked above) is low before any of it.
        crc_instr = CORE_CRC_INSTR_PER_BYTE * sum(
            sec["size"] for sec in sys_exe["sections"] if sec["flags"] & 2 and sec["addr"] >= 0x01E00000)
        if before_ms is None or before_ms > 4200 or not 0 < back < 2 * TICK_HZ * o.tick_instr + crc_instr:
            bad.append(f"the keyed hang lasted {before_ms} ms and {back} instructions after the restart")
        if rf.tunes[tunes_before:] != [START_HZ]:
            bad.append(f"after the watchdog the receiver was tuned to {rf.tunes[tunes_before:]}")
        request_record()

    # ---- after the reset: the same RAM, every register fresh
    if not bad:
        mem.power_on()
        mem.on_pin = None
        fl = ec.load_flasher()
        host = None
        uart = ec.Uart(mem, lambda data: host.rx(data), False)
        mem.uart = uart
        host = ec.Host(fl, b"", uart)
        seen.clear()
        boot(0x5AB1)
        start, quiet, ended = cpu.steps, 0, "limit"
        try:
            while cpu.steps - start < 6_000_000:
                for _ in range(2000):
                    cpu.step()
                if uart.on and uart.r.get(ec.Uart.RXCNT) and not uart.queue:
                    if host.pong and host.s.phase == "app":
                        ended = "pong"
                        break
                    quiet += 1
                    if quiet >= 3:
                        quiet = 0
                        if host.pings >= 5:
                            raise Fail("five pings without a pong")
                        host.ping()
        except Reset:
            ended = "reset"
        except (Fail, RuntimeError) as e:
            ended = "error"
            bad.append(str(e))
        state = {n: ec.word(mem, core[n]) for n in ("core_state", "core_entry_reason", "core_last_result")}
        print(f"restart: ended by {ended} after {cpu.steps - start} instructions; "
              + " ".join(f"{k}={v:#x}" for k, v in state.items())
              + f"; core entries {[r.hex() for r in seen.get('core', [])]}, system entered: {'entry' in seen}")
        if ended != "pong" or state["core_state"] != 3 or state["core_entry_reason"] != 2:
            bad.append("after the request the core did not come up in update mode and answer the ping")
        if "entry" in seen:
            bad.append("after the request the system was started again")
        if len(seen.get("core", [])) != 1 or seen["core"][0][6:8] != b"\x02\xbf":
            bad.append("the core was not entered once, with the reason 'request' in the record")
        try:
            if screen_text(mem.lcd) != (HERE.parent / "core" / "screens" / "trial1-ready.txt").read_text():
                bad.append("the update screen after the request is not core/screens/trial1-ready.txt")
        except Fail as e:
            bad.append(str(e))
        if chip.ops:
            bad.append("flash written before any update")

    for b in bad:
        print("FAIL", b)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
