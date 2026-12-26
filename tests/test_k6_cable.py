"""Level 18's cable_read (c/k6/k6_mod.h; Jeff 2026-12-18: "a basic serial cable API to our core
that creates watchdog check-ins"): a module that waits on the cable for a word, on the emulated
Cortex-M0 (tests/test_k6_i2s.py). The call is the watchdog check-in (docs/watchdog.md), not the
bytes: a module that only asks for them keeps the 13 s rule however long the cable stays quiet.
SPDX-License-Identifier: MIT"""
import os
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402

from modem import k6mod  # noqa: E402

WAITER = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
/* waits WAIT_S for the word on the cable: 1 with it (the bytes up to it read in pieces of 4),
   0 when the time is up; nothing else but delay_us and ms between */
int k6_main(const k6_api_t *api) {
  static const char w[] = "PIG QUIET";
  uint8_t b[4];
  uint32_t t0 = api->ms(), heard = 0;
  int n, i;
  while (api->ms() - t0 < WAIT_S * 1000u) {
    n = api->cable_read(b, sizeof b);
    for (i = 0; i < n; i++) {
      heard = b[i] == (uint8_t)w[heard] ? heard + 1 : b[i] == (uint8_t)w[0];
      if (heard == sizeof w - 1u) return 1;
    }
    api->delay_us(2000);
  }
  return 0;
}
'''
QUIET = (                                            # the calls that aren't check-ins
    "ms",
    "ticks",
    "delay_us",
    "clock_get",
    "udiv",
    "dec",
)


def run_waiter(tmp_path, rx, wait_s=30, level=18):
    src = tmp_path / "waiter.c"
    src.write_text(WAITER)
    code = k6mod.build(str(src), cflags=k6mod.CFLAGS + ["-I" + os.path.join(ROOT, "c", "k6"),
                                                         f"-DWAIT_S={wait_s}u"])
    cable, calls = {"rx": list(rx)}, []
    ret, said, _, _ = run_k6({}, src=str(src), code=code, level=level, spare=256, cable=cable, calls=calls,
                             count=200_000_000)
    ins = [us for name, us in calls if name not in QUIET]
    gaps = [b - a for a, b in zip(ins, ins[1:])]
    return ret, cable, calls, max(gaps) if gaps else 0


@need_clang
def test_the_module_reads_the_cable_and_finds_the_word(tmp_path):
    rx = [(3_000_000, b"\x00junk PIG QUIT PIG "), (12_000_000, b"QUIET\n")]
    ret, cable, calls, _ = run_waiter(tmp_path, rx)
    assert ret == 1
    took = b"".join(b for _, b in cable["reads"])
    assert took == rx[0][1] + rx[1][1]              # in pieces of up to 4
    assert max(len(b) for _, b in cable["reads"]) == 4
    assert 12_000_000 <= calls[-1][1] < 12_100_000


@need_clang
def test_asking_for_the_cable_is_the_watchdogs_check_in(tmp_path):
    """30 s with nothing on the cable: cable_read the only check-in, never more than a few ms
    apart (the core's dog needs one within 13 s)"""
    ret, cable, calls, gap = run_waiter(tmp_path, [], wait_s=30)
    assert ret == 0
    assert calls[-1][1] >= 30_000_000
    assert all(b == b"" for _, b in cable["reads"])
    assert 0 < gap < 13_000_000, gap


@need_clang
def test_the_ring_keeps_256_bytes(tmp_path):
    """a burst bigger than the core's ring before the module reads: the newest bytes are lost,
    as on the radio, so the word at its end isn't heard"""
    ret, cable, _, _ = run_waiter(tmp_path, [(0, b"x" * 300 + b"PIG QUIET")], wait_s=2)
    assert ret == 0
    assert sum(len(b) for _, b in cable["reads"]) == 256


def test_the_header_says_level_22():
    with open(os.path.join(ROOT, "c", "k6", "k6_mod.h")) as f:
        h = f.read()
    assert "#define KM_LEVEL 22" in h
    assert h.index("int (*redraw)(void);") < h.index("int (*cable_read)(uint8_t *buf, uint32_t n);") < h.index("} k6_api_t;")
    with open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "pager.rs")) as f:
        rs = f.read()
    assert "level: 22," in rs and "cable_read: mod_cable_read," in rs
