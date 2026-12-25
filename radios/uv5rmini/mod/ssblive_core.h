/* ssblive_core.h: speech -> the BK4829's writes for one moving carrier (polar SSB), as it arrives.
 * What tools/mini_fmssb.py does to a whole clip on the PC, block by block in int32, so that a
 * module can do it while it sends (mod/ssblive.h). No hardware in it: the PC tests it as it is
 * (mod/host/ssblive_host.c, tools/mini_ssblive.py).
 *
 *   sl_init(&s, iters, drive)     iters: APC passes (0 to SL_ITERS_MAX); drive: the envelope's
 *                                 gain in eighths over the talker's peak (8: none; 16: peaks
 *                                 clipped by 6 dB, a louder average)
 *   sl_block(&s, pcm, out)        64 samples in (8 kHz, +-32767), 64 writes out (8,000 a second)
 *
 * out[i] with i % 8 == 0 is REG_36's low byte (the driver gains, bias held at 120), every other
 * one REG_70's gain (the write is 0x80 | gain). A block, by 128-point FFTs over 128 samples, half
 * new:
 *   1. FFT, keep +300..+2700 Hz doubled, inverse FFT: the band-passed analytic signal (the
 *      Hilbert transform and the band-pass in one);
 *   2. iters times: smooth the magnitude (three running means of 8 samples, about 250 Hz), give
 *      the signal that magnitude, and keep only the band again (alternating projections);
 *   3. overlap-add under a Hann window;
 *   4. magnitude and angle of each sample; the angle is tracked write by write through the
 *      measured gain table, a write's error going into the next (as track_phase in the tool);
 *   5. the magnitude through the same three means, but causal: that is 10.5 samples late against
 *      the write it goes out in, which is the 1.75 ms the radio wants (its envelope is on the air
 *      that much before the phase written with it), and through the driver gains' ladder against
 *      a peak that falls over about four seconds.
 * So a block costs 2 + 2 * iters FFTs. An inverse one is a forward one with real and imaginary
 * parts swapped going in and coming out: only the forward transform is asked of the hardware.
 *
 * The includer defines, before the include:
 *   SL_FFT(x)     128 complex int32 (re, im) in place, forward, unscaled (sl_fft_sw is one)
 *   SL_YIELD()    called every few dozen cycles: the place to send a write that is due
 * SL_SQRT_WIN (the K6's build): a sine window on the 128 samples before the FFT as well as after,
 * in place of the Hann window after only. A tone between two FFT bins (400 Hz: bin 6.4) leaks,
 * the band's edges cut the leak, and the cut wraps around the block, so with the window only
 * after it the blocks' joins came out as sidebands at the block rate (+-125 Hz, 27 dB down, on
 * the K6's air and in its emulator, 2026-12-25). Sine twice is Hann overall, so the overlap-add
 * still sums to one.
 * All in int32: no 64-bit arithmetic (the pi32v2 compiler's faults). SPDX-License-Identifier: MIT */
#ifndef SSBLIVE_CORE_H
#define SSBLIVE_CORE_H
#include <stdint.h>

#define SL_N 128
#define SL_HOP 64
#define SL_DIV 8                /* one write in 8 is the envelope's */
#ifndef SL_ITERS_MAX
#define SL_ITERS_MAX 8
#endif
#define SL_BIN_LO 5             /* 312.5 Hz (62.5 Hz a bin) */
#define SL_BIN_HI 43            /* 2687.5 Hz */
#define SL_GAINS 97             /* REG_70 gains 0 to 96 */
#define SL_DIAL_HZ 600          /* the dial over the plain carrier */
#ifndef SL_FALL
#define SL_FALL 9               /* the peak falls 1 / 2^this a block (8 ms): 9, about four seconds */
#endif
#define SL_PK_MIN 1024          /* the quietest peak followed: 42 dB under full scale */

/* sin(pi i / 64), Q15 */
static const int16_t SL_SIN[33] = {
    0,
    1608,
    3212,
    4808,
    6393,
    7962,
    9512,
    11039,
    12540,
    14010,
    15447,
    16846,
    18205,
    19520,
    20788,
    22006,
    23170,
    24279,
    25330,
    26320,
    27246,
    28106,
    28899,
    29622,
    30274,
    30853,
    31357,
    31786,
    32138,
    32413,
    32610,
    32729,
    32767,
};
#ifndef SL_TABLES_GIVEN
/* The radio's two tables: an includer for another radio (the K6's c/k6/mod/usbvfo.c) defines
   SL_TABLES_GIVEN and its own SL_HZ10 and SL_LADDER, in the same form, before the include. */
