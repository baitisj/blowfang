/* ssb_core.h: single sideband (USB / LSB) out of complex I/Q, for SURF on the Mini, with no
 * hardware in it, so the PC tests it as it is (mod/host/ssb_host.c).
 *
 * Jeff, 2026-12-13: "Right now we have DSB -- so let's remove that and instead add LSB and USB
 * for 2m and 13 cm where we can actually receive SSB." The BK4829's DSB plays both sidebands
 * on top of each other; the AC695N's FM receiver hands us complex I/Q (HF_CON1 bit 1, ~601.6 or
 * 752 kS/s, mod/iqpan_core.h), and from complex samples one sideband can be kept alone.
 *
 * The Weaver way, all in int32 (no 64-bit arithmetic: the pi32v2 compiler's faults):
 *   1. the caller tunes the I/Q so that the sideband's middle (the listening frequency + 1.5 kHz
 *      for USB, - 1.5 kHz for LSB) sits near fs / 4 (ssb_tuning), and turning the samples by
 *      -1/4 of a cycle each (j^-n: swaps and signs, no products) brings it near 0 Hz;
 *   2. two cascaded integrate-and-dump stages (a second-order CIC) take the rate down to 8 kHz
 *      (75.2 input samples a point at 601.6 kS/s, 94 at 752 kS/s; see ssb_block);
 *   3. at 8 kHz, a phase accumulator turns the point by what is left (under +-1 kHz), so the
 *      middle is at 0 Hz exactly; the products are 8,000 a second instead of 601,600 (run
 *      mini-surfssb-c: one product per input sample took most of the CPU in the interrupt);
 *   4. a 33-tap low-pass (Hamming window: -6 dB at 1.35 kHz, -14 dB at 1.5, -35 dB from
 *      1.7 kHz) keeps +-1.35 kHz on I and Q, so 150-2850 Hz of audio;
 *   5. back up by 1.5 kHz (a 16-step table: 1500 / 8000 = 3 / 16), and the real part is the
 *      audio: the other sideband has been filtered away in step 4;
 *   6. an AGC: a peak follower (fast up, ~0.5 s down) sets the gain so speech peaks near
 *      SSB_TARGET, at most SSB_GMAX.
 * The sign: a carrier above the I/Q's tuning is at a positive frequency (iqpan_core.h).
 * SPDX-License-Identifier: MIT */
#ifndef SSB_CORE_H
#define SSB_CORE_H
#include <stdint.h>

#define SSB_TAPS 33
#define SSB_TARGET 12000        /* AGC: speech peaks here (of 32767) */
#define SSB_GMAX 4096           /* AGC: the most gain, x16 (256 = x16 ... the gain is x / 16) */

/* the low-pass at 8 kHz: 33 taps, cut-off 1.35 kHz, Hamming window, Q15, sum 32768 */
static const int16_t SSB_LP[SSB_TAPS] = {
    -50,
    -12,
    65,
    119,
    29,
    -212,
    -351,
    -61,
    570,
    853,
    98,
    -1381,
    -2012,
    -126,
    4294,
    9027,
    11068,
    9027,
    4294,
    -126,
    -2012,
    -1381,
    98,
    853,
    570,
    -61,
    -351,
    -212,
    29,
    119,
    65,
    -12,
    -50,
};

typedef struct {
  uint32_t ph, step;            /* step 3: the phase (a turn = 2^32) and its step at 8 kHz */
  uint32_t i1, q1, i2, q2;      /* step 2: the integrators (they wrap: unsigned) */
  uint32_t ci, cq;              /* (the second integrator at the last dump, for the first comb) */
  int32_t di1, dq1;             /* (the first comb's last output, for the second) */
  int n, d, dk;                 /* groups of 4 in this point, D now, the 19/18 (24/23) pattern's place */
  uint32_t fs;                  /* the input rate */
  int16_t hi[2 * SSB_TAPS], hq[2 * SSB_TAPS];
  int hp;                       /* the FIR's ring (each point written twice, TAPS apart: the last
                                   TAPS points always in one piece) */
  uint32_t wk;                  /* step 4's place, 0..15 */
  int usb;                      /* 1 USB, 0 LSB */
  int32_t pk;                   /* step 5: the peak follower (x16) */
  int32_t gain;                 /* x16 */
} ssb_t;

