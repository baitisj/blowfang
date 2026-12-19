"""Level 18's calls for PigAlarm (c/k6/k6_mod.h; handoff doc 2026-12-18, Jeff 2026-12-19: "pull in
several of their requests"): key_held (which key, how long), battery_mv and lamp, from a module on
the emulated Cortex-M0 (tests/test_k6_i2s.py), against the header's contract.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402

from modem import k6mod  # noqa: E402

HOLD = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
/* waits for * held 2 s (key_held's ms), says the battery, lights the flashlight on the way and
   the backlight out; returns the mV, or -1 after 20 s with no hold */
int k6_main(const k6_api_t *api) {
  uint32_t t0 = api->ms(), ms = 0;
  int k, lit = 0;
  while (api->ms() - t0 < 20000u) {
    k = api->key_held(&ms);
    if (k == '#' && !lit) lit = api->lamp(KM_LAMP_FLASH, 1);
    if (k == '*' && ms >= 2000u) {
      api->lamp(KM_LAMP_LIGHT, 0);
      if (api->lamp(7, 1) != -1) return -2;
      return api->battery_mv();
    }
    api->delay_us(50000);
  }
  return -1;
}
'''


def run_hold(tmp_path, keypad, mv=7900):
    src = tmp_path / "hold.c"
    src.write_text(HOLD)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    core, calls = {"mv": mv}, []
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=18, spare=256, keypad=keypad, core=core,
                             calls=calls, count=200_000_000)
    return ret, core, calls


@need_clang
def test_a_two_second_hold_of_star_is_timed_and_the_battery_read(tmp_path):
    keypad = [(1_000_000, 1_500_000, "#"), (3_000_000, 4_000_000, "*"), (6_000_000, 9_000_000, "*")]
    ret, core, calls = run_hold(tmp_path, keypad)
    assert ret == 7900                                   # the short * hold didn't count
    assert core["lamp_log"][0][1:] == (1, 1)             # flashlight on at the #
    assert core["lamp_log"][-1][1:] == (0, 0)            # backlight out
    t_done = [us for name, us in calls if name == "battery_mv"][0]
    assert 8_000_000 <= t_done < 8_200_000, t_done       # 2 s into the second hold


@need_clang
def test_no_hold_times_out(tmp_path):
    ret, core, _ = run_hold(tmp_path, [(1_000_000, 1_200_000, "1")])
    assert ret == -1 and "lamp_log" not in core


def test_the_header_lists_the_calls_in_the_cores_order():
    h = open(os.path.join(ROOT, "c", "k6", "k6_mod.h")).read()
    tail = h[h.index("int (*cable_read)"):h.index("} k6_api_t;")]
    names = ["cable_read", "key_held", "battery_mv", "lamp", "lcd_big", "udiv", "dec", "spk"]
    order = sorted((tail.index(f"(*{n})"), n) for n in names)
    assert [n for _, n in order] == names
    order = names
    rs = open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "pager.rs")).read()
    pos = [rs.index(f"        pub {n}: unsafe extern") for n in order]
    assert pos == sorted(pos)


BIG = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
int k6_main(const k6_api_t *api) {
  api->lcd_text(0, "PIGALARM");
  api->lcd_text(2, "ALERT");
  api->lcd_big(2, 1);
  api->lcd_big(5, 1);                 /* refused: line 5 has no line under it */
  api->lcd_flush();
  api->lcd_big(2, 0);
  api->lcd_flush();
  return 0;
}
'''


@need_clang
def test_a_big_line_is_flagged_and_cleared(tmp_path):
    src = tmp_path / "big.c"
    src.write_text(BIG)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    lcd = {}
    ret, _, _, _ = run_k6({}, src=str(src), code=code, level=18, spare=256, lcd=lcd, count=50_000_000)
    assert ret == 0
    assert [f["big"] for f in lcd["frames"]] == [1 << 2, 0]
    assert lcd["frames"][0]["text"][2] == "ALERT"


ARITH = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
int k6_main(const k6_api_t *api) {
  char b[16], *e;
  e = api->dec(b, api->udiv(100000u, 7u), 6);   /* 14285 -> "014285" */
  api->say(b);
  if (api->udiv(5u, 0u) != 0u) return -1;
  return (int)(e - b);
}
'''


@need_clang
def test_udiv_and_dec(tmp_path):
    src = tmp_path / "arith.c"
    src.write_text(ARITH)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=18, spare=256, count=50_000_000)
    assert ret == 6 and said == ["014285"], (ret, said)


def test_the_cores_udiv_and_dec_are_no_check_ins():
    rs = open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "pager.rs")).read()
    for fn in ("mod_udiv", "mod_dec"):
        body = rs[rs.index(f"unsafe extern \"C\" fn {fn}("):]
        body = body[:body.index("\n}\n")]
        assert "api_in" not in body and "dog::seen" not in body, fn


BEEP = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
/* a 1 kHz square beep, 16 samples a block, until a key or 2 s; returns how it ended */
int k6_main(const k6_api_t *api) {
  int16_t b[16];
  int i, k = 0, blk;
  if (api->spk(KM_SPK_OPEN, 0, 0)) return -1;
  if (api->spk(KM_SPK_OPEN, 0, 0) != -1) return -2;      /* already open */
  for (i = 0; i < 16; i++) b[i] = i < 8 ? 800 : -800;
  for (blk = 0; blk < 2000 && !k; blk++) k = api->spk(KM_SPK_PLAY, b, 16);
  api->spk(KM_SPK_CLOSE, 0, 0);
  return k ? 1 : 0;
}
'''


def run_beep(tmp_path, keys=()):
    src = tmp_path / "beep.c"
    src.write_text(BEEP)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    core = {}
    ret, _, _, _ = run_k6({}, src=str(src), code=code, level=18, spare=256, keys=list(keys), core=core,
                          count=200_000_000)
    return ret, core


@need_clang
def test_a_beep_plays_two_seconds_then_closes(tmp_path):
    ret, core = run_beep(tmp_path)
    log = core["spk"]
    assert ret == 0 and log[0][0] == "open" and log[-1][0] == "close"
    plays = [e for e in log if e[0] == "play"]
    assert len(plays) == 2000 and plays[0][2] == (800,) * 8 + (-800,) * 8


@need_clang
def test_a_key_stops_the_beep(tmp_path):
    ret, core = run_beep(tmp_path, keys=[(500_000, 700_000)])
    plays = [e for e in core["spk"] if e[0] == "play"]
    assert ret == 1 and 400 < len(plays) < 500 and core["spk"][-1][0] == "close"


BATT = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
#include "mod/k6ui.h"
int k6_main(const k6_api_t *api) {
  char b[12];
  ui_batt(b, api);
  api->say(b);
  return 0;
}
'''


@need_clang
def test_k6ui_says_the_battery(tmp_path):
    src = tmp_path / "batt.c"
    src.write_text(BATT)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    for mv, want in ((7949, "7.9V"), (8150, "8.2V"), (6000, "6.0V")):
        ret, said, _, _ = run_k6({}, src=str(src), code=code, level=18, spare=256, core={"mv": mv},
                                 count=50_000_000)
        assert said == [want], (mv, said)


@need_clang
def test_the_radio_check_module_passes_in_the_emulator():
    """c/k6/mod/lvl18chk.c, the hands-free check run on the radio after the level 18 flash"""
    src = os.path.join(ROOT, "c", "k6", "mod", "lvl18chk.c")
    code = k6mod.build(src, cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    assert len(code) <= 2048, len(code)
    core = {"mv": 7900}
    ret, said, _, _ = run_k6({}, src=src, code=code, level=18, spare=256, core=core,
                             settings={}, lcd={}, cable={}, count=400_000_000)
    lines = [s for s in said if s.startswith("l18 ")]
    assert not [s for s in lines if " FAIL " in s], lines
    assert lines[-1].startswith("l18 done pass=10 fail=0"), lines
    assert ret == 0x18
    assert core["lamp_log"][-1][1:2] == (1,)            # the flashlight's last word: off


LOCKED = r'''
#define K6_MODULE_LEVEL 19
#include "k6_mod.h"
/* level 19 (PigAlarm's ask, 2026-12-19): the keypad lock's state, for a hint */
int k6_main(const k6_api_t *api) {
  api->say(api->key_locked() ? "LOCKED: HOLD * 3S" : "UNLOCKED");
  return api->key_locked();
}
'''


@need_clang
def test_level_19_key_locked_reads_the_lock(tmp_path):
    src = tmp_path / "locked.c"
    src.write_text(LOCKED)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6")])
    assert k6mod.source_level(str(src)) == 19
    for locked, line in ((True, "LOCKED: HOLD * 3S"), (False, "UNLOCKED")):
        ret, said, _, _ = run_k6({}, src=str(src), code=code, level=19, spare=256, core={"locked": locked},
                                 count=20_000_000)
        assert ret == int(locked) and said == [line]
