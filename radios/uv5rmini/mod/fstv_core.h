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
#ifndef FV_SYNC_STEP
#define FV_SYNC_STEP 1                   /* fold every line, or (2) the even ones only: half the work, z / 1.4 */
#endif
#ifndef FV_COH_SH
#define FV_COH_SH 3                      /* FV_AMC's phase smoothing: 2^3 samples (2.7 us) */
#endif                    /* a sync this many deviations (x10) over the noise is real */

enum {
  FV_AM = 0,
  FV_FM = 1,
  FV_AMC = 2,                            /* AM detected coherently: on the carrier's own phase */
  FV_AMF = 3,                            /* FV_AMC's sense, fast: fv_front_fast */
  FV_AMFR = 4,                           /* FV_AMF on a burst as the tap wrote it: fv_reverse's work done on the way */
  FV_AMFX = 5,                           /* FV_AMFR with the projection and a shorter half-band in one pass (fv_front_fuse) */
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
#ifndef FV_SMALL
#define FV_SMALL                         /* a module built for speed marks the once-a-burst code small with it */
#endif
__attribute__((unused, noinline)) FV_SMALL static int32_t fv_atan2(int32_t y, int32_t x) {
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
#ifndef FV_FB_SMALL
#define FV_FB_SMALL
#endif
FV_FB_SMALL static int fv_front_fast(uint32_t *w, int nw, int rev);
FV_FB_SMALL static int fv_front_fuse(uint32_t *w, int nw);
__attribute__((unused)) FV_FB_SMALL static int fv_front(uint32_t *w, int nw, int mode) {
  uint16_t *env = (uint16_t *)w;
  int32_t si = 0, sq = 0, mi, mq, n_out, pi = 0, pq = 0;
  int n;
  if (mode == FV_AMF || mode == FV_AMFR) return fv_front_fast(w, nw, mode == FV_AMFR);
  if (mode == FV_AMFX) return fv_front_fuse(w, nw);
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

/* The fast coherent front end (fv_front with FV_AMF; same output layout and scale as FV_AMC):
 * 1. one pass of adds: the DC, and the carrier's phasor summed over blocks of FV_BLK samples
 *    (turned back by (-j)^n; the DC and the mirror sum to nothing over 4 samples);
 * 2. each block's phase (fv_atan2 of the [1 2 1]-smoothed sums), unwrapped, then per sample a
 *    straight line between block centres: the carrier's phase with no lag and any offset up to
 *    +-fs/(2 x FV_BLK) (+-47 kHz);
 * 3. each sample (DC off, turned back) projected on that phase: real, int16, in place;
 * 4. a real half-band (19 taps: 5 multiplies an output, against 16 for fv_front), every second.
 * About 1/8 of fv_front's time: run mini-13cm-vid-c measured 49 ms for 12288 words. */
#define FV_BLK 64                        /* 10.7 us */
#ifndef FV_FAST_TAPS
#define FV_FAST_TAPS 19                  /* 19: 5 multiplies an output, 28 dB from 1.75 MHz; 31: fv_hb's 49 dB */
#endif
#define FV_BLK_MAX 256                   /* 16384 words */
#ifndef FV_PH_STEP
#define FV_PH_STEP 1                     /* FV_AMFX's DC and block phases from every group of 4 samples, or (2) every other */
#endif
#ifndef FV_FUSE_TAPS
#define FV_FUSE_TAPS 7                   /* FV_AMFX's half-band: 7 (runs gg7/gg11: 1 ms a burst faster than 11,
                                            the card as good, 0.945 against 0.942), or 11 (-1 dB at 1.2 MHz, not -3) */
#endif
#define FV_PH_TURN 8192                  /* fv_atan2's units: 4096 a half turn */
static int16_t fv_sin_t[129];            /* a quarter turn of sin, Q14 (fv_sin_init) */
static int16_t fv_blk_ph[FV_BLK_MAX];    /* block phases, unwrapped, mod 8 turns */
static void fv_sin_init(void) {
  /* a rotation by 2 pi / 512 repeated, in Q30: cos and sin of the step below */
  int64_t c = (int64_t)1 << 30, sn = 0;
  const int64_t cd = 1073660973, sd = 13176464;  /* cos, sin (pi / 256) x 2^30 */
  for (int k = 0; k <= 128; k++) {
    fv_sin_t[k] = (int16_t)((sn + (1 << 15)) >> 16);
    int64_t c2 = (c * cd - sn * sd) >> 30;
    sn = (sn * cd + c * sd) >> 30;
    c = c2;
  }
  fv_sin_t[128] = 16384;
}
static inline int32_t fv_sin(int32_t a) {   /* a: 512 a turn */
  a &= 511;
  if (a < 128) return fv_sin_t[a];
  if (a < 256) return fv_sin_t[256 - a];
  if (a < 384) return -fv_sin_t[a - 256];
  return -fv_sin_t[512 - a];
}
/* a smoothed block phasor's phase, unwrapped onto the last one's */
static inline int32_t fv_unwrap(int32_t ci, int32_t cq, int32_t prev, int first) {
  int32_t ph = fv_atan2(cq, ci), d;
  if (first) return ph;
  d = ph - (prev & (FV_PH_TURN - 1));
  d = ((d + FV_PH_TURN / 2) & (FV_PH_TURN - 1)) - FV_PH_TURN / 2;
  return prev + d;
}
FV_FB_SMALL static int fv_front_fast(uint32_t *w, int nw, int rev) {
  /* rev: the words read from the end with Q's sign turned (fv_reverse's work, no pass of its
     own), the projected samples written from the end backwards (each word read before its
     place is written over), the filter reading them there */
  const uint32_t *wp = rev ? w + nw - 1 : w;
  const int st = rev ? -1 : 1, qs = rev ? -1 : 1;
  int16_t *r = rev ? (int16_t *)w + 2 * nw - 1 : (int16_t *)w;
  uint16_t *env = (uint16_t *)w;
  int32_t si = 0, sq = 0, mi, mq;
  int nb = nw / FV_BLK, n, k;
  int32_t s2i = 0, s2q = 0, s1i = 0, s1q = 0, prev = 0;   /* the last two blocks' sums */
  if (nw < FV_TAPS + 2 || nb < 2) return 0;
  if (nb > FV_BLK_MAX) nb = FV_BLK_MAX;
  if (!fv_sin_t[128]) fv_sin_init();
  for (k = 0; k < nb; k++) {             /* 1. DC, block sums, the phase of the block before */
    const uint32_t *b = wp + st * k * FV_BLK;
    int32_t ai = 0, aq = 0;
    for (n = 0; n < FV_BLK; n += 4) {
      uint32_t x0 = b[st * n], x1 = b[st * (n + 1)], x2 = b[st * (n + 2)], x3 = b[st * (n + 3)];
      int32_t i0 = fv_i(x0), q0 = qs * fv_q(x0), i1 = fv_i(x1), q1 = qs * fv_q(x1);
      int32_t i2 = fv_i(x2), q2 = qs * fv_q(x2), i3 = fv_i(x3), q3 = qs * fv_q(x3);
      si += i0 + i1 + i2 + i3;
      sq += q0 + q1 + q2 + q3;
      ai += i0 + q1 - i2 - q3;
      aq += q0 - i1 - q2 + i3;
    }
    if (k == 1)                          /* block 0: [1 2 1] with itself before it */
      prev = fv_blk_ph[0] = (int16_t)fv_unwrap(3 * s1i + ai, 3 * s1q + aq, 0, 1);
    else if (k > 1)
      prev = fv_unwrap(s2i + 2 * s1i + ai, s2q + 2 * s1q + aq, prev, 0), fv_blk_ph[k - 1] = (int16_t)prev;
    s2i = s1i, s2q = s1q, s1i = ai, s1q = aq;
  }
  fv_blk_ph[nb - 1] = (int16_t)fv_unwrap(s2i + 3 * s1i, s2q + 3 * s1q, prev, 0);
  for (n = nb * FV_BLK; n < nw; n++) si += fv_i(wp[st * n]), sq += qs * fv_q(wp[st * n]);
  mi = si / nw;
  mq = sq / nw;
  {                                      /* 3. project each sample on the carrier's phase */
    int32_t ph = 0, dph = 0;             /* Q8 of fv_atan2's units */
    int n4 = nw & ~3;
    for (n = 0; n < n4; n += 4) {        /* four samples a step, one phase for them (their middle) */
      int32_t c = n - FV_BLK / 2;        /* block centres at k FV_BLK + FV_BLK / 2 */
      if (n == 0 || (c >= 0 && !(c & (FV_BLK - 1)))) {
        int32_t kb = c < 0 ? 0 : c / FV_BLK;
        int32_t k0 = kb + 1 < nb ? kb : nb - 2;
        int32_t d = (int16_t)(fv_blk_ph[k0 + 1] - fv_blk_ph[k0]);
        if (kb > nb - 1) kb = nb - 1;
        dph = d * 256 / FV_BLK;
        ph = (int32_t)fv_blk_ph[kb] * 256 + (c < 0 ? c : c - kb * FV_BLK) * dph;
      }
      int32_t ang = (ph + dph + (dph >> 1)) >> 12;   /* 8192 x 256 a turn -> 512 */
      int32_t co = fv_sin(ang + 128), sn = fv_sin(ang);
      uint32_t w0 = wp[st * n], w1 = wp[st * (n + 1)], w2 = wp[st * (n + 2)], w3 = wp[st * (n + 3)];
      int32_t i0 = fv_i(w0) - mi, q0 = qs * fv_q(w0) - mq, i1 = fv_i(w1) - mi, q1 = qs * fv_q(w1) - mq;
      int32_t i2 = fv_i(w2) - mi, q2 = qs * fv_q(w2) - mq, i3 = fv_i(w3) - mi, q3 = qs * fv_q(w3) - mq;
      /* (-j)^n: (i, q), (q, -i), (-i, -q), (-q, i), then onto (co, sn) */
      int32_t v0 = (i0 * co + q0 * sn) >> 14, v1 = (q1 * co - i1 * sn) >> 14;
      int32_t v2 = -((i2 * co + q2 * sn) >> 14), v3 = (i3 * sn - q3 * co) >> 14;
      r[st * n] = (int16_t)v0;           /* |v| <= |I| + |Q| of 12-bit samples: no clamp needed */
      r[st * (n + 1)] = (int16_t)v1;
      r[st * (n + 2)] = (int16_t)v2;
      r[st * (n + 3)] = (int16_t)v3;
      ph += 4 * dph;
    }
    for (; n < nw; n++) r[st * n] = 0;
  }
  int n_out = (nw - FV_TAPS) / 2 + 1;    /* 4. a real half-band, every second sample */
#if FV_FAST_TAPS == 19
  for (int m = 0; m < n_out; m++) {
    const int16_t *c = r + st * (2 * m + FV_HALF);   /* the filter is even: c[-k] and c[k] either way */
    int32_t o = 16384 * c[0] + 9930 * (c[-1] + c[1]) - 3069 * (c[-3] + c[3]) + 1574 * (c[-5] + c[5]) -
                875 * (c[-7] + c[7]) + 632 * (c[-9] + c[9]);
    o = (o >> 11) + 16384;
    env[m] = (uint16_t)(o < 0 ? 0 : o > 65535 ? 65535 : o);
  }
#else
  for (int m = 0; m < n_out; m++) {
    const int16_t *c = r + st * (2 * m + FV_HALF);
    int32_t o = fv_c0 * c[0];
    for (k = 0; k < 8; k++) o += fv_hb[k] * (c[-(2 * k + 1)] + c[2 * k + 1]);
    o = (o >> 11) + 16384;
    env[m] = (uint16_t)(o < 0 ? 0 : o > 65535 ? 65535 : o);
  }
#endif
  return n_out;
}

/* FV_AMFX: fv_front_fast's sense on a burst as the tap wrote it (backwards, rev 1), in two passes
 * instead of three, for the live picture (48 MHz, each load ~10 cycles):
 * 1. as fv_front_fast's 1 and 2, the words read from the end by a falling pointer;
 * 2. block by block (the phase line's pieces, no test a sample), each four samples projected and
 *    fed straight into a short half-band (FV_FUSE_TAPS: 7 or 11 taps, in 1/512) held in
 *    registers (no projected samples stored and read back). 3 MS/s out, the same centres
 *    (2m + FV_HALF), scale and offset as fv_front_fast. The outputs are written from the
 *    buffer's top down (always over words already read), then moved to its start, two a word.
 * Against FV_AMFR (19 taps): host burst correlation 0.995 (11 taps) / 0.992 (7); on air the test
 * card 0.942 / 0.945 against 0.952, the front end 17 -> 14.6 / 13.6 ms (runs ee, gg11, gg7). */
FV_FB_SMALL static int fv_front_fuse(uint32_t *w, int nw) {
  const uint32_t *wp = w + nw - 1;       /* time 0 */
  int32_t si = 0, sq = 0, mi, mq;
  int nb = nw / FV_BLK, k;
  int32_t s2i = 0, s2q = 0, s1i = 0, s1q = 0, prev = 0;
  if (nw < FV_TAPS + 2 || nb < 2) return 0;
  if (nb > FV_BLK_MAX) nb = FV_BLK_MAX;
  if (!fv_sin_t[128]) fv_sin_init();
  {                                      /* 1. DC, block sums, phases (Q read with its sign turned) */
    const uint32_t *b = wp;
    for (k = 0; k < nb; k++) {
      int32_t ai = 0, aq = 0;
      for (int n = 0; n < FV_BLK; n += 4 * FV_PH_STEP, b -= 4 * FV_PH_STEP) {
        uint32_t x0 = b[0], x1 = b[-1], x2 = b[-2], x3 = b[-3];
        int32_t i0 = fv_i(x0), q0 = -fv_q(x0), i1 = fv_i(x1), q1 = -fv_q(x1);
        int32_t i2 = fv_i(x2), q2 = -fv_q(x2), i3 = fv_i(x3), q3 = -fv_q(x3);
        si += i0 + i1 + i2 + i3;
        sq += q0 + q1 + q2 + q3;
        ai += i0 + q1 - i2 - q3;
        aq += q0 - i1 - q2 + i3;
      }
      if (k == 1)
        prev = fv_blk_ph[0] = (int16_t)fv_unwrap(3 * s1i + ai, 3 * s1q + aq, 0, 1);
      else if (k > 1)
        prev = fv_unwrap(s2i + 2 * s1i + ai, s2q + 2 * s1q + aq, prev, 0), fv_blk_ph[k - 1] = (int16_t)prev;
      s2i = s1i, s2q = s1q, s1i = ai, s1q = aq;
    }
    fv_blk_ph[nb - 1] = (int16_t)fv_unwrap(s2i + 3 * s1i, s2q + 3 * s1q, prev, 0);
  }
  mi = si / (nb * FV_BLK / FV_PH_STEP);  /* the DC from the blocks' samples summed */
  mq = sq / (nb * FV_BLK / FV_PH_STEP);
  int n_out = (nw - FV_TAPS) / 2 + 1;
  uint16_t *top = (uint16_t *)w + 2 * nw - 1;   /* output m at top[-m] */
  {                                      /* 2. project, filter */
    /* the evens before this group's: e[n-10] .. e[n-2]; the odds n-1, n-3 (last group), n-5 */
    int32_t e10 = 0, e8 = 0, e6 = 0, e4 = 0, e2 = 0, o1 = 0, o3 = 0, o5 = 0;
    const uint32_t *x = wp;
    int n4 = nw & ~3, n = 0;
    for (int sg = -1; n < n4; sg++) {    /* pieces of the phase line: n 0..31, then 64 a block centre to the next */
      int kb = sg < 0 ? 0 : sg;
      if (kb > nb - 1) kb = nb - 1;
      int k0 = kb + 1 < nb ? kb : nb - 2;
      int32_t dph = (int32_t)(int16_t)(fv_blk_ph[k0 + 1] - fv_blk_ph[k0]) * (256 / FV_BLK);
      int32_t ph = (int32_t)fv_blk_ph[kb] * 256 + (sg < 0 ? -FV_BLK / 2 : FV_BLK * (sg - kb)) * dph;
      int nend = sg < 0 ? FV_BLK / 2 : FV_BLK / 2 + FV_BLK * (sg + 1);
      if (nend > n4) nend = n4;
      /* the phase over the piece by rotation (four multiplies a group, no table look-ups): the
         piece's first angle and its step from fv_sin, in 1/4096 of a table step for the start */
      int32_t a0 = ph + dph + (dph >> 1), st4 = 4 * dph;          /* Q8 of fv_atan2's units */
      int32_t co, sn, cr, sr;
      {
        int32_t ia = a0 >> 12, fa = a0 & 4095;                    /* 512 a turn, and the rest */
        int32_t c0 = fv_sin(ia + 128), s0 = fv_sin(ia), c1 = fv_sin(ia + 129), s1 = fv_sin(ia + 1);
        co = c0 + (((c1 - c0) * fa) >> 12);
        sn = s0 + (((s1 - s0) * fa) >> 12);
        int32_t is = st4 >> 12, fs = st4 & 4095;
        int32_t d0 = fv_sin(is + 128), e0 = fv_sin(is), d1 = fv_sin(is + 129), e1 = fv_sin(is + 1);
        cr = d0 + (((d1 - d0) * fs) >> 12);
        sr = e0 + (((e1 - e0) * fs) >> 12);
      }
      for (; n < nend; n += 4, x -= 4) {
        uint32_t w0 = x[0], w1 = x[-1], w2 = x[-2], w3 = x[-3];
        int32_t i0 = fv_i(w0) - mi, q0 = -fv_q(w0) - mq, i1 = fv_i(w1) - mi, q1 = -fv_q(w1) - mq;
        int32_t i2 = fv_i(w2) - mi, q2 = -fv_q(w2) - mq, i3 = fv_i(w3) - mi, q3 = -fv_q(w3) - mq;
        int32_t v0 = (i0 * co + q0 * sn) >> 14, v1 = (q1 * co - i1 * sn) >> 14;
        int32_t v2 = -((i2 * co + q2 * sn) >> 14), v3 = (i3 * sn - q3 * co) >> 14;
        /* centres n-5 (o5, evens n-10..n) and n-3 (o3, evens n-8..n+2) */
        int32_t c = n - 5;
        if (c >= FV_HALF) {
          int m = (c - FV_HALF) >> 1;
#if FV_FUSE_TAPS == 7
          int32_t a = 256 * o5 + 144 * (e6 + e4) - 16 * (e8 + e2);   /* [-1 0 9 16 9 0 -1] / 32 */
          int32_t b = 256 * o3 + 144 * (e4 + e2) - 16 * (e6 + v0);
#else
          int32_t a = 256 * o5 + 150 * (e6 + e4) - 25 * (e8 + e2) + 3 * (e10 + v0);
          int32_t b = 256 * o3 + 150 * (e4 + e2) - 25 * (e6 + v0) + 3 * (e8 + v2);
#endif
          a = (a >> 5) + 16384;
          b = (b >> 5) + 16384;
          if (m < n_out) top[-m] = (uint16_t)(a < 0 ? 0 : a > 65535 ? 65535 : a);
          if (m + 1 < n_out) top[-m - 1] = (uint16_t)(b < 0 ? 0 : b > 65535 ? 65535 : b);
        }
        e10 = e6, e8 = e4, e6 = e2, e4 = v0, e2 = v2;
        o5 = o1, o3 = v1, o1 = v3;
        (void)e10;                       /* unused by the 7-tap filter */
        int32_t c2 = (co * cr - sn * sr) >> 14;
        sn = (sn * cr + co * sr) >> 14;
        co = c2;
      }
    }
  }
  {                                      /* 3. top[-m] -> env[m], two a word: word j = (top[-2j], top[-2j-1]) */
    const uint32_t *src = w + nw - 1;    /* halves: high = top[-2j], low = top[-2j-1] */
    int nj = (n_out + 1) >> 1;
    for (int j = 0; j < nj; j++) {
      uint32_t v = src[-j];
      w[j] = v >> 16 | v << 16;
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
#ifndef FV_SMALL
#define FV_SMALL                         /* a module built for speed marks the once-a-burst code small with it */
#endif
/* the profile's samples a..b-1 (of a line's FV_PROF), every line of the burst; lines folded */
__attribute__((noinline)) FV_FB_SMALL static int fv_fold(const uint16_t *env, int n, uint32_t *prof, int a, int b) {
  int lines = 0, k;
  for (k = a; k < b; k++) prof[k] = 0;
  for (int i = 0;; i += FV_SYNC_STEP) {  /* line i at i x 190.5 samples */
    int st = (i * FV_LINE_H) >> 1;
    if (st + FV_PROF + 1 > n) break;
    const uint16_t *e = env + st;
    if (i & 1)                           /* odd lines start half a sample later: the mean of two */
      for (k = a; k < b; k++) prof[k] += ((uint32_t)e[k] + e[k + 1] + 1u) >> 1;
    else
      for (k = a; k < b; k++) prof[k] += e[k];
    lines++;
  }
  return lines;
}

#define FV_WIN 10                        /* fv_sync_at: the box's start searched this many samples either side */
/* fv_sync, or with hint >= 0 (the sync box's expected start, samples into the line, from the
   field's timing) the profile folded only around it (48 samples of 190) and the box looked for
   within +-FV_WIN. Returns 0 when the hinted search can't be trusted (no sync, or the best box at
   the window's edge): then fold the whole line (hint -1) */
__attribute__((unused, noinline)) FV_SMALL static int fv_sync_at(const uint16_t *env, int n, fv_sync_t *s, uint32_t *prof, int hint) {
  int lines = 0, k, best = 0;
  uint32_t box = 0, bmax = 0;
  const int L = FV_PROF - 1;
  if (hint < 0) {
    lines = fv_fold(env, n, prof, 0, FV_PROF);
  } else {
    int a = hint - FV_WIN - 8, b = hint + FV_WIN + FV_SYNC_N + 25;   /* edge search back 7, blanking +17..24 */
    a = ((a % L) + L) % L;
    b = a + (b - (hint - FV_WIN - 8));
    if (b <= L) {
      lines = fv_fold(env, n, prof, a, b);
    } else {
      lines = fv_fold(env, n, prof, a, L);
      fv_fold(env, n, prof, 0, b - L);
    }
  }
  s->ok = 0;
  s->vline = -1;
  s->lines = 0;
  if (lines < 2) return 0;
  if (hint < 0) {
    for (k = 0; k < FV_SYNC_N; k++) box += prof[k];
    for (k = 0; k < L; k++) {            /* the 4.7 us box's best start (circular over a line) */
      if (box > bmax) bmax = box, best = k;
      box += prof[(k + FV_SYNC_N) % L];
      box -= prof[k];
    }
  } else {
    int k0 = ((hint - FV_WIN) % L + L) % L;
    for (k = 0; k < FV_SYNC_N; k++) box += prof[(k0 + k) % L];
    for (int j = 0; j <= 2 * FV_WIN; j++) {
      int kk = (k0 + j) % L;
      if (box > bmax) bmax = box, best = kk;
      box += prof[(kk + FV_SYNC_N) % L];
      box -= prof[kk];
    }
    int d = ((best - k0) % L + L) % L;
    if (d == 0 || d == 2 * FV_WIN) return 0;   /* still rising at the window's edge */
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
      if (base + 45 * FV_Q >= 0 && ((base + 75 * FV_Q) >> 8) < n - 1) {
        const uint16_t *e = env + ((base + 45 * FV_Q) >> 8);   /* whole samples: a 30-sample mean */
        for (int j = 0; j < 30; j++) m += e[j];
      } else {
        for (int32_t q = base + 45 * FV_Q; q < base + 75 * FV_Q; q += FV_Q) m += fv_at(env, n, q);
      }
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
  return s->ok;
}
__attribute__((unused)) static void fv_sync(const uint16_t *env, int n, fv_sync_t *s, uint32_t *prof) {
  fv_sync_at(env, n, s, prof, -1);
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
static uint16_t fv_px_q[FV_W];           /* each pixel's middle from the active start (no 64-bit divide a pixel) */
__attribute__((unused)) FV_FB_SMALL static void fv_raw(const uint16_t *env, int n, const fv_sync_t *s, int32_t i, int16_t *x) {
  uint16_t *px_q = fv_px_q;
  int32_t base = s->edge_q + i * FV_LINE_Q + FV_ACT_Q;
  if (!px_q[FV_W - 1])
    for (int p = 0; p < FV_W; p++) px_q[p] = (uint16_t)(((int64_t)(2 * p + 1) * FV_ACT_LEN_Q) / (2 * FV_W));
  if (base - 80 >= 0 && base + px_q[FV_W - 1] + 80 < ((int32_t)(n - 1) << 8)) {
    /* the whole line inside the burst: fv_at without its end checks (same numbers) */
    int32_t blank4 = s->blank * 4;
    for (int p = 0; p < FV_W; p++) {
      int32_t q0 = base + px_q[p] - 80, q1 = q0 + 160;
      const uint16_t *e0 = env + (q0 >> 8), *e1 = env + (q1 >> 8);
      int32_t f0 = q0 & 255, f1 = q1 & 255;
      int32_t v = (((e0[0] * (256 - f0) + e0[1] * f0) >> 8) + ((e1[0] * (256 - f1) + e1[1] * f1) >> 8)) >> 1;
      int32_t g = blank4 - v * 4;
      x[p] = (int16_t)(g < -32767 ? -32767 : g > 32767 ? 32767 : g);
    }
    return;
  }
  for (int p = 0; p < FV_W; p++) {
    int32_t q = base + px_q[p];
    int32_t v = (fv_at(env, n, q - 80) + fv_at(env, n, q + 80)) >> 1;
    int32_t g = (s->blank - v) * 4;
    x[p] = (int16_t)(g < -32767 ? -32767 : g > 32767 ? 32767 : g);
  }
}

/* acc = acc + (x - acc) / 2^k, a row of fv_raw pixels integrated over fields */
__attribute__((unused)) FV_FB_SMALL static void fv_acc(int16_t *acc, const int16_t *x, int k) {
  for (int p = 0; p < FV_W; p++) {
    int32_t a = acc[p];
    a += (x[p] - a + ((1 << k) >> 1)) >> k;
    acc[p] = (int16_t)a;
  }
}

/* fv_raw then fv_acc in one pass, straight into the integrated row (no row in between): the
   same numbers when the line sits inside the burst (else the two steps). first: the row takes
   the line as it is */
#ifndef FV_PX_SMOOTH
#define FV_PX_SMOOTH 1                   /* 1: a pixel is the mean of two points 0.6 sample apart (as fv_raw); 0: one */
#endif
__attribute__((unused, noinline)) FV_FB_SMALL static void fv_raw_acc(const uint16_t *env, int n, const fv_sync_t *s, int32_t i,
                                                         int16_t *acc, int k, int first) {
  uint16_t *pq = fv_px_q;
  int32_t base = s->edge_q + i * FV_LINE_Q + FV_ACT_Q;
  if (!pq[FV_W - 1])
    for (int p = 0; p < FV_W; p++) pq[p] = (uint16_t)(((int64_t)(2 * p + 1) * FV_ACT_LEN_Q) / (2 * FV_W));
  if (base - 80 < 0 || base + pq[FV_W - 1] + 80 >= ((int32_t)(n - 1) << 8)) {
    int16_t x[FV_W];
    fv_raw(env, n, s, i, x);
    if (first)
      for (int p = 0; p < FV_W; p++) acc[p] = x[p];
    else
      fv_acc(acc, x, k);
    return;
  }
  int32_t blank4 = s->blank * 4, half = (1 << k) >> 1;
  for (int p = 0; p < FV_W; p++) {
#if FV_PX_SMOOTH
    int32_t q0 = base + pq[p] - 80, q1 = q0 + 160;
    const uint16_t *e0 = env + (q0 >> 8), *e1 = env + (q1 >> 8);
    int32_t f0 = q0 & 255, f1 = q1 & 255;
    int32_t v = (((e0[0] * (256 - f0) + e0[1] * f0) >> 8) + ((e1[0] * (256 - f1) + e1[1] * f1) >> 8)) >> 1;
#else
    int32_t q = base + pq[p];
    const uint16_t *e = env + (q >> 8);
    int32_t v = e[0] + (((e[1] - e[0]) * (q & 255)) >> 8);
#endif
    int32_t g = blank4 - v * 4;
    g = g < -32767 ? -32767 : g > 32767 ? 32767 : g;
    if (first) {
      acc[p] = (int16_t)g;
    } else {
      int32_t a = acc[p];
      acc[p] = (int16_t)(a + ((g - a + half) >> k));
    }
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

/* fv_levels in 32 bits (pi32v2 has no 64-bit arithmetic of its own) on every second column: the
   mean, then the spread about it (each pixel's distance clamped to +-4095, far past 2 sd) */
__attribute__((unused)) FV_SMALL static void fv_levels32(const int16_t *acc, int n, int32_t *lo, int32_t *hi) {
  int32_t s1 = 0, rows = 0;
  uint32_t s2 = 0;
  for (int i = 0; i < n; i += FV_W) {
    if (acc[i] == -32768) continue;
    const int16_t *a = acc + i;
    int32_t r = 0;
    for (int p = 0; p < FV_W; p += 2) r += a[p];
    s1 += r, rows++;
  }
  if (!rows) {
    *lo = 0, *hi = 1;
    return;
  }
  int32_t m = s1 / (rows * (FV_W / 2));
  for (int i = 0; i < n; i += FV_W) {
    if (acc[i] == -32768) continue;
    const int16_t *a = acc + i;
    uint32_t r = 0;
    for (int p = 0; p < FV_W; p += 2) {
      int32_t d = a[p] - m;
      if (d > 4095) d = 4095;
      if (d < -4095) d = -4095;
      r += (uint32_t)(d * d);            /* 64 x 4095^2 < 2^31 */
    }
    s2 += r >> 7;                        /* mean square x 64 / 128: a row at most 2^23 */
  }
  uint32_t var = s2 / (uint32_t)rows * 2u, sd = 0;
  for (uint32_t b = 1u << 15; b; b >>= 1)   /* sqrt, bit by bit */
    if ((sd | b) * (sd | b) <= var) sd |= b;
  if (!sd) sd = 1;
  *lo = m - 2 * (int32_t)sd;
  *hi = m + 2 * (int32_t)sd;
}

__attribute__((unused)) static uint8_t fv_grey(int32_t x, int32_t lo, int32_t hi) {
  int32_t g = (x - lo) * 255 / (hi > lo ? hi - lo : 1);
  return (uint8_t)(g < 0 ? 0 : g > 255 ? 255 : g);
}
/* fv_grey with the divide done once: k = fv_grey_k(lo, hi), then fv_grey_q(x, lo, hi, k) */
__attribute__((unused)) static int32_t fv_grey_k(int32_t lo, int32_t hi) {
  return (255 << 16) / (hi > lo ? hi - lo : 1);
}
__attribute__((unused)) static inline uint8_t fv_grey_q(int32_t x, int32_t lo, int32_t hi, int32_t k) {
  if (x <= lo) return 0;
  if (x >= hi) return 255;
  return (uint8_t)(((uint32_t)(x - lo) * (uint32_t)k) >> 16);   /* (x - lo) < hi - lo: under 255 << 16 */
}

/* a picture row integrated over fields: row = (row x (2^k - 1) + px) / 2^k (k 0: replaced) */
__attribute__((unused)) static void fv_blend(uint8_t *row, const uint8_t *px, int k) {
  for (int p = 0; p < FV_W; p++) {
    int32_t acc = (int32_t)row[p] * ((1 << k) - 1) + px[p];
    row[p] = (uint8_t)((acc + ((1 << k) >> 1)) >> k);
  }
}

/* ---- Direct active-only coherent AM path (Speed Round 4b) ----
 * At 48 MHz on the 16-register pi32v2, the 5-tap sliding window spilled to stack and bloated code
 * size (PR #499: pix=947 ms / 2 s, cap_words=9,728). This Round 4b path uses a 4-tap [1,1,1,1]/4
 * fs/4 boxcar (fv_tap4) which still cancels DC, fs/4 LO leak, and -1.5 MHz mirror identically
 * (+1.4 dB narrower noise BW), fits in ~9 live registers with zero stack spills, absorbs the
 * (t & 3) * pi/2 mix into (co, sn) (no switch, no per-pixel rotation multiply), persists carr->dph
 * across bursts for weak-signal lock, and folds [a, L) + [0, b-L) seam-free as fv_sync_at. */
typedef struct {
  uint32_t ph0;                          /* carrier phase at tap t = 0, 2^25 per turn (Q12 of fv_atan2) */
  int32_t dph;                           /* phase step per 6 MS/s tap sample, same units */
  int have_dph;                          /* 1: dph carried from previous locked burst */
} fv_carr_t;

__attribute__((noinline)) FV_SMALL static void fv_phasor(uint32_t ph, int32_t *co, int32_t *sn) {
  int32_t ia = (int32_t)(((ph + 0x8000u) >> 16) & 511u);
  *co = fv_sin(ia + 128);
  *sn = fv_sin(ia);
}

/* 4-tap [1, 1, 1, 1] / 4 coherent AM projection at backwards tap pointer q = wp - t (covering
   times t..t+3, centred at t + 1.5), with (co, sn) = fv_phasor(ph(t + 1.5) + (t & 3) * pi/2).
   Exact zeros at DC, fs/4, and fs/2; scale matches fv_front_fuse: 16 * amplitude + 16384. */
static inline int32_t fv_tap4(const uint32_t *q, int32_t co, int32_t sn) {
  uint32_t a = q[0], c = q[-2];
  int32_t u = fv_i(a) - fv_i(c);
  int32_t v = fv_q(c) - fv_q(a);
  uint32_t b = q[-1], d = q[-3];
  u += fv_q(d) - fv_q(b);
  v += fv_i(d) - fv_i(b);
  return ((u * co + v * sn) >> 12) + 16384;
}

/* Fold prof[a..b-1] directly from backwards tap wp = w + nw - 1 using fv_tap4 (same stopping line
   for both halves of a wrapped window so prof[0..b-L-1] and prof[a..L-1] sum identical line counts). */
__attribute__((noinline)) static int fv_direct_fold(const uint32_t *wp, int nw, uint32_t *prof,
                                                    uint32_t ph0, int32_t dph, int a, int b) {
  int lines = 0;
  for (int k = a; k < b; k++) prof[k] = 0;
  for (int i = 0;; i += FV_SYNC_STEP) {
    if (i * FV_LINE_H + FV_LINE_H + FV_HALF + 2 >= nw) break;
    int t = i * FV_LINE_H + 2 * a + FV_HALF - 2;
    int32_t co = 16384, sn = 0;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
    for (int k = a; k < b; k++) {
      if (!((k - a) & 7))
        fv_phasor(ph0 + (uint32_t)(t + 9) * (uint32_t)dph + ((uint32_t)t & 3u) * 0x800000u, &co, &sn);
      int32_t o = fv_tap4(wp - t, co, sn);
      prof[k] += (uint32_t)(o < 0 ? 0 : o > 65535 ? 65535 : o);
      t += 2;
      co = -co, sn = -sn;
    }
    lines++;
  }
  return lines;
}

/* Estimate carrier (ph0, dph) and flywheel H-sync directly from a backwards tap burst w[0..nw-1].
   hint is the expected sync box start in 0..FV_PROF-2 (as fv_sync_at). If carr->have_dph is set,
   skips noisy 32-sample coarse frequency estimation and coherently tracks carr->dph across the
   burst (+32 dB gain on weak signals). Returns 1 on trusted lock, 0 to fall back. */
__attribute__((unused, noinline)) FV_SMALL static int fv_direct_sync(const uint32_t *w, int nw, int hint,
                                                                     fv_sync_t *s, uint32_t *prof,
                                                                     fv_carr_t *carr) {
  const uint32_t *wp = w + nw - 1;       /* time 0 (tap writes backwards, Q negated) */
  const int L = FV_PROF - 1;
  int32_t pi[FV_MAX_LINES], pq[FV_MAX_LINES], tc[FV_MAX_LINES];
  int m = 0, mx = 0;
  int32_t csr = 0, csi = 0;
  if (nw < FV_LINE_H * 3 || hint < 0) return 0;
  if (!fv_sin_t[128]) fv_sin_init();
  /* 1A. 64-sample sync/back-porch phasors per line */
  {
    int off0 = (2 * hint + FV_HALF) % FV_LINE_H;
    for (int i = 0; i < FV_MAX_LINES; i++) {
      int t0 = (i * FV_LINE_H + off0) & ~3;
      if (t0 < 0) continue;
      if (t0 + 64 > nw) break;
      const uint32_t *b = wp - t0;
      int32_t r0 = 0, j0 = 0, r1 = 0, j1 = 0;
      for (int n = 0; n < 32; n += 4, b -= 4) {
        uint32_t x0 = b[0], x1 = b[-1], x2 = b[-2], x3 = b[-3];
        r0 += (fv_i(x0) - fv_i(x2)) + (fv_q(x3) - fv_q(x1));
        j0 += (fv_q(x2) - fv_q(x0)) + (fv_i(x3) - fv_i(x1));
      }
      for (int n = 0; n < 32; n += 4, b -= 4) {
        uint32_t x0 = b[0], x1 = b[-1], x2 = b[-2], x3 = b[-3];
        r1 += (fv_i(x0) - fv_i(x2)) + (fv_q(x3) - fv_q(x1));
        j1 += (fv_q(x2) - fv_q(x0)) + (fv_i(x3) - fv_i(x1));
      }
      if (!carr->have_dph) {
        int32_t a0 = r0 >> 5, b0 = j0 >> 5, a1 = r1 >> 5, b1 = j1 >> 5;
        if (a0 > 2048) a0 = 2048; else if (a0 < -2048) a0 = -2048;
        if (b0 > 2048) b0 = 2048; else if (b0 < -2048) b0 = -2048;
        if (a1 > 2048) a1 = 2048; else if (a1 < -2048) a1 = -2048;
        if (b1 > 2048) b1 = 2048; else if (b1 < -2048) b1 = -2048;
        csr += a0 * a1 + b0 * b1;
        csi += a0 * b1 - b0 * a1;
      }
      pi[m] = r0 + r1;
      pq[m] = j0 + j1;
      tc[m] = t0 + 32;
      if (fv_abs(pi[m]) > mx) mx = fv_abs(pi[m]);
      if (fv_abs(pq[m]) > mx) mx = fv_abs(pq[m]);
      m++;
    }
  }
  if (m < 4) return 0;
  {
    int sh = 0;
    while ((mx >> sh) > 2048) sh++;
    for (int i = 0; i < m; i++) pi[i] >>= sh, pq[i] >>= sh;
  }
  int32_t dph;
  if (carr->have_dph) {
    dph = carr->dph;
  } else {
    if (!csr && !csi) return 0;
    dph = fv_atan2(csi, csr) * 128;      /* +-93.75 kHz unambiguous */
    /* 1-line refinement (~381 samples -> +-7.87 kHz) */
    int32_t sr = 0, si = 0;
    for (int i = 0; i + 1 < m; i++) {
      int32_t c, sn, pr, pj;
      fv_phasor((uint32_t)(tc[i + 1] - tc[i]) * (uint32_t)dph, &c, &sn);
      pr = (pi[i] * c - pq[i] * sn) >> 14;
      pj = (pi[i] * sn + pq[i] * c) >> 14;
      sr += pr * pi[i + 1] + pj * pq[i + 1];
      si += pr * pq[i + 1] - pj * pi[i + 1];
    }
    if (sr || si) dph += (fv_atan2(si, sr) * 4096) / FV_LINE_H;
  }
  /* half-burst refinement (~12-15 lines -> +-525 Hz pull-in, ~15 Hz accuracy) */
  {
    int h = m >> 1;
    if (h >= 2) {
      int32_t sr = 0, si = 0;
      for (int i = 0; i + h < m; i++) {
        int32_t c, sn, pr, pj;
        fv_phasor((uint32_t)(tc[i + h] - tc[i]) * (uint32_t)dph, &c, &sn);
        pr = (pi[i] * c - pq[i] * sn) >> 14;
        pj = (pi[i] * sn + pq[i] * c) >> 14;
        sr += pr * pi[i + h] + pj * pq[i + h];
        si += pr * pq[i + h] - pj * pi[i + h];
      }
      if (sr || si) dph += (fv_atan2(si, sr) * 4096) / (h * FV_LINE_H);
    }
  }
  /* global phase ph0 at t = 0, coherently integrated over all m sync windows */
  int32_t sr = 0, si = 0;
  for (int i = 0; i < m; i++) {
    int32_t c, sn;
    fv_phasor((uint32_t)tc[i] * (uint32_t)dph, &c, &sn);
    sr += (pi[i] * c + pq[i] * sn) >> 14;
    si += (pq[i] * c - pi[i] * sn) >> 14;
  }
  if (!sr && !si) {
    carr->have_dph = 0;
    return 0;
  }
  uint32_t ph0 = (uint32_t)(fv_atan2(si, sr) * 4096);
  carr->ph0 = ph0;
  carr->dph = dph;

  /* 1B. Flywheel H-sync fold split across wrap boundary identically to fv_sync_at */
  int a = ((hint - FV_WIN - 8) % L + L) % L;
  int b = a + (2 * FV_WIN + FV_SYNC_N + 33);
  int lines;
  if (b <= L) {
    lines = fv_direct_fold(wp, nw, prof, ph0, dph, a, b);
  } else {
    lines = fv_direct_fold(wp, nw, prof, ph0, dph, a, L);
    fv_direct_fold(wp, nw, prof, ph0, dph, 0, b - L);
  }
  s->ok = 0;
  s->vline = -1;
  s->lines = 0;
  if (lines < 2) {
    carr->have_dph = 0;
    return 0;
  }

  /* 1C. Best sync box, edge, tip, blanking, and back-porch noise (same units as fv_sync_at) */
  uint32_t box = 0, bmax = 0;
  int best = 0;
  int k0 = ((hint - FV_WIN) % L + L) % L;
  for (int k = 0; k < FV_SYNC_N; k++) box += prof[(k0 + k) % L];
  for (int j = 0; j <= 2 * FV_WIN; j++) {
    int kk = (k0 + j) % L;
    if (box > bmax) bmax = box, best = kk;
    box += prof[(kk + FV_SYNC_N) % L];
    box -= prof[kk];
  }
  int d = ((best - k0) % L + L) % L;
  if (d == 0 || d == 2 * FV_WIN) return 0;   /* still rising at the window edge -> fallback */

  int32_t tip = (int32_t)(bmax / FV_SYNC_N / (uint32_t)lines), blank = 0, half, e;
  for (int k = 17; k < 25; k++) blank += (int32_t)prof[(best + k) % L];
  blank /= 8 * lines;
  s->tip = tip;
  s->blank = blank;
  half = (tip + blank) / 2 * lines;
  e = best * FV_Q;
  for (int k = 0; k < 6; k++) {
    int pa_i = (best - k - 1 + L) % L, pb_i = (best - k + L) % L;
    int32_t pa = (int32_t)prof[pa_i], pb = (int32_t)prof[pb_i];
    if (pa < half && pb >= half) {
      e = (best - k - 1) * FV_Q + (pb > pa ? (half - pa) * FV_Q / (pb - pa) : 0);
      break;
    }
  }
  s->edge_q = e;

  /* Count whole lines & sample 8 back-porch outputs per line for s->noise / s->z10 */
  int n_env = (nw - FV_TAPS) / 2 + 1;
  int32_t dev = 0, cnt = 0, nl = 0;
  for (int i = 0; i < FV_MAX_LINES; i++) {
    int32_t base = s->edge_q + i * FV_LINE_Q;
    if (((base + FV_LINE_Q) >> 8) >= n_env) break;
    nl = i + 1;
    int tb = FV_HALF - 2 + 2 * ((base + 17 * FV_Q) >> 8);
    if (tb < 0 || tb + 17 >= nw) continue;
    int32_t co, sn;
    fv_phasor(ph0 + (uint32_t)(tb + 8) * (uint32_t)dph + ((uint32_t)tb & 3u) * 0x800000u, &co, &sn);
    for (int j = 0; j < 8; j++) {
      int32_t o = fv_tap4(wp - tb, co, sn);
      if (o < 0) o = 0;
      else if (o > 65535) o = 65535;
      dev += fv_abs(o - blank);
      cnt++;
      tb += 2;
      co = -co, sn = -sn;
    }
  }
  s->lines = nl;
  s->noise = cnt ? dev / cnt : 0;
  if (s->noise < 1) s->noise = 1;
  s->snr10 = 10 * (s->tip - s->blank) / s->noise;
  {
    int32_t sd = s->noise * 5 / 4, nm = FV_SYNC_N * lines, r = 1;
    while ((r + 1) * (r + 1) <= nm) r++;
    s->z10 = 10 * (s->tip - s->blank) * r / (sd < 1 ? 1 : sd);
  }
  s->ok = s->tip > s->blank && s->z10 >= FV_Z10_MIN;
  carr->have_dph = s->ok;
  return s->ok;
}

/* Demodulate one active video line (128 unclipped pixels = (blank - env) * 4) directly from raw
   backwards tap w[0..nw-1] into out[FV_W] using the zero-spill 4-tap kernel. */
__attribute__((unused, noinline)) static int fv_direct_line(const uint32_t *w, int nw, const fv_carr_t *carr,
                                                            const fv_sync_t *s, int32_t line_idx, int16_t *out) {
  int32_t tq = (FV_HALF << 8) + 2 * (s->edge_q + line_idx * FV_LINE_Q + FV_ACT_Q) + 315 - 384 + 13;
  int32_t cur_t = (tq + 128) >> 8;
  int32_t end_t = (tq + 127 * 631 + 128) >> 8;
  if (cur_t < 0 || end_t + 3 >= nw) return 0;
  const uint32_t *wp = w + nw - 1;
  const uint32_t ph0 = carr->ph0, dph = (uint32_t)carr->dph;
  const int32_t blank = s->blank;
  for (int blk = 0; blk < FV_W; blk += 4) {
    int32_t co, sn;
    fv_phasor(ph0 + (uint32_t)(cur_t + 5) * dph + ((uint32_t)cur_t & 3u) * 0x800000u, &co, &sn);
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
    for (int k = 0; k < 4; k++) {
      int32_t g = (blank - fv_tap4(wp - cur_t, co, sn)) * 4;
      out[blk + k] = (int16_t)(g < -32767 ? -32767 : g > 32767 ? 32767 : g);
      tq += 631;
      int32_t nt = (tq + 128) >> 8;
      if (nt - cur_t == 2) {
        co = -co, sn = -sn;
      } else {
        int32_t tmp = co;
        co = sn, sn = -tmp;
      }
      cur_t = nt;
    }
  }
  return 1;
}

/* Fused second line of a display row: demodulates line_idx directly from raw tap w[] and averages
   each pixel pair with r0[] straight into 32-bit aligned acc[FV_W] (zero r1[] buffer, zero spills). */
__attribute__((unused, noinline)) static int fv_direct_line_acc(const uint32_t *w, int nw, const fv_carr_t *carr,
                                                                const fv_sync_t *s, int32_t line_idx,
                                                                const int16_t *r0, int16_t *acc, int k, int first) {
  int32_t tq = (FV_HALF << 8) + 2 * (s->edge_q + line_idx * FV_LINE_Q + FV_ACT_Q) + 315 - 384 + 13;
  int32_t cur_t = (tq + 128) >> 8;
  int32_t end_t = (tq + 127 * 631 + 128) >> 8;
  if (cur_t < 0 || end_t + 3 >= nw) return 0;
  const uint32_t *wp = w + nw - 1;
  const uint32_t ph0 = carr->ph0, dph = (uint32_t)carr->dph;
  const int32_t blank = s->blank;
  int kp = k > 0 ? k - 1 : 0;
  int32_t half = (1 << kp) >> 1;
  uint32_t *a32 = (uint32_t *)acc;
  const uint32_t *p0 = (const uint32_t *)r0;
  int32_t co = 16384, sn = 0, g_ev = 0;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
  for (int p = 0; p < FV_W; p++) {
    if (!(p & 3))
      fv_phasor(ph0 + (uint32_t)(cur_t + 5) * dph + ((uint32_t)cur_t & 3u) * 0x800000u, &co, &sn);
    int32_t g = (blank - fv_tap4(wp - cur_t, co, sn)) * 4;
    if (g < -32767) g = -32767;
    else if (g > 32767) g = 32767;
    if (!(p & 1)) {
      g_ev = g;
    } else {
      int j = p >> 1;
      uint32_t u0 = p0[j];
      int32_t m0 = ((int32_t)(int16_t)(u0 & 0xFFFFu) + g_ev) >> 1;
      int32_t m1 = ((int32_t)(int16_t)(u0 >> 16) + g) >> 1;
      if (first) {
        a32[j] = (uint32_t)(uint16_t)m0 | ((uint32_t)(uint16_t)m1 << 16);
      } else {
        uint32_t ua = a32[j];
        int32_t a0 = (int16_t)(ua & 0xFFFFu), a1 = (int16_t)(ua >> 16);
        a0 += (m0 - a0 + half) >> kp;
        a1 += (m1 - a1 + half) >> kp;
        a32[j] = (uint32_t)(uint16_t)a0 | ((uint32_t)(uint16_t)a1 << 16);
      }
    }
    tq += 631;
    int32_t nt = (tq + 128) >> 8;
    if (nt - cur_t == 2) co = -co, sn = -sn;
    else { int32_t tmp = co; co = sn, sn = -tmp; }
    cur_t = nt;
  }
  return 1;
}

/* Update an aligned int16_t acc[FV_W] row from two field lines (or one) using 32-bit packed
   loads/stores (64 words/row = half the RAM accesses of int16_t RMW). For a pair, effective shift
   is k-1 (matches two sequential shift-k updates). */
__attribute__((unused, noinline)) static void fv_acc_pair(int16_t *acc, const int16_t *r0, const int16_t *r1,
                                                          int k, int first) {
  uint32_t *a32 = (uint32_t *)acc;
  const uint32_t *p0 = (const uint32_t *)r0, *p1 = (const uint32_t *)r1;
  int kp = k > 0 ? k - 1 : 0;
  int32_t half = (1 << kp) >> 1;
  if (first) {
    for (int j = 0; j < FV_W / 2; j++) {
      uint32_t u0 = p0[j], u1 = p1[j];
      int32_t g0 = ((int32_t)(int16_t)(u0 & 0xFFFFu) + (int32_t)(int16_t)(u1 & 0xFFFFu)) >> 1;
      int32_t g1 = ((int32_t)(int16_t)(u0 >> 16) + (int32_t)(int16_t)(u1 >> 16)) >> 1;
      a32[j] = (uint32_t)(uint16_t)g0 | ((uint32_t)(uint16_t)g1 << 16);
    }
    return;
  }
  for (int j = 0; j < FV_W / 2; j++) {
    uint32_t ua = a32[j], u0 = p0[j], u1 = p1[j];
    int32_t a0 = (int16_t)(ua & 0xFFFFu), a1 = (int16_t)(ua >> 16);
    int32_t g0 = ((int32_t)(int16_t)(u0 & 0xFFFFu) + (int32_t)(int16_t)(u1 & 0xFFFFu)) >> 1;
    int32_t g1 = ((int32_t)(int16_t)(u0 >> 16) + (int32_t)(int16_t)(u1 >> 16)) >> 1;
    a0 += (g0 - a0 + half) >> kp;
    a1 += (g1 - a1 + half) >> kp;
    a32[j] = (uint32_t)(uint16_t)a0 | ((uint32_t)(uint16_t)a1 << 16);
  }
}

__attribute__((unused, noinline)) static void fv_acc_one(int16_t *acc, const int16_t *r0, int k, int first) {
  uint32_t *a32 = (uint32_t *)acc;
  const uint32_t *p0 = (const uint32_t *)r0;
  int32_t half = (1 << k) >> 1;
  if (first) {
    for (int j = 0; j < FV_W / 2; j++) a32[j] = p0[j];
    return;
  }
  for (int j = 0; j < FV_W / 2; j++) {
    uint32_t ua = a32[j], u0 = p0[j];
    int32_t a0 = (int16_t)(ua & 0xFFFFu), a1 = (int16_t)(ua >> 16);
    int32_t g0 = (int16_t)(u0 & 0xFFFFu), g1 = (int16_t)(u0 >> 16);
    a0 += (g0 - a0 + half) >> k;
    a1 += (g1 - a1 + half) >> k;
    a32[j] = (uint32_t)(uint16_t)a0 | ((uint32_t)(uint16_t)a1 << 16);
  }
}

/* Lighter fv_levels32: every 4th row, every 4th column (8x fewer RAM loads, < 0.3 ms at 48 MHz) */
__attribute__((unused, noinline)) FV_SMALL static void fv_levels32_fast(const int16_t *acc, int n, int32_t *lo, int32_t *hi) {
  int32_t s1 = 0, rows = 0;
  uint32_t s2 = 0;
  for (int i = 0; i < n; i += 4 * FV_W) {
    if (acc[i] == -32768) continue;
    const int16_t *a = acc + i;
    int32_t r = 0;
    for (int p = 0; p < FV_W; p += 4) r += a[p];
    s1 += r, rows++;
  }
  if (!rows) {
    *lo = 0, *hi = 1;
    return;
  }
  int32_t m = s1 / (rows * (FV_W / 4));
  for (int i = 0; i < n; i += 4 * FV_W) {
    if (acc[i] == -32768) continue;
    const int16_t *a = acc + i;
    uint32_t r = 0;
    for (int p = 0; p < FV_W; p += 4) {
      int32_t d = a[p] - m;
      if (d > 4095) d = 4095;
      if (d < -4095) d = -4095;
      r += (uint32_t)(d * d);
    }
    s2 += r >> 6;
  }
  uint32_t var = s2 / (uint32_t)rows * 2u, sd = 0;
  for (uint32_t b = 1u << 15; b; b >>= 1)
    if ((sd | b) * (sd | b) <= var) sd |= b;
  if (!sd) sd = 1;
  *lo = m - 2 * (int32_t)sd;
  *hi = m + 2 * (int32_t)sd;
}

/* ---- I/Q Line-Sequential Color Demodulator (VID_COLOR) ----
 * TX sends standard negative AM luminance Y on I, and Q = 0 during sync/blanking so carrier
 * phase lock is unaffected. During active video, even active lines (20, 22, ..) carry
 * Q = +0.70 * Cb and odd active lines (21, 23, ..) carry Q = +0.70 * Cr (Cb, Cr in [-0.5, +0.5],
 * low-passed to 600 kHz).
 *
 * fv_tap4_iq extracts both Y_env = ((u*co + v*sn) >> 12) + 16384 and C = (v*co - u*sn) >> 12
 * (= +16 * A * Q_tx) from the same 4 tap loads, cancelling DC and the -1.5 MHz mirror on both
 * axes. Pairs of horizontal pixels are averaged into 64-wide 4:2:0 int8_t chroma rows ([-127,127]),
 * calibrated directly against sync height (s->tip - s->blank = 4 * A). Pure int32, zero spills. */
#define FV_CHROMA_K 186514               /* round(255 / (2 * 4 * 0.70) * 4096) for sum of 2 pixels */

static inline int32_t fv_tap4_iq(const uint32_t *q, int32_t co, int32_t sn, int32_t *c_out) {
  uint32_t a = q[0], c = q[-2];
  int32_t u = fv_i(a) - fv_i(c);
  int32_t v = fv_q(c) - fv_q(a);
  uint32_t b = q[-1], d = q[-3];
  u += fv_q(d) - fv_q(b);
  v += fv_i(d) - fv_i(b);
  *c_out = (v * co - u * sn) >> 12;
  return ((u * co + v * sn) >> 12) + 16384;
}

/* Refine carr->ph0 strictly over Q=0 sync tip + early back porch (0.7..7.3 us, 40 tap samples,
   ending 2.1 us before active video) so saturated left-edge colors cannot bias carrier phase. */
__attribute__((unused, noinline)) FV_SMALL static void fv_direct_color_ph(const uint32_t *w, int nw,
                                                                          const fv_sync_t *s, fv_carr_t *carr) {
  const uint32_t *wp = w + nw - 1;
  const uint32_t dph = (uint32_t)carr->dph;
  int32_t sr = 0, si = 0;
  for (int i = 0; i < s->lines; i++) {
    int32_t t_edge = FV_HALF + ((s->edge_q + i * FV_LINE_Q) >> 7);
    int32_t t0 = (t_edge + 4) & ~3;
    if (t0 < 0 || t0 + 40 > nw) continue;
    const uint32_t *b = wp - t0;
    int32_t r = 0, j = 0;
    for (int n = 0; n < 40; n += 4, b -= 4) {
      uint32_t x0 = b[0], x1 = b[-1], x2 = b[-2], x3 = b[-3];
      r += (fv_i(x0) - fv_i(x2)) + (fv_q(x3) - fv_q(x1));
      j += (fv_q(x2) - fv_q(x0)) + (fv_i(x3) - fv_i(x1));
    }
    r >>= 4;
    j >>= 4;
    if (r > 2048) r = 2048; else if (r < -2048) r = -2048;
    if (j > 2048) j = 2048; else if (j < -2048) j = -2048;
    int32_t c, sn;
    fv_phasor((uint32_t)(t0 + 20) * dph, &c, &sn);
    sr += (r * c + j * sn) >> 14;
    si += (j * c - r * sn) >> 14;
  }
  if (sr || si) carr->ph0 = (uint32_t)(fv_atan2(si, sr) * 4096);
}

static inline int32_t fv_chroma_scale(const fv_sync_t *s) {
  int32_t span = s->tip - s->blank;
  if (span < 4) span = 4;
  return FV_CHROMA_K / span;
}

static inline int8_t fv_chroma_put(int8_t cur, int32_t c_sum, int32_t c_scale, int kc, int c_first) {
  int32_t v = (c_sum * c_scale + 2048) >> 12;
  if (v < -127) v = -127;
  else if (v > 127) v = 127;
  if (c_first || kc <= 0) return (int8_t)v;
  int32_t a = cur;
  a += (v - a + ((1 << kc) >> 1)) >> kc;
  if (a < -127) a = -127;
  else if (a > 127) a = 127;
  return (int8_t)a;
}

/* Color variant of fv_direct_line: extracts 128 Y pixels into out[FV_W] and updates 64 chroma
   samples in cacc[FV_W/2] (Cb on even active lines, Cr on odd active lines). */
__attribute__((unused, noinline)) static int fv_direct_line_color(const uint32_t *w, int nw, const fv_carr_t *carr,
                                                                  const fv_sync_t *s, int32_t line_idx, int16_t *out,
                                                                  int8_t *cacc, int kc, int c_first) {
  int32_t tq = (FV_HALF << 8) + 2 * (s->edge_q + line_idx * FV_LINE_Q + FV_ACT_Q) + 315 - 384 + 13;
  int32_t cur_t = (tq + 128) >> 8;
  int32_t end_t = (tq + 127 * 631 + 128) >> 8;
  if (cur_t < 0 || end_t + 3 >= nw) return 0;
  const uint32_t *wp = w + nw - 1;
  const uint32_t ph0 = carr->ph0, dph = (uint32_t)carr->dph;
  const int32_t blank = s->blank, c_scale = fv_chroma_scale(s);
  int32_t co = 16384, sn = 0, c_ev = 0;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
  for (int p = 0; p < FV_W; p++) {
    if (!(p & 3))
      fv_phasor(ph0 + (uint32_t)(cur_t + 5) * dph + ((uint32_t)cur_t & 3u) * 0x800000u, &co, &sn);
    int32_t cv;
    int32_t g = (blank - fv_tap4_iq(wp - cur_t, co, sn, &cv)) * 4;
    if (g < -32767) g = -32767;
    else if (g > 32767) g = 32767;
    out[p] = (int16_t)g;
    if (!(p & 1)) {
      c_ev = cv;
    } else {
      int j = p >> 1;
      cacc[j] = fv_chroma_put(cacc[j], c_ev + cv, c_scale, kc, c_first);
    }
    tq += 631;
    int32_t nt = (tq + 128) >> 8;
    if (nt - cur_t == 2) co = -co, sn = -sn;
    else { int32_t tmp = co; co = sn, sn = -tmp; }
    cur_t = nt;
  }
  return 1;
}

/* Color variant of fv_direct_line_acc: fuses second Y line with r0[] into acc[FV_W] and updates
   64 chroma samples in cacc[FV_W/2] in one pass over the raw tap words. */
__attribute__((unused, noinline)) static int fv_direct_line_acc_color(const uint32_t *w, int nw, const fv_carr_t *carr,
                                                                      const fv_sync_t *s, int32_t line_idx,
                                                                      const int16_t *r0, int16_t *acc, int k, int first,
                                                                      int8_t *cacc, int kc, int c_first) {
  int32_t tq = (FV_HALF << 8) + 2 * (s->edge_q + line_idx * FV_LINE_Q + FV_ACT_Q) + 315 - 384 + 13;
  int32_t cur_t = (tq + 128) >> 8;
  int32_t end_t = (tq + 127 * 631 + 128) >> 8;
  if (cur_t < 0 || end_t + 3 >= nw) return 0;
  const uint32_t *wp = w + nw - 1;
  const uint32_t ph0 = carr->ph0, dph = (uint32_t)carr->dph;
  const int32_t blank = s->blank, c_scale = fv_chroma_scale(s);
  int kp = k > 0 ? k - 1 : 0;
  int32_t half = (1 << kp) >> 1;
  uint32_t *a32 = (uint32_t *)acc;
  const uint32_t *p0 = (const uint32_t *)r0;
  int32_t co = 16384, sn = 0, g_ev = 0, c_ev = 0;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
  for (int p = 0; p < FV_W; p++) {
    if (!(p & 3))
      fv_phasor(ph0 + (uint32_t)(cur_t + 5) * dph + ((uint32_t)cur_t & 3u) * 0x800000u, &co, &sn);
    int32_t cv;
    int32_t g = (blank - fv_tap4_iq(wp - cur_t, co, sn, &cv)) * 4;
    if (g < -32767) g = -32767;
    else if (g > 32767) g = 32767;
    if (!(p & 1)) {
      g_ev = g;
      c_ev = cv;
    } else {
      int j = p >> 1;
      uint32_t u0 = p0[j];
      int32_t m0 = ((int32_t)(int16_t)(u0 & 0xFFFFu) + g_ev) >> 1;
      int32_t m1 = ((int32_t)(int16_t)(u0 >> 16) + g) >> 1;
      if (first) {
        a32[j] = (uint32_t)(uint16_t)m0 | ((uint32_t)(uint16_t)m1 << 16);
      } else {
        uint32_t ua = a32[j];
        int32_t a0 = (int16_t)(ua & 0xFFFFu), a1 = (int16_t)(ua >> 16);
        a0 += (m0 - a0 + half) >> kp;
        a1 += (m1 - a1 + half) >> kp;
        a32[j] = (uint32_t)(uint16_t)a0 | ((uint32_t)(uint16_t)a1 << 16);
      }
      cacc[j] = fv_chroma_put(cacc[j], c_ev + cv, c_scale, kc, c_first);
    }
    tq += 631;
    int32_t nt = (tq + 128) >> 8;
    if (nt - cur_t == 2) co = -co, sn = -sn;
    else { int32_t tmp = co; co = sn, sn = -tmp; }
    cur_t = nt;
  }
  return 1;
}

/* Integer BT.601 full-range YUV -> RGB565 (native or byte-swapped for ST7735S SPI1 DMA). */
static inline uint16_t fv_rgb565_from_d(int32_t y, int32_t dr, int32_t dg, int32_t db) {
  int32_t r = y + dr, g = y - dg, b = y + db;
  if (r < 0) r = 0; else if (r > 255) r = 255;
  if (g < 0) g = 0; else if (g > 255) g = 255;
  if (b < 0) b = 0; else if (b > 255) b = 255;
  return (uint16_t)(((uint32_t)(r & 0xF8) << 8) | ((uint32_t)(g & 0xFC) << 3) | ((uint32_t)b >> 3));
}

static inline uint16_t fv_yuv_rgb565(int32_t y, int32_t u, int32_t v) {
  return fv_rgb565_from_d(y, (359 * v + 128) >> 8, (88 * u + 183 * v + 128) >> 8, (454 * u + 128) >> 8);
}

static inline uint16_t fv_yuv_rgb565_be(int32_t y, int32_t u, int32_t v) {
  uint32_t c = fv_yuv_rgb565(y, u, v);
  return (uint16_t)((c >> 8) | ((c & 0xFFu) << 8));
}
#endif
