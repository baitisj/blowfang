/* cvsd.c: CVSD for the headset link (cvsd.h). From the Bluetooth Core specification, Vol 2,
 * Part B, 9.2: b(k) = sgn(x(k) - x^(k-1)); four equal bits in a row grow the step by delta_min,
 * otherwise it decays by beta = 1 - 1/1024; delta between 10 and 1280; y(k) = x^(k-1) +/- delta
 * held inside 16 bits; x^(k) = h y(k) with h = 1 - 1/32. Bit 1 steps up. The accumulator and
 * the step carry 10 fraction bits.
 * SPDX-License-Identifier: MIT */
#include "cvsd.h"

#define CV_Q 10
#define CV_STEP_MIN (10 << CV_Q)
#define CV_STEP_MAX (1280 << CV_Q)
#define CV_Y_MAX (32767 << CV_Q)
#define CV_Y_MIN (-32768 * (1 << CV_Q))

/* the low-pass at 64 kHz: Kaiser-windowed sinc (beta 7), cutoff 3.6 kHz, 64 taps summing to
   32768; symmetric, so the first half is stored. -0.2 dB at 2 kHz, -2.4 at 3 kHz, -9.8 at
   4 kHz, -27 at 5 kHz, under -70 from 6 kHz */
static const int16_t cv_half[CVSD_TAPS / 2] = {
  -2,
  -4,
  -6,
  -6,
  -4,
  1,
  12,
  28,
  48,
  68,
  84,
  89,
  77,
  42,
  -20,
  -106,
  -211,
  -320,
  -414,
  -470,
  -463,
  -370,
  -174,
  132,
  544,
  1043,
  1599,
  2168,
  2704,
  3159,
  3490,
  3666,
};

static inline int32_t cv_tap(unsigned k) {
  return cv_half[k < CVSD_TAPS / 2 ? k : CVSD_TAPS - 1 - k];
}

static void cv_core_init(cvsd_core_t *c) {
  c->acc = 0;
  c->step = CV_STEP_MIN;
  c->run = 0x5;                         /* no run of four yet */
}

/* one bit: the step, then the accumulator */
static inline int32_t cv_bit(cvsd_core_t *c, uint32_t b) {
  int32_t y;
  c->run = c->run << 1 | b;
  if ((c->run & 15u) == 0 || (c->run & 15u) == 15u)
    c->step = c->step + CV_STEP_MIN < CV_STEP_MAX ? c->step + CV_STEP_MIN : CV_STEP_MAX;
  else
    c->step = c->step - (c->step >> 10) > CV_STEP_MIN ? c->step - (c->step >> 10) : CV_STEP_MIN;
  y = b ? c->acc + c->step : c->acc - c->step;
  if (y > CV_Y_MAX) y = CV_Y_MAX;
  if (y < CV_Y_MIN) y = CV_Y_MIN;
  c->acc = y - (y >> 5);
  return c->acc;
}

void cvsd_dec_init(cvsd_dec_t *d) {
  unsigned k;
  cv_core_init(&d->c);
  for (k = 0; k < CVSD_TAPS; k++) d->hist[k] = 0;
  d->at = 0;
}

void cvsd_decode(cvsd_dec_t *d, const uint8_t *air, int16_t *pcm, unsigned n) {
  unsigned i, k, at = d->at;
  for (i = 0; i < n; i++) {
    uint32_t byte = air[i];
    int32_t s = 0;
    for (k = 0; k < 8; k++) {           /* the oldest bit is bit 0 */
      d->hist[at] = (int16_t)(cv_bit(&d->c, byte >> k & 1u) >> CV_Q);
      at = (at + 1) & (CVSD_TAPS - 1);
    }
    for (k = 0; k < CVSD_TAPS; k++)     /* at is the oldest sample now */
      s += cv_tap(k) * d->hist[(at + k) & (CVSD_TAPS - 1)];
    s = (s + (1 << 14)) >> 15;
    pcm[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
  }
  d->at = at;
}

void cvsd_enc_init(cvsd_enc_t *e) {
  unsigned k;
  cv_core_init(&e->c);
  for (k = 0; k < CVSD_TAPS / 8; k++) e->hist[k] = 0;
  e->at = 0;
}

void cvsd_encode(cvsd_enc_t *e, const int16_t *pcm, uint8_t *air, unsigned n) {
  unsigned i, p, q, at = e->at;
  for (i = 0; i < n; i++) {
    uint32_t byte = 0;
    e->hist[at] = pcm[i];               /* the newest */
    for (p = 0; p < 8; p++) {           /* the 64 kHz sample 8i + p: taps p, p + 8, ... */
      int32_t x = 0;
      for (q = 0; q < CVSD_TAPS / 8; q++)
        x += cv_tap(8 * q + p) * e->hist[(at + CVSD_TAPS / 8 - q) & (CVSD_TAPS / 8 - 1)];
      x <<= 3;                          /* the zeros between the 8 kHz samples: gain 8 */
      x = (x + (1 << 4)) >> 5;          /* Q15 -> Q10 */
      byte |= (uint32_t)(x >= e->c.acc) << p;
      cv_bit(&e->c, byte >> p & 1u);
    }
    air[i] = (uint8_t)byte;
    at = (at + 1) & (CVSD_TAPS / 8 - 1);
  }
  e->at = at;
}
