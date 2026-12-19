"""PigAlarm's alarm on the K6 (c/k6/mod/pigalarm.c), as the 16-FSK receiver's hand-off runs it
(c/k6/mod/pig16hook.h, pig16alrx.c): kept unpacked in library slot 25 under the name PIGALARM, read
into the caller's RAM and handed one decoded 30-byte packet, on an emulated Cortex-M0 at base
level 18 (Sotto's PR 579: the core's sound player, lamps, battery, cable ring, big text and
numbers, as test_k6_i2s models them) with the keypad matrix modelled as PigAlarm's own K6 tests
have it (the silencing reads * and # from the pins). The receiver's side is pig16hook.h's
version 2 (PR 573): an over's copies in one call, the keep area held between calls, ticks:

  - the over's short line (c/common/pigmsg.h pig_short: T= H= S= M=, no "PIG " tag) comes back
    in the long form PigAlarm's K6 always read (pig_long), and the same short/long pair round
    trips in C for every line the relay sends;
  - an ALERT latches: the speaker rings past any time limit until * is held 3 s and then # 3 s,
    and then the alarm returns 0 so the receiver listens again;
  - a CLEAR rings once and returns 0 at once;
  - the keep area carries the counts from one call to the next, and the alarm asks the receiver
    to keep its screen up (PH_KEEP_SCREEN);
  - ticks with no packet: past PIG_BEAT_PING_MS NO BEAT and a ping each tick, at
    PIG_BEAT_ALARM_MS the latched HEARTBEAT? alarm; the next packet brings HEARTBEAT OK;
  - with -D PIG_BENCH_QUIET_S an alarm stops by itself (bench runs with nobody at the radio);
  - the text PIG QUIET on the cable (level 18's cable_read) silences a latched alarm (Jeff,
    2026-12-18: "a serial message"); other text, stray bytes and a word cut short do not;
  - a latched alarm with nobody at the radio keeps the watchdog fed: never 13 s without a base
    API call other than ms, ticks, delay_us and clock_get (docs/watchdog.md);
  - the alarm's code and its work space fit what pig16alrx.c leaves of the 16,688-byte block
    (after ph_t and the keep area);
  - run on its own (MENU 22) it plays the sound tour: every call and kind's ring, each name on
    the screen, round and round until EXIT, with the flashlight dark;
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

GPIOC, GPIOF = 0x48000800, 0x48001400
MV = 8000                                        # the core's battery_mv
PACE_S = 0.05                                    # k6_install.py's Quiet: a byte every 50 ms
BYTE_US = 87                                     # a byte at 115200 8N1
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
    """the * # MENU keys on the keypad matrix (GPIOB rows, GPIOC and GPIOF columns), and after a
    run the core's side: core (spk, lamps) and cable (rx, reads), test_k6_i2s's dicts"""

    def __init__(self, keypad=(), cable=()):
        self.rows_low = set()
        self.keypad = [(int(a * 1e6), int(b * 1e6), k) for a, b, k in keypad]
        self.core = {"mv": MV}
        # what the PC writes on the cable, (t, text, gap_s): each byte at its time, gap_s apart
        self.cable = {"rx": sorted((int(t * 1e6) + i * max(BYTE_US, int(g * 1e6)), bytes([b]))
                                   for t, text, g in cable for i, b in enumerate(text))}

    def gpiob(self, off, value, st):
        assert off in (0x18, 0x28) and value in ROW.values(), (hex(off), value)
        (self.rows_low.discard if off == 0x18 else self.rows_low.add)(value)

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

    def mmio(self):
        return [(GPIOC, 0x400, self.gpioc_r, lambda *a: None), (GPIOF, 0x400, self.gpiof_r, lambda *a: None)]

    def spans(self, what):
        """"spk": the player's open .. close; "flash": the flashlight lit (us from, us to)"""
        out, t = [], None
        if what == "spk":
            ev = [(e[1], e[0] == "open") for e in self.core.get("spk", []) if e[0] != "play"]
        else:
            ev = [(us, bool(on)) for us, which, on in self.core.get("lamp_log", []) if which == 1]
        for us, on in ev:
            if on and t is None:
                t = us
            elif not on and t is not None:
                out.append((t, us))
                t = None
        return out