/* sin(2 pi k / 16) in Q15: step 4's table */
static const int16_t SSB_W16[16] = {
    0,
    12540,
    23170,
    30274,
    32767,
    30274,
    23170,
    12540,
    0,
    -12540,
    -23170,
    -30274,
    -32767,
    -30274,
    -23170,
    -12540,
};

/* 2^32 / fs x f, for |f| up to ~1 MHz, without 64-bit products */
static uint32_t ssb_step(int32_t f_hz, uint32_t fs) {
  uint32_t q = 0xFFFFFFFFu / fs, r = 0xFFFFFFFFu - q * fs + 1u;    /* 2^32 = q fs + r */
  uint32_t a = (uint32_t)(f_hz < 0 ? -f_hz : f_hz);
  uint32_t s = a * q + (uint32_t)(((r >> 8) * (a >> 4)) / (fs >> 12));   /* (r a / fs, close) */
  return f_hz < 0 ? 0u - s : s;
}

#define SSB_RATE 8000u         /* the points' rate */
/* the kHz to tune the I/Q to for listening at hz (USB or LSB): the sideband's middle near fs/4 */
static uint32_t ssb_tuning(uint32_t hz, int usb, uint32_t fs) {
  uint32_t mid = usb ? hz + 1500u : hz - 1500u;
  return (mid - fs / 4u + 500u) / 1000u;
}
/* what step 3 turns by: the sideband's middle less fs/4, off_hz being the listening frequency
   less the I/Q's tuning */
static int32_t ssb_rest(int32_t off_hz, int usb, uint32_t fs) {
  return off_hz + (usb ? 1500 : -1500) - (int32_t)(fs / 4u);
}
/* off_hz: the listening frequency less the I/Q's tuning (fs/4 -+ 1.5 kHz, within +-1 kHz: from
   ssb_tuning); usb 1 / 0; fs 601600 or 752000 */
static void ssb_init(ssb_t *s, int32_t off_hz, int usb, uint32_t fs) {
  for (int k = 0; k < 2 * SSB_TAPS; k++) s->hi[k] = s->hq[k] = 0;
  s->ph = 0;
  s->i1 = s->q1 = s->i2 = s->q2 = s->ci = s->cq = s->di1 = s->dq1 = 0;
  s->n = 0;
  s->dk = 0;
  s->fs = fs;
  s->d = fs >= 700000u ? 24 : 19;
  s->hp = 0;
  s->wk = 0;
  s->usb = usb;
  s->pk = 0;
  s->gain = 256;
  s->step = ssb_step(-ssb_rest(off_hz, usb, fs), SSB_RATE);
}
/* the listening frequency moved (the filter's state kept) */
static void ssb_retune(ssb_t *s, int32_t off_hz) {
  s->step = ssb_step(-ssb_rest(off_hz, s->usb, s->fs), SSB_RATE);
}

/* sin of a phase (a turn = 2^32), Q15: iqpan_core.h's table, 1024 a turn */
#define SSB_SIN(ph) iq_sin((ph) >> 22)
#define SSB_COS(ph) iq_cos((ph) >> 22)

/* one 8 kHz complex point: low-pass, up 1.5 kHz, the real part, the AGC; the audio sample */
static int16_t ssb_point(ssb_t *s, int32_t pi, int32_t pq) {
  int32_t ai, aq, y;
  const int16_t *a, *b;
  int16_t vi = (int16_t)(pi > 32767 ? 32767 : pi < -32768 ? -32768 : pi);
  int16_t vq = (int16_t)(pq > 32767 ? 32767 : pq < -32768 ? -32768 : pq);
  s->hi[s->hp] = s->hi[s->hp + SSB_TAPS] = vi;
  s->hq[s->hp] = s->hq[s->hp + SSB_TAPS] = vq;
  s->hp = s->hp + 1 == SSB_TAPS ? 0 : s->hp + 1;
  a = s->hi + s->hp;                       /* the last TAPS points, oldest first */
  b = s->hq + s->hp;
  /* the taps are symmetric: the two ends added first, half the products (on the Mini's 13 cm
     receiver every cycle of a point counts: run mini-13cm-ssb-h5). The taps' magnitudes add up
     to 49,588 < 2^16, so no sum reaches 2^31 */
  ai = a[SSB_TAPS / 2] * SSB_LP[SSB_TAPS / 2];
  aq = b[SSB_TAPS / 2] * SSB_LP[SSB_TAPS / 2];
  for (int k = 0; k < SSB_TAPS / 2; k++) {
    ai += (a[k] + a[SSB_TAPS - 1 - k]) * SSB_LP[k];
    aq += (b[k] + b[SSB_TAPS - 1 - k]) * SSB_LP[k];
  }
  ai >>= 15;
  aq >>= 15;
  /* up (USB) or down (LSB) 1.5 kHz: Re{(ai + j aq)(cos + j sin)} = ai cos - aq sin */
  {
    uint32_t k = s->wk;
    int32_t c = SSB_W16[(k + 4u) & 15u], sn = SSB_W16[k];
    if (!s->usb) sn = -sn;
    y = (ai * c - aq * sn) >> 15;
    s->wk = (k + 3u) & 15u;
  }
  /* the AGC (x16 levels) */
  {
    int32_t a = (y < 0 ? -y : y) * 16;
    if (a > s->pk) s->pk += (a - s->pk) >> 2;
    else s->pk -= s->pk >> 12;              /* (8 kHz: ~0.5 s a 1/e) */
    if (s->pk < 16) s->pk = 16;
    s->gain = (int32_t)(((uint32_t)SSB_TARGET * 16u * 16u) / (uint32_t)s->pk);
    if (s->gain > SSB_GMAX) s->gain = SSB_GMAX;
  }
  y = (y * s->gain) >> 4;
  if (y > 32767) y = 32767;
  if (y < -32768) y = -32768;
  return (int16_t)y;
}

