/* b13ssb.c: USB and LSB on 13 cm from the 2.4 GHz receiver (mod/bt13_rx.h), a bench probe for
 * Jeff's "add LSB and USB for 2m and 13 cm" (2026-12-13). Receive only.
 *
 * The tap gives 6 MS/s complex I/Q a grab; grabs armed back to back (the FSTV thread's runs:
 * no hang with no gap) make an unbroken stream. Each grab of 750 words (125 us) becomes one
 * 8 kHz point, made while the next grab fills (run mini-13cm-ssb-b: ~7,900 points a second, no
 * grab late). The tap writes each grab time-reversed (FSTV thread, run mini-13cm-vid-n) with the
 * frequency's sign kept, so a grab's point is the true one conjugated (times a fixed phase): the
 * points are conjugated (C 1).
 *
 * Three front ends:
 *   zero IF (bs_phase, bs_if 0): the LO on the sideband's middle, every BS_STRIDE-th word summed
 *     (a boxcar). Run mini-13cm-ssb-c: near its LO this receiver has NO image rejection (a carrier
 *     600 Hz off and its mirror equal to 0.1 dB), so both sidebands land on each other.
 *   low IF (bs_phase, bs_if 1): the LO 1.5 MHz (fs/4) under the middle, groups of 4 words turned
 *     by (-j)^k and summed. Run mini-13cm-ssb-d measured the image against the LO offset (0 dB
 *     within ~25 kHz, 2-4 dB at 100-400 kHz, 7.5 dB at 1.5 MHz), but run mini-13cm-ssb-e found
 *     the grabs' re-arm jitter (~1 us, a quarter turn at 1.5 MHz) scrambles the phase from grab
 *     to grab: no carrier line at all.
 *   offset (bs_off, the one used, and SURF's): 16 kHz points (375-word grabs, every 5th word),
 *     the LO 4 kHz under the middle for USB, over it for LSB, so the receiver's image of the
 *     passband falls 5.15-7.85 kHz beyond the dial on the far side instead of on the other
 *     sideband; (-j)^n or j^n brings the middle to 0 Hz, 1 3 3 1 and every other point make
 *     8 kHz. Run mini-13cm-ssb-g2 (Pluto carrier ~700 Hz under 2405.000): USB heard it from a dial
 *     1 kHz under it and not from 1 kHz over it, LSB the other way, neither from 10 kHz off.
 * Then a slow mean takes any offset out, an 8 kHz phase accumulator turns the point by what the
 * kHz tuning left, and mod/ssb_core.h's ssb_point does the rest (the 33-tap low-pass, back up
 * 1.5 kHz, the real part, the AGC).
 *
 * Bench lines (tenths of a dB where levels):
 *   "bs img K X raw L M corr L M fl F a A b B": the LO X kHz under 2405.000 MHz, 512-word grabs,
 *     the FFT's bin +K (the carrier) and -K (its image), raw and corrected (a Q15, b Q12);
 *   "bs fft C IF corr X top HZ L mir M fl F": 512 points of the 8 kHz stream, the strongest bin
 *     (HZ from 2405.000 MHz) and the level at -HZ;
 *   "bs usb|lsb C IF corr X dial D pts N late L g16 G pk P": SSB phases (D Hz from 2405 MHz; pts
 *     points a second; late = grabs finished before they were waited on, a gap; g16 the AGC's
 *     gain x16, low = strong; pk the level before the AGC; 4095 = silence);
 *   "bs off usb|lsb dial D pts N late L g16 G pk P": bs_off's phases (main: dial 1 kHz under the
 *     carrier, 1 kHz over, 10 kHz over, 6.5 kHz over; "bs tune K vt V": V 0 = the PLL locked).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

#ifndef BS_WAIT_S
#define BS_WAIT_S 8
#endif
#ifndef BS_PHASE_S
#define BS_PHASE_S 8
#endif
#define BS_W 750u               /* words a grab: 125 us at 6 MS/s */
#ifndef BS_STRIDE
#define BS_STRIDE 3             /* zero IF: every 3rd word summed (run mini-13cm-ssb-a summed all 750
                                   and took ~235 us a grab: half the stream lost) */
