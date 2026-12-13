/* b13fmdiag.c: which step of the FM receiver's start (mod/fm_rx.h fmrx_init) stops the 2.4 GHz
 * receiver (mod/bt13_rx.h) from hearing a carrier.
 *
 * Bench runs mini-13cm-surf-e/-f (thread "Add 13 cm and SSB to the Mini's SURF"): with the FM
 * receiver never started, a Pluto carrier on 2405 MHz shows ~23 dB over the floor in every look;
 * after fmrx_init it is gone, even with the FM block stopped (FX_CON, FX_ADC_CON 0) and CLK_CON1
 * bits 23-22 cleared. This module runs fmrx_init's steps one at a time and, after each, prints
 * the registers that changed and measures the carrier again (the RF block opened, two looks with
 * the LO 1.5 MHz either side of FD_HZ, closed). Then it tries fixes on top of b13_open (fd_x).
 * Run mini-13cm-fmdiag-a: the carrier (~24 dB over the median) went at clk_early_init; writing the
 * PLL and clock words back from the first snapshot did not bring it back.
 *
 * Lines: "fd m TAG s LO pk BIN DB med DB top BIN DB" (dB = the FFT's dB8 / 8, BIN signed,
 * the carrier expected near +-128), "fd d TAG ADDR OLD NEW" (at most FD_DMAX a step).
 * Ends by the watchdog's reset (the clock tree is changed). Receive only: nothing transmits.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

#ifndef FD_HZ
#define FD_HZ 2405000u          /* kHz: the Pluto's carrier */
#endif
#ifndef FD_WAIT_S
#define FD_WAIT_S 25            /* after "fd ready", for the Pluto to start */
#endif
#ifndef FD_K
#define FD_K 4                  /* grabs (spectra) averaged a look */
#endif
#ifndef FD_NO_EARLY
#define FD_NO_EARLY 0           /* 1: fmrx_init's steps without clk_early_init (run fmdiag-c: the
                                   receiver goes deaf at that step and no register put back helps) */
#endif
#ifndef FD_FM_S
#define FD_FM_S 0               /* then this long the FM receiver on 145.750: "fd fm" lines every 2 s */
#endif
#ifndef FD_DMAX
#define FD_DMAX 16
#endif

