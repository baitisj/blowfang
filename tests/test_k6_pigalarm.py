"""PigAlarm's alarm on the K6 (c/k6/mod/pigalarm.c), as the 16-FSK receiver's hand-off runs it
(c/k6/mod/pig16hook.h, pig16alrx.c): kept unpacked in library slot 25 under the name PIGALARM, read
into the caller's RAM and handed one decoded 30-byte packet, on an emulated Cortex-M0 with
TIM1 (the speaker's PWM), the amplifier and flashlight on GPIOB, the backlight and the keypad
matrix modelled as PigAlarm's own K6 tests have them. The receiver's side is pig16hook.h's
version 2 (PR 573): an over's copies in one call, the keep area held between calls, ticks:

  - the over's short line (c/common/pigmsg.h pig_short: T= H= S= M=, no "PIG " tag) comes back
    in the long form PigAlarm's K6 always read (pig_long), and the same short/long pair round
    trips in C for every line the relay sends;
  - an ALERT latches: the speaker rings past any time limit until * is held 3 s and then # 3 s,
    and then the alarm returns 0 so the receiver listens again;
  - a CLEAR rings once and returns 0 at once;
  - the keep area carries the counts from one call to the next, and the alarm asks the receiver
    to keep its screen up (PH_KEEP_SCREEN);
  - ticks with no packet: past PIG_BEAT_PING_MS the radar and a ping each tick, at
    PIG_BEAT_ALARM_MS the latched HEARTBEAT? alarm; the next packet brings HEARTBEAT OK;
  - with -D PIG_BENCH_QUIET_S an alarm stops by itself (bench runs with nobody at the radio);
  - the text PIG QUIET on the cable (USART1) silences a latched alarm (Jeff, 2026-12-18: "a
    serial message"), and the core's receive interrupt is back on after; other text, stray
    bytes and a word cut short do not;
  - a latched alarm with nobody at the radio keeps the watchdog fed: never 13 s without a base
    API call other than ms, ticks, delay_us and clock_get (docs/watchdog.md);
  - the alarm's code and its work space fit what pig16alrx.c leaves of the 16,688-byte block
    (after ph_t and the keep area);
  - nothing is ever transmitted.
SPDX-License-Identifier: MIT"""
import os
import subprocess
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import FL_LO, ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402

sys.path.insert(0, ROOT)
from modem import k6mod  # noqa: E402

SLOT = 25
SRC = os.path.join(ROOT, "c", "k6", "mod", "pigalarm.c")
ALRX = os.path.join(ROOT, "c", "k6", "mod", "pig16alrx.c")
PIGMSG = os.path.join(ROOT, "c", "common", "pigmsg.h")

TIM1, RCC, GPIOA, GPIOC, GPIOF = 0x40012C00, 0x40021000, 0x48000000, 0x48000800, 0x48001400
USART1 = 0x40013800
ADC = 0x40012400                                 # ADC1: the K6's battery on channel 1
ADC_RAW = 2700                                   # 8,088 mV at Aura's default calibration
RXNEIE = 1 << 5                                  # CR1; ISR's RXNE is the same bit
ORE = 1 << 3                                     # ISR's overrun, cleared through ICR
PACE_S = 0.05                                    # k6_install.py's Quiet: a byte every 50 ms
BYTE_US = 87                                     # a byte at 115200 8N1
SPK, LIGHT, BACKLIGHT = 1 << 2, 1 << 7, 1 << 7
ROW = {"*": 1 << 10, "#": 1 << 0, "M": 1 << 11}  # the keypad rows of * (PB10), # (PB0), MENU (PB11)

