/* fstab.c: how steady the Mini's receivers stay in frequency, for WSPR (Jeff 2026-12-13: "check
 * frequency stability on 2m and on 13 cm for WSPR"). Receive only: a Pluto carrier is the
 * reference, and every line is that carrier's offset as the Mini hears it.
 *
 * Part 1, 2 m (FS_2M_S seconds): the FM receiver (mod/fm_rx.h, FX_EARLY 0) tuned FS_2M_KHZ - 1,
 * so a carrier on FS_2M_KHZ sits about 1 kHz up in its complex I/Q (~601.6 kS/s, the n5 filter).
 * Every finished half's lag-1 products x[n] conj(x[n-1]) are summed for 2 s; the angle of the
 * sum is 2 pi f / fs. Line: "fs 2m T RE IM halves N amp A" (RE, IM the sum >> FS_2M_SH; the host
 * takes atan2: f = fs atan2(IM, RE) / 2 pi).
 *
 * Part 2, 13 cm (FS_13_S seconds): the 2.4 GHz receiver (mod/bt13_rx.h, the FM receiver left
 * running). A coarse look (512-point FFT, the peak near +1.5 MHz) finds the carrier, then the LO
 * is set so the carrier sits within 500 Hz of fs/4 (6 MS/s / 4), where x[n] (-j)^n brings it to
 * DC for free. Each 4096-word grab gives two sums of 2048 (A, B: 0.34 ms apart); B conj(A),
 * summed over the grabs of 2 s, has the angle 2 pi f_r 2048 / fs (+-1465 Hz unambiguous).
 * Line: "fs 13 T LO RE IM grabs N" (f = LO + 1.5 MHz + f_r).
 *
 * Both LOs come from the same 24 MHz crystal, so a drift in ppm should match. Ends by the
 * watchdog's reset (the FM receiver changes clocks).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

#ifndef FS_2M_KHZ
#define FS_2M_KHZ 145750u
#endif
#ifndef FS_2M_S
#define FS_2M_S 250
#endif
#ifndef FS_2M_SH
#define FS_2M_SH 8              /* the 2 s sums said >> this (16 in run fstab-b: the angle quantized to ~130 Hz) */
#endif
#ifndef FS_13_KHZ
#define FS_13_KHZ 2405000u
#endif
#ifndef FS_13_S
#define FS_13_S 250
#endif
#ifndef FS_13_WAIT_S
#define FS_13_WAIT_S 25         /* after "fs ready 13", for the Pluto to start */
#endif
#ifndef FS_13_SH
#define FS_13_SH 14
#endif

