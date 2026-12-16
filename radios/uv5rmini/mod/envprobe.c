/* envprobe.c: the BK4829's amplifier bias (REG_36's high byte) as an envelope control, keyed, on
 * the UV-5R Mini's image 11 (docs/bk-ssb-test-plan.md, Stage 2b). Image 11 lets a module write
 * REG_36 while keyed when the low byte is the gain the image keyed with (0xD7) and the bias is no
 * more than the bias it keyed with (never above the stock firmware's low power); earlier images
 * refuse every REG_36 write (the "env w" line then says rc=-1).
 *
 * Two overs on 440.850 MHz, each under the image's 10 s, AG7EW in Morse first and last:
 *   over 1, plain carrier: the bias held ENV_STEP_MS at each of 0 1 2 4 8 16 24 32 48 64 96 128
 *     160 and the keyed bias (values above it skipped), then the bias toggled between the keyed
 *     bias and half of it at 100, 300 and 1000 Hz for ENV_TOG_MS each (the envelope's bandwidth).
 *   over 2, the FSK hold that mod/fmssb.c uses (g ENV_G): the same steps, a few, then the bias
 *     toggled at 300 Hz while REG_70 toggles ENV_G <-> ENV_G2 at 100 Hz, writes interleaved (both
 *     controls together, as SSB voice needs them).
 * A Pluto capture with the "carrier" decoder (level per 10 ms) gives level against bias; with
 * "iqslice" the toggles' sidebands.
 *   env start hz=440850000 pa=P bat=NNN
 *   env key o=O rc=0 r36=XXXX           (the image's own REG_36 at key-up)
 *   env w o=O rc=R r36=XXXX             (the first bias write's answer, and REG_36 after it)
 *   env step o=O t=MS b=B               (from key-up)
 *   env tog o=O t=MS hz=H n=N late=L
 *   env end rc=N ms=MS
 *   -D ENV_HZ=440850000  -D ENV_STEP_MS=180  -D ENV_TOG_MS=600  -D ENV_G=32  -D ENV_G2=96
 *   -D ENV_FINE: over 1 only, bias 64..176 by 4 and toggles at 20 50 100 150 200 Hz (with
 *   -D ENV_STEP_MS=80 -D ENV_TOG_MS=400)
 * Build: tools/mini_mod.py build ../mod/envprobe.c --level 4 -o envprobe.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef ENV_HZ
#define ENV_HZ 440850000u
#endif
#ifndef ENV_STEP_MS
#define ENV_STEP_MS 180u
#endif
#ifndef ENV_TOG_MS
#define ENV_TOG_MS 600u
#endif
#ifndef ENV_G
#define ENV_G 32u
#endif
#ifndef ENV_G2
#define ENV_G2 96u
#endif
#define OVER_MS 9800u
#define GAIN_LOW 0xD7u
#define CW_WORD 8260u
#define CW_ON 0xBC00u
#define CW_UNIT_MS 40u
#define CW_N 52
#define N_STEPS2 6
static const uint32_t CW_UNITS[2] = {
    0x5771771Du,
    0x0001DD11u,
};
#ifdef ENV_FINE
/* -D ENV_FINE (run mini-env1b found the knee: bias 64 and under is the chip's leak, 96 is 10 dB
   under the keyed bias, and the bias node follows 100 Hz but not 300): bias 64 to 176 by 4, and
   slower toggles, one over */