# the receiver's side of the hand-off, as pig16rx.c does it (hook version 2): for each step of
# SEQ wait wait_s, check slot 25, then call it with a packet (copies heard, its 30 bytes padded
# with spaces as the Mini sends it) or a tick (copies 0), the keep area held between calls
CALLER = r'''
#define K6_MODULE_LEVEL 5
#include "k6_mod.h"
#include "mod/pig16hook.h"
typedef struct {
  uint32_t wait_s, copies;
  uint8_t pay[PH_PAYLOAD];
} step_t;
int k6_main(const k6_api_t *api) {
  static const step_t seq[] = SEQ;
  uint32_t room = 0, i, j;
  uint8_t *a = (uint8_t *)api->scratch(&room), *b = (uint8_t *)(((uint32_t)a + 3u) & ~3u);
  uint8_t hdr[32], keep[PH_KEEP], fl;
  int r = 0;
  for (j = 0; j < PH_KEEP; j++) keep[j] = 0;
  for (i = 0; i < sizeof seq / sizeof seq[0]; i++) {
    for (j = 0; j < seq[i].wait_s; j++) api->delay_us(1000000u);
    r = ph_check(api, CALL_SLOT, room - (uint32_t)(b - a), hdr);
    if (r <= 0) return r;
    r = ph_call(api, b, room - (uint32_t)(b - a), CALL_SLOT, hdr, seq[i].copies ? PH_WHY_PACKET : PH_WHY_TICK,
                seq[i].copies ? seq[i].pay : 0, 7, -95, seq[i].copies, keep, &fl);
    api->say(fl & PH_KEEP_SCREEN ? "caller keep" : "caller draw");
    if (r) return r;
  }
  return r;
}
'''


class Board:
    """TIM1 (an update every 62.5 us once it runs), RCC, GPIOA, and GPIOB's speaker amplifier and
    flashlight, the backlight on PF7 and the * # MENU keys on the matrix"""

    def __init__(self, keypad=(), cable=(), power_off_s=None):
        self.power_off_us = None if power_off_s is None else int(power_off_s * 1e6)
        self.adc = {0x28: 1 << 9}                # CHSELR as the core left it (some other channel)
        self.adc_raw = ADC_RAW
        self.adc_reads = 0
        self.tim = {}
        self.rcc = {0x18: 0x0000_0201}
        self.gpioa = {0x00: 0x2800_0000, 0x08: 0x0C00_0000, 0x24: 0x0000_0110}
        self.armed = False
        self.n_ccr4 = 0
        self.pins = []                   # (us, "spk" | "light" | "backlight", on)
        self.rows_low = set()
        self.keypad = [(int(a * 1e6), int(b * 1e6), k) for a, b, k in keypad]
        # USART1: what the PC writes on the cable, (t, text, gap_s): each byte with the time it is
        # in, gap_s apart (0: back to back). RDR holds one byte; one more before it is read sets
        # ORE and is lost, as on the radio
        self.rx = sorted((int(t * 1e6) + i * max(BYTE_US, int(g * 1e6)), b)
                         for t, text, g in cable for i, b in enumerate(text))
        self.rdr, self.ore, self.lost = None, False, 0
        self.usart = {0x00: 0x2D}                  # CR1 as the core leaves it: UE RE TE RXNEIE (TXEIE off)
        self.cr1_log = []                          # (us, CR1) each write

    def tim_r(self, uc, off, size, st):
        if off == 0x10 and self.tim.get(0x00, 0) & 1:
            if not self.armed:
                self.armed = True
                return 0
            st["us"] += 62 + (self.n_ccr4 & 1)
            return 1
        return self.tim.get(off, 0)

    def tim_w(self, uc, off, size, value, st):
        if off == 0x10:
            self.armed = False
        if off == 0x40:
            self.n_ccr4 += 1
        self.tim[off] = value

    def reg(self, name):
        d = getattr(self, name)
        return (lambda uc, off, size, st: d.get(off, 0)), (lambda uc, off, size, v, st: d.__setitem__(off, v))

    def gpiob(self, off, value, st):
        assert off in (0x18, 0x28) and value in (SPK, LIGHT, *ROW.values()), (hex(off), value)
        on = off == 0x18
        if value in ROW.values():
            (self.rows_low.discard if on else self.rows_low.add)(value)
            return
        self.pins.append((st["us"], "spk" if value == SPK else "light", on))

    def usart_in(self, us):
        while self.rx and self.rx[0][0] <= us:
            b = self.rx.pop(0)[1]
            if self.rdr is None:
                self.rdr = b
            else:
                self.ore, self.lost = True, self.lost + 1

    def usart_r(self, uc, off, size, st):
        self.usart_in(st["us"])
        if off == 0x1C:                            # ISR: TXE and TC always, RXNE with a byte in, ORE
            return 0xC0 | (RXNEIE if self.rdr is not None else 0) | (ORE if self.ore else 0)
        if off == 0x24:
            b, self.rdr = self.rdr or 0, None
            return b
        return self.usart.get(off, 0)

    def usart_w(self, uc, off, size, v, st):
        self.usart_in(st["us"])
        if off == 0x00:
            self.cr1_log.append((st["us"], v))
        if off == 0x20 and v & ORE:
            self.ore = False
        self.usart[off] = v

    def pb_idr(self, st):
        return 0x10 | 1 << 14

    def held(self, keys, st):
        return any(a <= st["us"] < b and k in keys and ROW[k] in self.rows_low for a, b, k in self.keypad)

    def gpioc_r(self, uc, off, size, st):
        if off != 0x10:
            return 0
        return (0 if self.held("M", st) else 1 << 13) | 1 << 14

    def gpiof_r(self, uc, off, size, st):
        if off != 0x10:
            return 0
        return 0 if self.held("*#", st) else 1 << 6

    def gpiof_w(self, uc, off, size, value, st):
        assert off in (0x18, 0x28) and value == BACKLIGHT, (hex(off), value)
        self.pins.append((st["us"], "backlight", off == 0x18))

    def gpioa_r(self, uc, off, size, st):
        """IDR's PA15 (POW_DET) reads high once the power knob is turned off (power_off_s)"""
        if off == 0x10:
            return int(self.power_off_us is not None and st["us"] >= self.power_off_us) << 15
        return self.gpioa.get(off, 0)

    def adc_r(self, uc, off, size, st):
        """one conversion at a time: EOC (ISR bit 2) always up, DR the battery's raw count on channel 1"""
        if off == 0x00:
            return 1 << 2
        if off == 0x40:
            assert self.adc.get(0x28) == 1 << 1, hex(self.adc.get(0x28, 0))
            self.adc_reads += 1
            return self.adc_raw
        return self.adc.get(off, 0)

    def mmio(self):
        return [(TIM1, 0x400, self.tim_r, self.tim_w), (RCC, 0x400, *self.reg("rcc")),
                (GPIOA, 0x400, self.gpioa_r, self.reg("gpioa")[1]), (GPIOC, 0x400, self.gpioc_r, lambda *a: None),
                (GPIOF, 0x400, self.gpiof_r, self.gpiof_w), (USART1, 0x400, self.usart_r, self.usart_w),
                (ADC, 0x400, self.adc_r, self.reg("adc")[1])]

    def spans(self, pin):
        out, t = [], None
        for us, p, on in self.pins:
            if p != pin:
                continue
            if on and t is None:
                t = us
            elif not on and t is not None:
                out.append((t, us))
                t = None
        return out