#endif
#ifndef BS_OFF_STRIDE
#define BS_OFF_STRIDE 5         /* bs_off: every 5th of 375 words (run mini-13cm-ssb-f: every 3rd made
                                   every grab late, ~65.5 us a point for 62.5) */
#endif
#ifndef BS_GSTEP
#define BS_GSTEP 12             /* low IF: a group of 4 words every 12 (252 words a grab) */
#endif
#define BS_IF_KHZ 1500u         /* fs / 4 */

static const mm_api_t *M;
#define B13_API M
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "bt13_rx.h"
#include "iqpan_core.h"
#include "ssb_core.h"
#pragma clang diagnostic pop

static uint32_t bs_buf[2][BS_W + 16];
static uint32_t bs_cur;
static uint32_t bs_stride = BS_STRIDE;
static uint32_t bs_w = BS_W;                /* words a grab (bs_off: half, 16 kHz points) */
static uint32_t bs_odd;                    /* low IF: every other point negated */
static int bs_if;                           /* 1: the low-IF front end */
static int bs_corr;                         /* 1: the I/Q correction (low IF: in bs_point) */
static ssb_t bs;
static char bs_t[160];
static int32_t bs_x[2 * IQ_N];             /* 512 points, then the FFT */
static uint32_t bs_g[IQ_N + 16];           /* bs_img's grab */
static int32_t bs_pw[IQ_N];                /* bs_fft: each bin's level summed (eighths of a dB) */
static int32_t bs_a, bs_b = 4096;          /* the correction: Q' = (Q - a I) b; a Q15, b Q12 */
static int32_t bs_car_hz;                  /* the carrier above 2405.000 MHz that bs_fft found */
static int bs_car_ok;
static int bs_gap;                          /* bs_off: 1 a key scan every 64 ms, 2 and a poll every 250 ms */

static void bs_say(void) {
  M->say(bs_t);
}

static int32_t bs_clamp(int32_t v, int32_t m) { return v > m ? m : v < -m ? -m : v; }

static uint32_t bs_isqrt(uint32_t v) {
  uint32_t r = 0, b = 1u << 30;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) v -= r + b, r = (r >> 1) + b;
    else r >>= 1;
    b >>= 2;
  }
  return r;
}

/* a and b from the sums of I I, Q Q and I Q (each under 2^31): a = E[IQ] / E[II],
   b = sqrt(E[II] / E[(Q - a I)^2]), E[(Q - a I)^2] = E[QQ] - a E[IQ]; 0 when too few */
static int bs_est(int32_t sii, int32_t sqq, int32_t siq, int32_t *a, int32_t *b) {
  int32_t qp, r8;
  if ((sii >> 15) <= 0) return 0;
  *a = bs_clamp(siq / (sii >> 15), 32767);
  qp = sqq - (((*a >> 1) * (siq >> 15)) << 1);   /* (a E[IQ] is under E[QQ]: no overflow) */
  r8 = (qp >> 8) > 0 ? sii / (qp >> 8) : (1 << 22);
  if (r8 > (1 << 22)) r8 = 1 << 22;
  if (r8 < 16) r8 = 16;
  *b = (int32_t)(bs_isqrt((uint32_t)r8 << 8) << 4);   /* sqrt(ratio) x 4096 */
  if (*b > 32 * 4096) *b = 32 * 4096;
  return 1;
}

static int32_t bs_fixq(int32_t pi, int32_t pq) {
  int32_t q = bs_clamp(pq - ((bs_clamp(pi, 32767) * (bs_a >> 1)) >> 14), 32767);
  return bs_clamp(((q >> 3) * bs_b) >> 9, 32767);
}

static void bs_tune_say(uint32_t khz) {
  uint32_t vt = b13_tune(khz);
  char *p = mm_int(mm_put(bs_t, "bs tune "), (int32_t)(khz - 2400000u));
  mm_int(mm_put(p, " vt "), (int32_t)vt);   /* (0: the PLL locked) */
  bs_say();
}

static void bs_tune_khz(uint32_t khz) {
  bs_tune_say(khz - (bs_if ? BS_IF_KHZ : 0u));
}