def alarm_image(defs=()):
    """pigalarm.c as the library keeps it in slot 25: unpacked, level 18 (the tag's key is no matter
    here: a module can't check it)"""
    code, entry = k6mod.build(SRC, cflags=k6mod.CFLAGS + [f"-D{k}={v}" for k, v in defs])
    return k6mod.image(code, entry, 7, bytes(16), level=k6mod.source_level(SRC), lib=SLOT, lz4=False), len(code)


def c_str(text):
    return '"' + text.replace('"', '\\"') + '"'


def hand(tmp_path, pay=None, keypad=(), defs=(), spare=8_800, count=2_000_000_000, calls=None, cable=(),
         seq=None, lcd=None, copies=2, level=18):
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
    board, tx, led = Board(keypad, cable), {}, []
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=level, spare=spare, scratch_at=0x10000,
                             flash={"mem": mem}, mmio=board.mmio(), gpiob=board.gpiob, pb_idr=board.pb_idr,
                             keys=[(int(a * 1e6), int(b * 1e6)) for a, b, _ in board.keypad], led=led, tx=tx,
                             lcd={} if lcd is None else lcd, count=count, calls=calls,
                             cable=board.cable, core=board.core, settings={})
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
    """no packet for PIG_BEAT_PING_MS: NO BEAT and a ping on each tick; at PIG_BEAT_ALARM_MS the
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
def test_the_screen_left_up(tmp_path):
    """Jeff 2026-12-18: one big line (the core's lcd_big over lines 2-3) plus the small line, the
    temperature as a normal line, the way out, and the K6's battery as an icon with a knob. The
    core keeps it all after the call (PH_KEEP_SCREEN), with nothing in the alarm's memory but the
    glyphs, which the receiver's next screen doesn't use"""
    lcd = {}
    ret, said, board = hand(tmp_path, "CLEAR T=3.10 H=2.00 U=F", count=400_000_000, lcd=lcd)
    assert ret == 0 and "caller keep" in said, said
    last = lcd["frames"][-1]
    assert last["wf"] == [] and last["big"] == 1 << 2, last
    assert last["text"][2] == " TEMP OK" and last["text"][4] == "37.6 F", last["text"]
    assert last["text"][5] == "HOLD *, THEN EXIT \x80\x81\x82", last["text"]
    # the K6's battery (Jeff 2026-12-18): an outline, fill by twelfths of 6.8-8.3 V, a knob on the right
    fill = min(12, (MV - 6800) // 125)
    cols = [c for g in last["glyphs"] for c in g]
    assert cols == ([0x1FE, 0x102] + [0x17A if i < fill else 0x102 for i in range(12)] + [0x102, 0x1FE, 0x78, 0x78]), cols
    assert all(fr["bar"][5] == (0, 0) for fr in lcd["frames"])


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
NOT_DOG = {"ms", "ticks", "delay_us", "clock_get", "udiv", "dec"}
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


@need_clang
def test_other_text_on_the_cable_does_not_silence(tmp_path):
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", defs=[("PIG_BENCH_QUIET_S", 12)],
                            cable=[(5, b"\x00" * 40, 0), (6, b"PIG QUIT\nPIG  QUIET\npig quiet\n", PACE_S),
                                   (8, b"\xff\x80PIG QUIE", PACE_S)])
    assert ret == 0 and any(l.startswith("pig quiet ALERT") and l.endswith("bench") for l in said), said


@need_clang
def test_the_word_back_to_back_is_heard(tmp_path):
    """bench pigquiet-2: the word written in one go (0.9 ms) was lost while the alarm read USART1's
    one byte itself; the core's 256-byte ring (cable_read) keeps it"""
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", defs=[("PIG_BENCH_QUIET_S", 10)],
                            cable=[(4, b"PIG QUIET\n", 0)])
    q = [l for l in said if l.startswith("pig quiet ALERT")]
    assert len(q) == 1 and q[0].endswith(" serial"), said


