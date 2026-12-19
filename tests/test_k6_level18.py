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
    order = [n for n in ("cable_read", "key_held", "battery_mv", "lamp") if f"(*{n})" in tail]
    assert order == ["cable_read", "key_held", "battery_mv", "lamp"]
    rs = open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "pager.rs")).read()
    pos = [rs.index(f"        pub {n}: unsafe extern") for n in order]
    assert pos == sorted(pos)