static void bs_start(void) {
  bs_cur = 0;
  B13_DST = (uint32_t)(uintptr_t)bs_buf[0];
  B13_TAP = (bs_w << 16) | 1u;
}

static void bs_stop(void) {
  while (B13_TAP > 0xFFFFu) {}
}

/* the next 8 kHz point: wait for the grab, arm the next one, make this one's point; 1 when the
   grab was late */
static int bs_point(int conj, int32_t *pi_out, int32_t *pq_out) {
  uint32_t spin = 0, nx = bs_cur ^ 1u;
  int32_t pi, pq;
  const uint32_t *w = bs_buf[bs_cur];
  while (B13_TAP > 0xFFFFu && ++spin < 200000u) {}
  B13_DST = (uint32_t)(uintptr_t)bs_buf[nx];
  B13_TAP = (bs_w << 16) | 1u;              /* the next grab fills while this one is summed */
  if (bs_if) {
    /* x (-j)^k over a group k = 0..3: I gives (I0 - I2) + j (I3 - I1), Q the same */
    int32_t ir = 0, ii = 0, qr = 0, qi = 0;
    for (uint32_t k = 0; k + 4u <= BS_W; k += BS_GSTEP) {
      uint32_t w0 = w[k], w1 = w[k + 1u], w2 = w[k + 2u], w3 = w[k + 3u];
      ir += (int16_t)(w0 & 0xFFFFu) - (int16_t)(w2 & 0xFFFFu);
      ii += (int16_t)(w3 & 0xFFFFu) - (int16_t)(w1 & 0xFFFFu);
      qr += (int16_t)(w0 >> 16) - (int16_t)(w2 >> 16);
      qi += (int16_t)(w3 >> 16) - (int16_t)(w1 >> 16);
    }
    if (bs_corr) {
      qr = bs_fixq(ir, qr);
      qi = bs_fixq(ii, qi);
    }
    pi = ir - qi;                            /* I + j Q, both complex */
    pq = ii + qr;
    bs_odd ^= 1u;                            /* a grab is 750 words = 2 mod 4: (-j)^k starts each */
    if (bs_odd) pi = -pi, pq = -pq;          /* one at -1 times the last one's start */
  } else {
    pi = pq = 0;
    for (uint32_t k = 0; k < bs_w; k += bs_stride) {
      pi += (int16_t)(w[k] & 0xFFFFu);
      pq += (int16_t)(w[k] >> 16);
    }
  }
  bs_cur = nx;
  *pi_out = pi;
  *pq_out = conj ? -pq : pq;
  return spin == 0u;                        /* (finished before we looked: we were slow, a gap) */
}

static int32_t bs_db10(int32_t db8) { return db8 * 10 / 8; }

/* (probes kept for the record: runs mini-13cm-ssb-c/-d/-e) the image against the IF: the LO X below 2405.000 MHz (X = k x 11.72 kHz, the raw FFT's bins),
   512-word grabs (85 us, no sum), each one's offset out, the FFT; 2 s raw (and the correction
   measured on the words), then 2 s with it on each word */
static void bs_img_pass(int k, int corr, int32_t *lv, int32_t *mv, int32_t *fl, int32_t *ea, int32_t *eb) {
  uint32_t t0 = M->ms();
  int nb = 0, ne = 0;
  int32_t sl = 0, sm = 0, sf = 0, sa = 0, sb = 0;
  while (M->ms() - t0 < 2000u) {
    int32_t mi = 0, mq = 0, sii = 0, sqq = 0, siq = 0, a, b;
    int sh;
    if (!b13_grab(bs_g, IQ_N)) continue;
    for (int n = 0; n < IQ_N; n++) mi += (int16_t)(bs_g[n] & 0xFFFFu), mq += (int16_t)(bs_g[n] >> 16);
    mi /= IQ_N;
    mq /= IQ_N;
    for (int n = 0; n < IQ_N; n++) {
      int32_t i = bs_clamp((int16_t)(bs_g[n] & 0xFFFFu) - mi, 1448), q = bs_clamp((int16_t)(bs_g[n] >> 16) - mq, 1448);
      sii += i * i;
      sqq += q * q;
      siq += i * q;
      bs_x[2 * n] = i * 16;
      bs_x[2 * n + 1] = corr ? bs_fixq(i * 16, q * 16) : q * 16;
    }
    if (bs_est(sii, sqq, siq, &a, &b)) {
      sa += a;
      sb += b >> 4;
      ne++;
    }
    sh = iq_prep(bs_x, bs_x, 0, 0, &mi, &mq);
    iq_fft_sw(bs_x);
    {
      int32_t f = 0;
      for (int j = 0; j < IQ_N; j++) f += iq_db8(bs_x[2 * j], bs_x[2 * j + 1], sh);
      sf += f / IQ_N;
    }
    sl += iq_db8(bs_x[2 * k], bs_x[2 * k + 1], sh);
    sm += iq_db8(bs_x[2 * (IQ_N - k)], bs_x[2 * (IQ_N - k) + 1], sh);
    nb++;
    if ((nb & 7) == 0) M->poll();
  }
  if (nb == 0) nb = 1;
  *lv = bs_db10(sl / nb);
  *mv = bs_db10(sm / nb);
  *fl = bs_db10(sf / nb);
  *ea = ne ? sa / ne : 0;
  *eb = ne ? (sb / ne) << 4 : 4096;
}