def alarm_image(defs=()):
    """pigalarm.c as the library keeps it in slot 25: unpacked, level 5 (the tag's key is no matter
    here: a module can't check it)"""
    code, entry = k6mod.build(SRC, cflags=k6mod.CFLAGS + [f"-D{k}={v}" for k, v in defs])
    return k6mod.image(code, entry, 7, bytes(16), level=5, lib=SLOT, lz4=False), len(code)


def c_str(text):
    return '"' + text.replace('"', '\\"') + '"'


def hand(tmp_path, pay=None, keypad=(), defs=(), spare=8_800, count=2_000_000_000, calls=None, cable=(),
         seq=None, lcd=None, copies=2, power_off_s=None, level=9):
    """the receiver hands pay (copies heard) to the alarm in slot 25, or runs seq: (wait_s, copies,
    pay; copies 0 a tick); spare: the receiver's scratch (pig16alrx.c leaves about 8.9 KB)"""
    seq = seq or [(0, copies, pay)]
    img, _ = alarm_image(defs)
    mem = bytearray(b"\xff" * (0x200000 - FL_LO))
    at = 0x110000 + SLOT * 0x4000 - FL_LO
    mem[at:at + len(img)] = img
    src = tmp_path / "caller.c"
    src.write_text(CALLER)
    lit = "{" + ", ".join("{%d, %d, %s}" % (w, n, c_str((p or "").ljust(30) if n else "")) for w, n, p in seq) + "}"
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6"),
                                                         f"-DCALL_SLOT={SLOT}", f"-DSEQ={lit}"])
    board, tx, led = Board(keypad, cable, power_off_s), {}, []
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=level, spare=spare, scratch_at=0x10000,
                             flash={"mem": mem}, mmio=board.mmio(), gpiob=board.gpiob, pb_idr=board.pb_idr,
                             keys=[(int(a * 1e6), int(b * 1e6)) for a, b, _ in board.keypad], led=led, tx=tx,
                             lcd={} if lcd is None else lcd, count=count, calls=calls)
    assert "log" not in tx                          # never keyed
    return ret, said, board