/* tools/data/fskhold_cal.json: gain 0, 4, 8 ... 96 -> Hz x 10 over the plain carrier */
static const uint16_t SL_HZ10[25] = {
    6891,
    7729,
    8594,
    9473,
    10353,
    11220,
    12064,
    12969,
    13824,
    15570,
    17296,
    19044,
    20755,
    22522,
    24268,
    25989,
    27729,
    31196,
    34660,
    38139,
    41611,
    45091,
    48565,
    52050,
    55494,
};
/* tools/data/pagain_map.json at bias 120: the driver-gain codes, loudest first, and the level
   (Q15 of the peak) under which the next one is nearer */
static const struct {
  uint8_t code;
  uint16_t under;
} SL_LADDER[21] = {
    {0xD6, 32768},
    {0xD5, 32393},
    {0xD7, 31838},
    {0xD4, 30581},
    {0xCF, 29543},
    {0xCE, 28213},
    {0xD3, 26943},
    {0xCD, 26029},
    {0xD2, 24291},
    {0xD1, 22932},
    {0xD0, 21650},
    {0xC7, 20675},
    {0xCC, 17597},
    {0xCB, 13272},
    {0xCA, 10482},
    {0xC6, 9289},
    {0xC9, 8619},
    {0xC8, 5861},
    {0xC5, 2773},
    {0xC4, 1030},
    {0xC3, 0},
};
#endif

typedef struct {
  int32_t z[2 * SL_N];          /* the block (and the FFT's buffer: aligned for the hardware) */
  int32_t ola[SL_N];            /* the half still to be added to: re, im */
  int32_t mag[SL_N];
  int32_t inc[SL_GAINS];        /* a write's turn of the phase at each gain, 2^28 a turn */
  int32_t ph[SL_HOP + 2];       /* the wanted phase; two samples of the block before in front */
  int32_t env[SL_HOP + 2];
  int32_t hist[3][8], sum[3];   /* the three running means */
  int16_t in[SL_HOP];           /* the last block's samples */
  int32_t tx, pk;
  uint32_t t;                   /* writes so far, modulo 8 for the means */
  uint32_t iters, drive, held;
} sl_state;

static inline int32_t sl_abs(int32_t v) { return v < 0 ? -v : v; }
static inline int32_t sl_wrap(int32_t v) { return (int32_t)((uint32_t)v << 4) >> 4; }   /* 2^28 a turn */
static inline int32_t sl_cos(uint32_t k) { return k <= 32u ? SL_SIN[32u - k] : -SL_SIN[k - 32u]; }

/* a * w / 2^15 for |a| < 2^30, w Q15, in 32-bit products */
static inline int32_t sl_mulq15(int32_t a, int32_t w) {
  return (a >> 15) * w + (((a & 0x7FFF) * w) >> 15);
}

/* the FFT in software: what the hardware's is checked against, and the PC's */
__attribute__((unused, noinline)) static void sl_fft_sw(int32_t *x) {
  uint32_t i, j = 0, len, k, s;
  for (i = 0; i < SL_N; i++) {
    uint32_t bit = SL_N >> 1;
    if (j > i) {
      int32_t a = x[2 * i], b = x[2 * i + 1];
      x[2 * i] = x[2 * j];
      x[2 * i + 1] = x[2 * j + 1];
      x[2 * j] = a;
      x[2 * j + 1] = b;
    }
    while (j & bit) j ^= bit, bit >>= 1;
    j |= bit;
  }
  for (len = 2; len <= SL_N; len <<= 1) {
    uint32_t half = len >> 1, step = SL_N / len;
    for (k = 0; k < half; k++) {
      uint32_t a64 = k * step;                      /* 0 to 63: half a turn is 64 */
      int32_t wr = sl_cos(a64), wi = -(a64 <= 32u ? SL_SIN[a64] : SL_SIN[64u - a64]);
      for (s = 0; s < SL_N; s += len) {
        int32_t *a = x + 2 * (s + k), *b = a + 2 * half;
        int32_t tr = sl_mulq15(b[0], wr) - sl_mulq15(b[1], wi);
        int32_t ti = sl_mulq15(b[0], wi) + sl_mulq15(b[1], wr);
        b[0] = a[0] - tr;
        b[1] = a[1] - ti;
        a[0] += tr;
        a[1] += ti;
      }
      SL_YIELD();
    }
  }
}