/* every X; the correction measured at 1.5 MHz (the low IF) is kept in bs_a, bs_b */
static void bs_img(void) {
  static const uint8_t KS[] = {
      128,
  };
  int32_t ka = 0, kb = 4096;
  for (unsigned i = 0; i < sizeof KS; i++) {
    int k = KS[i];
    uint32_t x = ((uint32_t)k * 46875u + 2u) / 4u / 1000u;   /* k x 11.71875 kHz, to the kHz */
    int32_t l0, m0, f0, l1, m1, f1, a, b, a1, b1;
    char *p;
    bs_tune_say(2405000u - x);
    bs_a = 0;
    bs_b = 4096;
    bs_img_pass(k, 0, &l0, &m0, &f0, &a, &b);
    bs_a = a;
    bs_b = b;
    bs_img_pass(k, 1, &l1, &m1, &f1, &a1, &b1);
    if (k == 128) ka = a, kb = b;
    p = mm_int(mm_put(bs_t, "bs img "), k);
    p = mm_int(mm_put(p, " x "), (int32_t)x);
    p = mm_int(mm_put(p, " raw "), l0);
    p = mm_int(mm_put(p, " "), m0);
    p = mm_int(mm_put(p, " corr "), l1);
    p = mm_int(mm_put(p, " "), m1);
    p = mm_int(mm_put(p, " fl "), f0);
    p = mm_int(mm_put(p, " a "), a);
    mm_int(mm_put(p, " b "), b);
    bs_say();
    M->poll();
  }
  bs_a = ka;
  bs_b = kb;
}

/* a spectrum of the 8 kHz stream for 2405.000 MHz: blocks of 512 points (64 ms, no gaps), each
   one's offset out, a Hann window and the FFT, a line every 2 s */