static const mm_api_t *M;
#define B13_API M
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* (the headers' other helpers) */
#include "fm_rx.h"
#include "bt13_rx.h"
#include "iqpan_core.h"
#pragma clang diagnostic pop

static int32_t iq_w[2 * IQ_N] __attribute__((aligned(16)));
static int32_t fd_acc[IQ_N];
static int16_t fd_db[IQ_N], fd_srt[IQ_N];
static uint32_t fd_raw[IQ_N];
static char fd_t[160];

/* ---- registers: the clock block, the RF analog block (WLA), the FM block, WL_CON ---- */
#define FD_NREG (32 + 64 + 6 + 1)
static uint32_t fd_s0[FD_NREG], fd_sp[FD_NREG], fd_sn[FD_NREG];
static uint32_t fd_addr(int i) {
  if (i < 32) return 0x1E0000u + 4u * (uint32_t)i;
  if (i < 96) return 0x1E1900u + 4u * (uint32_t)(i - 32);
  if (i < 102) return 0x1F1700u + 4u * (uint32_t)(i - 96);   /* (0x1F1718, the filter's port, not read) */
  return 0x1F1800u;
}
static void fd_snap(uint32_t *s) {
  for (int i = 0; i < FD_NREG; i++) s[i] = *(volatile uint32_t *)fd_addr(i);
}

static void fd_say(void) {
  M->say(fd_t);
  M->poll();
}

/* what changed since the last call (fd_sp), then fd_sp = now */
static void fd_diff(const char *tag) {
  int n = 0;
  fd_snap(fd_sn);
  for (int i = 0; i < FD_NREG; i++) {
    if (fd_sn[i] == fd_sp[i]) continue;
    if (n++ < FD_DMAX) {
      char *p = mm_put(mm_put(fd_t, "fd d "), tag);
      p = mm_hex(mm_put(p, " "), fd_addr(i) & 0xFFFFFFu, 6);
      p = mm_hex(mm_put(p, " "), fd_sp[i], 8);
      mm_hex(mm_put(p, " "), fd_sn[i], 8);
      fd_say();
    }
    fd_sp[i] = fd_sn[i];
  }
  {
    char *p = mm_put(mm_put(fd_t, "fd n "), tag);
    mm_int(mm_put(p, " "), n);
    fd_say();
  }
}

/* one look: the LO at lo_khz, FD_K spectra averaged into fd_db; 0 if the tap failed */
static int fd_look(uint32_t lo_khz) {
  int got = 0;
  b13_tune(lo_khz);
  for (int i = 0; i < IQ_N; i++) fd_acc[i] = 0;
  for (int k = 0; k < FD_K; k++) {
    int32_t si = 0, sq = 0, mi, mq, sh;
    if (!b13_grab(fd_raw, IQ_N)) continue;
    for (int n = 0; n < IQ_N; n++) {
      int32_t i = (int16_t)(fd_raw[n] & 0xFFFFu), q = (int16_t)(fd_raw[n] >> 16);
      iq_w[2 * n] = i;
      iq_w[2 * n + 1] = q;
      si += i;
      sq += q;
    }
    sh = iq_prep(iq_w, iq_w, si / IQ_N, sq / IQ_N, &mi, &mq);
    iq_fft_sw(iq_w);
    for (int b = 0; b < IQ_N; b++) fd_acc[b] += iq_db8(iq_w[2 * b], iq_w[2 * b + 1], sh);
    got++;
    M->poll();
  }
  if (!got) return 0;
  for (int b = 0; b < IQ_N; b++) fd_db[b] = (int16_t)(fd_acc[b] / got);
  return 1;
}

static int16_t fd_median(void) {
  for (int i = 0; i < IQ_N; i++) {
    int16_t v = fd_db[i];
    int j = i;
    while (j > 0 && fd_srt[j - 1] > v) fd_srt[j] = fd_srt[j - 1], j--;
    fd_srt[j] = v;
  }
  return fd_srt[IQ_N / 2];
}

/* the fixes tried on top of b13_open (run mini-13cm-fmdiag-a: clk_early_init deafens the
   receiver; it leaves WLA9 bit 2 clear, which b13_open's OR does not set, and changes 0x1E0008
   bit 8 and 0x1E0014 bit 7): bit 0 WLA9 |= 4, bit 1 0x1E0014 |= 0x80, bit 2 0x1E0008 &= ~0x100,
   bit 3 WLA8 (the BT crystal oscillator's word) back to the start's but for the capacitors
   (early sets bits 1, 2, 7, 9, 10 differently), each put back at close. Run fmdiag-b: bits 0-2
   alone (and all three) brought nothing back. */
static uint32_t fd_x, fd_w9, fd_c14, fd_c08, fd_w8;
#define FD_C08 (*(volatile uint32_t *)0x1E0008u)
#define FD_C14 (*(volatile uint32_t *)0x1E0014u)
static void fd_fix_on(void) {
  fd_w9 = B13_WLA(9);
  fd_c14 = FD_C14;
  fd_c08 = FD_C08;
  fd_w8 = B13_WLA(8);
  if (fd_x & 8u) B13_WLA(8) = (fd_s0[32 + 8] & ~B13_OSC_MASK) | (fd_w8 & B13_OSC_MASK);
  if (fd_x & 1u) B13_WLA(9) |= 4u;
  if (fd_x & 2u) FD_C14 |= 0x80u;
  if (fd_x & 4u) FD_C08 &= ~0x100u;
  if (fd_x) M->delay_us(2000);
}
static void fd_fix_off(void) {
  if (fd_x & 4u) FD_C08 = fd_c08;
  if (fd_x & 2u) FD_C14 = fd_c14;
  if (fd_x & 1u) B13_WLA(9) = fd_w9;
  if (fd_x & 8u) B13_WLA(8) = fd_w8;
}

/* the RF block opened, the two looks measured and said, closed */
static void fd_meas(const char *tag) {
  b13_open();
  fd_fix_on();
  for (int s = 0; s < 2; s++) {
    uint32_t lo = s ? FD_HZ + 1500u : FD_HZ - 1500u;
    int c = s ? IQ_N - 128 : 128, pk = c - 24, top = 3;
    char *p = mm_put(mm_put(fd_t, "fd m "), tag);
    p = mm_int(mm_put(p, " s "), s);
    p = mm_int(mm_put(p, " "), (int32_t)lo);
    if (!fd_look(lo)) {
      mm_put(p, " tap failed");
      fd_say();
      continue;
    }
    for (int b = c - 24; b <= c + 24; b++)
      if (fd_db[b] > fd_db[pk]) pk = b;
    for (int b = 3; b <= IQ_N - 3; b++)
      if (fd_db[b] > fd_db[top]) top = b;
    p = mm_int(mm_put(p, " pk "), pk < IQ_N / 2 ? pk : pk - IQ_N);
    p = mm_int(mm_put(p, " "), fd_db[pk] / 8);
    p = mm_int(mm_put(p, " med "), fd_median() / 8);
    p = mm_int(mm_put(p, " top "), top < IQ_N / 2 ? top : top - IQ_N);
    mm_int(mm_put(p, " "), fd_db[top] / 8);
    fd_say();
  }
  fd_fix_off();
  b13_close();
}

/* a step: its registers' changes, then the carrier again */
static void fd_step(const char *tag) {
  M->poll();
  fd_diff(tag);
  fd_meas(tag);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[3] = {
      "13CM FM DIAG",
      "RECEIVE",
      "ONLY",
  };
  (void)ram, (void)ram_len;
  M = api;
  FX = api;
  api->lines(text, 3);
  iq_tables();
  fd_snap(fd_s0);
  fd_snap(fd_sp);
  fd_meas("quiet");
  api->say("fd ready");
  for (int i = 0; i < FD_WAIT_S * 20; i++) {
    api->delay_us(50000);
    api->poll();
  }
  fd_step("nofm");
  fd_snap(fd_sp);                       /* (b13_open/close's own leftovers not counted) */

  clk_init_osc_ldos(3);
  fd_step("ldos");
  clk_init_osc_cap(11, 11);
  fd_step("cap");
  clk_voltage_init(0, 0, 2, 0);
  fd_step("volt");
#if !FD_NO_EARLY
  clk_early_init(7, 24000000u, 48000000u);
  fd_step("early");
#endif
  fm_config_dat_t = fx_cfg;
  fm_inside_default_config();
  fm_adc_dat_t = fm_adc_dat;
  fm_dem_buf_t = 0;
  fd_step("defcfg");
  FX_PLL_CON1 |= 1u << 24;
  fd_step("pll24");
  FX_CLK_CON1 = (FX_CLK_CON1 & ~0xC00000u) | 0x400000u;
  fd_step("clk22");
  fm_rf_init(0);
  fd_step("rfinit");
  fx_bank_lo = 0xFFFFFFFFu;
  fx_bank_hi = 0;
  for (int i = 0; i < 80; i++) {
    uint32_t v = (uint32_t)bta_pll_bank_limit[i];
    if (!v) continue;
    if (v < fx_bank_lo) fx_bank_lo = v;
    if (v > fx_bank_hi) fx_bank_hi = v;
  }
  if (!fx_bank_hi) fx_bank_lo = vco_min, fx_bank_hi = vco_max;
  fx_bank_scan();
  fd_step("bscan");
  fx_hw_init_n5();
  fd_step("hwinit");
  fmrx_tune(145750u);
  fd_step("tune");
#if FD_FM_S
  {                                     /* the FM receiver's power estimate and halves, 2 s a line */
    uint32_t t0 = api->ms();
    fx_hw_init_n5();                    /* (as SURF's pan_load after 13 cm) */
    fmrx_tune(145750u);
    while (api->ms() - t0 < FD_FM_S * 1000u) {
      uint32_t t1 = api->ms(), n = 0, k = 0;
      int lo = 127, hi = -128;
      while (api->ms() - t1 < 2000u) {
        if (FX_HF_CON1 & 0x80u) FX_HF_CON1 |= 0x40u, n++;
        if (++k % 2000u == 0u) {
          int v = fmrx_pw();
          if (v < lo) lo = v;
          if (v > hi) hi = v;
          api->poll();
        }
      }
      {
        char *p = mm_int(mm_put(fd_t, "fd fm pw "), lo);
        p = mm_int(mm_put(p, " "), hi);
        mm_int(mm_put(p, " halves "), (int32_t)n);
        fd_say();
      }
    }
  }
#endif
  FX_ADC_CON = 0u;
  FX_CON = 0u;
  FX_CLK_CON1 &= ~0xC00000u;
  fd_step("fmoff");

  api->say("fd end reset");
  api->delay_us(300000);
  for (;;) {}
  return 0;
}
