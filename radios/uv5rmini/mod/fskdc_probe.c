/* fskdc_probe.c: Probe 2a-ii of docs/bk-ssb-test-plan.md on the UV-5R Mini: can the BK4829's own
 * FSK modulator, holding one bit, carry a steady carrier offset that REG_70's gain moves at
 * audio rates? A RAM module (level 4, image 7 on); nothing is flashed.
 *
 * Why: REG_51 (the all-ones CDCSS word's gain) moves the carrier and holds it, but through the
 * sub-audio path's low-pass, about 200-250 Hz (jobs mini-cdcss3c, mini-cdcurve3): fine for FT8,
 * too slow for speech. The FSK modem sends 6,347 baud on this image, so its path is wide, and
 * REG_70's low seven bits set its deviation (0x10 to 0x7F measured, docs/uv5rmini-
 * characteristics.md). Sent slowly (FD_BAUD, 50: 20 ms a bit) with the least preamble, a sync
 * word of ones and a FIFO of ones that outlasts the over, the modulator should hold the "one"
 * side, the carrier at the deviation REG_70 asks. (Run mini-fskdc1b, 2026-12-16, tried REG_72 = 1,
 * about 0.1 baud, set just after the send: the carrier never moved at any gain; the first bit
 * likely never began.) The image lets a module write 0x58-0x5F,
 * 0x70 and 0x72 while keyed (the data link does), so if the hold is steady and REG_70 moves it
 * fast, a module has a carrier it can steer at speech rates with no new image.
 *
 * Two overs on 440.850 MHz, each under the image's 10 s, each with AG7EW in Morse (the chip's
 * tone generator, 800 Hz, 30 wpm) first and last:
 *   over 1 (static): FD_BASE_MS plain carrier; the modem started (REG_58 = 0x00E9, no CRC,
 *     REG_59 = FD_59, sync 0xFFFF 0xFFFF, a FIFO of 0xFFFF words, REG_72 for FD_BAUD, send) with
 *     REG_70 = 0x80 | 0x40, FD_LEAD_MS for the preamble and sync; then
 *     REG_70 = 0x80 | g for g in 0 16 32 64 96 127 (FD_STEP_MS each), 127 held FD_HOLD_MS more
 *     (droop), 64 with REG_59's TX-invert bit (9) off and then on (the other sign, live?), then
 *     the modem stopped (the carrier home)
 *   over 2 (speed): the modem started at 0x80 | FD_GLO .. FD_GHI's middle, REG_70 toggled between
 *     0x80 | FD_GLO and 0x80 | FD_GHI as a square wave at 100, 300, 1000, 1500 Hz and as fast as
 *     the bus goes (FD_RATE_MS each), 200 back-to-back writes timed, the modem stopped
 * The Pluto records IQ and the runner's "carrier" decoder reads the carrier every 10 ms and the
 * strongest tone of each 50 ms window: the holds' sizes and sign, droop, and the toggles' depth
 * against rate (full depth at 1 kHz and up = a speech-rate control).
 *
 * Lines (all start "fdp"):
 *   fdp start hz=440850000 pa=1 bat=NNN most=NN
 *   fdp key o=N rc=0 r40=XXXX r58=XXXX r59=XXXX r70=XXXX r72=XXXX     each over, just keyed
 *   fdp fsk o=N r58=XXXX r59=XXXX r70=XXXX r72=XXXX st=XXXX           the modem, started and slowed
 *   fdp seg o=N name=NAME t=MS                                        each part, ms from over 1's key-up
 *   fdp bus n=200 us=NNNN
 *   fdp end rc=N ms=MS
 *   -D FD_PA=1  -D FD_HZ=440850000  -D FD_GLO=32  -D FD_GHI=96  -D FD_STEP_MS=350
 *   -D FD_HOLD_MS=1000  -D FD_RATE_MS=600  -D FD_INV=0x0200 (REG_59's TX-invert bit)
 * Build: tools/mini_mod.py build ../mod/fskdc_probe.c --level 4 -o fskdc_probe.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef FD_HZ
#define FD_HZ 440850000u
#endif
#ifndef FD_PA
#define FD_PA 1u
#endif
#ifndef FD_BASE_MS
#define FD_BASE_MS 400u
#endif
#ifndef FD_STEP_MS
#define FD_STEP_MS 350u
#endif
#ifndef FD_HOLD_MS
#define FD_HOLD_MS 1000u
#endif
#ifndef FD_RATE_MS
#define FD_RATE_MS 600u
#endif
#ifndef FD_GLO
#define FD_GLO 32u
#endif
#ifndef FD_GHI
#define FD_GHI 96u
#endif
#ifndef FD_INV
#define FD_INV 0x0200u
#endif
#ifndef FD_CURVE_MAX
#define FD_CURVE_MAX 96u
#endif
#ifndef FD_CURVE_MS
#define FD_CURVE_MS 150u
#endif
#if FD_GLO > 127 || FD_GHI > 127
#error "FD_GLO, FD_GHI: REG_70's FSK gain is 7 bits"
#endif

#define OVER_MS 9800u                    /* tx_on's ask, under the image's 10 s */
#define CW_WORD 8260u                    /* 0x71: 800 Hz */
#define CW_ON 0xBC00u                    /* 0x70: the tone on */
#define CW_UNIT_MS 40u                   /* 30 wpm */
#define CW_N 52                          /* AG7EW in units, first in bit 0, 1 = tone */
#define FSK_58 0x00E9u                   /* direct FSK, as the data link */
#ifndef FD_59
#define FD_59 0x0000u                    /* REG_59: the least preamble, 2-byte sync, no scrambler */
#endif
#define FSK_59 FD_59
#define FSK_5C 0x5625u                   /* CRC off */
#define FSK_72 0x60CBu                   /* 2400 baud: the register put back */
#ifndef FD_BAUD
#define FD_BAUD 50u                      /* the bit clock while it sends ones: 20 ms a bit */
#endif
#define FSK_SLOW ((uint16_t)((FD_BAUD * 258111ul + 12500ul) / 25000ul))
#ifndef FD_LEAD_MS
#define FD_LEAD_MS 600u                  /* preamble and sync go by first (24 bits) */
#endif
#define FSK_WORDS 32u                    /* 0xFFFF words in the FIFO */
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