static void bs_fft(int conj, int corr, int s) {
  uint32_t t0, tl;
  int nb = 0;
  bs_corr = corr;
  bs_tune_khz(2405000u);
  for (int k = 0; k < IQ_N; k++) bs_pw[k] = 0;
  t0 = tl = M->ms();
  for (;;) {
    int32_t mi = 0, mq = 0;
    int sh;
    bs_start();
    for (int n = 0; n < IQ_N; n++) (void)bs_point(conj, &bs_x[2 * n], &bs_x[2 * n + 1]);
    bs_stop();
    for (int n = 0; n < IQ_N; n++) mi += bs_x[2 * n] / IQ_N, mq += bs_x[2 * n + 1] / IQ_N;
    sh = iq_prep(bs_x, bs_x, mi, mq, &mi, &mq);   /* (the offset out, a Hann window) */
    for (int k = 0; k < IQ_N; k++) bs_pw[k] += iq_db8(bs_x[2 * k], bs_x[2 * k + 1], sh);
    nb++;
    M->poll();
    {
      uint32_t t = M->ms();
      if (t - tl >= 2000u && nb > 0) {
        int top = 3, ft, mir;
        int32_t fl = 0, hz;
        char *p;
        for (int k = 0; k < IQ_N; k++) {
          int f = k < IQ_N / 2 ? k : k - IQ_N;
          fl += bs_pw[k] / nb;
          if (f >= -3 && f <= 3) continue;   /* (the offset's leftovers) */
          if (bs_pw[k] > bs_pw[top]) top = k;
        }
        fl /= IQ_N;
        ft = top < IQ_N / 2 ? top : top - IQ_N;
        mir = (IQ_N - top) & (IQ_N - 1);
        hz = ft * 8000 / IQ_N;
        p = mm_int(mm_put(bs_t, "bs fft "), conj);
        p = mm_int(mm_put(p, " "), bs_if);
        p = mm_int(mm_put(p, " corr "), corr);
        p = mm_int(mm_put(p, " top "), hz);
        p = mm_int(mm_put(p, " L "), bs_db10(bs_pw[top] / nb));
        p = mm_int(mm_put(p, " mir "), bs_db10(bs_pw[mir] / nb));
        mm_int(mm_put(p, " fl "), bs_db10(fl));
        bs_say();
        if (conj && bs_pw[top] / nb > fl + 15 * 8 && (!bs_if || bs_pw[top] > bs_pw[mir] + 3 * 8 * nb)) {
          bs_car_hz = hz;                    /* (a carrier 15 dB over the floor, 3 dB over its image) */
          bs_car_ok = 1;
        }
        for (int k = 0; k < IQ_N; k++) bs_pw[k] = 0;
        nb = 0;
        tl = M->ms();
        if (tl - t0 >= (uint32_t)s * 1000u) return;
      }
    }
  }
}

/* one SSB phase: dial in usb/lsb, conj 1/0, corr, for s seconds, a line every 2 s */
__attribute__((unused)) static void bs_phase(uint32_t dial, int usb, int conj, int corr, int s) {
  uint32_t mid = usb ? dial + 1500u : dial - 1500u, khz = (mid + 500u) / 1000u;
  int32_t rest = (int32_t)mid - (int32_t)(khz * 1000u);    /* the middle above the tuning */
  uint32_t ph = 0, step = ssb_step(-rest, SSB_RATE), t0, tl, n = 0, late = 0;
  int32_t dci = 0, dcq = 0;                 /* any offset left, x 16 */
  uint32_t gsum = 0;                        /* (no 64-bit sums: README "Compiler faults") */
  bs_corr = corr;
  bs_tune_khz(khz);
  ssb_init(&bs, 0, usb, 601600u);           /* (only ssb_point is used: fs, step unused) */
  t0 = tl = M->ms();
  bs_start();
  for (;;) {
    int32_t si, sq, pi, pq;
    late += (uint32_t)bs_point(conj, &si, &sq);
    if (!bs_if && corr) {
      dci += (si * 16 - dci) >> 8;
      dcq += (sq * 16 - dcq) >> 8;
      si -= dci >> 4;
      sq = bs_fixq(si, sq - (dcq >> 4));
    } else {
      dci += (si * 16 - dci) >> 8;           /* (x16, ~30 ms: the offset, not the audio) */
      dcq += (sq * 16 - dcq) >> 8;
      si -= dci >> 4;
      sq -= dcq >> 4;
    }
    pi = bs_clamp(si >> 2, 32767);           /* (the turn's products under 2^31) */
    pq = bs_clamp(sq >> 2, 32767);
    {                                        /* turned by what the kHz tuning left */
      int32_t c = SSB_COS(ph), sn = SSB_SIN(ph), ri = (pi * c - pq * sn) >> 15, rq = (pi * sn + pq * c) >> 15;
      ph += step;
      (void)ssb_point(&bs, ri, rq);
    }
    gsum += (uint32_t)bs.gain;
    n++;
    if ((n & 1023u) == 0u) {
      uint32_t t = M->ms();
      if (t - tl >= 2000u) {
        char *p = mm_put(mm_put(bs_t, "bs "), usb ? "usb " : "lsb ");
        p = mm_int(p, conj);
        p = mm_int(mm_put(p, " "), bs_if);
        p = mm_int(mm_put(p, " corr "), corr);
        p = mm_int(mm_put(p, " dial "), (int32_t)(dial - 2405000000u));
        p = mm_int(mm_put(p, " pts "), (int32_t)(n * 1000u / (t - tl)));
        p = mm_int(mm_put(p, " late "), (int32_t)late);
        p = mm_int(mm_put(p, " g16 "), (int32_t)(gsum / n));
        mm_int(mm_put(p, " pk "), bs.pk);
        bs_stop();                            /* (the line and poll take ms: the stream breaks here) */
        bs_say();
        M->poll();
        n = late = 0;
        gsum = 0;
        tl = M->ms();
        if (tl - t0 >= (uint32_t)s * 1000u) return;
        bs_start();
      }
    }
  }
}

