/* cdcss_smoke.c: Stage 2a of docs/bk-ssb-test-plan.md on the UV-5R Mini: does the BK4829's
 * sub-audio generator, fed an all-ones CDCSS word, move the carrier by a steady amount that
 * REG_51's gain sets? If it does, REG_51 is a live frequency control a RAM module may use while
 * keyed (the image's gate refuses 0x40, the deviation, while keyed, but takes 0x07, 0x08 and
 * 0x51), and constant-envelope modes an SSB receiver hears (FT8, FT4, WSPR, MFSK, Hell) need no
 * new image. A RAM module (level 4, image 7 on); nothing is flashed.
 *
 * Two overs on 440.850 MHz, each under the image's 10 s, each starting with AG7EW in Morse (the
 * chip's tone generator, 800 Hz, 30 wpm), the second ending with it too:
 *   over 1 (static): CD_BASE_MS plain carrier, then the all-ones word primed (0x07 = 0x0AD7,
 *     0x08 = 0x0FFF then 0x87FF) and 0x51 = 0xA000 | g for g in 0 16 32 64 96 127 (CD_STEP_MS
 *     each), then 0x8040 and 0x807F (bit 13 clear: the other polarity?), then 0xA07F held
 *     CD_HOLD_MS (droop), then 0x51 = 0 (the carrier home again)
 *   over 2 (speed): 0x51 toggled between 0xA000 | CD_GLO and 0xA000 | CD_GHI as a square wave at
 *     100, 300 and 1000 Hz (CD_RATE_MS each), then as fast as the bus goes (and timed), then
 *     0x51 = 0
 * The Pluto records IQ (pluto rx OUT.cf32) and the runner's "carrier" decoder (tools/
 * bench_carrier.py) gives the carrier's place every 10 ms and each 50 ms window's strongest
 * tone: the steps' sizes, their sign, droop, and how the toggles' depth falls with rate.
 *
 * Lines (all start "cdm"):
 *   cdm start hz=440850000 pa=1 bat=NNN most=NN
 *   cdm key o=N rc=0 r40=XXXX r51=XXXX r52=XXXX           each over (the registers just keyed)
 *   cdm seg o=N name=NAME t=MS                            each part's start, ms from over 1's key-up
 *   cdm prime r07=XXXX r08=XXXX r51=XXXX                  read back after the priming
 *   cdm bus n=200 us=NNNN                                 0x51 writes back to back: the time for 200
 *   cdm end rc=N ms=MS
 *
 * One part alone (-D CD_ONE): one over, AG7EW, CD_ONE_MS of that part, AG7EW: -D CD_R51=0xA040 holds
 * REG_51 there, -D CD_TOG_HZ=N toggles at N Hz (0: as fast as the bus, timed). For reading with
 * the runner's pluto peaks / measure on a capture of that over alone, while the carrier decoder
 * waits for its merge: the part's line stands out from the IDs' carrier. With -D CD_R51B as well,
 * CD_R51 then CD_R51B, half the time each (two lines in one capture: give them opposite signs).
 *   -D CD_PA=1        the amplifier's step (0: the chip's leak only; the image clamps it to the
 *                     radio's own low power and keys pa 0 only on a low battery)
 *   -D CD_HZ=440850000  -D CD_GLO=32 -D CD_GHI=96  -D CD_STEP_MS=400  -D CD_RATE_MS=800
 * Build: tools/mini_mod.py build ../mod/cdcss_smoke.c --level 4 -o cdcss_smoke.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef CD_HZ
#define CD_HZ 440850000u
#endif
#ifndef CD_PA
#define CD_PA 1u
#endif
#ifndef CD_BASE_MS
#define CD_BASE_MS 500u
#endif
#ifndef CD_STEP_MS
#define CD_STEP_MS 400u
#endif
#ifndef CD_HOLD_MS
#define CD_HOLD_MS 1500u
#endif
#ifndef CD_RATE_MS
#define CD_RATE_MS 800u
#endif
#ifndef CD_GLO
#define CD_GLO 32u
#endif
#ifndef CD_GHI
#define CD_GHI 96u
#endif
#ifndef CD_ONE_MS
#define CD_ONE_MS 5000u
#endif
#if defined(CD_ONE) && !defined(CD_R51) && !defined(CD_TOG_HZ)
#error "CD_ONE: give CD_R51 (a value held) or CD_TOG_HZ (a toggle, 0 = bus speed)"
#endif
#if CD_GLO > 127 || CD_GHI > 127
#error "CD_GLO, CD_GHI: REG_51's gain is 7 bits"
#endif

#define OVER_MS 9800u                    /* tx_on's ask, under the image's 10 s */
#define CW_WORD 8260u                    /* 0x71: 800 Hz */
#define CW_ON 0xBC00u                    /* 0x70: the tone on, as pig16tx's */
#define CW_UNIT_MS 40u                   /* 30 wpm */
#define CW_N 52                          /* AG7EW in units, first in bit 0, 1 = tone */
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