def quiet_keys(at):
    """the silencing from at (s): * held 3.3 s, let go 0.5 s, # held 3.3 s"""
    return [(at, at + 3.3, "*"), (at + 3.8, at + 7.1, "#")]


@need_clang
def test_fits_what_the_receiver_leaves():
    """pig16alrx.c's -Oz build leaves the alarm its code plus its work space (pig_t, 704 B; 768
    with its alignment and a margin) after ph_t (48) and the keep area (32)"""
    rx = len(k6mod.build(ALRX)[0])
    left = k6mod.ARENA_BYTES_16 - 16 - rx - 8 - 3 - 48 - 32
    code, entry = k6mod.build(SRC)
    assert k6mod.module_name(code) == "PIGALARM"
    assert len(code) + 768 <= left, (len(code), left)


@need_clang
def test_alert_latches_until_star_then_hash(tmp_path):
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", keypad=quiet_keys(8))
    assert ret == 0, said                                       # the receiver listens again
    assert said[0] == "pig rx ALERT c=2 r=-95 s=7", said   # the over's two copies: one call
    assert said[1] == "pig t ALERT TEMP=1.20 THRESH=2.00 U=F", said   # the long keys back
    assert "pig alarm ALERT" in said and "pig quiet *" in said, said
    q = [l for l in said if l.startswith("pig quiet ALERT ms=")]
    assert len(q) == 1, said
    spk = board.spans("spk")
    assert len(spk) == 1 and 14.5 < spk[0][1] / 1e6 < 16.0, spk    # rang until # had been held 3 s


@need_clang
def test_clear_rings_once_and_returns(tmp_path):
    ret, said, board = hand(tmp_path, "CLEAR T=3.10 H=2.00 U=F", count=400_000_000)
    assert ret == 0, said
    assert "pig t CLEAR TEMP=3.10 THRESH=2.00 U=F" in said and "pig ring CLEAR" in said, said
    assert not any(l.startswith("pig alarm") for l in said), said
    assert len(board.spans("spk")) == 1


def top_lines(lcd):
    return [fr["text"][0] for fr in lcd.get("frames", [])]


@need_clang
def test_the_keep_area_carries_the_counts_and_the_screen_stays(tmp_path):
    """hook version 2: what the alarm keeps (the counts, the repeater battery) comes back on its
    next call, and each call asks the receiver to leave its screen up"""
    lcd = {}
    seq = [(0, 2, "CLEAR T=3.10 H=2.00 U=F"), (20, 1, "BEAT B=87"), (20, 2, "CLEAR T=3.20 H=2.00 U=F")]
    ret, said, board = hand(tmp_path, seq=seq, lcd=lcd, count=1_200_000_000)
    assert ret == 0, said
    assert [l for l in said if l.startswith("pig rx")] == [
        "pig rx CLEAR c=2 r=-95 s=7", "pig rx BEAT c=1 r=-95 s=7", "pig rx CLEAR c=2 r=-95 s=7"], said
    assert said.count("caller keep") == 3 and "caller draw" not in said, said
    tops = top_lines(lcd)
    assert tops[-1].startswith("PIG RX 3  RINGS 2"), tops   # the third call still knows the first two
    assert any("BATTERY 87%" in fr["text"][1] for fr in lcd["frames"]), lcd["frames"]