#define N_STEPS 29
#define N_TOG 5
static const uint8_t STEPS[N_STEPS] = {
    64,
    68,
    72,
    76,
    80,
    84,
    88,
    92,
    96,
    100,
    104,
    108,
    112,
    116,
    120,
    124,
    128,
    132,
    136,
    140,
    144,
    148,
    152,
    156,
    160,
    164,
    168,
    172,
    176,
};
static const uint16_t TOG_HZ[N_TOG] = {
    20,
    50,
    100,
    150,
    200,
};
#else
#define N_STEPS 13
#define N_TOG 3
static const uint8_t STEPS[N_STEPS] = {
    0,
    1,
    2,
    4,
    8,
    16,
    24,
    32,
    48,
    64,
    96,
    128,
    160,
};
static const uint16_t TOG_HZ[N_TOG] = {
    100,
    300,
    1000,
};
#endif
static const uint8_t STEPS2[N_STEPS2] = {
    0,
    8,
    32,
    64,
    128,
    160,
};
_Static_assert(2u * CW_N * CW_UNIT_MS + (N_STEPS + 1u) * ENV_STEP_MS + N_TOG * ENV_TOG_MS + 1000u < OVER_MS,
               "over 1 must fit");
_Static_assert(2u * CW_N * CW_UNIT_MS + 600u + (N_STEPS2 + 1u) * ENV_STEP_MS + 2u * ENV_TOG_MS + 1000u < OVER_MS,
               "over 2 must fit");

static const mm_api_t *A;
static uint32_t t0, t_next, pa;
static int stopped;
static char ln[120];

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
  A->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N; i++) {
    A->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    if (wait_ticks(CW_UNIT_MS * 10u)) break;
  }
  A->fd_write(0x70, 0);
  return stopped ? -1 : 0;
}

static int bias(uint32_t b) {
  return A->fd_write(0x36, (uint16_t)(b << 8 | GAIN_LOW));
}

static uint32_t ms_now(void) {
  return (A->ticks() - t0) / 10u;
}

static void fsk_start(uint32_t g) {
  uint32_t i;
  A->fd_write(0x70, 0);
  A->fd_write(0x58, 0x00E9u);
  A->fd_write(0x72, 0x0204u);
  A->fd_write(0x5A, 0xFFFFu);
  A->fd_write(0x5B, 0xFFFFu);
  A->fd_write(0x5C, 0x5625u);
  A->fd_write(0x5D, (uint16_t)(63u << 8));
  A->fd_write(0x70, (uint16_t)(0x80u | g));
  A->fd_write(0x59, 0xC000u);
  A->fd_write(0x59, 0x0000u);
  for (i = 0; i < 32u; i++) A->fd_write(0x5F, 0xFFFFu);
  A->fd_write(0x59, 0x0800u);
}

static void fsk_stop(void) {
  A->fd_write(0x59, 0x0000u);
  A->fd_write(0x02, 0);
  A->fd_write(0x58, 0);
  A->fd_write(0x72, 0x60CBu);
  A->fd_write(0x70, 0);
}

static void steps(uint32_t o, const uint8_t *s, uint32_t n) {
  uint32_t i;
  char *p;
  for (i = 0; i <= n && !stopped; i++) {
    uint32_t b = i < n ? s[i] : pa;
    if (b > pa) continue;
    bias(b);
    p = mm_put(ln, "env step o=");
    p = mm_int(p, (int32_t)o);
    p = mm_put(p, " t=");
    p = mm_int(p, (int32_t)ms_now());
    p = mm_put(p, " b=");
    mm_int(p, (int32_t)b);
    A->say_q(ln);
    wait_ticks(ENV_STEP_MS * 10u);
  }
  bias(pa);
}

/* toggles the bias pa <-> pa/2 at hz (two writes a period); with g2, REG_70 also toggles ENV_G <->
   ENV_G2 at g_hz, its writes between the bias writes */
