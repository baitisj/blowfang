/* fstv_core.h: fast-scan amateur TV from the Mini's 2.4 GHz raw tap (docs/uv5rmini-fstv-plan.md,
 * phase 2). Pure C, int32 only, no libc: the radio's module (mod/fstv.c) and the host test
 * (mod/host/fstv_host.c) build the same code.
 *
 * The picture is tools/fstv_card.py's: 262-line progressive fields, a 63.5 us line (381 samples
 * of the tap's 6 MS/s), H-sync 0-4.7 us, active video 9.4-62.0 us as 128 pixels, broad V-sync
 * pulses on lines 4-6, the picture on lines 20-259 (each of 120 rows on two lines). AM is
 * negative (sync tip the strongest carrier, white the weakest), narrowband FM puts sync tip
 * lowest in frequency.
 *
 * The receiver's LO sits FV_IF (1.5 MHz) under the carrier, so the picture (+-1.25 MHz) lies at
 * +0.25..+2.75 MHz and its mirror (the tap's I/Q are only ~3 dB apart at zero IF, run
 * mini-13cm-man-b) at -0.25..-2.75 MHz: they never overlap. The front end turns the samples a
 * quarter of a cycle back each (multiplies by (-j)^n: the carrier to 0 Hz, no multiplies), low-
 * passes I and Q with a 31-tap half-band filter (pass +-1.25 MHz, 39 dB down from 1.75 MHz: the
 * mirror and the LO's own DC leak go) and keeps every second sample: 3 MS/s, 190.5 a line.
 * AM is the envelope (alpha max plus beta min); FM the angle between successive outputs.
 *
 * Sync works on a whole burst at once: the envelope folded over the line period (every line of
 * the burst added into one 190-sample profile) puts the H-sync where the profile's 4.7 us box is
 * largest, robust far below the signal-to-noise where single pulses could be sliced. The sync
 * tip and blanking levels come from that profile; lines whose first half stays at sync tip are
 * the V-sync's broad pulses and number the burst's lines. Each line's pixels are then read at
 * the folded line positions (the Pluto's and the Mini's crystals agree to some 50 ppm, 0.1 us
 * over a 32-line burst).
 * SPDX-License-Identifier: MIT */
#ifndef FSTV_CORE_H
#define FSTV_CORE_H
#include <stdint.h>

#define FV_FS 6000000                    /* the tap */
#define FV_IF 1500000                    /* the carrier above the LO: fs/4 */
#define FV_TAPS 31
#define FV_HALF 15
#define FV_LINE_H 381                    /* a line in tap samples (= half samples at 3 MS/s) */
#define FV_LINES 262
#define FV_W 128
#define FV_H 120
#define FV_FIRST 20                      /* the field's first and last picture lines (1-based) */
#define FV_LAST 259
#define FV_PROF 191                      /* folded profile: 3 MS/s samples a line, rounded up */
#define FV_SYNC_N 14                     /* 4.7 us at 3 MS/s */
#define FV_Q 256                         /* positions in 1/256 of a 3 MS/s sample */
#define FV_LINE_Q (FV_LINE_H * FV_Q / 2) /* 48768 */
#define FV_ACT_Q 7219                    /* 9.4 us x 3 MS/s x 256: sync edge to the first pixel */
#define FV_ACT_LEN_Q 40397               /* 52.6 us x 3 MS/s x 256: the 128 pixels */
#define FV_MAX_LINES 64                  /* lines a burst may hold, for the per-line table */
#define FV_Z10_MIN 60
#ifndef FV_COH_SH
#define FV_COH_SH 3                      /* FV_AMC's phase smoothing: 2^3 samples (2.7 us) */
#endif                    /* a sync this many deviations (x10) over the noise is real */

enum {
  FV_AM = 0,
  FV_FM = 1,
  FV_AMC = 2,                            /* AM detected coherently: on the carrier's own phase */
};

/* the half-band's taps (Kaiser beta 4, Q15, sum 32768): the centre, then offsets 1, 3, .. 15 */
static const int32_t fv_c0 = 16398;
static const int32_t fv_hb[8] = {
    10359,
    -3245,
    1715,
    -1005,
    590,
    -328,
    161,
    -62,
};