/* magnitude to 0.4 %; *turn: the angle, 2^28 a turn, to 0.25 degree (0 when not wanted) */
static inline int32_t sl_polar(int32_t re, int32_t im, int32_t *turn) {
  int32_t a = sl_abs(re), b = sl_abs(im), hi = a > b ? a : b, lo = a > b ? b : a, r, t;
  if (!hi) {
    if (turn) *turn = 0;
    return 0;
  }
  r = (int32_t)(((uint32_t)lo << 12) / (uint32_t)hi);          /* Q12; hi < 2^19 */
  if (turn) {
    /* atan(r) = r (pi / 4 + 0.273 (1 - r)): in turns r / 8 + 0.04345 r (1 - r) */
    t = (r << 13) + r * (((4096 - r) * 178) >> 8);             /* 2^28 a turn: r / 8 = r << 13 */
    if (b > a) t = (1 << 26) - t;
    if (re < 0) t = (1 << 27) - t;
    *turn = im < 0 ? -t : t;
  }
  /* sqrt(1 + r^2) = 1 + r^2 (0.5 - 0.0858 r^2) */
  t = (r * r) >> 12;
  t = (t * (2048 - ((t * 351) >> 12))) >> 12;                  /* Q12, 0 to 0.414 */
  return hi + (((hi >> 2) * t) >> 10);
}

/* keep the band, scaled (sh right; doubled is sh one less), and swap for the inverse */
static void sl_band(int32_t *z, int sh) {
  int k, half = 1 << (sh - 1);
  for (k = 0; k < SL_N; k++) {
    if (k < SL_BIN_LO || k > SL_BIN_HI) {
      z[2 * k] = z[2 * k + 1] = 0;
    } else {
      int32_t re = z[2 * k];
      z[2 * k] = (z[2 * k + 1] + half) >> sh;
      z[2 * k + 1] = (re + half) >> sh;
    }
    if ((k & 15) == 15) SL_YIELD();
  }
}

/* one pass: the signal given its own smoothed magnitude, then the band again */
static void sl_pass(sl_state *s) {
  int32_t *z = s->z, *m = s->mag;
  int i, p;
  for (i = 0; i < SL_N; i++) {
    int32_t t = z[2 * i];                           /* (swapped still, from the inverse) */
    z[2 * i] = z[2 * i + 1];
    z[2 * i + 1] = t;
    m[i] = sl_polar(z[2 * i], z[2 * i + 1], 0);
    if ((i & 3) == 3) SL_YIELD();
  }
  /* three circular means of 8, each centred half a sample to one side: mag8 holds them, moved
     back by 10 of their 10.5 samples */
  for (p = 0; p < 3; p++) {
    int32_t sum = 0, keep[8];
    for (i = 0; i < 8; i++) sum += keep[i] = m[SL_N - 8 + i];
    for (i = 0; i < SL_N; i++) {
      int32_t v = m[i];
      sum += v - keep[i & 7];
      keep[i & 7] = v;
      m[i] = (sum + 4) >> 3;
      if ((i & 15) == 15) SL_YIELD();
    }
  }
  for (i = 0; i < SL_N; i++) {
    int32_t re = z[2 * i], im = z[2 * i + 1], mg = sl_polar(re, im, 0), g;
    int32_t w = m[(i + 10) & (SL_N - 1)];
    g = mg ? (int32_t)(((uint32_t)w << 12) / (uint32_t)mg) : 0;     /* |z| g <= w << 12 < 2^31 */
    z[2 * i] = (re * g) >> 12;
    z[2 * i + 1] = (im * g) >> 12;
    if ((i & 3) == 3) SL_YIELD();
  }
  SL_FFT(z);
  sl_band(z, 7);
  SL_FFT(z);
}

/* the gain whose turn is nearest to want */
static uint32_t sl_near(const int32_t *inc, int32_t want) {
  uint32_t lo = 0, hi = SL_GAINS - 1u;
  while (hi - lo > 1u) {
    uint32_t mid = (lo + hi) >> 1;
    if (inc[mid] <= want) lo = mid;
    else hi = mid;
  }
  return want - inc[lo] <= inc[hi] - want ? lo : hi;
}

__attribute__((unused)) static void sl_init(sl_state *s, uint32_t iters, uint32_t drive) {
  uint8_t *b = (uint8_t *)s;
  uint32_t i;
  for (i = 0; i < sizeof *s; i++) b[i] = 0;
  for (i = 0; i < SL_GAINS; i++) {
    int32_t a = SL_HZ10[i / 4], e = i / 4 < 24u ? SL_HZ10[i / 4 + 1] : a;
    int32_t hz40 = 4 * a + (e - a) * (int32_t)(i & 3) - 40 * SL_DIAL_HZ;      /* Hz x 40 over the dial */
    s->inc[i] = hz40 * 838 + (hz40 * 861) / 1000;                 /* 2^28 / 8000 / 40 = 838.861 */
  }
  s->iters = iters > SL_ITERS_MAX ? SL_ITERS_MAX : iters;
  s->drive = drive;
  s->pk = SL_PK_MIN;
}

