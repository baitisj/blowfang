/* cdcss_ft8.c: an FT8 frame from the UV-5R Mini as a true single-tone (SSB-style) signal, with no
 * new image: docs/bk-ssb-test-plan.md Stage 3a on the path cdcss_smoke.c found (Stage 2a). With
 * an all-ones CDCSS word primed (0x07, 0x08), REG_51 = 0xA000 | g moves the carrier up and
 * 0x8000 | g down by measured amounts; tools/mini_ft8seq.py turns a message and that calibration
 * into one REG_51 write every 2 ms (cdcss_ft8_seq.h), dithered between neighbouring gains so the
 * path's own low-pass leaves each symbol's mean on its tone. A USB receiver tuned CF_BASE_HZ +
 * ~1.5 kHz under the carrier hears FT8 near 1500 Hz. A RAM module (level 4, image 7 on).
 *
 * On 440.850 MHz (bench), pa CF_PA (default 1, the image clamps it to the radio's own low power):
 *   over 1: AG7EW in Morse (800 Hz tone, 30 wpm), the frame's first part
 *   over 2 (keyed again CF_REKEY_MS after over 1's key-up, under the image's 10 s): the rest of
 *     the frame, then AG7EW in Morse
 * The gap between the overs is the image's key-down and key-up (~15 ms); FT8's code rides it.
 *
 * Lines (all start "cf8"):
 *   cf8 start hz=440850000 pa=1 bat=NNN n=6320 w=500 base=277 text=CQ AG7EW CN87
 *   cf8 key o=N rc=0 at=MS        each keying, ms from the first
 *   cf8 frame at=MS               the frame's first write
 *   cf8 end rc=N late=N ms=MS     late: writes that went out more than a write late
 *
 *   -D CF_PA=1   -D CF_HZ=440850000   -D CF_REKEY_MS=9400
 * Build: tools/mini_ft8seq.py CAL.json ../mod/cdcss_ft8_seq.h, then
 *        tools/mini_mod.py build ../mod/cdcss_ft8.c --level 4 -o cdcss_ft8.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "cdcss_ft8_seq.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef CF_HZ
#define CF_HZ 440850000u
#endif
#ifndef CF_PA
#define CF_PA 1u
#endif
#ifndef CF_REKEY_MS
#define CF_REKEY_MS 9400u
#endif

#define OVER_MS 9800u
#define TICKS_A_WRITE (10000u / CF_WRITES)
#if TICKS_A_WRITE * CF_WRITES != 10000u
#error "CF_WRITES: a whole number of 100 us ticks a write"
#endif
#define CW_WORD 8260u
#define CW_ON 0xBC00u
#define CW_UNIT_MS 40u
#define CW_N 52
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

static const mm_api_t *A;
static uint32_t t0, t_key, t_next, keys_n, late;
static int stopped;
static char ln[112];

static int chores(void) {
  if ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll()) stopped = 1;
  return stopped;
}

static int wait_ticks(uint32_t ticks) {
  uint32_t n = 0;
  if (stopped) return -1;
  t_next += ticks;
  while ((int32_t)(A->ticks() - t_next) < 0) {
    if ((++n & 63u) == 0 && chores()) return -1;
    A->delay_us(200);
  }
  return 0;
}

static int cw_id(void) {
  int i;
  A->fd_write(0x51, 0);
  A->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N; i++) {
    A->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    if (wait_ticks(CW_UNIT_MS * 10u)) break;
  }
  A->fd_write(0x70, 0);
  return stopped ? -1 : 0;
}

static void prime(void) {
  A->fd_write(0x07, 0x0AD7);
  A->fd_write(0x08, 0x0FFF);
  A->fd_write(0x08, 0x87FF);
}

static int key(void) {
  int rc = A->tx_on(OVER_MS, CF_PA);
  char *p = mm_put(ln, "cf8 key o=");
  t_key = A->ticks();
  if (!keys_n) t0 = t_key;
  p = mm_int(p, (int32_t)++keys_n);
  p = mm_put(p, " rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " at=");
  mm_int(p, (int32_t)((t_key - t0) / 10u));
  A->say_q(ln);
  if (rc) stopped = 1;
  else prime();
  return rc;
}

static uint16_t word(uint8_t c) { return (uint16_t)((c & 0x80u ? 0xA000u : 0x8000u) | (c & 0x7Fu)); }

static void frame(void) {
  uint32_t i, n = 0;
  char *p = mm_put(ln, "cf8 frame at=");
  mm_int(p, (int32_t)((A->ticks() - t0) / 10u));
  A->say_q(ln);
  t_next = A->ticks();
  for (i = 0; i < CF_N && !stopped; i++) {
    if (A->ticks() - t_key >= CF_REKEY_MS * 10u) {
      A->tx_off();
      if (key()) break;
      t_next = A->ticks();               /* the frame's clock moves on by the gap */
    }
    A->fd_write(0x51, word(CF_SEQ[i]));
    t_next += TICKS_A_WRITE;
    if ((int32_t)(A->ticks() - t_next) > (int32_t)TICKS_A_WRITE) late++;
    while ((int32_t)(A->ticks() - t_next) < 0) {}
    if ((++n & 127u) == 0) chores();
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  const char *l[4] = {"FT8 TX", "440.850", "", "EXIT: STOP"};
  uint16_t r51, r70, r71;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(CF_HZ, 1);
  r51 = api->fd_read(0x51);
  r70 = api->fd_read(0x70);
  r71 = api->fd_read(0x71);
  p = mm_put(ln, "cf8 start hz=");
  p = mm_int(p, (int32_t)CF_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)CF_PA);
  p = mm_put(p, " bat=");
  p = mm_int(p, (int32_t)api->batt());
  p = mm_put(p, " n=");
  p = mm_int(p, (int32_t)CF_N);
  p = mm_put(p, " w=");
  p = mm_int(p, (int32_t)CF_WRITES);
  p = mm_put(p, " base=");
  p = mm_int(p, (int32_t)CF_BASE_HZ);
  p = mm_put(p, " text=");
  mm_put(p, CF_TEXT);
  api->say(ln);
  l[2] = "SENDING";
  api->lines(l, 4);

  if (!key()) {
    t_next = api->ticks();
    if (!cw_id()) {
      prime();
      frame();
      if (!stopped) cw_id();
    }
  }
  api->fd_write(0x51, 0);
  api->fd_write(0x70, 0);
  api->tx_off();
  api->fd_write(0x51, r51);
  api->fd_write(0x70, r70);
  api->fd_write(0x71, r71);
  api->tune(CF_HZ, 1);
  p = mm_put(ln, "cf8 end rc=");
  p = mm_int(p, stopped ? -2 : 0);
  p = mm_put(p, " late=");
  p = mm_int(p, (int32_t)late);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "SENT";
  api->lines(l, 4);
  return stopped ? -2 : 0;
}