@need_clang
def test_ticks_watch_the_heartbeat(tmp_path):
    """no packet for PIG_BEAT_PING_MS: the radar and a ping on each tick; at PIG_BEAT_ALARM_MS the
    latched HEARTBEAT? alarm; the next packet: HEARTBEAT OK and a purr (minutes made short here)"""
    defs = [("PIG_BEAT_PING_MS", "120000u"), ("PIG_BEAT_ALARM_MS", "240000u"), ("PIG_BENCH_QUIET_S", 5)]
    seq = [(0, 1, "BEAT B=87")] + [(60, 0, None)] * 4 + [(60, 1, "BEAT B=86")]
    lcd = {}
    ret, said, board = hand(tmp_path, seq=seq, defs=defs, lcd=lcd, count=1_500_000_000)
    assert ret == 0, said
    lost = [i for i, l in enumerate(said) if l.startswith("pig beat lost ms=")]
    assert len(lost) == 1 and 120_000 <= int(said[lost[0]].split("=")[1]) < 121_000, said
    assert not any(l.startswith("pig ring PING") for l in said[:lost[0]]), said
    assert said.count("pig ring PING") == 2, said              # the ticks at 2 and 3 minutes
    assert "pig alarm NOBEAT" in said, said
    q = [l for l in said if l.startswith("pig quiet NOBEAT")]
    assert len(q) == 1 and q[0].endswith("bench"), said
    i = said.index("pig alarm NOBEAT")
    assert said.index("pig beat ok") > i and said[-2] == "pig ring BEAT", said   # the purr
    assert any(fr["text"][0].startswith("PIG RX") for fr in lcd["frames"]), lcd["frames"]
    assert said.count("caller keep") == len(seq), said


@need_clang
def test_the_power_knob_ends_an_alarm(tmp_path):
    """road test 2026-12-18: the knob turned off did nothing while the receiver ran (the K6 powers
    down in software, once the running module leaves: k6_mod.h km_power_switch_off)"""
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", power_off_s=6)
    assert ret == 0, said
    q = [l for l in said if l.startswith("pig quiet ALERT")]
    assert len(q) == 1 and q[0].endswith(" power"), said
    spk = board.spans("spk")
    assert len(spk) == 1 and spk[0][1] < 6.2e6, spk