static inline int32_t fv_i(uint32_t w) { return (int32_t)(int16_t)(w & 0xFFFFu); }
static inline int32_t fv_q(uint32_t w) { return (int32_t)(int16_t)(w >> 16); }
static inline uint32_t fv_pack(int32_t i, int32_t q) {
  if (i > 32767) i = 32767;
  if (i < -32768) i = -32768;
  if (q > 32767) q = 32767;
  if (q < -32768) q = -32768;
  return (uint32_t)(uint16_t)i | (uint32_t)(uint16_t)q << 16;
}
static inline int32_t fv_abs(int32_t v) { return v < 0 ? -v : v; }

/* The tap writes a burst backwards in time: the last sample at the buffer's start (run
 * mini-13cm-vid-n: a card black on the left, white on the right came out mirrored, while the
 * Pluto's own receiver saw it the right way round; the long "ramp" after each H-sync and the
 * grey bars' inversion in runs h-l were the mirrored picture). Read forwards, the frequencies
 * are mirrored too, so the tap's carrier at +FV_IF is really at -FV_IF: the word's halves are Q
 * and I (or Q's sign is turned), which mirrors them back. fv_reverse puts the burst in time
 * order and conjugates it, so the carrier stays at +FV_IF for the front end. */
static void fv_reverse(uint32_t *w, int n) {
  for (int a = 0, b = n - 1; a <= b; a++, b--) {
    uint32_t x = w[a], y = w[b];
    w[a] = fv_pack(fv_i(y), -fv_q(y));
    w[b] = fv_pack(fv_i(x), -fv_q(x));
  }
}

/* atan2 in 1/4096 of a half turn (-4096..4096 = -pi..pi): atan t ~ pi/4 t + 0.273 t (1 - t),
   under 0.3 degrees off */
__attribute__((unused)) static int32_t fv_atan_q(int32_t t) {    /* t in Q12, 0..4096 -> 0..1024 (an eighth turn) */
  return (t >> 2) + (int32_t)(((int64_t)356 * t * (4096 - t)) >> 24);
}
__attribute__((unused)) static int32_t fv_atan2(int32_t y, int32_t x) {
  int32_t ax = fv_abs(x), ay = fv_abs(y), a;
  if (!ax && !ay) return 0;
  if (ax >= ay) a = fv_atan_q((int32_t)(((int64_t)ay << 12) / ax));
  else a = 2048 - fv_atan_q((int32_t)(((int64_t)ax << 12) / ay));
  if (x < 0) a = 4096 - a;
  return y < 0 ? -a : a;
}

/* The front end, in place: nw raw words (I low 16 bits, Q high) -> env (3 MS/s, uint16, larger
 * toward sync tip), written over the start of the same buffer. Returns the samples made:
 * (nw - FV_TAPS) / 2 + 1. env[m] is centred on word 2m + FV_HALF. */
__attribute__((unused)) static int fv_front(uint32_t *w, int nw, int mode) {
  uint16_t *env = (uint16_t *)w;
  int32_t si = 0, sq = 0, mi, mq, n_out, pi = 0, pq = 0;
  int n;
  if (nw < FV_TAPS + 2) return 0;
  for (n = 0; n < nw; n++) si += fv_i(w[n]), sq += fv_q(w[n]);
  mi = si / nw;
  mq = sq / nw;
  for (n = 0; n < nw; n++) {             /* DC off, then a quarter turn back a sample */
    int32_t i = fv_i(w[n]) - mi, q = fv_q(w[n]) - mq, a, b;
    switch (n & 3) {
      case 0: a = i, b = q; break;
      case 1: a = q, b = -i; break;
      case 2: a = -i, b = -q; break;
      default: a = -q, b = i; break;
    }
    w[n] = fv_pack(a, b);
  }
  n_out = (nw - FV_TAPS) / 2 + 1;
  int32_t ci = 0, cq = 0, ui = 1 << 14, uq = 0;   /* the carrier's phasor (x 2^5) and its unit (Q14) */
  for (int m = 0; m < n_out; m++) {
    const uint32_t *c = w + 2 * m + FV_HALF;
    int32_t oi = fv_c0 * fv_i(c[0]), oq = fv_c0 * fv_q(c[0]);
    for (int k = 0; k < 8; k++) {
      uint32_t lo = c[-(2 * k + 1)], hi = c[2 * k + 1];
      oi += fv_hb[k] * (fv_i(lo) + fv_i(hi));
      oq += fv_hb[k] * (fv_q(lo) + fv_q(hi));
    }
    oi >>= 11;                           /* Q15 -> 4 bits more than the input */
    oq >>= 11;
    if (mode == FV_FM) {                 /* minus the angle turned since the last output */
      int32_t cr = (int32_t)(((int64_t)pi * oq - (int64_t)pq * oi) >> 8);
      int32_t dt = (int32_t)(((int64_t)pi * oi + (int64_t)pq * oq) >> 8);
      int32_t d = m ? fv_atan2(cr, dt) : 0;
      int32_t v = 32768 - 6 * d;         /* +-1.25 MHz at 3 MS/s = +-3413: +-20480 */
      env[m] = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
      pi = oi;
      pq = oq;
    } else if (mode == FV_AMC) {
      /* the carrier is a clean line: its phase from the output itself, smoothed over ~32 samples
         (11 us), and the output projected on it. Linear in the carrier's amplitude with half the
         noise, where the envelope at ~0 dB CNR is mostly the noise's own (noise bias, small-
         signal suppression): averaging over fields then works as it should */
      ci += oi - (ci >> FV_COH_SH);
      cq += oq - (cq >> FV_COH_SH);
      if (!(m & 3)) {
        int32_t ai = fv_abs(ci), aq = fv_abs(cq);
        int32_t mag = ai > aq ? ai + ((3 * aq) >> 3) : aq + ((3 * ai) >> 3);
        if (mag > 0) {
          ui = (int32_t)(((int64_t)ci << 14) / mag);
          uq = (int32_t)(((int64_t)cq << 14) / mag);
        }
      }
      int32_t v = (int32_t)((((int64_t)oi * ui + (int64_t)oq * uq) >> 14)) + 16384;
      env[m] = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
    } else {
      int32_t ai = fv_abs(oi), aq = fv_abs(oq);
      int32_t v = ai > aq ? ai + ((3 * aq) >> 3) : aq + ((3 * ai) >> 3);
      env[m] = (uint16_t)(v > 65535 ? 65535 : v);
    }
  }
  return n_out;
}

