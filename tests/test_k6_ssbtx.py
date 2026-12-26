"""The K6 base's polar SSB player (c/k6/ssbtx_k6.c on c/common/ssbtx.c; docs/k6-usbvfo.md, Jeff
2026-12-25: the K6 upper-sideband transceiver) on the emulated M0.

The image calls sk_tick from TIM15's mic interrupt; here the same source runs inside a test
module (SSBTX_K6_NO_IMAGE: its state and the ring in the module's scratch) that calls it itself.
Its bit-bang on PB3/PB5/PB6 is decoded as the chip would take it (tests/test_k6_busprobe.py's
world), so the test sees the register writes that reach the FD6818: REG_70 then REG_36 a tick,
nothing on an empty ring or while the image's driver holds the bus, and nothing once a word fails
the check.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_busprobe import world  # noqa: E402
from test_k6_i2s import need_clang, run  # noqa: E402

SRC = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
#define SSBTX_K6_NO_IMAGE
#include "../common/mic.c"
#include "../common/ssbtx.c"
#include "ssbtx_k6.c"

/* ticks: 3 pairs, an empty tick, the bus busy for one tick (the pair waits), a bad envelope
   (over low power) that stops the player, and a pair after it that never goes out */
int k6_main(const k6_api_t *api) {
  uint32_t bytes, i;
  uint8_t *sc = api->scratch(&bytes);
  sk_t *k = (sk_t *)sc;
  volatile uint8_t *busy = sc + sizeof(sk_t);
  ssbtx_ring_t *r = (ssbtx_ring_t *)(sc + 64);
  static const uint32_t pairs[3] = {
    SSBTX_PAIR(0x0080, 0x40D7),
    SSBTX_PAIR(0x00A0, 0x80D7),
    SSBTX_PAIR(0x00FF, 0xAAD7),
  };
  *busy = 0;
  k->p.on = 0;
  if (sk_open(k, r, 16, 0xAAD7, busy)) return -1;
  if (sk_open(k, r, 16, 0xAAD7, busy) != -2) return -2;
  for (i = 0; i < 3; i++) r->w[r->head++ & r->mask] = pairs[i];
  for (i = 0; i < 3; i++) sk_tick(k);
  sk_tick(k);                                        /* empty: dry 1 */
  r->w[r->head++ & r->mask] = SSBTX_PAIR(0x0090, 0x00D7);
  *busy = 1;
  sk_tick(k);                                        /* late 1, nothing written */
  *busy = 0;
  sk_tick(k);                                        /* 0090 / 00d7 */
  r->w[r->head++ & r->mask] = SSBTX_PAIR(0x0080, 0xABD7);
  r->w[r->head++ & r->mask] = SSBTX_PAIR(0x0080, 0x40D7);
  sk_tick(k);                                        /* bad: stops */
  sk_tick(k);
  return (int)(r->dry + 10 * r->late + 100 * r->bad + 1000 * k->p.on + 10000 * r->tail);
}
'''


@need_clang
def test_pairs_go_out_as_reg_70_then_reg_36_and_a_bad_one_stops_it(tmp_path):
    from test_k6_micprobe import build
    p = tmp_path / "sk.c"
    p.write_text(SRC)
    regs, bus, rcc, tim, gpiob, mmio = world()
    seen = []

    def gpiob_log(off, value, st):
        n = bus["words"]
        gpiob(off, value, st)
        if bus["words"] > n:
            seen.append(((bus["bits"] >> 16) & 0x7F, bus["bits"] & 0xFFFF))

    ret, said, regs, writes = run(regs, src=str(p), code=build(str(p)), level=18, gpiob=gpiob_log,
                                  mmio=mmio, live_regs=True, spare=4096)
    # dry 1, late 1, bad 1, stopped, tail 4 (the bad word and the one after never taken)
    assert ret == 1 + 10 + 100 + 0 + 40000, ret
    assert seen == [
        (0x70, 0x0080),
        (0x36, 0x40D7),
        (0x70, 0x00A0),
        (0x36, 0x80D7),
        (0x70, 0x00FF),
        (0x36, 0xAAD7),
        (0x70, 0x0090),
        (0x36, 0x00D7),
    ], seen
    assert writes == []                    # nothing through the API: the player's own bus only


DEDUP_SRC = r'''
#define K6_MODULE_LEVEL 18
#include "k6_mod.h"
#define SSBTX_K6_NO_IMAGE
#include "../common/mic.c"
#include "../common/ssbtx.c"
#include "ssbtx_k6.c"

/* 5 pairs matching uv_slot()'s 4 kHz REG_70 / half-slot REG_36 cadence + an identical repeat */
int k6_main(const k6_api_t *api) {
  uint32_t bytes, i;
  uint8_t *sc = api->scratch(&bytes);
  sk_t *k = (sk_t *)sc;
  volatile uint8_t *busy = sc + sizeof(sk_t);
  ssbtx_ring_t *r = (ssbtx_ring_t *)(sc + 64);
  static const uint32_t pairs[5] = {
    SSBTX_PAIR(0x0080, 0x40D7),   /* first tick: writes 70 and 36 */
    SSBTX_PAIR(0x0080, 0x50D7),   /* 70 unchanged: writes 36 only */
    SSBTX_PAIR(0x0090, 0x50D7),   /* 36 unchanged: writes 70 only */
    SSBTX_PAIR(0x0090, 0x50D7),   /* both unchanged: writes nothing */
    SSBTX_PAIR(0x00A0, 0x60D7),   /* both changed: writes 70 and 36 */
  };
  *busy = 0;
  k->p.on = 0;
  if (sk_open(k, r, 16, 0xAAD7, busy)) return -1;
  for (i = 0; i < 5; i++) r->w[r->head++ & r->mask] = pairs[i];
  for (i = 0; i < 5; i++) sk_tick(k);
  sk_close(k);
  return (int)r->tail;
}
'''


@need_clang
def test_sk_tick_skips_redundant_reg70_and_reg36_writes(tmp_path):
    from test_k6_micprobe import build
    p = tmp_path / "sk_dedup.c"
    p.write_text(DEDUP_SRC)
    regs, bus, rcc, tim, gpiob, mmio = world()
    seen = []

    def gpiob_log(off, value, st):
        n = bus["words"]
        gpiob(off, value, st)
        if bus["words"] > n:
            seen.append(((bus["bits"] >> 16) & 0x7F, bus["bits"] & 0xFFFF))

    ret, said, regs, writes = run(regs, src=str(p), code=build(str(p)), level=18, gpiob=gpiob_log,
                                  mmio=mmio, live_regs=True, spare=4096)
    assert ret == 5, ret
    assert seen == [
        (0x70, 0x0080),
        (0x36, 0x40D7),
        (0x36, 0x50D7),
        (0x70, 0x0090),
        (0x70, 0x00A0),
        (0x36, 0x60D7),
    ], seen
    assert writes == []
