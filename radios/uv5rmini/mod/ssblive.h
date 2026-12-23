/* ssblive.h: mod/fmssb.c -D FS_LIVE: SSB made on the radio while it is sent. The clip is speech
 * (8 kHz, a mu-law byte a sample: tools/mini_ssblive.py), not writes; each 64 samples become 64
 * writes (mod/ssblive_core.h) while the 64 before them go out over the module's own bus
 * (mod/bus_fast.h). The FFTs run on the chip's FFT block (mod/hw_fft.h), so the CPU has them for
 * nothing and sends in the meantime.
 *
 * There is no interrupt: the arithmetic asks every few dozen cycles whether a write is due
 * (SL_YIELD) and sends it then. Two buffers: one going out, one being made.
 *
 * lv_check, before the key-up: the FFT block against the software FFT on 128 samples of the clip,
 * and what a block of 64 samples costs with each ("fms live hw=1 err=E us=H sw=S bus=B room=R":
 * E the largest difference of any bin, H and S the microseconds a block, B those of its 64 writes,
 * R what is left of its time). Not keyed at all when the block is wrong or there is no room.
 * lv_play's line: "fms live blocks=N dry=D low=L": writes that had nothing to send, and the
 * fewest writes still waiting when a block was done (64: never close).
 * SPDX-License-Identifier: MIT */
#ifndef SSBLIVE_H
#define SSBLIVE_H
#include "bus_fast.h"
#include "hw_fft.h"

#ifndef LV_ITERS
#define LV_ITERS 0u             /* APC passes: each a cleaner opposite sideband and a duller voice */
#endif
#ifndef LV_DRIVE
#define LV_DRIVE 16u            /* eighths: 16 clips the envelope's peaks by 6 dB */
#endif
#ifndef LV_TRY
#define LV_TRY 16u              /* blocks timed by lv_check */
#endif
#define LV_BLOCK_US (64000000u / FS_RATE)

static uint8_t lv_on, lv_hw;
static void lv_poll(void);
static void lv_fft(int32_t *x);
#define SL_YIELD() do { if (lv_on) lv_poll(); } while (0)
#define SL_FFT(x) lv_fft(x)
#include "ssblive_core.h"

_Static_assert(FS_N % SL_HOP == 0u && FS_SPLIT % SL_HOP == 0u, "whole blocks of 64 samples");
_Static_assert(FS_ENV_DIV == SL_DIV && FS_PA == 120u, "the core's envelope: one write in 8, at bias 120");

static sl_state lv_s __attribute__((aligned(8)));
static uint8_t lv_q[2][SL_HOP];
static volatile uint8_t lv_full[2];
static uint32_t lv_i, lv_buf, lv_due, lv_frac, lv_now, lv_late, lv_dry, lv_bias;
static uint16_t lv_last;

/* the write whose time it is */
static __attribute__((noinline)) void lv_send(void) {
  uint32_t next = lv_due, v;
  lv_frac += STEP_T2;
  next += lv_frac >> 16;
  lv_frac &= 0xFFFFu;
  lv_due = next;
  if (!lv_full[lv_buf]) {        /* nothing made yet: the carrier holds */
    lv_dry++;
    return;
  }
  v = lv_q[lv_buf][lv_i];
  if ((int32_t)(lv_now - next) >= 0) lv_late++;
  else if ((lv_i & (SL_DIV - 1u)) == 0u) bf_write(0x36u, lv_bias << 8 | v, FS_FAST);
  else bf_write(0x70u, 0x80u | v, FS_FAST);
  if (++lv_i == SL_HOP) {
    lv_i = 0;
    lv_full[lv_buf] = 0;
    lv_buf ^= 1u;
  }
}

static inline __attribute__((always_inline)) void lv_poll(void) {
  uint16_t c = (uint16_t)T2_CNT;
  lv_now += (uint16_t)(c - lv_last);
  lv_last = c;
  if ((int32_t)(lv_now - lv_due) >= 0) lv_send();
}

/* 128 points in place: on the FFT block, sending while it works */
static void lv_fft(int32_t *x) {
  uint32_t spin = 0;
  if (!lv_hw) {
    sl_fft_sw(x);
    return;
  }
  hwfft_ctx.config = hwfft_config(SL_N, 7u, 1, 0, 0);
  hwfft_ctx.in = x;
  hwfft_ctx.out = x;
  HWFFT_CON = 0;
  HWFFT_CON |= 1u << 8;
  HWFFT_CADR = (uint32_t)(uintptr_t)&hwfft_ctx;
  HWFFT_CON |= 1u;
  while (!(HWFFT_CON & 0x80u)) {
    SL_YIELD();
    if (++spin > 200000u) {      /* it never said done: lv_check finds the wrong bins */
      HWFFT_CON = 0;
      lv_hw = 0;
      return;
    }
  }
  HWFFT_CON |= 1u << 6;
}