/* the carrier at k x 250 kHz (k -11..11) instead of fs/4: the samples turned back by a table
   (24 steps a turn), then fv_front's filter as if at fs/4. For trying other offsets from the LO */
static const int16_t fv_cos24[24] = {
    16384,
    15826,
    14189,
    11585,
    8192,
    4240,
    0,
    -4240,
    -8192,
    -11585,
    -14189,
    -15826,
    -16384,
    -15826,
    -14189,
    -11585,
    -8192,
    -4240,
    0,
    4240,
    8192,
    11585,
    14189,
    15826,
};
__attribute__((unused)) static void fv_retune(uint32_t *w, int nw, int k) {
  /* turn back by k x 250 kHz, then forward by 1.5 MHz (6 steps): the carrier lands at fs/4 */
  int step = (6 - k) % 24;
  if (step < 0) step += 24;
  for (int n = 0, ph = 0; n < nw; n++, ph = (ph + step) % 24) {
    int32_t i = fv_i(w[n]), q = fv_q(w[n]);
    int32_t c = fv_cos24[ph], sn = fv_cos24[(ph + 18) % 24];   /* sin = cos(x - 90 deg) */
    w[n] = fv_pack((i * c - q * sn) >> 14, (i * sn + q * c) >> 14);
  }
}

typedef struct {
  int32_t edge_q;                        /* the first line's sync edge, 1/256 sample (may be < 0) */
  int32_t tip, blank;                    /* levels, env units */
  int32_t noise;                         /* the back porch's mean deviation a sample, env units */
  int32_t lines;                         /* whole lines in the burst from edge_q */
  int32_t vline;                         /* the burst line that is the field's line 4, or -1 */
  int32_t snr10;                         /* (tip - blank) / noise, x10: a single sample's */
  int32_t z10;                           /* the folded sync's standing over the noise, x10 */
  int32_t ok;                            /* 1: a sync stood out of the profile */
  uint8_t broad[FV_MAX_LINES];           /* each line's first half at sync tip (V-sync) */
} fv_sync_t;

static inline int32_t fv_at(const uint16_t *env, int n, int32_t q) {   /* linear, q in 1/256 */
  int32_t i = q >> 8, f = q & 255;
  if (i < 0) return env[0];
  if (i >= n - 1) return env[n - 1];
  return (env[i] * (256 - f) + env[i + 1] * f) >> 8;
}