static const mm_api_t *A;
static uint32_t t0, t_next;
static int stopped;
static char ln[120];

static int chores(void) {
  if ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll()) stopped = 1;
  return stopped;
}

/* wait on the clock until t_next + ticks (100 us), the cable and EXIT looked at every ~13 ms */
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
  char *p = mm_put(ln, "fdp seg o=");
  p = mm_int(p, (int32_t)over);
  p = mm_put(p, " name=");
  p = mm_put(p, name);
  p = mm_put(p, " t=");
  mm_int(p, (int32_t)((A->ticks() - t0) / 10u));
  A->say_q(ln);
}

static char *regs(char *p) {
  static const uint8_t r[4] = {0x58, 0x59, 0x70, 0x72};
  static const char *const n[4] = {" r58=", " r59=", " r70=", " r72="};
  for (int i = 0; i < 4; i++) p = mm_hex(mm_put(p, n[i]), A->fd_read(r[i]), 4);
  return p;
}

static int cw_id(void) {
  int i;
  A->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N; i++) {
    A->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    if (wait_ticks(CW_UNIT_MS * 10u)) break;
  }
  A->fd_write(0x70, 0);
  return stopped ? -1 : 0;
}

static int key(uint32_t over) {
  int rc = A->tx_on(OVER_MS, FD_PA);
  char *p = mm_put(ln, "fdp key o=");
  p = mm_int(p, (int32_t)over);
  p = mm_put(p, " rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " r40=");
  p = mm_hex(p, A->fd_read(0x40), 4);
  regs(p);
  A->say_q(ln);
  t_next = A->ticks();
  if (over == 1) t0 = t_next;
  if (rc) stopped = 1;
  return rc;
}

/* the modem on, sending 0xFFFF words, its bit clock then slowed so it holds one bit */
static void fsk_start(uint32_t over, uint32_t g) {
  char *p;
  uint32_t i;
  A->fd_write(0x70, 0);
  A->fd_write(0x58, FSK_58);
  A->fd_write(0x72, FSK_SLOW);
  A->fd_write(0x5A, 0xFFFFu);            /* the sync word all ones too */
  A->fd_write(0x5B, 0xFFFFu);
  A->fd_write(0x5C, FSK_5C);
  A->fd_write(0x5D, (uint16_t)((2u * FSK_WORDS - 1u) << 8));
  A->fd_write(0x70, (uint16_t)(0x80u | g));
  A->fd_write(0x59, FSK_59 | 0xC000u);   /* both FIFOs cleared */
  A->fd_write(0x59, FSK_59);
  for (i = 0; i < FSK_WORDS; i++) A->fd_write(0x5F, 0xFFFFu);
  A->fd_write(0x59, FSK_59 | 0x0800u);   /* send: a FIFO of ones at FD_BAUD outlasts the over */
  p = mm_put(ln, "fdp fsk o=");
  p = mm_int(p, (int32_t)over);
  p = regs(p);
  p = mm_put(p, " st=");
  mm_hex(p, A->fd_read(0x0C), 4);
  A->say_q(ln);
}

static void fsk_stop(void) {
  A->fd_write(0x59, FSK_59);
  A->fd_write(0x02, 0);
  A->fd_write(0x58, 0);
  A->fd_write(0x72, FSK_72);
  A->fd_write(0x70, 0);
}

static int hold70(uint32_t over, const char *name, uint32_t g, uint32_t ms) {
  seg(over, name);
  A->fd_write(0x70, (uint16_t)(0x80u | g));
  return wait_ticks(ms * 10u);
}

/* REG_70 toggled lo/hi as a square wave of hz for ms (hz 0: back to back, as fast as the bus) */
static int toggle(uint32_t hz, uint32_t ms) {
  uint32_t half = hz ? 5000u / hz : 0, end, n = 0;
  int hi = 0;
  if (stopped) return -1;
  end = t_next + ms * 10u;
  while ((int32_t)(A->ticks() - end) < 0) {
    hi ^= 1;
    A->fd_write(0x70, (uint16_t)(0x80u | (hi ? FD_GHI : FD_GLO)));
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
  for (i = 0; i < 200u; i++) A->fd_write(0x70, (uint16_t)(0x80u | (i & 1u ? FD_GHI : FD_GLO)));
  t = A->ticks() - t;
  p = mm_put(ln, "fdp bus n=200 us=");
  mm_int(p, (int32_t)(t * 100u));
  A->say_q(ln);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const uint8_t g[6] = {0, 16, 32, 64, 96, 127};
  static const char *const gname[6] = {"g0", "g16", "g32", "g64", "g96", "g127"};
  static const uint16_t rate[5] = {100, 300, 1000, 1500, 0};
  static const char *const rname[5] = {"r100", "r300", "r1000", "r1500", "rmax"};
  const char *l[4] = {"FSK DC TEST", "440.850 TX", "", "EXIT: STOP"};
  uint16_t s58, s59, s5a, s5b, s5c, s5d, s70, s71, s72;
  uint32_t i;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(FD_HZ, 1);
  s58 = api->fd_read(0x58);
  s59 = api->fd_read(0x59);
  s5a = api->fd_read(0x5A);
  s5b = api->fd_read(0x5B);
  s5c = api->fd_read(0x5C);
  s5d = api->fd_read(0x5D);
  s70 = api->fd_read(0x70);
  s71 = api->fd_read(0x71);
  s72 = api->fd_read(0x72);
  p = mm_put(ln, "fdp start hz=");
  p = mm_int(p, (int32_t)FD_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)FD_PA);
  p = mm_put(p, " bat=");
  p = mm_int(p, (int32_t)api->batt());
  p = mm_put(p, " most=");
  mm_int(p, (int32_t)api->tx_pa_max());
  api->say(ln);
  l[2] = "OVER 1";
  api->lines(l, 4);

#ifdef FD_CURVE
  /* -D FD_CURVE=STEP: one over, holds of REG_70 = 0x80 | g for g = 0, STEP, .. FD_CURVE_MAX, FD_CURVE_MS
     each, named "cN" (the gain-to-Hz table a voice module steers by) */
  if (!key(1) && !cw_id()) {
    seg(1, "start");
    fsk_start(1, 0u);
    if (!wait_ticks(FD_LEAD_MS * 10u)) {
      for (i = 0; i <= FD_CURVE_MAX && !stopped; i += FD_CURVE) {
        char nm[8], *q = mm_put(nm, "c");
        mm_int(q, (int32_t)i);
        hold70(1, nm, i, FD_CURVE_MS);
      }
    }
    fsk_stop();
    if (!stopped) {
      seg(1, "home");
      if (!wait_ticks(200u * 10u)) cw_id();
    }
  }
  stopped |= 4;                          /* one over only (cleared below for the end line) */
  if (0) {
#else
  if (!key(1) && !cw_id()) {
#endif
    seg(1, "base");
    if (!wait_ticks(FD_BASE_MS * 10u)) {
      seg(1, "start");
      fsk_start(1, 64u);
      if (!wait_ticks(FD_LEAD_MS * 10u)) {
        for (i = 0; i < 6u && !stopped; i++) hold70(1, gname[i], g[i], FD_STEP_MS);
        if (!stopped) hold70(1, "hold127", 127u, FD_HOLD_MS);
        if (!stopped) hold70(1, "inv0", 64u, FD_STEP_MS);
        if (!stopped) {
          seg(1, "inv1");
          api->fd_write(0x59, FSK_59 | 0x0800u | FD_INV);
          wait_ticks(FD_STEP_MS * 10u);
        }
      }
      fsk_stop();
      if (!stopped) {
        seg(1, "home");
        if (!wait_ticks(200u * 10u)) cw_id();
      }
    }
  }
  fsk_stop();
  api->tx_off();
  if (!stopped) {
    l[2] = "OVER 2";
    api->lines(l, 4);
    api->delay_us(300000u);
    t_next = api->ticks();
    if (!key(2) && !cw_id()) {
      seg(2, "start");
      fsk_start(2, (FD_GLO + FD_GHI) / 2u);
      if (!wait_ticks(FD_LEAD_MS * 10u)) {
        for (i = 0; i < 5u && !stopped; i++) {
          seg(2, rname[i]);
          toggle(rate[i], FD_RATE_MS);
        }
        if (!stopped) {
          seg(2, "bus");
          bus_time();
          t_next = api->ticks();
        }
      }
      fsk_stop();
      if (!stopped) {
        seg(2, "home");
        if (!wait_ticks(200u * 10u)) cw_id();
      }
    }
  }
  fsk_stop();
  api->tx_off();
#ifdef FD_CURVE
  stopped &= 3;
#endif
  api->fd_write(0x58, s58);
  api->fd_write(0x59, s59);
  api->fd_write(0x5A, s5a);
  api->fd_write(0x5B, s5b);
  api->fd_write(0x5C, s5c);
  api->fd_write(0x5D, s5d);
  api->fd_write(0x70, s70);
  api->fd_write(0x71, s71);
  api->fd_write(0x72, s72);
  api->tune(FD_HZ, 1);
  p = mm_put(ln, "fdp end rc=");
  p = mm_int(p, stopped ? -2 : 0);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "DONE";
  api->lines(l, 4);
  return stopped ? -2 : 0;
}