static void toggle(uint32_t o, uint32_t hz, uint32_t g_hz) {
  uint32_t half = 5000u / hz, end, k = 0, late = 0, due, gk = 0;
  uint32_t ghalf = g_hz ? 5000u / g_hz : 0, gdue;
  uint32_t start = A->ticks();
  char *p;
  if (stopped) return;
  end = start + ENV_TOG_MS * 10u;
  due = gdue = start;
  while ((int32_t)(A->ticks() - end) < 0) {
    if (ghalf && (int32_t)(A->ticks() - gdue) >= 0) {
      A->fd_write(0x70, (uint16_t)(0x80u | ((gk++ & 1u) ? ENV_G2 : ENV_G)));
      gdue += ghalf;
    }
    if ((int32_t)(A->ticks() - due) >= 0) {
      if ((int32_t)(A->ticks() - (due + half)) >= 0) late++;
      bias((k++ & 1u) ? pa / 2u : pa);
      due += half;
      if ((k & 255u) == 0 && chores()) break;
    }
  }
  bias(pa);
  if (ghalf) A->fd_write(0x70, (uint16_t)(0x80u | ENV_G));
  t_next = A->ticks();
  p = mm_put(ln, "env tog o=");
  p = mm_int(p, (int32_t)o);
  p = mm_put(p, " t=");
  p = mm_int(p, (int32_t)((start - t0) / 10u));
  p = mm_put(p, " hz=");
  p = mm_int(p, (int32_t)hz);
  p = mm_put(p, " n=");
  p = mm_int(p, (int32_t)k);
  p = mm_put(p, " late=");
  mm_int(p, (int32_t)late);
  A->say_q(ln);
}

static int over(uint32_t o) {
  int rc, w;
  uint32_t i;
  char *p;
  rc = A->tx_on(OVER_MS, pa);
  t0 = t_next = A->ticks();
  p = mm_put(ln, "env key o=");
  p = mm_int(p, (int32_t)o);
  p = mm_put(p, " rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " r36=");
  mm_hex(p, A->fd_read(0x36), 4);
  A->say_q(ln);
  if (rc) return rc;
  if (!cw_id()) {
    w = bias(pa);
    p = mm_put(ln, "env w o=");
    p = mm_int(p, (int32_t)o);
    p = mm_put(p, " rc=");
    p = mm_int(p, w);
    p = mm_put(p, " r36=");
    mm_hex(p, A->fd_read(0x36), 4);
    A->say_q(ln);
    if (o == 1) {
      steps(o, STEPS, N_STEPS);
      for (i = 0; i < N_TOG; i++) toggle(o, TOG_HZ[i], 0);
    } else {
      fsk_start(ENV_G);
      wait_ticks(6000u);
      steps(o, STEPS2, N_STEPS2);
      toggle(o, 300u, 100u);
      toggle(o, 1000u, 0);
      fsk_stop();
    }
    bias(pa);
    if (!wait_ticks(1000u)) cw_id();
  }
  fsk_stop();
  A->tx_off();
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  const char *l[4] = {"ENVELOPE", "440.850 TX", "BIAS PROBE", "EXIT: STOP"};
  uint16_t s58, s59, s5a, s5b, s5c, s5d, s70, s71, s72;
  int rc;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(ENV_HZ, 1);
  pa = api->tx_pa_max();
  if (pa > 255u) pa = 255u;
  s58 = api->fd_read(0x58);
  s59 = api->fd_read(0x59);
  s5a = api->fd_read(0x5A);
  s5b = api->fd_read(0x5B);
  s5c = api->fd_read(0x5C);
  s5d = api->fd_read(0x5D);
  s70 = api->fd_read(0x70);
  s71 = api->fd_read(0x71);
  s72 = api->fd_read(0x72);
  p = mm_put(ln, "env start hz=");
  p = mm_int(p, (int32_t)ENV_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)pa);
  p = mm_put(p, " bat=");
  mm_int(p, (int32_t)api->batt());
  api->say(ln);
  api->lines(l, 4);

  rc = over(1);
#ifndef ENV_FINE
  if (!rc && !stopped) {
    t_next = api->ticks();
    wait_ticks(15000u);              /* 1.5 s between the overs */
    rc = over(2);
  }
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
  api->tune(ENV_HZ, 1);
  p = mm_put(ln, "env end rc=");
  p = mm_int(p, stopped ? -2 : rc);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "DONE";
  api->lines(l, 4);
  return stopped ? -2 : rc;
}