/* the folded profile, its sync, levels and V-sync (prof: FV_PROF words of scratch) */
__attribute__((unused)) static void fv_sync(const uint16_t *env, int n, fv_sync_t *s, uint32_t *prof) {
  int lines = 0, k, best = 0;
  uint32_t box = 0, bmax = 0;
  for (k = 0; k < FV_PROF; k++) prof[k] = 0;
  for (int i = 0;; i++) {                /* line i at i x 190.5 samples */
    int st = (i * FV_LINE_H) >> 1;
    if (st + FV_PROF + 1 > n) break;
    if (i & 1)                           /* odd lines start half a sample later: the mean of two */
      for (k = 0; k < FV_PROF; k++) prof[k] += ((uint32_t)env[st + k] + env[st + k + 1] + 1u) >> 1;
    else
      for (k = 0; k < FV_PROF; k++) prof[k] += env[st + k];
    lines++;
  }
  s->ok = 0;
  s->vline = -1;
  s->lines = 0;
  if (lines < 2) return;
  for (k = 0; k < FV_SYNC_N; k++) box += prof[k];
  for (k = 0; k < FV_PROF - 1; k++) {    /* the 4.7 us box's best start (circular over a line) */
    if (box > bmax) bmax = box, best = k;
    box += prof[(k + FV_SYNC_N) % (FV_PROF - 1)];
    box -= prof[k];
  }
  {
    int32_t tip = (int32_t)(bmax / FV_SYNC_N / (uint32_t)lines), blank = 0, half, e;
    for (k = 17; k < 25; k++) blank += (int32_t)prof[(best + k) % (FV_PROF - 1)];
    blank /= 8 * lines;
    s->tip = tip;
    s->blank = blank;
    half = (tip + blank) / 2 * lines;
    /* the edge: where the profile rises through halfway, searched back from the box's start */
    e = best * FV_Q;
    for (k = 0; k < 6; k++) {
      int a = (best - k - 1 + FV_PROF - 1) % (FV_PROF - 1), b = (best - k + FV_PROF - 1) % (FV_PROF - 1);
      int32_t pa = (int32_t)prof[a], pb = (int32_t)prof[b];
      if (pa < half && pb >= half) {
        e = (best - k - 1) * FV_Q + (pb > pa ? (half - pa) * FV_Q / (pb - pa) : 0);
        break;
      }
    }
    s->edge_q = e;
  }
  {
    int32_t dev = 0, cnt = 0, thr = (s->tip + s->blank) / 2;
    int32_t nl = 0;
    for (int i = -1; i < FV_MAX_LINES; i++) {
      int32_t base = s->edge_q + i * FV_LINE_Q;
      int32_t a = base + 17 * FV_Q, b = base + 25 * FV_Q, m = 0;
      if (base + 60 * FV_Q < 0) continue;
      if (((base + FV_LINE_Q) >> 8) >= n) break;
      if (i >= 0) nl = i + 1;
      /* the first half line's middle: sync tip on a broad pulse, blanking or picture else */
      for (int32_t q = base + 45 * FV_Q; q < base + 75 * FV_Q; q += FV_Q) m += fv_at(env, n, q);
      if (i >= 0) s->broad[i] = (uint8_t)(base + 45 * FV_Q >= 0 && m / 30 > thr);
      if (a >= 0 && !(i >= 0 && s->broad[i]))        /* the back porch's noise (not on a broad pulse) */
        for (int32_t q = a; q < b; q += FV_Q) dev += fv_abs((int32_t)env[q >> 8] - s->blank), cnt++;
    }
    s->lines = nl;
    s->noise = cnt ? dev / cnt : 0;
    if (s->noise < 1) s->noise = 1;
    s->snr10 = 10 * (s->tip - s->blank) / s->noise;
    for (int i = 0; i < nl; i++) {
      if (!s->broad[i] || (i && s->broad[i - 1])) continue;
      if ((i + 1 < nl && !s->broad[i + 1])) continue;          /* broad pulses come in threes */
      s->vline = i;
      break;
    }
    /* the sync box's standing in the profile: its excess over the blanking, against the noise of
       a sum of FV_SYNC_N x lines samples (mean deviation x 5/4 ~ the deviation) */
    {
      int32_t sd = s->noise * 5 / 4, m = FV_SYNC_N * lines, r = 1;
      while ((r + 1) * (r + 1) <= m) r++;                     /* sqrt(m) */
      s->z10 = 10 * (s->tip - s->blank) * r / (sd < 1 ? 1 : sd);
    }
    s->ok = s->tip > s->blank && s->z10 >= FV_Z10_MIN;
  }
}