#define T2_CNT (*(volatile uint32_t *)0x1E0604u)   /* the image's timer 2: 24 MHz / 512, 21.33 us */
/* how long the breaks take: T2 ticks for 64 key scans, 8 polls, 64 points' work (BS_TIME) */
static void bs_time(void) {
  uint32_t t0, tk, tp, tw;
  int32_t si, sq;
  t0 = T2_CNT & 0xFFFFu;
  for (int i = 0; i < 64; i++) (void)M->keys();
  tk = ((T2_CNT & 0xFFFFu) - t0) & 0xFFFFu;
  t0 = T2_CNT & 0xFFFFu;
  for (int i = 0; i < 8; i++) (void)M->poll();
  tp = ((T2_CNT & 0xFFFFu) - t0) & 0xFFFFu;
  bs_w = BS_W / 2u;
  bs_stride = BS_OFF_STRIDE;
  bs_start();
  t0 = T2_CNT & 0xFFFFu;
  for (int i = 0; i < 64; i++) (void)bs_point(1, &si, &sq);
  tw = ((T2_CNT & 0xFFFFu) - t0) & 0xFFFFu;
  bs_stop();
  bs_w = BS_W;
  bs_stride = BS_STRIDE;
  {
    char *p = mm_int(mm_put(bs_t, "bs time keys64 "), (int32_t)tk);
    p = mm_int(mm_put(p, " poll8 "), (int32_t)tp);
    mm_int(mm_put(p, " grab64 "), (int32_t)tw);
    bs_say();
  }
}

/* offset tuning (run mini-13cm-ssb-c/-e: near its LO this receiver has no image rejection, and
   past ~25 kHz, where it has some, the grabs' re-arm jitter (~1 us) scrambles the phase): 16 kHz
   points (375-word grabs), the LO 4 kHz (a quarter of that rate) under the sideband's middle for
   USB, over it for LSB, so the receiver's image of the passband falls 5.15-7.85 kHz on the far
   side of the dial instead of on the other sideband; (-j)^n (or j^n) brings the middle to 0 Hz,
   1 3 3 1 (nothing at 8 kHz) and every other point make 8 kHz, then as bs_phase */
