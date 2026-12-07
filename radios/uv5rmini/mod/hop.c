/* hop.c: does the receiver follow the frequency registers alone? A measurement, receive only.
 *
 * The image's tune (system/rf.c) is the careful one: audio off, the chip idle, the path and
 * band switches, the frequency, the filter, receive armed and on again, then 30 ms. A band
 * scan pays that for every read. The chip's frequency is two registers (0x38 and 0x39, Hz / 10),
 * which a module may write; what it may not write is 0x30, whose off-and-on the careful tune
 * uses to make the chip take a new frequency. So: with a steady carrier on the listening
 * frequency f0 (the bench's Pluto), does the level follow the two registers by themselves?
 *
 * A line for each step d (kHz) of a round, levels as the raw register 0x67 (2 a dB):
 *   "hop d=+100 ref=XXX off=XXX back=XXX away=XXX home=XXX"
 *     ref   after the image's tune to f0: the carrier
 *     off   then only the registers to f0 + d, 5 ms: the floor, if the chip followed
 *     back  then only the registers to f0 again, 5 ms: the carrier again, if it followed
 *     away  after the image's tune to f0 + d: what is really there
 *     home  then only the registers to f0, 5 ms: the carrier, if it followed that far
 * and each round "settle d=+500 us=XXX,XXX,..." (the level 0.3, 1, 2, 3, 5 and 8 ms after the
 * registers went from f0 + 500 kHz back to f0) and "bus read=N write=N" (the microseconds one
 * register read and one write take, timed over 50). It runs HOP_S seconds (60) or until the
 * cable asks, and returns the rounds. The image tunes back to f0 itself when it ends.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef HOP_S
#define HOP_S 60
#endif

static const mm_api_t *M;

static uint32_t lv(void) { return M->fd_read(0x67) & 0x1FFu; }

/* the frequency registers and nothing else */
static void regs(uint32_t hz) {
  uint32_t word = hz / 10u;
  M->fd_write(0x38, (uint16_t)(word & 0xFFFFu));
  M->fd_write(0x39, (uint16_t)(word >> 16));
}

static char *signed_k(char *p, int32_t k) {
  *p++ = k < 0 ? '-' : '+';
  return mm_int(p, k < 0 ? -k : k);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const int32_t D[] = {25, 100, 500, 2000, -2000, 10000};
  static const uint16_t AT[] = {300, 1000, 2000, 3000, 5000, 8000};
  static const char *text[4] = {"HOP TEST", "RECEIVE", "ONLY", ""};
  char t[96], *p;
  uint32_t f0 = api->rx_hz(), t0 = api->ms(), a, b;
  int rounds = 0;
  unsigned i;

  (void)ram;
  (void)ram_len;
  M = api;
  api->lines(text, 4);
  p = mm_int(mm_put(t, "hop: f0 "), (int32_t)f0);
  p = mm_int(mm_put(p, " seconds "), HOP_S);
  api->say(t);
  while (api->ms() - t0 < 1000u * HOP_S && !api->poll()) {
    for (i = 0; i < sizeof D / sizeof D[0]; i++) {
      uint32_t fd = (uint32_t)((int32_t)f0 + 1000 * D[i]), ref, off, back, away, home;
      api->tune(f0, 1);
      ref = lv();
      regs(fd);
      api->delay_us(5000);
      off = lv();
      regs(f0);
      api->delay_us(5000);
      back = lv();
      api->tune(fd, 1);
      away = lv();
      regs(f0);
      api->delay_us(5000);
      home = lv();
      p = signed_k(mm_put(t, "hop d="), D[i]);
      p = mm_hex(mm_put(p, " ref="), ref, 3);
      p = mm_hex(mm_put(p, " off="), off, 3);
      p = mm_hex(mm_put(p, " back="), back, 3);
      p = mm_hex(mm_put(p, " away="), away, 3);
      p = mm_hex(mm_put(p, " home="), home, 3);
      api->say(t);
      if (api->poll()) return rounds;
    }
    api->tune(f0 + 500000u, 1);
    regs(f0);
    a = api->ticks();
    p = mm_put(t, "settle d=+500 us=");
    for (i = 0; i < sizeof AT / sizeof AT[0]; i++) {
      while ((api->ticks() - a) * 100u < AT[i]) {}
      p = mm_hex(p, lv(), 3);
      *p++ = i + 1 < sizeof AT / sizeof AT[0] ? ',' : 0;
    }
    *p = 0;
    api->say(t);
    a = api->ticks();
    for (i = 0; i < 50; i++) (void)lv();
    b = api->ticks();
    p = mm_int(mm_put(t, "bus read="), (int32_t)((b - a) * 2u));        /* 100 us ticks over 50 */
    for (i = 0; i < 25; i++) regs(f0);
    a = api->ticks();
    p = mm_int(mm_put(p, " write="), (int32_t)((a - b) * 2u));
    api->say(t);
    rounds++;
  }
  return rounds;
}
