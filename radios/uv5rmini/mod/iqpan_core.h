/* iqpan_core.h: the arithmetic of SURF's I/Q panadapter (mod/surf.c -D SURF_IQ=1), with no
 * hardware in it, so the PC tests it as it is (mod/host/iqpan_host.c).
 *
 * The AC695N's FM receiver gives complex baseband I/Q (FM HF_CON1 bit 1, run mini-fmcorner-a):
 * halves of 512 interleaved I, Q signed 32-bit words at ~601.6 kS/s. A half is one 512-point
 * FFT, 1,175 Hz a bin, +-300 kHz around the tuning. Here:
 *   - iq_prep: a DC the caller learnt taken out (its own means given back), a Hann window, and a
 *     power-of-two scale that puts the block's peak near 2^14 (the shift is kept, so levels
 *     still compare between blocks);
 *   - iq_fft_sw: a plain radix-2 FFT in int32, unscaled (512 x 2^14 < 2^24), with Q15
 *     twiddles multiplied in two halves so no product passes 2^31 (no 64-bit arithmetic: the
 *     pi32v2 compiler's 64-bit faults, README "Compiler faults"). It is the reference the
 *     chip's FFT block is checked against at start (mod/hw_fft.h), and the fallback;
 *   - iq_db8: |X| (the larger part plus 3/8 of the smaller, within 0.7 dB) in eighths of a dB;
 *   - the rows of the screen: a span is NR rows, each the strongest bin it covers. A span up
 *     to +-300 kHz is one tuning; a wider one is several tunings 400 kHz apart, each giving the
 *     rows within +-200 kHz of it (the flat part of our wide channel filter).
 * The sign: with the tuning below a carrier, the carrier is at a positive frequency, bin k
 * (k < 256) or k - 512 (run mini-fmiqsweep-a).
 * SPDX-License-Identifier: MIT */
#ifndef IQPAN_CORE_H
#define IQPAN_CORE_H
#include <stdint.h>

#ifndef IQ_POLL
#define IQ_POLL() ((void)0)     /* (a caller's look at something time-critical, every 32 points: audio) */
#endif
#define IQ_N 512                /* complex points a half, and so the FFT's size */
#define IQ_LOG2 9
#ifndef IQ_FS_HZ
#define IQ_FS_HZ 601600u        /* the stream's rate (the discriminator's, run mini-fmcf-a) */
#endif
#define IQ_FS_FAST_HZ 752000u   /* ADC_CON bits 3-2 = 00: the same IF, x1.25 (run mini-fmrange4-a) */
static uint32_t iq_fs_hz = IQ_FS_HZ;   /* the rate now (iq_set_fs) */
#define IQ_PEAK 16384           /* iq_prep scales a block's largest part to this or under */

/* ---- sines: Q15, sin(2 pi k / 1024), built at start (a Taylor series, ~1 LSB) ---- */
static int16_t iq_sin_q[257];   /* k = 0 .. 256, a quarter wave */

static void iq_tables(void) {
  for (uint32_t k = 0; k <= 256u; k++) {
    uint32_t x = (k * 205887u + 512u) >> 10;          /* 2 pi k / 1024 in Q15 (205887 = 2 pi 2^15) */
    uint32_t x2 = (x * x) >> 15, a, s;
    a = 32768u - x2 / 72u;
    a = 32768u - ((x2 * a) >> 15) / 42u;
    a = 32768u - ((x2 * a) >> 15) / 20u;
    a = 32768u - ((x2 * a) >> 15) / 6u;
    s = (x * a) >> 15;
    iq_sin_q[k] = (int16_t)(s > 32767u ? 32767u : s);
  }
}

/* sin(2 pi k / 1024), any k */
static int32_t iq_sin(uint32_t k) {
  k &= 1023u;
  if (k <= 256u) return iq_sin_q[k];
  if (k <= 512u) return iq_sin_q[512u - k];
  if (k <= 768u) return -iq_sin_q[k - 512u];
  return -iq_sin_q[1024u - k];
}
static int32_t iq_cos(uint32_t k) { return iq_sin(k + 256u); }