@need_clang
def test_the_screen_left_up_is_text(tmp_path):
    """road test 2026-12-18: the big lines kept on screen (PH_KEEP_SCREEN) came out garbled: lcd_wf's
    rows live in the work space the receiver takes back. The screen left up has no rows, the big
    lines as text, and EXIT as the way out (the receiver's own key)"""
    lcd = {}
    ret, said, board = hand(tmp_path, "CLEAR T=3.10 H=2.00 U=F", count=400_000_000, lcd=lcd)
    assert ret == 0 and "caller keep" in said, said
    last = lcd["frames"][-1]
    assert last["wf"] == [], last
    assert last["text"][2] == "TEMP OK" and last["text"][3].startswith("37.6"), last["text"]
    assert last["text"][5] == "HOLD *, THEN EXIT \x80\x81\x82", last["text"]
    # the K6's battery (Jeff 2026-12-18): an outline, fill by twelfths of 6.8-8.3 V, a knob on the right
    fill = min(12, ((ADC_RAW * 49082 >> 14) - 6800) // 125)
    cols = [c for g in last["glyphs"] for c in g]
    assert cols == ([0x1FE, 0x102] + [0x17A if i < fill else 0x102 for i in range(12)] + [0x102, 0x1FE, 0x78, 0x78]), cols
    assert all(fr["bar"][5] == (0, 0) for fr in lcd["frames"])
    assert board.adc[0x28] == 1 << 9                         # the core's channel put back


@need_clang
def test_bench_build_stops_by_itself(tmp_path):
    ret, said, board = hand(tmp_path, "TEST T=21.50 U=F", defs=[("PIG_BENCH_QUIET_S", 6)])
    assert ret == 0 and "pig alarm TEST" in said, said
    assert any(l.startswith("pig quiet TEST") and l.endswith("bench") for l in said), said


@need_clang
def test_short_and_long_lines_round_trip(tmp_path):
    """every line the Mini sends fits 30 bytes in its short form and reads back as it was"""
    lines = [
        "PIG ALERT TEMP=1.20 THRESH=2.00 U=F",
        "PIG CLEAR TEMP=3.10 THRESH=2.00 U=F",
        "PIG FAULT SENSOR",
        "PIG TEST TEMP=21.50 U=F",
        "PIG BEAT B=87",
        "PIG BATT LOW SOC=9 MIN=12",
        "PIG BATT OK SOC=55",
        "PIG LINK OK",
    ]
    src = tmp_path / "rt.c"
    src.write_text('#include <stdio.h>\n#include <string.h>\n#include <stdint.h>\n#include "' + PIGMSG + '"\n'
                   "int main(int argc, char **argv) {\n"
                   "  for (int i = 1; i < argc; i++) {\n"
                   "    uint8_t s[64], l[64]; int n = pig_short((const uint8_t *)argv[i], (int)strlen(argv[i]), s);\n"
                   "    int m = pig_long(s, n, l);\n"
                   "    printf(\"%d %.*s|%.*s\\n\", n, n, s, m, l);\n"
                   "  }\n  return 0;\n}\n")
    exe = tmp_path / "rt"
    subprocess.run(["cc", "-std=c99", "-Wall", "-Werror", "-o", str(exe), str(src)], check=True)
    out = subprocess.run([str(exe), *lines], check=True, capture_output=True, text=True).stdout.splitlines()
    for line, got in zip(lines, out):
        n, rest = got.split(" ", 1)
        short, back = rest.split("|")
        assert int(n) <= 30 and not short.startswith("PIG "), got
        assert back == line, got
    assert out[0].split(" ", 1)[1].startswith("ALERT T=1.20 H=2.00 U=F|"), out[0]


# the calls the watchdog doesn't count as progress (docs/watchdog.md: the 13 s rule)
NOT_DOG = {"ms", "ticks", "delay_us", "clock_get"}
DOG_S = 13


@need_clang
def test_a_latched_alarm_keeps_the_watchdog_fed(tmp_path):
    """Jeff's review of PR 570: ringing with nobody at the radio, the latch loop called only ms and
    delay_us, so the K6's watchdog reset it about 13 s in"""
    calls = []
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", defs=[("PIG_BENCH_QUIET_S", 30)], calls=calls)
    assert ret == 0 and any(l.startswith("pig quiet ALERT") and l.endswith("bench") for l in said), said
    dog = [us for name, us in calls if name not in NOT_DOG]
    end = calls[-1][1]
    assert end > 30e6, end                                  # it rang the whole 30 s
    gaps = [b - a for a, b in zip(dog, dog[1:] + [end])]
    assert max(gaps) < DOG_S * 1e6 / 2, max(gaps) / 1e6     # well inside the 13 s rule


@need_clang
def test_pig_quiet_on_the_cable_silences_an_alarm(tmp_path):
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F",
                            cable=[(6, b"\x00\xff junk PIG QU", PACE_S), (8, b"PIG QUIET\n", PACE_S)])
    assert ret == 0, said
    q = [l for l in said if l.startswith("pig quiet ALERT")]
    assert len(q) == 1 and q[0].endswith(" serial"), said
    ms = int(q[0].split("ms=")[1].split()[0])
    assert 8_400 < ms < 9_000, ms                            # the word's last letter is in at 8.4 s
    spk = board.spans("spk")
    assert len(spk) == 1 and spk[0][1] < 9.0e6, spk
    cr1 = [v for _, v in board.cr1_log]
    assert cr1 == [0x2D & ~RXNEIE, 0x2D], board.cr1_log      # the core's interrupt off while ringing, then back


@need_clang
def test_other_text_on_the_cable_does_not_silence(tmp_path):
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", defs=[("PIG_BENCH_QUIET_S", 12)],
                            cable=[(5, b"\x00" * 40, 0), (6, b"PIG QUIT\nPIG  QUIET\npig quiet\n", PACE_S),
                                   (8, b"\xff\x80PIG QUIE", PACE_S)])
    assert ret == 0 and any(l.startswith("pig quiet ALERT") and l.endswith("bench") for l in said), said
    assert board.cr1_log[-1][1] & RXNEIE


@need_clang
def test_the_word_back_to_back_is_lost_to_overrun(tmp_path):
    """bench pigquiet-2: the PC wrote the word in one go (0.9 ms) and the K6 never heard it. USART1
    holds one byte, so the PC paces it (PACE_S), and this shows why"""
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", defs=[("PIG_BENCH_QUIET_S", 10)],
                            cable=[(4, b"PIG QUIET\n", 0), (6, b"PIG QUIET\n", 0)])
    assert any(l.startswith("pig quiet ALERT") and l.endswith("bench") for l in said), said
    assert board.lost >= 16, board.lost
