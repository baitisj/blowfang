/* gainprobe.c: the BK4829's internal driver gains (REG_36's low byte: pa_gain1 [5:3], pa_gain2
 * [2:0]) as a fast amplitude control, keyed, on the UV-5R Mini's image 12. The bias (REG_36's
 * high byte, the PACTL pin behind the board's RC) follows only about 80 Hz (run mini-env2); the
 * driver gains are inside the chip, so they may move as fast as the bus writes them. Image 12
 * lets a module lower them while keyed (bits 7-6 as D7 has them, pa_gain1 0..2, pa_gain2 0..7:
 * never more drive than the stock low power's D7); image 11 and earlier refuse ("gp w rc=-1").
 *
 * One over on 440.850 MHz under the image's 10 s, AG7EW in Morse first and last, the bias held
 * at the keyed one (the radio's own low-power bias):
 *   the low byte held GP_STEP_MS at D7, then every allowed value from C0|2<<3|7 down to C0, then
 *     D7 again (level against setting)
 *   toggled between D7 and GP_LO at 100, 300, 1000 Hz and as fast as the bus goes, GP_TOG_MS each
 *     (the control's bandwidth: a fast one keeps its full swing)
 * A Pluto capture with the "carrier" decoder (level per 10 ms) and "iqslice" (the toggles'
 * sidebands) reads it.
 *   gp start hz=440850000 pa=P bat=NNN
 *   gp key rc=0 r36=XXXX                (the image's own REG_36 at key-up)
 *   gp w rc=R r36=XXXX                  (the first low-byte write's answer, and REG_36 after it)
 *   gp step t=MS v=XX                   (from key-up; v = the low byte)
 *   gp tog t=MS hz=H n=N                (hz 0: as fast as the bus goes)
 *   gp end rc=N ms=MS
 *   -D GP_HZ=440850000  -D GP_STEP_MS=100  -D GP_TOG_MS=400  -D GP_LO=0xC5
 *   -D GP_TOG=0 the steps only (no toggles): a map of level against bias and gain, one build a bias
 *   -D GP_PA=N  the bias to key at (default: the radio's own, tx_pa_max); never above it. At the
 *               full bias the PA is compressed and the driver gains may not show (mini-gain1)
 * Build: tools/mini_mod.py build ../mod/gainprobe.c --level 4 -o gainprobe.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef GP_HZ
#define GP_HZ 440850000u
#endif
#ifndef GP_STEP_MS
#define GP_STEP_MS 100u
#endif
#ifndef GP_TOG_MS
#define GP_TOG_MS 400u
#endif
#ifndef GP_LO
#define GP_LO 0xC5u                      /* pa_gain1 0, pa_gain2 5: -15.7 dB at bias 128 (C7 is D7's level) */
#endif
#ifndef GP_TOG
#define GP_TOG 1
#endif
#ifndef GP_PA
#define GP_PA 0u                         /* 0: the radio's own keyed bias */
#endif
#define OVER_MS 9800u
#define GAIN_LOW 0xD7u
#define CW_WORD 8260u
#define CW_ON 0xBC00u
#define CW_UNIT_MS 40u
#define CW_N 52
#define N_TOG 4
static const uint32_t CW_UNITS[2] = {
    0x5771771Du,
    0x0001DD11u,
};
static const uint16_t TOG_HZ[N_TOG] = {
    100,
    300,
    1000,
    0,
};
_Static_assert((GP_LO & 0xC0u) == 0xC0u && (GP_LO & 0x38u) <= 0x10u, "GP_LO inside image 12's gate");
_Static_assert(2u * CW_N * CW_UNIT_MS + 26u * GP_STEP_MS + GP_TOG * N_TOG * GP_TOG_MS + 800u < OVER_MS, "the over must fit");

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

static int low(uint32_t v) {
  return A->fd_write(0x36, (uint16_t)(pa << 8 | v));
}

static uint32_t ms_now(void) {
  return (A->ticks() - t0) / 10u;
}

static void step(uint32_t v) {
  char *p;
  low(v);
  p = mm_put(ln, "gp step t=");
  p = mm_int(p, (int32_t)ms_now());
  p = mm_put(p, " v=");
  mm_hex(p, v, 2);
  A->say_q(ln);
  wait_ticks(GP_STEP_MS * 10u);
}

/* GP_TOG_MS of D7 <-> GP_LO, a write each half period (hz 0: back to back) */
static void toggle(uint32_t hz) {
  uint32_t n = 0, end, half = hz ? 5000u / hz : 0, due;   /* half a period in 100 us ticks */
  char *p;
  p = mm_put(ln, "gp tog t=");
  p = mm_int(p, (int32_t)ms_now());
  due = A->ticks();
  end = due + GP_TOG_MS * 10u;
  while ((int32_t)(A->ticks() - end) < 0) {
    low((n & 1u) ? GP_LO : GAIN_LOW);
    n++;
    if (half) {
      due += half;
      while ((int32_t)(A->ticks() - due) < 0) {}
    }
    if ((n & 255u) == 0 && chores()) break;
  }
  low(GAIN_LOW);
  t_next = end;
  p = mm_put(p, " hz=");
  p = mm_int(p, (int32_t)hz);
  p = mm_put(p, " n=");
  mm_int(p, (int32_t)n);
  A->say_q(ln);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  const char *l[4] = {"GAIN PROBE", "440.850 TX", "REG_36 LOW", "EXIT: STOP"};
  uint32_t i, g1, g2;
  int rc;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(GP_HZ, 1);
  pa = api->tx_pa_max();
  if (GP_PA && GP_PA < pa) pa = GP_PA;
  p = mm_put(ln, "gp start hz=");
  p = mm_int(p, (int32_t)GP_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)pa);
  p = mm_put(p, " bat=");
  mm_int(p, (int32_t)api->batt());
  api->say(ln);
  api->lines(l, 4);

  rc = api->tx_on(OVER_MS, pa);
  p = mm_put(ln, "gp key rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " r36=");
  mm_hex(p, api->fd_read(0x36), 4);
  api->say_q(ln);
  t0 = t_next = api->ticks();
  if (rc) stopped = 1;
  if (!stopped && !cw_id()) {
    rc = low(0xC0u | 2u << 3 | 6u);
    p = mm_put(ln, "gp w rc=");
    p = mm_int(p, rc);
    p = mm_put(p, " r36=");
    mm_hex(p, api->fd_read(0x36), 4);
    api->say_q(ln);
    step(GAIN_LOW);
    for (g1 = 3; g1-- > 0 && !stopped;)
      for (g2 = 8; g2-- > 0 && !stopped;) step(0xC0u | g1 << 3 | g2);
    step(GAIN_LOW);
    for (i = 0; GP_TOG && i < N_TOG && !stopped; i++) toggle(TOG_HZ[i]);
    if (!stopped && !wait_ticks(2000u)) cw_id();
  }
  low(GAIN_LOW);
  api->tx_off();
  api->tune(GP_HZ, 1);
  p = mm_put(ln, "gp end rc=");
  p = mm_int(p, stopped ? -2 : 0);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)ms_now());
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "DONE";
  api->lines(l, 4);
  return stopped ? -2 : 0;
}