/* a * w / 2^15 for |a| < 2^30 and |w| <= 2^15, with no product past 2^31 */
static int32_t iq_mulq15(int32_t a, int32_t w) {
  int32_t hi = a >> 15, lo = a & 0x7FFF;
  return hi * w + ((lo * w) >> 15);
}

/* ---- a block: DC out, the window, the scale ---- */
static int32_t iq_absmax(const int32_t *x, int n) {
  int32_t m = 0;
  for (int i = 0; i < n; i++) {
    int32_t v = x[i] < 0 ? -x[i] : x[i];
    if (v > m) m = v;
  }
  return m;
}

/* src: IQ_N interleaved I, Q words as the receiver gives them; dst (may be src): the same,
 * ready for the FFT. dci, dcq are taken off every word first (a DC the caller has learnt; the
 * receiver mixes to baseband digitally, so it may well have none); *mi, *mq get this block's
 * own means. Returns the shift that was applied (dst = (src - dc) * 2^shift * window), so a
 * level from this block in dB is 20 log10 |X| - 6.02 shift. Words are clipped to +-2^22. */
static int32_t iq_clip(int32_t v) { return v > 0x3FFFFF ? 0x3FFFFF : v < -0x3FFFFF ? -0x3FFFFF : v; }

__attribute__((noinline)) static int iq_prep(const int32_t *src, int32_t *dst, int32_t dci, int32_t dcq,
                                             int32_t *mi, int32_t *mq) {
  int32_t si = 0, sq = 0, m;
  int sh = 0;
  for (int n = 0; n < IQ_N; n++) {   /* (the sums of words clipped to 2^21: 512 x 2^21 = 2^30) */
    if ((n & 31) == 31) IQ_POLL();
    int32_t a = iq_clip(src[2 * n]), b = iq_clip(src[2 * n + 1]);
    int32_t ca = a > 0x1FFFFF ? 0x1FFFFF : a < -0x1FFFFF ? -0x1FFFFF : a;
    int32_t cb = b > 0x1FFFFF ? 0x1FFFFF : b < -0x1FFFFF ? -0x1FFFFF : b;
    si += ca;
    sq += cb;
    dst[2 * n] = iq_clip(a - dci);
    dst[2 * n + 1] = iq_clip(b - dcq);
  }
  *mi = si / IQ_N;
  *mq = sq / IQ_N;
  m = iq_absmax(dst, 2 * IQ_N);
  if (m == 0) return 0;
  while (m >= IQ_PEAK) m >>= 1, sh--;
  while (m < IQ_PEAK / 2) m <<= 1, sh++;
  for (int n = 0; n < IQ_N; n++) {
    /* the Hann window sin^2(pi n / N) = sin(2 pi n / 1024)^2 for N = 512 */
    int32_t s = iq_sin((uint32_t)n), w = (s * s) >> 15;
    if ((n & 31) == 31) IQ_POLL();
    for (int c = 0; c < 2; c++) {
      int32_t v = dst[2 * n + c];
      v = sh >= 0 ? v * (1 << sh) : v >> -sh;
      dst[2 * n + c] = (v * w) >> 15;
    }
  }
  return sh;
}

/* ---- the software FFT: in place, forward (X[k] = sum x[n] e^(-2 pi i k n / N)), unscaled ---- */
static uint16_t iq_rev(uint16_t k) {
  uint16_t r = 0;
  for (int b = 0; b < IQ_LOG2; b++) r = (uint16_t)(r << 1 | ((k >> b) & 1u));
  return r;
}