static const mm_api_t *A;
static uint32_t t0, t_next;
static int stopped;
static char ln[112];

static int chores(void) {
  if ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll()) stopped = 1;
  return stopped;
}

/* wait on the clock until t_next + ticks, the cable and EXIT looked at every ~13 ms */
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

static void seg(uint32_t over, const char *name) {
  char *p = mm_put(ln, "cdm seg o=");
  p = mm_int(p, (int32_t)over);
  p = mm_put(p, " name=");
  p = mm_put(p, name);
  p = mm_put(p, " t=");
  mm_int(p, (int32_t)((A->ticks() - t0) / 10u));
  A->say_q(ln);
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

static int hold51(uint32_t over, const char *name, uint16_t v, uint32_t ms) {
  seg(over, name);
  A->fd_write(0x51, v);
  return wait_ticks(ms * 10u);
}

static int key(uint32_t over) {
  int rc = A->tx_on(OVER_MS, CD_PA);
  char *p = mm_put(ln, "cdm key o=");
  p = mm_int(p, (int32_t)over);
  p = mm_put(p, " rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " r40=");
  p = mm_hex(p, A->fd_read(0x40), 4);
  p = mm_put(p, " r51=");
  p = mm_hex(p, A->fd_read(0x51), 4);
  p = mm_put(p, " r52=");
  mm_hex(p, A->fd_read(0x52), 4);
  A->say_q(ln);
  t_next = A->ticks();
  if (over == 1) t0 = t_next;
  if (rc) stopped = 1;
  return rc;
}

static void prime(void) {
  char *p;
  A->fd_write(0x07, 0x0AD7);             /* 134.4 Hz bit clock */
  A->fd_write(0x08, 0x0FFF);             /* the 23-bit word, all ones, in two halves */
  A->fd_write(0x08, 0x87FF);
  p = mm_put(ln, "cdm prime r07=");
  p = mm_hex(p, A->fd_read(0x07), 4);
  p = mm_put(p, " r08=");
  p = mm_hex(p, A->fd_read(0x08), 4);
  p = mm_put(p, " r51=");
  mm_hex(p, A->fd_read(0x51), 4);
  A->say_q(ln);
}

/* REG_51 toggled lo/hi as a square wave of hz for ms (hz 0: back to back, as fast as the bus) */
static int toggle(uint32_t hz, uint32_t ms) {
  uint32_t half = hz ? 5000u / hz : 0, end, n = 0;
  int hi = 0;
  if (stopped) return -1;
  end = t_next + ms * 10u;
  while ((int32_t)(A->ticks() - end) < 0) {
    hi ^= 1;
    A->fd_write(0x51, (uint16_t)(0xA000u | (hi ? CD_GHI : CD_GLO)));
    if (half) {
      t_next += half;
      while ((int32_t)(A->ticks() - t_next) < 0) {}
    }
    if ((++n & 255u) == 0 && chores()) return -1;
  }
  t_next = end;
  return 0;
}

static void bus_time(void) {
  uint32_t i, t = A->ticks();
  char *p;
  for (i = 0; i < 200u; i++) A->fd_write(0x51, (uint16_t)(0xA000u | (i & 1u ? CD_GHI : CD_GLO)));
  t = A->ticks() - t;
  p = mm_put(ln, "cdm bus n=200 us=");
  mm_int(p, (int32_t)(t * 100u));
  A->say_q(ln);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const uint8_t g[6] = {0, 16, 32, 64, 96, 127};
  static const char *const gname[6] = {"g0", "g16", "g32", "g64", "g96", "g127"};
  const char *l[4] = {"CDCSS TEST", "440.850 TX", "", "EXIT: STOP"};
  uint16_t r07, r08, r51, r70, r71;
  uint32_t i;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(CD_HZ, 1);
  r07 = api->fd_read(0x07);
  r08 = api->fd_read(0x08);
  r51 = api->fd_read(0x51);
  r70 = api->fd_read(0x70);
  r71 = api->fd_read(0x71);
  p = mm_put(ln, "cdm start hz=");
  p = mm_int(p, (int32_t)CD_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)CD_PA);
  p = mm_put(p, " bat=");
  p = mm_int(p, (int32_t)api->batt());
  p = mm_put(p, " most=");
  mm_int(p, (int32_t)api->tx_pa_max());
  api->say(ln);
  l[2] = "OVER 1";
  api->lines(l, 4);

#ifdef CD_ONE
  if (!key(1) && !cw_id()) {
    prime();
#ifdef CD_TOG_HZ
    seg(1, "tog");
    if (!toggle(CD_TOG_HZ, CD_ONE_MS) && !CD_TOG_HZ) bus_time();
    t_next = api->ticks();
#elif defined(CD_R51B)
    if (!hold51(1, "one", (uint16_t)(CD_R51), CD_ONE_MS / 2u))
      hold51(1, "two", (uint16_t)(CD_R51B), CD_ONE_MS / 2u);
#else
    hold51(1, "one", (uint16_t)(CD_R51), CD_ONE_MS);
#endif
    if (!stopped && !hold51(1, "home", 0, 200u)) cw_id();
  }
  if (0) {
#else
  if (!key(1) && !cw_id()) {
#endif
    if (!hold51(1, "base", 0, CD_BASE_MS)) {
      prime();
      for (i = 0; i < 6u && !stopped; i++) hold51(1, gname[i], (uint16_t)(0xA000u | g[i]), CD_STEP_MS);
      if (!stopped) hold51(1, "inv64", 0x8040u, CD_STEP_MS);
      if (!stopped) hold51(1, "inv127", 0x807Fu, CD_STEP_MS);
      if (!stopped) hold51(1, "hold127", 0xA07Fu, CD_HOLD_MS);
      if (!stopped) hold51(1, "home", 0, 300u);
    }
  }
  api->fd_write(0x51, 0);
  api->fd_write(0x70, 0);
  api->tx_off();
#ifdef CD_ONE
  if (0) {
#else
  if (!stopped) {
#endif
    l[2] = "OVER 2";
    api->lines(l, 4);
    api->delay_us(300000u);
    t_next = api->ticks();
    if (!key(2) && !cw_id()) {
      prime();
      seg(2, "r100");
      if (!toggle(100u, CD_RATE_MS)) {
        seg(2, "r300");
        if (!toggle(300u, CD_RATE_MS)) {
          seg(2, "r1000");
          if (!toggle(1000u, CD_RATE_MS)) {
            seg(2, "rmax");
            if (!toggle(0u, CD_RATE_MS)) {
              seg(2, "bus");
              bus_time();
              t_next = api->ticks();
              hold51(2, "home", 0, 300u);
              if (!stopped) cw_id();
            }
          }
        }
      }
    }
  }
  api->fd_write(0x51, 0);
  api->fd_write(0x70, 0);
  api->tx_off();
  api->fd_write(0x07, r07);
  api->fd_write(0x08, r08);
  api->fd_write(0x51, r51);
  api->fd_write(0x70, r70);
  api->fd_write(0x71, r71);
  api->tune(CD_HZ, 1);
  p = mm_put(ln, "cdm end rc=");
  p = mm_int(p, stopped ? -2 : 0);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "DONE";
  api->lines(l, 4);
  return stopped ? -2 : 0;
}