/* mu-law, a byte a sample -> +-32124 */
static void lv_pcm(uint32_t at, int16_t *pcm) {
  uint32_t i;
  for (i = 0; i < SL_HOP; i++) {
    uint32_t u = (uint32_t)FS_PCM[at + i] ^ 0xFFu;
    int32_t v = (int32_t)((((u & 15u) << 3) + 132u) << (u >> 4 & 7u)) - 132;
    pcm[i] = (int16_t)(u & 0x80u ? -v : v);
    if ((i & 15u) == 15u) SL_YIELD();
  }
}

/* the microseconds a block costs, over LV_TRY blocks from the clip's middle, nothing sent */
static uint32_t lv_time(void) {
  int16_t pcm[SL_HOP];
  uint32_t i, t = 0, at = FS_N / 2u / SL_HOP;
  sl_init(&lv_s, LV_ITERS, LV_DRIVE);
  for (i = 0; i < LV_TRY; i++) {
    uint16_t a;
    a = (uint16_t)T2_CNT;
    lv_pcm((at + i) % (FS_N / SL_HOP) * SL_HOP, pcm);
    sl_block(&lv_s, pcm, lv_q[0]);
    t += (uint16_t)((uint16_t)T2_CNT - a);
    chores();
  }
  return t * 64u / 3u / LV_TRY;
}

/* before the key-up: 1 when the live way can be sent; write_us10: a write, tenths of a us */
static int lv_check(uint32_t write_us10) {
  static int32_t ref[2 * SL_N];
  uint32_t i, us, sw, bus = write_us10 * SL_HOP / 10u;
  int32_t err = 0, room;
  char *p;
  lv_on = 0;
  for (i = 0; i < SL_N; i++) {
    uint32_t u = FS_PCM[FS_N / 2u + (i & 63u)];
    ref[2 * i] = lv_s.z[2 * i] = ((int32_t)u - 128) * 64 * ((i & 64u) ? -1 : 1);
    ref[2 * i + 1] = lv_s.z[2 * i + 1] = (int32_t)(i * 97u & 0x1FFFu) - 4096;
  }
  sl_fft_sw(ref);
  lv_hw = 1;
  lv_fft(lv_s.z);
  for (i = 0; i < 2 * SL_N; i++) {
    int32_t d = sl_abs(lv_s.z[i] - ref[i]);
    if (d > err) err = d;
  }
  if (err > 256) lv_hw = 0;                         /* of bins up to 2^20: 72 dB down */
  us = lv_time();
  i = lv_hw;
  lv_hw = 0;
  sw = lv_time();
  lv_hw = (uint8_t)i;
  room = (int32_t)LV_BLOCK_US - (int32_t)(us + bus);
  p = mm_int(mm_put(ln, "fms live hw="), lv_hw);
  p = mm_int(mm_put(p, " err="), err);
  p = mm_int(mm_put(p, " us="), (int32_t)us);
  p = mm_int(mm_put(p, " sw="), (int32_t)sw);
  p = mm_int(mm_put(p, " bus="), (int32_t)bus);
  mm_int(mm_put(p, " room="), room);
  A->say_q(ln);
  return lv_hw && room > (int32_t)(LV_BLOCK_US / 16u);
}

/* sending until buffer b is free; the image's clock is asked every 16 writes: it follows the
   timer's rounds (1.4 s) and feeds the watchdog only when asked */
static void lv_drain(uint32_t b) {
  uint32_t was = lv_i;
  while (lv_full[b]) {
    SL_YIELD();
    if ((lv_i ^ was) & 16u) {
      was = lv_i;
      A->ticks();
    }
  }
}

/* samples from..to made and sent; the writes missed or with nothing to send */
static uint32_t lv_play(uint32_t from, uint32_t to) {
  int16_t pcm[SL_HOP];
  uint32_t b = 0, low = SL_HOP, n = 0;
  char *p;
  sl_init(&lv_s, LV_ITERS, LV_DRIVE);
  lv_i = lv_buf = lv_frac = lv_now = lv_due = lv_late = lv_dry = 0;
  lv_full[0] = lv_full[1] = 0;
  lv_bias = pa_on < FS_PA ? pa_on : FS_PA;
  for (; from < to; from += SL_HOP, b ^= 1u, n++) {
    /* the over's time (past it the image has keyed down, and REG_36 is not to be touched) */
    if (A->ticks() - key_t >= OVER_MS * 10u - 300u) break;
    lv_drain(b);
    lv_pcm(from, pcm);
    sl_block(&lv_s, pcm, lv_q[b]);
    lv_full[b] = 1;
    if (!lv_on) {                                   /* the first block is made: start sending */
      lv_last = (uint16_t)T2_CNT;
      lv_on = 1;
    } else {
      uint32_t left = lv_full[b ^ 1u] ? SL_HOP - lv_i : 0u;
      if (left < low) low = left;
    }
  }
  lv_drain(b);                                      /* the older one, then the last */
  lv_drain(b ^ 1u);
  lv_on = 0;
  t_next = A->ticks();
  p = mm_int(mm_put(ln, "fms live blocks="), (int32_t)n);
  p = mm_int(mm_put(p, " dry="), (int32_t)lv_dry);
  mm_int(mm_put(p, " low="), (int32_t)low);
  A->say_q(ln);
  chores();
  return lv_late + lv_dry;
}
#endif