__attribute__((noinline)) static void iq_fft_sw(int32_t *x) {
  for (uint16_t i = 0; i < IQ_N; i++) {
    uint16_t j = iq_rev(i);
    if (j > i) {
      int32_t t0 = x[2 * i], t1 = x[2 * i + 1];
      x[2 * i] = x[2 * j];
      x[2 * i + 1] = x[2 * j + 1];
      x[2 * j] = t0;
      x[2 * j + 1] = t1;
    }
  }
  for (int len = 2; len <= IQ_N; len <<= 1) {
    int half = len >> 1;
    uint32_t step = 1024u / (uint32_t)len;            /* the twiddle's step in the 1024 table */
    for (int k = 0; k < half; k++) {
      int32_t wr = iq_cos(step * (uint32_t)k), wi = -iq_sin(step * (uint32_t)k);
      for (int s = 0; s < IQ_N; s += len) {
        int32_t *a = x + 2 * (s + k), *b = x + 2 * (s + k + half);
        int32_t tr = iq_mulq15(b[0], wr) - iq_mulq15(b[1], wi);
        int32_t ti = iq_mulq15(b[0], wi) + iq_mulq15(b[1], wr);
        b[0] = a[0] - tr;
        b[1] = a[1] - ti;
        a[0] += tr;
        a[1] += ti;
      }
    }
  }
}

/* ---- levels: eighths of a dB ---- */
static int iq_clz(uint32_t v) {
  int n = 0;
  if (!v) return 32;
  if (!(v & 0xFFFF0000u)) n += 16, v <<= 16;
  if (!(v & 0xFF000000u)) n += 8, v <<= 8;
  if (!(v & 0xF0000000u)) n += 4, v <<= 4;
  if (!(v & 0xC0000000u)) n += 2, v <<= 2;
  if (!(v & 0x80000000u)) n += 1;
  return n;
}

/* 256 log2 m, m >= 1 (to ~1/256 of a bit: 0.02 dB) */
static int32_t iq_log2q8(uint32_t m) {
  static const uint8_t FR[32] = {
      0,
      11,
      22,
      33,
      44,
      54,
      63,
      73,
      82,
      92,
      100,
      109,
      118,
      126,
      134,
      142,
      150,
      157,
      165,
      172,
      179,
      186,
      193,
      200,
      207,
      213,
      220,
      226,
      232,
      238,
      244,
      250,
  };
  int e;
  uint32_t f;
  if (m < 1u) m = 1u;
  e = 31 - iq_clz(m);
  f = e >= 5 ? (m >> (e - 5)) & 31u : (m << (5 - e)) & 31u;
  return (int32_t)e * 256 + FR[f];
}

/* |re + i im| in eighths of a dB (20 log10), minus 6.02 dB a step of shift */
static int16_t iq_db8(int32_t re, int32_t im, int shift) {
  uint32_t a = (uint32_t)(re < 0 ? -re : re), b = (uint32_t)(im < 0 ? -im : im), m;
  if (a < b) m = a, a = b, b = m;
  m = a + (b >> 2) + (b >> 3);                        /* within -0.0/+0.7 dB of |z| */
  return (int16_t)(((iq_log2q8(m) - 256 * shift) * 12330) >> 16);   /* 6.0206 x 8 / 256 = 12330 / 65536 */
}

/* ---- spans ---- */
#ifndef IQ_NR
#define IQ_NR 85                /* rows on the screen (odd: the middle row is the tuning) */
#endif
#define IQ_MID (IQ_NR / 2)
#define IQ_CHUNK_HZ 400000      /* a wide span's tunings: this far apart, each +-200 kHz */
typedef struct {
  int32_t row_hz;               /* a row's width */
  uint8_t tunes;                /* 1: one tuning, +-300 kHz at most; else 400 kHz apart */
  const char *name;
} iq_span_t;
static iq_span_t IQ_SPANS[] = {   /* (the third follows the rate: iq_set_fs) */
    {1175, 1, "+-50K"},
    {2350, 1, "+-100K"},
    {7050, 1, "+-300K"},
    {23530, 5, "+-1M"},
    {47060, 10, "+-2M"},
};
#define IQ_NSPANS ((int)(sizeof IQ_SPANS / sizeof IQ_SPANS[0]))