/* n complex input samples (interleaved int32 I, Q; n a multiple of 4); the audio into out (at
 * most max points). Returns the points made. Each group of 4 samples turned by j^-n and summed
 * (a 4-sample boxcar, its nulls at +-fs/4 and fs/2, so the products-free step 1 is also a first
 * decimation by 4); the CIC then runs at fs/4 with D/4 (18.8 at 601.6 kS/s: 19, 19, 19, 19, 18;
 * 23.5 at 752: 24, 23). In the interrupt for every half (run mini-surfssb-d: a sample at a time
 * the main loop still starved). The input is taken as |I|, |Q| < 2^17 (the FM receiver's are
 * hundreds), so the sums fit: 4 x 2^17 x 24^2 < 2^31. */
static int ssb_block(ssb_t *s, const int32_t *iq, int n, int16_t *out, int max) {
  int no = 0;
  uint32_t i1 = s->i1, q1 = s->q1, i2 = s->i2, q2 = s->q2;
  for (int i = 0; i + 4 <= n; i += 4, iq += 8) {
    int32_t mi = iq[0] + iq[3] - iq[4] - iq[7];   /* a0 + b1 - a2 - b3 */
    int32_t mq = iq[1] - iq[2] - iq[5] + iq[6];   /* b0 - a1 - b2 + a3 */
    i1 += (uint32_t)mi;
    q1 += (uint32_t)mq;
    i2 += i1;
    q2 += q1;
    if (++s->n >= s->d) {
      /* the combs: the first stage's sum over the point, then the second's */
      int32_t o1 = (int32_t)(i2 - s->ci), o2 = (int32_t)(q2 - s->cq);
      int32_t pi, pq, c, sn, ri, rq;
      s->ci = i2;
      s->cq = q2;
      pi = o1 - s->di1;
      pq = o2 - s->dq1;
      s->di1 = o1;
      s->dq1 = o2;
      /* the gain 4 D^2 out, then x 8 */
      pi = (pi / s->d) / s->d * 2;
      pq = (pq / s->d) / s->d * 2;
      pi = pi > 32767 ? 32767 : pi < -32768 ? -32768 : pi;
      pq = pq > 32767 ? 32767 : pq < -32768 ? -32768 : pq;
      c = SSB_COS(s->ph);                   /* step 3: the rest of the turn */
      sn = SSB_SIN(s->ph);
      s->ph += s->step;
      ri = (pi * c - pq * sn) >> 15;
      rq = (pi * sn + pq * c) >> 15;
      if (no < max) out[no++] = ssb_point(s, ri, rq);
      s->n = 0;
      s->dk = s->fs < 700000u ? (s->dk == 4 ? 0 : s->dk + 1) : (s->dk ^ 1);
      s->d = s->fs < 700000u ? (s->dk == 4 ? 18 : 19) : (s->dk ? 23 : 24);
    }
  }
  s->i1 = i1;
  s->q1 = q1;
  s->i2 = i2;
  s->q2 = q2;
  return no;
}
#endif