/* the field line (1..262) of burst line i, given the burst's V-sync (or a known first line) */
static inline int32_t fv_field_line(const fv_sync_t *s, int32_t i, int32_t first_line) {
  int32_t ln = s->vline >= 0 ? i - s->vline + 4 : i + first_line;
  while (ln > FV_LINES) ln -= FV_LINES;
  while (ln < 1) ln += FV_LINES;
  return ln;
}

/* burst line i's 128 pixels, grey 0 (black) .. 255 (white) */
__attribute__((unused)) static void fv_pixels(const uint16_t *env, int n, const fv_sync_t *s, int32_t i, uint8_t *px) {
  int32_t base = s->edge_q + i * FV_LINE_Q + FV_ACT_Q;
  int32_t span = s->tip - s->blank;
  int32_t black = s->blank - span / 5;   /* black 0.70, blanking 0.75, tip 1.00, white 0.15 */
  int32_t range = 11 * span / 5;
  if (range < 1) range = 1;
  for (int p = 0; p < FV_W; p++) {
    int32_t q = base + (int32_t)(((int64_t)(2 * p + 1) * FV_ACT_LEN_Q) / (2 * FV_W));
    int32_t v = (fv_at(env, n, q - 80) + fv_at(env, n, q + 80)) >> 1;   /* a pixel's width, smoothed */
    int32_t g = (black - v) * 255 / range;
    px[p] = (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g);
  }
}

/* a field line's 128 pixels unclipped, for a weak picture: blanking minus the envelope, x4
   (larger = whiter), so noise averages out over fields instead of piling up at black. Clipping
   each field to 0..255 first (fv_pixels) buried a picture at ~0 dB CNR (bench run mini-13cm-vid-e:
   two thirds of the pixels at 0) */
__attribute__((unused)) static void fv_raw(const uint16_t *env, int n, const fv_sync_t *s, int32_t i, int16_t *x) {
  int32_t base = s->edge_q + i * FV_LINE_Q + FV_ACT_Q;
  for (int p = 0; p < FV_W; p++) {
    int32_t q = base + (int32_t)(((int64_t)(2 * p + 1) * FV_ACT_LEN_Q) / (2 * FV_W));
    int32_t v = (fv_at(env, n, q - 80) + fv_at(env, n, q + 80)) >> 1;
    int32_t g = (s->blank - v) * 4;
    x[p] = (int16_t)(g < -32767 ? -32767 : g > 32767 ? 32767 : g);
  }
}

/* acc = acc + (x - acc) / 2^k, a row of fv_raw pixels integrated over fields */
__attribute__((unused)) static void fv_acc(int16_t *acc, const int16_t *x, int k) {
  for (int p = 0; p < FV_W; p++) {
    int32_t a = acc[p];
    a += (x[p] - a + ((1 << k) >> 1)) >> k;
    acc[p] = (int16_t)a;
  }
}

/* the display's grey for integrated pixels: mean - 2 sd .. mean + 2 sd of what the rows hold
   (rows with nothing yet left out: their first pixel is -32768) */
__attribute__((unused)) static void fv_levels(const int16_t *acc, int n, int32_t *lo, int32_t *hi) {
  int64_t s1 = 0, s2 = 0;
  int32_t c = 0;
  for (int i = 0; i < n; i += FV_W) {
    if (acc[i] == -32768) continue;
    for (int p = 0; p < FV_W; p++) s1 += acc[i + p], s2 += (int64_t)acc[i + p] * acc[i + p], c++;
  }
  if (!c) {
    *lo = 0, *hi = 1;
    return;
  }
  int32_t m = (int32_t)(s1 / c);
  int64_t var = s2 / c - (int64_t)m * m;
  int32_t sd = 1;
  while ((int64_t)sd * sd < var) sd++;
  *lo = m - 2 * sd;
  *hi = m + 2 * sd;
}

__attribute__((unused)) static uint8_t fv_grey(int32_t x, int32_t lo, int32_t hi) {
  int32_t g = (x - lo) * 255 / (hi > lo ? hi - lo : 1);
  return (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g);
}

/* a picture row integrated over fields: row = (row x (2^k - 1) + px) / 2^k (k 0: replaced) */
__attribute__((unused)) static void fv_blend(uint8_t *row, const uint8_t *px, int k) {
  for (int p = 0; p < FV_W; p++) {
    int32_t acc = (int32_t)row[p] * ((1 << k) - 1) + px[p];
    row[p] = (uint8_t)((acc + ((1 << k) >> 1)) >> k);
  }
}
#endif