static void bs_off(uint32_t dial, int usb, int s) {
  uint32_t mid = usb ? dial + 1500u : dial - 1500u, lohz = usb ? mid - 4000u : mid + 4000u,
           khz = (lohz + 500u) / 1000u, ph = 0, t0, tl, tp = 0, n = 0, late = 0, gsum = 0, q = 0;
  int32_t rest = (int32_t)lohz - (int32_t)(khz * 1000u);  /* the middle above where it lands */
  uint32_t step = ssb_step(-rest, SSB_RATE);
  int32_t dci = 0, dcq = 0, h[6] = {0, 0, 0, 0, 0, 0};    /* the 1 3 3 1's last three points */
  bs_w = BS_W / 2u;
  bs_stride = BS_OFF_STRIDE;
  bs_tune_say(khz);
  ssb_init(&bs, 0, usb, 601600u);
  t0 = tl = M->ms();
  bs_start();
  for (;;) {
    int32_t si, sq, ri, rq;
    late += (uint32_t)bs_point(1, &si, &sq);
    dci += (si * 16 - dci) >> 8;
    dcq += (sq * 16 - dcq) >> 8;
    si -= dci >> 4;
    sq -= dcq >> 4;
    switch (q & 3u) {                        /* x (-j)^n for USB, x j^n for LSB */
    case 0: ri = si, rq = sq; break;
    case 1: ri = usb ? sq : -sq, rq = usb ? -si : si; break;
    case 2: ri = -si, rq = -sq; break;
    default: ri = usb ? -sq : sq, rq = usb ? si : -si; break;
    }
    q++;
    {
      int32_t yi = ri + 3 * h[0] + 3 * h[2] + h[4], yq = rq + 3 * h[1] + 3 * h[3] + h[5];
      h[4] = h[2], h[5] = h[3], h[2] = h[0], h[3] = h[1], h[0] = ri, h[1] = rq;
      if ((q & 1u) == 0u) continue;          /* (every other point) */
      yi = bs_clamp(yi >> 4, 32767);
      yq = bs_clamp(yq >> 4, 32767);
      {
        int32_t c = SSB_COS(ph), sn = SSB_SIN(ph), ai = (yi * c - yq * sn) >> 15, aq = (yi * sn + yq * c) >> 15;
        ph += step;
        (void)ssb_point(&bs, ai, aq);
      }
    }
    gsum += (uint32_t)bs.gain;
    n++;
    if (bs_gap && (n & 511u) == 0u) {        /* SURF's breaks: a key scan every 64 ms, the cable's poll */
      (void)M->keys();
      if (bs_gap > 1 && M->ms() - tp >= 250u) tp = M->ms(), (void)M->poll();
    }
    if ((n & 1023u) == 0u) {
      uint32_t t = M->ms();
      if (t - tl >= 2000u) {
        char *p = mm_put(mm_put(bs_t, "bs off "), usb ? "usb" : "lsb");
        p = mm_int(mm_put(p, " gap "), bs_gap);
        p = mm_int(mm_put(p, " dial "), (int32_t)(dial - 2405000000u));
        p = mm_int(mm_put(p, " pts "), (int32_t)(n * 1000u / (t - tl)));
        p = mm_int(mm_put(p, " late "), (int32_t)late);
        p = mm_int(mm_put(p, " g16 "), (int32_t)(gsum / n));
        mm_int(mm_put(p, " pk "), bs.pk);
        bs_stop();
        bs_say();
        M->poll();
        n = late = 0;
        gsum = 0;
        tl = M->ms();
        if (tl - t0 >= (uint32_t)s * 1000u) break;
        bs_start();
      }
    }
  }
  bs_w = BS_W;
  bs_stride = BS_STRIDE;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[3] = {
      "13CM SSB PROBE",
      "RECEIVE",
      "ONLY",
  };
  (void)ram, (void)ram_len;
  M = api;
  api->lines(text, 3);
  iq_tables();
  b13_open();
  bs_tune_khz(2405000u);
  for (int i = 0; i < 3; i++) bs_time();    /* (64 grabs back to back: 64 x 62.5 us = 187.5 ticks) */
  bs_img();                                 /* (quiet: the floor; the receiver's health: LO 1.5 MHz under) */
  bs_fft(1, 0, 4);
  api->say("bs ready");
  for (int i = 0; i < BS_WAIT_S * 20; i++) {
    api->delay_us(50000);
    api->poll();
  }
  bs_img();                                 /* (the carrier 1.5 MHz up: run ssb-d had it ~30 dB over the floor) */
  bs_car_ok = 0;
  bs_fft(1, 0, 4);                          /* how far the carrier is off (zero IF: no sign) */
  {
    /* run mini-13cm-ssb-c: the Pluto's carrier sits under 2405.000 MHz on this Mini */
    int32_t off = bs_car_ok ? (bs_car_hz < 0 ? bs_car_hz : -bs_car_hz) : -700;
    uint32_t car = (uint32_t)((int32_t)2405000000u + off);
    for (int g = 0; g < 3; g++) {            /* the other sideband with SURF's breaks: run mini-13cm-ssb-h2 */
      bs_gap = g;
      bs_off((uint32_t)((int32_t)car + 1000), 0, BS_PHASE_S);   /* LSB: a 1 kHz tone */
      bs_off((uint32_t)((int32_t)car + 1000), 1, BS_PHASE_S);   /* USB: nothing */
    }
    bs_gap = 0;
    bs_off((uint32_t)((int32_t)car + 10000), 1, BS_PHASE_S);    /* the floor */
  }
  b13_close();
  api->say("bs end");
  return 0;
}