/* tuning t of a span, as an offset from the middle (Hz) */
/* the stream's rate: 601.6 or 752 kS/s; the widest one-tuning span follows it (+-300K, +-370K) */
static void iq_set_fs(uint32_t fs) {
  iq_fs_hz = fs;
  IQ_SPANS[2].row_hz = fs > IQ_FS_HZ ? 8700 : 7050;
  IQ_SPANS[2].name = fs > IQ_FS_HZ ? "+-370K" : "+-300K";
}

static int32_t iq_tune_off(const iq_span_t *sp, int t) {
  return sp->tunes <= 1 ? 0 : (2 * t - (sp->tunes - 1)) * (IQ_CHUNK_HZ / 2);
}

/* the FFT's bin (0 .. N-1) of an offset from the tuning (Hz) */
static int iq_bin(int32_t off_hz) {
  int32_t b = (off_hz * 64 + (off_hz >= 0 ? 1 : -1) * (int32_t)(iq_fs_hz / 16u)) / (int32_t)(iq_fs_hz / 8u);  /* round(off / (fs / 512)) */
  return (int)(b & (IQ_N - 1));
}

/* the rows tuning t of span sp fills from one spectrum db (N bins, eighths of a dB): each row
 * the strongest bin in it; rows outside this tuning's share are left as they are */
static void iq_rows(const iq_span_t *sp, int t, const int16_t *db, int16_t *row) {
  int32_t toff = iq_tune_off(sp, t), lim = sp->tunes <= 1 ? (int32_t)(iq_fs_hz / 2u) - 1175 : IQ_CHUNK_HZ / 2;
  for (int r = 0; r < IQ_NR; r++) {
    int32_t lo = (r - IQ_MID) * sp->row_hz - sp->row_hz / 2 - toff, hi = lo + sp->row_hz;
    int16_t best = -32768;
    int kb, ke;
    if ((r & 7) == 7) IQ_POLL();
    if (sp->tunes > 1 && (lo + sp->row_hz / 2 < -lim || lo + sp->row_hz / 2 >= lim)) continue;
    if (lo < -lim) lo = -lim;
    if (hi > lim) hi = lim;
    if (hi <= lo) continue;
    kb = iq_bin(lo);
    ke = iq_bin(hi - 1);
    for (int k = kb;; k = (k + 1) & (IQ_N - 1)) {
      if (db[k] > best) best = db[k];
      if (k == ke) break;
    }
    row[r] = best;
  }
}

/* the floor of a set of rows: the quarter-way value (a histogram, eighths of a dB, 1 dB bins) */
static int16_t iq_floor(const int16_t *row, int n) {
  static uint16_t h[160];
  int lo = 32767, i, want = n / 4, c = 0;
  for (i = 0; i < n; i++)
    if (row[i] > -32768 && row[i] < lo) lo = row[i];
  if (lo == 32767) return 0;
  for (i = 0; i < 160; i++) h[i] = 0;
  for (i = 0; i < n; i++) {
    int b;
    if (row[i] == -32768) continue;
    b = (row[i] - lo) / 8;
    if (b > 159) b = 159;
    h[b]++;
  }
  for (i = 0; i < 160; i++) {
    c += h[i];
    if (c > want) break;
  }
  return (int16_t)(lo + 8 * i + 4);
}

/* a waterfall colour for d dB over the floor (0 .. 48): black, blue, cyan, green, yellow,
   red, white */
static uint16_t iq_heat(int d) {
  static const uint8_t K[7][3] = {
      {0, 0, 0},
      {0, 0, 24},
      {0, 40, 31},
      {0, 60, 0},
      {31, 63, 0},
      {31, 0, 0},
      {31, 63, 31},
  };
  int s, f, r, g, b;
  if (d <= 0) return 0;
  if (d >= 48) return 0xFFFFu;
  s = d / 8;
  f = d % 8;
  r = K[s][0] + (K[s + 1][0] - K[s][0]) * f / 8;
  g = K[s][1] + (K[s + 1][1] - K[s][1]) * f / 8;
  b = K[s][2] + (K[s + 1][2] - K[s][2]) * f / 8;
  return (uint16_t)(r << 11 | g << 5 | b);
}
#endif