/* sin(pi i / 128), i = 0..64, Q15 (half steps of SL_SIN's quarter turn, odd ones the mean) */
static inline int32_t sl_hw(uint32_t i) {
  int32_t w = SL_SIN[i >> 1];
  if (i & 1u) w = (w + SL_SIN[(i >> 1) + 1u]) >> 1;
  return w;
}

__attribute__((unused)) static void sl_block(sl_state *s, const int16_t *pcm, uint8_t *out) {
  int32_t *z = s->z;
  uint32_t i, k;
  int32_t top = 0;
  for (i = 0; i < SL_HOP; i++) {                    /* 1. the analytic signal: 2^17 is full scale */
#ifdef SL_SQRT_WIN
    z[2 * i] = (s->in[i] >> 2) * sl_hw(i) >> 15;
    z[2 * i + 1] = 0;
    z[2 * (i + SL_HOP)] = (pcm[i] >> 2) * sl_hw(SL_HOP - i) >> 15;
#else
    z[2 * i] = s->in[i] >> 2;
    z[2 * i + 1] = 0;
    z[2 * (i + SL_HOP)] = pcm[i] >> 2;
#endif
    z[2 * (i + SL_HOP) + 1] = 0;
    s->in[i] = pcm[i];
    if ((i & 15u) == 15u) SL_YIELD();
  }
  SL_FFT(z);
  sl_band(z, 3);                                    /* 2 / 128 of it, x 8 */
  SL_FFT(z);
  for (k = 0; k < s->iters; k++) sl_pass(s);        /* 2. */

  s->ph[0] = s->ph[SL_HOP];
  s->ph[1] = s->ph[SL_HOP + 1];
  s->env[0] = s->env[SL_HOP];
  s->env[1] = s->env[SL_HOP + 1];
  for (i = 0; i < SL_HOP; i++) {                    /* 3. and 4. (z is im, re) */
    int32_t w = sl_hw(i), re, im;                   /* sin^2(pi i / 128), from sin(pi i / 128) */
#ifdef SL_SQRT_WIN
    int32_t w2 = sl_hw(SL_HOP - i) >> 2;            /* the tail's: cos(pi i / 128), Q13 */
    w >>= 2;                                        /* sin(pi i / 128), Q13 */
#else
    int32_t w2;
    w = (w * w) >> 17;                              /* Q13 */
    w2 = 8192 - w;
#endif
    re = s->ola[2 * i] + ((z[2 * i + 1] >> 2) * w >> 11);
    im = s->ola[2 * i + 1] + ((z[2 * i] >> 2) * w >> 11);
    s->ola[2 * i] = (z[2 * (i + SL_HOP) + 1] >> 2) * w2 >> 11;
    s->ola[2 * i + 1] = (z[2 * (i + SL_HOP)] >> 2) * w2 >> 11;
    s->env[i + 2] = sl_polar(re, im, &s->ph[i + 2]);
    if ((i & 3u) == 3u) SL_YIELD();
  }
  for (i = 0; i < SL_HOP; i++) {                    /* 5. write i is for sample i of ph */
    int32_t e = s->env[i];
    for (k = 0; k < 3u; k++) {
      int32_t *h = &s->hist[k][i & 7u];
      s->sum[k] += e - *h;
      *h = e;
      e = s->sum[k] >> 3;
    }
    if (e > top) top = e;
    if ((i & 7u) == 0u) {
      int32_t lev = e > 0 ? (int32_t)(((uint32_t)e << 12) / (uint32_t)s->pk) : 0;   /* Q12 of the peak */
      uint32_t q = (uint32_t)lev * s->drive;        /* Q15 */
      for (k = 0; k < sizeof SL_LADDER / sizeof *SL_LADDER - 1u && q < SL_LADDER[k].under; k++) {}
      out[i] = SL_LADDER[k].code;
      s->tx = sl_wrap(s->tx + s->inc[s->held]);
    } else {
      /* a write before the envelope's holds for two */
      uint32_t two = (i & 7u) == 7u;
      int32_t want = sl_wrap(s->ph[i + 1] - s->ph[i]) + sl_wrap(s->ph[i] - s->tx);
      if (two) want = (want + sl_wrap(s->ph[i + 2] - s->ph[i + 1])) >> 1;
      s->held = sl_near(s->inc, want);
      out[i] = (uint8_t)s->held;
      s->tx = sl_wrap(s->tx + s->inc[s->held]);
    }
    if ((i & 1u) == 1u) SL_YIELD();
  }
  s->pk -= s->pk >> SL_FALL;                              /* slowly down, at once up */
  if (s->pk < top) s->pk = top;
  if (s->pk < SL_PK_MIN) s->pk = SL_PK_MIN;
}
#endif