@need_clang
def test_the_ring_lights_and_sounds_through_the_core(tmp_path):
    """the flashlight strobes and goes out, the backlight is lit again, the player opens and
    closes once, its samples inside +-1000"""
    ret, said, board = hand(tmp_path, "TEST T=21.50 U=F", defs=[("PIG_BENCH_QUIET_S", 3)])
    assert ret == 0, said
    assert len(board.spans("spk")) == 1
    flashes = board.spans("flash")
    assert len(flashes) > 10 and board.core["lamps"][1] == 0, flashes
    assert board.core["lamps"][0] == 1
    plays = [e[2] for e in board.core["spk"] if e[0] == "play"]
    assert plays and all(len(p) == 16 for p in plays)
    assert max(max(abs(v) for v in p) for p in plays) <= 1000


@need_clang
def test_a_level_17_image_refuses_it(tmp_path):
    """the image declares level 18, so on a level 17 K6 the hand-off refuses it before it runs
    (pig16hook.h ph_check) and nothing rings; slot 25 keeps PR 578's level 17 alarm until the flash"""
    ret, said, board = hand(tmp_path, "ALERT T=1.20 H=2.00 U=F", level=17)
    assert ret < 0 and not any(l.startswith("pig ") for l in said), (ret, said)


TOUR = [
    ("WHEEK", "GUINEA PIG CALL"),
    ("LONG WHEEK", "GUINEA PIG CALL"),
    ("CHUT", "ALL CLEAR CHIRP"),
    ("PING", "NO HEARTBEAT YET"),
    ("PURR", "HEARTBEAT OK"),
    ("TOO COLD", "ALERT RING"),
    ("SENSOR", "FAULT RING"),
    ("TEST", "TEST RING"),
    ("TEMP OK", "CLEAR, LINK OK RING"),
    ("BT LINK", "LOST RING"),
    ("NO BEAT", "HEARTBEAT? RING"),
    ("BATTERY", "BATT LOW RING"),
]


def on_its_own(exit_at, count):
    """pigalarm.c run on its own (MENU 22, no hand-off block), EXIT held from exit_at (s) for 1 s"""
    lcd, core, tx, calls = {}, {"mv": MV}, {}, []
    code = k6mod.build(SRC)
    ret, said, _, _ = run_k6({}, src=SRC, code=code, level=18, spare=12_288, scratch_at=0x10000,
                             keypad=[(int(exit_at * 1e6), int((exit_at + 1) * 1e6), "X")], tx=tx, led=[],
                             lcd=lcd, count=count, calls=calls, cable={"rx": []}, core=core, settings={})
    assert "log" not in tx                          # never keyed
    return ret, said, lcd, core, calls


@need_clang
def test_on_its_own_it_plays_every_sound_until_exit():
    """Jeff 2026-12-18: started by hand it loops through all the alarm's sounds, each name on the
    screen, until EXIT; the flashlight stays dark and the player opens and closes once"""
    ret, said, lcd, core, calls = on_its_own(40, 8_000_000_000)
    assert ret == 0 and said[0] == "pig tour" and said[-1] == "pig tour end", said
    shown = [(f["text"][2].strip(), f["text"][1], f["text"][4]) for f in lcd["frames"]]
    n = len(TOUR)
    want = [(big, small, f"{i + 1} OF {n}") for i, (big, small) in enumerate(TOUR)]
    assert shown[:n] == want, shown
    assert shown[n] == want[0], shown               # round again
    assert all(f["big"] == 1 << 2 and f["text"][0] == "PIG ALARM SOUNDS" for f in lcd["frames"])
    assert all(f["text"][5] == "HOLD *, THEN EXIT \x80\x81\x82" for f in lcd["frames"])
    spk = [e[0] for e in core["spk"] if e[0] != "play"]
    assert spk == ["open", "close"], spk
    assert core["spk"][-1][1] < 41.5e6              # stopped within a sound's block of EXIT
    assert not core.get("lamp_log"), core.get("lamp_log")
    dog = [us for name, us in calls if name not in NOT_DOG]
    gaps = [b - a for a, b in zip(dog, dog[1:] + [calls[-1][1]])]
    assert max(gaps) < DOG_S * 1e6 / 2, max(gaps) / 1e6     # the watchdog is fed