static const mm_api_t *M;
#define B13_API M
#define FX_EARLY 0
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* (the headers' other helpers) */
#include "fm_rx.h"
#include "bt13_rx.h"
#include "iqpan_core.h"
#pragma clang diagnostic pop

static int32_t fs_dma[3072 + 64] __attribute__((aligned(16)));   /* 2 x 1,024 I/Q + 2 x 512 discriminator */
static uint32_t fs_raw[4096];
static int32_t iq_w[2 * IQ_N] __attribute__((aligned(16)));
static int32_t fs_acc[IQ_N];
static char fs_t[160];

static void fs_say(void) {
  M->say(fs_t);
  M->poll();
}
static char *fs_i64(char *p, int64_t v) {      /* (said as an int32: the sums are scaled to fit) */
  if (v > 0x7FFFFFFFll) v = 0x7FFFFFFFll;
  if (v < -0x7FFFFFFFll) v = -0x7FFFFFFFll;
  return mm_int(p, (int32_t)v);
}

/* ---- 2 m ---- */
static void fs_2m(void) {
  uint32_t t0 = M->ms(), b = FX_HF_CON1 & 0x20u;
  FX_BASE = (uint32_t)fs_dma;
  delay(10);
  FX_HF_CON1 |= 2u;
  fmrx_tune(FS_2M_KHZ - 1u);
  M->delay_us(20000);
  while (M->ms() - t0 < FS_2M_S * 1000u) {
    uint32_t t1 = M->ms(), n = 0, amax = 0;
    int64_t re = 0, im = 0;
    while (M->ms() - t1 < 2000u) {
      uint32_t c = FX_HF_CON1, now = c & 0x20u;
      const int32_t *h;
      int64_t hr = 0, hi = 0;
      if (now == b) continue;
      b = now;
      h = fs_dma + (now ? 0u : 1024u);    /* (bit 5 set: the DMA on half 1, half 0 finished: run mini-surfiq-c) */
      for (int k = 1; k < 512; k++) {
        int32_t ar = h[2 * k] >> 4, ai = h[2 * k + 1] >> 4, br = h[2 * k - 2] >> 4, bi = h[2 * k - 1] >> 4;
        uint32_t m = (uint32_t)(ar < 0 ? -ar : ar);
        hr += (int64_t)ar * br + (int64_t)ai * bi;
        hi += (int64_t)ai * br - (int64_t)ar * bi;
        if (m > amax) amax = m;
      }
      re += hr;
      im += hi;
      n++;
      if ((n & 63u) == 0u) M->poll();
    }
    {
      char *p = mm_int(mm_put(fs_t, "fs 2m "), (int32_t)((M->ms() - t0) / 1000u));
      p = fs_i64(mm_put(p, " "), re >> FS_2M_SH);
      p = fs_i64(mm_put(p, " "), im >> FS_2M_SH);
      p = mm_int(mm_put(p, " halves "), (int32_t)n);
      mm_int(mm_put(p, " amp "), (int32_t)amax);
      fs_say();
    }
  }
}

/* ---- 13 cm ---- */
/* the coarse look: the LO at lo_khz, 8 spectra averaged, the peak bin in +-40 of +128 (+1.5 MHz)
   with its neighbours' dB8 for interpolation; returns the carrier's offset from the LO in Hz */
static int32_t fs_coarse(uint32_t lo_khz) {
  int pk = 128 - 40;
  int32_t a, b, c, d;
  b13_tune(lo_khz);
  for (int i = 0; i < IQ_N; i++) fs_acc[i] = 0;
  for (int k = 0; k < 8; k++) {
    int32_t si = 0, sq = 0, mi, mq, sh;
    if (!b13_grab(fs_raw, IQ_N)) continue;
    for (int n = 0; n < IQ_N; n++) {
      int32_t i = (int16_t)(fs_raw[n] & 0xFFFFu), q = (int16_t)(fs_raw[n] >> 16);
      iq_w[2 * n] = i;
      iq_w[2 * n + 1] = q;
      si += i;
      sq += q;
    }
    sh = iq_prep(iq_w, iq_w, si / IQ_N, sq / IQ_N, &mi, &mq);
    iq_fft_sw(iq_w);
    for (int i = 0; i < IQ_N; i++) fs_acc[i] += iq_db8(iq_w[2 * i], iq_w[2 * i + 1], sh);
    M->poll();
  }
  for (int i = 128 - 40; i <= 128 + 40; i++)
    if (fs_acc[i] > fs_acc[pk]) pk = i;
  a = fs_acc[pk - 1], b = fs_acc[pk], c = fs_acc[pk + 1];
  d = a - 2 * b + c;                       /* (a parabola through the three: the peak's fraction) */
  {
    int32_t frac = d ? (int32_t)(((int64_t)(a - c) * 500) / d) : 0;   /* thousandths of a bin */
    int32_t hz = (int32_t)(((int64_t)(pk * 1000 + frac) * (int64_t)B13_FS) / (1000 * IQ_N));
    char *p = mm_int(mm_put(fs_t, "fs 13 coarse "), (int32_t)lo_khz);
    p = mm_int(mm_put(p, " pk "), pk);
    p = mm_int(mm_put(p, " "), b / 64);
    p = mm_int(mm_put(p, " hz "), hz);
    fs_say();
    return hz;
  }
}

static void fs_13(void) {
  uint32_t t0, lo;
  int32_t hz;
  iq_tables();
  b13_open();
  for (int i = 0; i < FS_13_WAIT_S * 20; i++) {
    M->delay_us(50000);
    M->poll();
  }
#ifdef FS_13_LO_KHZ
  lo = FS_13_LO_KHZ;                    /* (a bench run's LO from an earlier coarse look: no carrier needed at start) */
  b13_tune(lo);                         /* (run fstab-d left this out: the LO stayed where the bank scan put it) */
  (void)hz;
  (void)fs_coarse;
#else
  lo = FS_13_KHZ - 1500u;
  hz = fs_coarse(lo);
  hz -= 1500000;
  lo = (uint32_t)((int32_t)lo + (hz >= 0 ? hz + 500 : hz - 500) / 1000);   /* the carrier within 500 Hz of fs/4 */
  fs_coarse(lo);
#endif
  t0 = M->ms();
  while (M->ms() - t0 < FS_13_S * 1000u) {
    uint32_t t1 = M->ms(), n = 0;
    int64_t re = 0, im = 0;
    while (M->ms() - t1 < 2000u) {
      int32_t ar = 0, ai = 0, br = 0, bi = 0;
      if (!b13_grab(fs_raw, 4096u)) continue;
      for (int k = 0; k < 4096; k += 4) {  /* x[n] (-j)^n: 1, -j, -1, +j */
        int32_t i0 = (int16_t)(fs_raw[k] & 0xFFFFu), q0 = (int16_t)(fs_raw[k] >> 16);
        int32_t i1 = (int16_t)(fs_raw[k + 1] & 0xFFFFu), q1 = (int16_t)(fs_raw[k + 1] >> 16);
        int32_t i2 = (int16_t)(fs_raw[k + 2] & 0xFFFFu), q2 = (int16_t)(fs_raw[k + 2] >> 16);
        int32_t i3 = (int16_t)(fs_raw[k + 3] & 0xFFFFu), q3 = (int16_t)(fs_raw[k + 3] >> 16);
        int32_t sr = i0 + q1 - i2 - q3, si = q0 - i1 - q2 + i3;
        if (k < 2048) ar += sr, ai += si;
        else br += sr, bi += si;
      }
      re += (int64_t)br * ar + (int64_t)bi * ai;   /* B conj(A) */
      im += (int64_t)bi * ar - (int64_t)br * ai;
      n++;
      if ((n & 15u) == 0u) M->poll();
    }
    {
      char *p = mm_int(mm_put(fs_t, "fs 13 "), (int32_t)((M->ms() - t0) / 1000u));
      p = mm_int(mm_put(p, " "), (int32_t)lo);
      p = fs_i64(mm_put(p, " "), re >> FS_13_SH);
      p = fs_i64(mm_put(p, " "), im >> FS_13_SH);
      mm_int(mm_put(p, " grabs "), (int32_t)n);
      fs_say();
    }
  }
  b13_close();
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[3] = {
      "FREQ STABILITY",
      "RECEIVE",
      "ONLY",
  };
  (void)ram, (void)ram_len;
  M = api;
  api->lines(text, 3);
  api->say(fmrx_init(api) ? "fs fm ok" : "fs fm none");
  api->say("fs ready 2m");
  if (FS_2M_S) fs_2m();
  api->say("fs ready 13");
  if (FS_13_S) fs_13();
  api->say("fs end reset");
  api->delay_us(300000);
  for (;;) {}
  return 0;
}
