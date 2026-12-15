/* wheek.h: a synthesized guinea pig "wheek" for the K6's speaker (k6/pigrx.c), and for the PC
 * preview (host/pig_host.c writes the same samples to a WAV).
 *
 * A wheek is a loud whistle that sweeps up, roughly 1.1 kHz to 2.9 kHz in a quarter of a second,
 * with a quick warble and a short fall at the end; pigs say it in runs ("wheek wheek wheeeek").
 * Here a call is a pitch and loudness contour, one point every 16 ms, read with straight lines
 * in between. The voice is a sine with its 2nd harmonic (the 3rd of 2.9 kHz would fold back
 * past 8 kHz), a 28 Hz vibrato of about 3 %, and a touch of breath noise at the onset.
 *
 * Sample rate WK_RATE (16 kHz, the rate midi.c's PWM path runs at), WK_BLK samples a block
 * (1 ms): pitch and loudness change once a block. wk_sample gives the next sample as a signed
 * offset in PWM counts around the middle, at most WK_PEAK either way.
 *
 * No divide and no writable statics (a K6 module); the tables are const and read by index (no
 * pointers in them, so the code stays position independent).
 * SPDX-License-Identifier: MIT */
#ifndef WHEEK_H
#define WHEEK_H
#include <stdint.h>

#define WK_RATE 16000
#define WK_BLK 16               /* samples a block: 1 ms */
#define WK_STEP_BLKS 16         /* blocks between contour points: 16 ms */
#ifndef WK_PEAK
#define WK_PEAK 900             /* PWM counts either side of the middle (midi.c's TOP is 2000) */
#endif
#define WK_INC_PER_HZ 268435u   /* 2^32 / 16000: the phase step of 1 Hz */
#define WK_VIB_INC 120259084u   /* 28 Hz vibrato, a step a block: 28 * 2^32 / 1000 */

enum { WK_WHEEK = 0, WK_LONG, WK_CHUT, WK_CALLS };

/* pitch (Hz) and loudness (0..255) at each contour point, all calls one after the other */
static const uint16_t wk_f[] = {
  /* WK_WHEEK: 18 points, 288 ms */
  1150, 1300, 1500, 1750, 2000, 2250, 2450, 2600, 2700, 2780, 2840, 2880, 2900, 2880, 2820, 2700,
  2500, 2250,
  /* WK_LONG: 30 points, 480 ms: a slower climb and a held top */
  1100, 1200, 1350, 1500, 1680, 1860, 2050, 2240, 2420, 2580, 2700, 2800, 2870, 2920, 2950, 2960,
  2960, 2950, 2940, 2950, 2960, 2960, 2950, 2920, 2880, 2800, 2680, 2520, 2350, 2150,
  /* WK_CHUT: 6 points, 96 ms: a soft low chirp, for all clear */
  700, 820, 940, 1000, 980, 900,
};
static const uint8_t wk_a[] = {
  40, 140, 220, 250, 255, 255, 255, 255, 255, 255, 255, 250, 240, 225, 190, 130, 60, 0,
  30, 90, 150, 200, 235, 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 250, 240, 220, 180, 130, 70, 0,
  60, 130, 140, 120, 70, 0,
};
static const uint8_t wk_start[WK_CALLS] = {0, 18, 48};
static const uint8_t wk_len[WK_CALLS] = {18, 30, 6};

/* sin(pi / 2 * i / 64), Q15 (midi.c's) */
static const int16_t wk_qsin[65] = {
  0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
  12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403,
  22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510,
  28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285,
  32412, 32521, 32609, 32678, 32728, 32757, 32767};

/* sin(2 pi ph / 2^32), Q15 */
static inline int32_t wk_sin(uint32_t ph) {
  uint32_t q = ph >> 30, x = (ph >> 14) & 0xFFFF, i, f;
  int32_t a, v;
  if (q & 1) x = 0x10000 - x;
  i = x >> 10, f = x & 1023;
  a = wk_qsin[i];
  v = i < 64 ? a + (int32_t)(((wk_qsin[i + 1] - a) * (int32_t)f) >> 10) : a;
  return q & 2 ? -v : v;
}

typedef struct {
  uint32_t ph, vph, inc, noise;
  int32_t gain, breath;         /* this block's: PWM counts at full scale; noise counts */
  uint16_t blk, blks;           /* this call's block, and its length in blocks */
  uint8_t first, n, k;          /* contour start and length; sample within the block */
} wk_t;

static inline void wk_block(wk_t *w) {
  uint32_t k = w->blk >> 4, fr = w->blk & 15u;
  uint32_t i0 = w->first + k, i1 = k + 1 < w->n ? i0 + 1 : i0;
  int32_t f = wk_f[i0] + (((int32_t)wk_f[i1] - (int32_t)wk_f[i0]) * (int32_t)fr >> 4);
  int32_t a = wk_a[i0] + (((int32_t)wk_a[i1] - (int32_t)wk_a[i0]) * (int32_t)fr >> 4);
  w->vph += WK_VIB_INC;
  f += (wk_sin(w->vph) * f) >> 20;                  /* +-3 % */
  w->inc = (uint32_t)f * WK_INC_PER_HZ;
  w->gain = (a * WK_PEAK) >> 8;
  w->breath = w->blk < 40 ? (w->gain * (40 - w->blk)) >> 8 : 0;   /* the first 40 ms */
}

static inline void wk_begin(wk_t *w, int call) {
  if (call < 0 || call >= WK_CALLS) call = WK_WHEEK;
  w->first = wk_start[call];
  w->n = wk_len[call];
  w->blks = (uint16_t)(wk_len[call] * WK_STEP_BLKS);
  w->blk = 0;
  w->k = 0;
  w->ph = 0;
  w->vph = 0;
  if (!w->noise) w->noise = 0xACE1u;
  wk_block(w);
}

static inline int wk_done(const wk_t *w) { return w->blk >= w->blks; }

/* the next sample, PWM counts either side of the middle (0 once the call is done) */
static inline int32_t wk_sample(wk_t *w) {
  int32_t s, nz;
  if (wk_done(w)) return 0;
  s = (wk_sin(w->ph) * 24000 + wk_sin(w->ph << 1) * 8700) >> 15;      /* Q15 */
  w->ph += w->inc;
  w->noise = (w->noise >> 1) ^ (-(int32_t)(w->noise & 1u) & 0xB400u);  /* 16-bit Galois LFSR */
  nz = (int32_t)(w->noise & 0xFF) - 128;
  s = ((s * w->gain) >> 15) + ((nz * w->breath) >> 7);
  if (s > WK_PEAK) s = WK_PEAK;
  if (s < -WK_PEAK) s = -WK_PEAK;
  if (++w->k == WK_BLK) {
    w->k = 0;
    w->blk++;
    if (!wk_done(w)) wk_block(w);
  }
  return s;
}

#endif
