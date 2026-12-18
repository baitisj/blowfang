"""PigAlarm's alarm on the K6 (c/k6/mod/pigalarm.c), as the 16-FSK receiver's hand-off runs it
(c/k6/mod/pig16hook.h, pig16alrx.c): kept unpacked in library slot 25 under the name PIGALARM, read
into the caller's RAM and handed one decoded 30-byte packet, on an emulated Cortex-M0 with
TIM1 (the speaker's PWM), the amplifier and flashlight on GPIOB, the backlight and the keypad
matrix modelled as PigAlarm's own K6 tests have them:

  - the over's short line (c/common/pigmsg.h pig_short: T= H= S= M=, no "PIG " tag) comes back
    in the long form PigAlarm's K6 always read (pig_long), and the same short/long pair round
    trips in C for every line the relay sends;
  - an ALERT latches: the speaker rings past any time limit until * is held 3 s and then # 3 s,
    and then the alarm returns 0 so the receiver listens again;
  - a CLEAR rings once and returns 0 at once;
  - with -D PIG_BENCH_QUIET_S an alarm stops by itself (bench runs with nobody at the radio);
  - the text PIG QUIET on the cable (USART1) silences a latched alarm (Jeff, 2026-12-18: "a
    serial message"), and the core's receive interrupt is back on after; other text, stray
    bytes and a word cut short do not;
  - a latched alarm with nobody at the radio keeps the watchdog fed: never 13 s without a base
    API call other than ms, ticks, delay_us and clock_get (docs/watchdog.md);
  - the alarm's code and its work space fit what pig16alrx.c leaves of the 16,688-byte block;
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
RXNEIE = 1 << 5                                  # CR1; ISR's RXNE is the same bit
ORE = 1 << 3                                     # ISR's overrun, cleared through ICR
PACE_S = 0.05                                    # k6_install.py's Quiet: a byte every 50 ms
BYTE_US = 87                                     # a byte at 115200 8N1
SPK, LIGHT, BACKLIGHT = 1 << 2, 1 << 7, 1 << 7
ROW = {"*": 1 << 10, "#": 1 << 0, "M": 1 << 11}  # the keypad rows of * (PB10), # (PB0), MENU (PB11)

# the receiver's side of the hand-off, as pig16alrx.c does it: check slot 25, then run it with
# one packet (PAY, padded with spaces to 30 bytes as the Mini sends it)
CALLER = r'''
#define K6_MODULE_LEVEL 5
#include "k6_mod.h"
#include "mod/pig16hook.h"
int k6_main(const k6_api_t *api) {
  static const uint8_t pay[30] = PAY;
  uint32_t room = 0;
  uint8_t *a = (uint8_t *)api->scratch(&room), *b = (uint8_t *)(((uint32_t)a + 3u) & ~3u);
  uint8_t hdr[32];
  int r = ph_check(api, CALL_SLOT, room - (uint32_t)(b - a), hdr);
  return r <= 0 ? r : ph_go(api, b, room - (uint32_t)(b - a), CALL_SLOT, hdr, pay, 7, -95);
}
'''


class Board:
    """TIM1 (an update every 62.5 us once it runs), RCC, GPIOA, and GPIOB's speaker amplifier and
    flashlight, the backlight on PF7 and the * # MENU keys on the matrix"""

    def __init__(self, keypad=(), cable=()):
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

    def mmio(self):
        return [(TIM1, 0x400, self.tim_r, self.tim_w), (RCC, 0x400, *self.reg("rcc")),
                (GPIOA, 0x400, *self.reg("gpioa")), (GPIOC, 0x400, self.gpioc_r, lambda *a: None),
                (GPIOF, 0x400, self.gpiof_r, self.gpiof_w), (USART1, 0x400, self.usart_r, self.usart_w)]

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


def hand(tmp_path, pay, keypad=(), defs=(), spare=9_600, count=2_000_000_000, calls=None, cable=()):
    """the receiver hands pay to the alarm in slot 25; spare: the receiver's scratch (pig16alrx.c
    leaves about 9.5 KB on the radio)"""
    img, _ = alarm_image(defs)
    mem = bytearray(b"\xff" * (0x200000 - FL_LO))
    at = 0x110000 + SLOT * 0x4000 - FL_LO
    mem[at:at + len(img)] = img
    src = tmp_path / "caller.c"
    src.write_text(CALLER)
    lit = '"' + pay.ljust(30).replace('"', '\\"') + '"'
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6"),
                                                         f"-DCALL_SLOT={SLOT}", f"-DPAY={lit}"])
    board, tx, led = Board(keypad, cable), {}, []
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=7, spare=spare, scratch_at=0x10000,
                             flash={"mem": mem}, mmio=board.mmio(), gpiob=board.gpiob, pb_idr=board.pb_idr,
                             keys=[(int(a * 1e6), int(b * 1e6)) for a, b, _ in board.keypad], led=led, tx=tx,
                             lcd={}, count=count, calls=calls)
    assert "log" not in tx                          # never keyed
    return ret, said, board


def quiet_keys(at):
    """the silencing from at (s): * held 3.3 s, let go 0.5 s, # held 3.3 s"""
    return [(at, at + 3.3, "*"), (at + 3.8, at + 7.1, "#")]


@need_clang
def test_fits_what_the_receiver_leaves():
    """pig16alrx.c's -Oz build leaves the alarm its code plus its work space (pig_t, about 0.7 KB)"""
    rx = len(k6mod.build(ALRX)[0])
    left = k6mod.ARENA_BYTES_16 - 16 - rx - 8 - 3 - 48
    code, entry = k6mod.build(SRC)
    assert k6mod.module_name(code) == "PIGALARM"
    assert len(code) + 1024 <= left, (len(code), left)


@need_clang
def test_alert_latches_until_star_then_hash(tmp_path):
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", keypad=quiet_keys(8))
    assert ret == 0, said                                       # the receiver listens again
    assert said[0] == "pig snr=7", said
    assert said[1] == "pig rx ALERT q=00 r=-95 w=1", said
    assert said[2] == "pig t ALERT TEMP=1.20 THRESH=2.00 U=F", said   # the long keys back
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
