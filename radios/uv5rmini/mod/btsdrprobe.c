/* btsdrprobe.c: probe the AC695N's Bluetooth transceiver as a 13 cm / 2.4 GHz SDR (receive only).
 *
 * Derived from JieLi's fw-AC63_BT_SDK btctrler.a (analog.c.o, RF.c.o, btagc.c.o) and documented
 * in docs/uv5rmini-bt-sdr-plan.md. Links no JieLi libraries (plain mini_mod.py build), uses no
 * interrupts, never enables TX PA / TX DAC, saves and restores WLA_CON8 (11/11 crystal caps)
 * and CLK_CON1, shuts BT RF down via bt_rf_close()'s register sequence, and returns cleanly.
 *
 * Modes (-D BT_MODE=1..4):
 *   1 (bt_vcomap_dma):   NO TX required. Checks BT PLL window comparator (WLA_CON30[2:1] with
 *                        WLA_CON10 bit 5), maps all 128 VCO2 banks (WLA_CON11[28:22]) across
 *                        2321-2576 MHz in integer-N mode plus extreme banks across 1800-3000 MHz
 *                        in fractional-N mode, benchmarks 0x1CFCB4/0x1CFCB8 RX ADC DMA burst
 *                        sizes and sample rate, and sweeps 0x1CFCB4[15:0] channel/tap modes.
 *   2 (bt_rx_hunt):      Tests 16 candidate live-antenna RX analog/modem configs (WLA_CON2 bit 24,
 *                        WLA_CON1[19:18], zero-IF bit in MDM_24) on BT_LISTEN_KHZ (default
 *                        2405000 kHz, US Part 97 13 cm primary amateur 2390-2417 MHz) at offset
 *                        -BT_OFF_KHZ, then checks LO tracking across three offsets.
 *   3 (bt_iq_hunt):      Sweeps 0x1CFCB4[15:0] modes at -BT_OFF_KHZ and +BT_OFF_KHZ around
 *                        BT_LISTEN_KHZ, evaluating complex (low16, high16) sideband rejection
 *                        to detect any interleaved (I, Q) mode, plus 100-burst DMA throughput.
 *   4 (bt_passive_sweep): NO TX required. Passive 2390-2485 MHz spectrum sweep using the 128-bank
 *                        VCO2 table, 0x1CFCB4 RMS power (I and Q), and 0x1CFD8C RSSI.
 *
 * Build: tools/mini_mod.py build radios/uv5rmini/mod/btsdrprobe.c -D BT_MODE=1
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

#ifndef BT_MODE
#define BT_MODE 1
#endif
#ifndef BT_START_S
#define BT_START_S 0u                   /* wait this many seconds first (for a bench Pluto source) */
#endif
#ifndef BT_LISTEN_KHZ
#define BT_LISTEN_KHZ 2405000u          /* US Part 97 13 cm primary amateur (2390-2417 MHz) */
#endif
#ifndef BT_OFF_KHZ
#define BT_OFF_KHZ 250                  /* baseband carrier offset in kHz for Modes 2-3 */
#endif
#ifndef BT_RX_CFG
#define BT_RX_CFG 0                     /* live-RX preset index (0..7) for Modes 3-4 */
#endif
#ifndef BT_SWEEP_LO
#define BT_SWEEP_LO 2390u               /* MHz: passive sweep start (Mode 4) */
#endif
#ifndef BT_SWEEP_HI
#define BT_SWEEP_HI 2485u               /* MHz: passive sweep end (Mode 4) */
#endif
#ifndef BT_SWEEP_STEP
#define BT_SWEEP_STEP 1u                /* MHz: passive sweep step (Mode 4) */
#endif
#ifndef BT_W0_18
#define BT_W0_18 1                      /* 1: WLA_CON0 bit 18 on in the RX presets */
#endif
#ifndef BT_FRAC_SCAN
#define BT_FRAC_SCAN 1                  /* 1: bank table from the fractional-N comparator */
#endif
#ifndef BT_RESET_END
#define BT_RESET_END 0                  /* 0: clean teardown and return 0; 1: watchdog reset */
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static const mm_api_t *A;
static int bt_stop;

/* ---- AC695N (br23) wireless / BT registers (from btctrler.a RF.c.o, analog.c.o, btagc.c.o) ---- */
#define R(a) (*(volatile u32 *)(a))
#define CLK_CON1 R(0x1E0010u)
#define WL_CON R(0x1F1800u)
#define BT_CORE0 R(0x1C0000u)

#define WLA0 R(0x1E1900u)
#define WLA1 R(0x1E1904u)
#define WLA2 R(0x1E1908u)
#define WLA3 R(0x1E190Cu)
#define WLA4 R(0x1E1910u)
#define WLA5 R(0x1E1914u)
#define WLA6 R(0x1E1918u)
#define WLA7 R(0x1E191Cu)
#define WLA8 R(0x1E1920u)
#define WLA9 R(0x1E1924u)
#define WLA10 R(0x1E1928u)
#define WLA11 R(0x1E192Cu)
#define WLA12 R(0x1E1930u)
#define WLA13 R(0x1E1934u)
#define WLA20 R(0x1E1950u)
#define WLA21 R(0x1E1954u)
#define WLA30 R(0x1E1978u)

#define MDM_00 R(0x1CFC00u)
#define MDM_04 R(0x1CFC04u)
#define MDM_08 R(0x1CFC08u)
#define MDM_0C R(0x1CFC0Cu)
#define MDM_10 R(0x1CFC10u)
#define MDM_14 R(0x1CFC14u)
#define MDM_18 R(0x1CFC18u)
#define MDM_1C R(0x1CFC1Cu)
#define MDM_20 R(0x1CFC20u)
#define MDM_24 R(0x1CFC24u)
#define MDM_28 R(0x1CFC28u)
#define MDM_40 R(0x1CFC40u)
#define MDM_48 R(0x1CFC48u)
#define MDM_50 R(0x1CFC50u)
#define MDM_78 R(0x1CFC78u)
#define MDM_7C R(0x1CFC7Cu)
#define MDM_98 R(0x1CFC98u)
#define MDM_9C R(0x1CFC9Cu)
#define MDM_A0 R(0x1CFCA0u)
#define MDM_B4 R(0x1CFCB4u)             /* RX ADC DMA control/count [31:16] and tap mode [15:0] */
#define MDM_B8 R(0x1CFCB8u)             /* RX ADC DMA destination RAM address */
#define MDM_RSSI R(0x1CFD8Cu)           /* live RSSI [5:0] and AGC index [13:8] */

#define OSC_CAP_MASK (0xFFu << 11)
#define OSC_CAP_11 ((11u << 11) | (11u << 15))

/* ---- cable line builder (as mod/fmprobe.c) ---- */
static char line[200], *lp;
static void ln_start(const char *tag) { lp = mm_put(line, tag); }
static void ln_raw(const char *s) { lp = mm_put(lp, s); }
static void ln_int(int32_t v) { *lp++ = ' '; lp = mm_int(lp, v); }
static void ln_hex(u32 v, int d) { *lp++ = ' '; lp = mm_hex(lp, v, d); }
static void ln_end(void) { *lp = 0; A->say(line); }

static void bt_delay(unsigned n) {
  while (n--) __asm__ volatile("nop");
}

/* ---- pure int32 math helpers (no int64 accumulators for pi32_lint safety) ---- */
static const int16_t bt_qsin[17] = {
    0,
    100,
    200,
    297,
    392,
    483,
    569,
    650,
    724,
    792,
    851,
    903,
    946,
    980,
    1004,
    1019,
    1024,
};

static int32_t bt_sin64(int idx) {
  idx &= 63;
  if (idx <= 16) return bt_qsin[idx];
  if (idx <= 32) return bt_qsin[32 - idx];
  if (idx <= 48) return -bt_qsin[idx - 32];
  return -bt_qsin[64 - idx];
}

static u32 bt_isqrt(u32 x) {
  u32 r = 0, b = 1u << 30;
  while (b > x) b >>= 2;
  while (b) {
    if (x >= r + b) x -= r + b, r = (r >> 1) + b;
    else r >>= 1;
    b >>= 2;
  }
  return r;
}

static int32_t bt_db10(u32 num, u32 den) {
  if (!num) return -999;
  if (!den) den = 1u;
  int32_t oct = 0;
  while (num >= (den << 1) && oct < 30) den <<= 1, oct++;
  while (num < den && oct > -30) num <<= 1, oct--;
  u32 frac = den ? ((num - den) * 30u) / den : 0u;
  return oct * 30 + (int32_t)frac;
}

/* ---- BT RF bring-up and clean teardown (receive-only, manual mode WLA20 = 0) ---- */
static u32 saved_osc, saved_clk1, saved_w20, saved_w21;

static void bt_hw_init(void) {
  saved_osc = WLA8;
  saved_w20 = WLA20;
  saved_w21 = WLA21;
  saved_clk1 = CLK_CON1;
  WLA8 = (saved_osc & ~OSC_CAP_MASK) | OSC_CAP_11;

  /* RF.c.o:bt_rf_init clock & WL wrapper enable */
  CLK_CON1 &= ~(0xC000u | 0xC0000u | 0x300000u);
  bt_delay(500);
  WL_CON |= 0x80u;
  WL_CON = (WL_CON & ~0x001F0000u) | 0x000C0000u;
  bt_delay(500);
  WL_CON |= 1u;
  bt_delay(500);
  MDM_40 |= 0x400u;
  BT_CORE0 |= 0xC0000000u;
  bt_delay(500);
  MDM_40 = 0xFFFFu & ~0x303u;
  MDM_78 = 0x1FFu;

  /* analog.c.o:RF_mdm_init defaults */
  MDM_9C = (MDM_9C & ~0x00FF000Fu) | 0x00360008u;
  MDM_9C = (MDM_9C & 0x00FFFFFFu) | 0x36000000u;
  MDM_98 = 0x02360236u;
  bt_delay(10);
  MDM_A0 &= ~0xFFFFu;
  MDM_48 = 185u;
  MDM_00 = 0x04FFD144u;
  MDM_04 = 0x6E003CDEu;
  MDM_08 = 0x00100000u;
  MDM_0C = 0x80808080u;
  MDM_10 = 0x80007878u;
  MDM_14 = 0x10640080u;
  MDM_18 = 0u;
  MDM_1C = 0u;
  MDM_20 = 0x36000000u;
  MDM_24 = 0x7C6DA040u;
  MDM_28 = 0x0205C820u;

  /* analog.c.o:RF_analog_init(0) + bt_analog_part_init (manual control, TX off) */
  WLA20 = 0u;
  WLA21 = 0x80u;
  WLA0 = 0x00448725u;
  WLA1 = 0x0C1C0000u;
  WLA2 = 0x0F718000u;
  WLA3 = 0x3A3A0E25u;
  WLA4 = 0x00000219u;
  WLA5 = 0x08B60DCEu;
  WLA6 = 0x1FFFF520u;
  WLA7 = 0u;
  WLA9 |= 0x0A1B9FE0u;
  WLA10 = 0x24FC4E0Au;
  MDM_00 &= ~0x0C000000u;
  A->delay_us(1000);
}

static void bt_hw_close(void) {
  WLA10 &= ~0x20u;
  MDM_7C &= ~0x12u;
  MDM_A0 &= ~0x10000u;
  WL_CON &= ~0x20u;
  bt_delay(1000);
  WL_CON = 0u;
  bt_delay(1000);
  CLK_CON1 = saved_clk1;
  bt_delay(1000);
  WLA8 = (WLA8 & ~OSC_CAP_MASK) | (saved_osc & OSC_CAP_MASK);
  WLA20 = saved_w20;
  WLA21 = saved_w21;
}

/* ---- BT VCO2 comparator and PLL tuning ---- */
static u32 bt_vt(void) {
  u32 v = WLA30;
  v |= WLA30;
  v |= WLA30;
  return (v >> 1) & 3u;
}

static void bt_comp_en(int on) {
  if (on) {
    WLA10 |= 0x20u;
    WLA21 = (WLA21 & ~0x380u) | 0x80u;
  } else {
    WLA10 &= ~0x20u;
  }
  bt_delay(100);
}

/* Integer-N scan mode (analog.c.o:bta_pll_bank_scan): f_mhz = 2321 + d, d in 0..255 */
static u32 bt_probe_int(u8 bank, u32 d, int comp_on) {
  WLA11 = (0x0DD527FDu & ~(0x7Fu << 22)) | ((u32)(bank & 0x7Fu) << 22);
  WLA12 = 0x0000D100u | (d & 0xFFu);
  bt_comp_en(comp_on);
  WLA9 &= ~0x80u;
  A->delay_us(10);
  WLA9 |= 0x80u;
  A->delay_us(130);
  return bt_vt();
}

/* Fractional-N mode (analog.c.o:bt_rf_analog_init): f_lo = (N + frac / 2^24) * 24 MHz */
static u32 bt_tune_frac(u32 lo_khz, u8 bank, int comp_on) {
  u32 n = lo_khz / 24000u;
  u32 rem = lo_khz % 24000u;
  u32 q1 = (rem << 12) / 24000u;
  u32 r1 = (rem << 12) % 24000u;
  u32 frac = (q1 << 12) | ((r1 << 12) / 24000u);
  WLA11 = ((u32)(bank & 0x7Fu) << 22) | 0x6526u;
  WLA12 = ((n & 0xFFu) << 18) | 0x0377u;
  WLA13 = frac & 0xFFFFFFu;
  bt_comp_en(comp_on);
  WLA9 |= 0x20u;
  WLA9 &= ~0x80u;
  A->delay_us(15);
  WLA9 |= 0x80u;
  A->delay_us(150);
  return bt_vt();
}

/* ---- 128-bank VCO2 table (MHz, max-margin picker as fm_rx.h) ---- */
static u16 bt_blo[128];
static u8 bt_bspan[128];
static u32 bt_vlo, bt_vhi, bt_bfound;

/* Fractional-N bank table: the comparator answers 2 below the window, 1 above (run mini-btsdr-b:
   the integer-N scan found no bank). Coarse binary search 2000-3000 MHz, then 1 MHz edges. */
static void bt_scan_banks_frac(int verbose) {
  bt_vlo = 0xFFFFFFFFu;
  bt_vhi = 0u;
  bt_bfound = 0u;
  for (u32 b = 0; b < 128u && !bt_stop; b++) {
    bt_blo[b] = 0u;
    bt_bspan[b] = 0u;
    u32 a = 2000u, c = 3000u, hit = 0u;
    for (int it = 0; it < 14 && a <= c; it++) {
      u32 mid = (a + c) >> 1;
      u32 vt = bt_tune_frac(mid * 1000u, (u8)b, 1);
      if (vt == 0u) {
        hit = mid;
        break;
      }
      if (vt == 2u) a = mid + 1u;
      else if (vt == 1u) c = mid - 1u;
      else break;
    }
    u32 lo = 0u, hi = 0u;
    if (hit) {
      lo = hi = hit;
      for (int k = 0; k < 60 && lo > 2000u; k++) {
        if (bt_tune_frac((lo - 1u) * 1000u, (u8)b, 1) != 0u) break;
        lo--;
      }
      for (int k = 0; k < 60 && hi < 3000u; k++) {
        if (bt_tune_frac((hi + 1u) * 1000u, (u8)b, 1) != 0u) break;
        hi++;
      }
      bt_blo[b] = (u16)lo;
      bt_bspan[b] = (u8)(hi - lo > 255u ? 255u : hi - lo);
      if (lo < bt_vlo) bt_vlo = lo;
      if (hi > bt_vhi) bt_vhi = hi;
      bt_bfound++;
    }
    if (verbose) {
      ln_start("bt vfb");
      ln_int((int32_t)b);
      ln_int((int32_t)lo);
      ln_int((int32_t)hi);
      ln_end();
    }
    if ((b & 7u) == 7u && A->poll()) bt_stop = 1;
  }
  bt_comp_en(0);
}

static void bt_scan_banks_int(int verbose) {
  bt_vlo = 0xFFFFFFFFu;
  bt_vhi = 0u;
  bt_bfound = 0u;
  for (u32 b = 0; b < 128u && !bt_stop; b++) {
    bt_blo[b] = 0u;
    bt_bspan[b] = 0u;
    u32 vt_lo = bt_probe_int((u8)b, 0u, 1);
    u32 vt_hi = bt_probe_int((u8)b, 255u, 1);
    u32 lo = 0u, hi = 0u, cnt = 0u, hit = 256u;
    if (vt_lo == 2u && vt_hi == 1u) {
      u32 a = 0u, c = 255u;
      for (int it = 0; it < 10 && a <= c; it++) {
        u32 mid = (a + c) >> 1;
        u32 vt = bt_probe_int((u8)b, mid, 1);
        if (vt == 3u) {
          A->delay_us(50);
          vt = bt_vt();
        }
        if (vt == 0u) {
          hit = mid;
          break;
        }
        if (vt == 2u) a = mid + 1u;
        else if (vt == 1u) {
          if (!mid) break;
          c = mid - 1u;
        } else {
          break;
        }
      }
      if (hit < 256u) {
        u32 dlo = hit, dhi = hit;
        while (dlo > 0u && bt_probe_int((u8)b, dlo - 1u, 1) == 0u) dlo--;
        while (dhi < 255u && bt_probe_int((u8)b, dhi + 1u, 1) == 0u) dhi++;
        lo = 2321u + dlo;
        hi = 2321u + dhi;
        cnt = dhi - dlo + 1u;
      }
    } else if (vt_lo == 0u || vt_hi == 0u) {
      for (u32 d = 0u; d <= 255u; d += 2u) {
        if (bt_probe_int((u8)b, d, 1) == 0u) {
          if (!lo) lo = 2321u + d;
          hi = 2321u + d;
          cnt++;
        }
      }
    }
    if (lo) {
      u32 sp = hi - lo;
      bt_blo[b] = (u16)lo;
      bt_bspan[b] = (u8)(sp > 255u ? 255u : sp);
      if (lo < bt_vlo) bt_vlo = lo;
      if (hi > bt_vhi) bt_vhi = hi;
      bt_bfound++;
    }
    if (verbose) {
      ln_start("bt vb");
      ln_int((int32_t)b);
      ln_int((int32_t)lo);
      ln_int((int32_t)hi);
      ln_int((int32_t)cnt);
      ln_int((int32_t)vt_lo);
      ln_int((int32_t)vt_hi);
      ln_end();
    }
    if ((b & 7u) == 7u && A->poll()) bt_stop = 1;
  }
  bt_comp_en(0);
}

static void bt_scan_banks(int verbose) {
  if (BT_FRAC_SCAN) bt_scan_banks_frac(verbose);
  else bt_scan_banks_int(verbose);
}

static u8 bt_pick_bank(u32 mhz) {
  u8 best = 64u;
  int32_t best_m = -1;
  u32 best_d = 0xFFFFFFFFu;
  for (u32 b = 0; b < 128u; b++) {
    u32 lo = bt_blo[b];
    if (!lo) continue;
    u32 hi = lo + bt_bspan[b];
    if (mhz >= lo && mhz <= hi) {
      u32 dl = mhz - lo, dh = hi - mhz;
      int32_t m = (int32_t)(dl < dh ? dl : dh);
      if (m > best_m) best_m = m, best = (u8)b;
    } else if (best_m < 0) {
      u32 mid = (lo + hi) >> 1;
      u32 d = mid > mhz ? mid - mhz : mhz - mid;
      if (d < best_d) best_d = d, best = (u8)b;
    }
  }
  return best;
}

/* ---- RX ADC DMA engine (0x1CFCB4 / 0x1CFCB8) ---- */
static int32_t bt_buf[4096];

static void bt_dma_prep(void) {
  MDM_7C |= 0x12u;                      /* bits 1 and 4 (analog.c.o:btrx_dctrim) */
  MDM_A0 |= 0x10000u;                   /* bit 16 */
  MDM_00 &= ~0x0C000000u;
  MDM_B8 = (u32)bt_buf;
}

/* Returns 1 on DMA completion, 0 on timeout; *elapsed_us holds approximate duration. */
static int bt_dma_grab(u32 words, u32 mode, u32 *elapsed_us) {
  if (words == 0u || words > 4096u) return 0;
  for (u32 i = 0; i < words; i++) bt_buf[i] = 0;
  MDM_B8 = (u32)bt_buf;
  u32 t0 = A->ms();
  MDM_B4 = (words << 16) | (mode & 0xFFFFu);
  u32 spin = 0u;
  while (MDM_B4 > 0xFFFFu && ++spin < 2000000u) {}
  u32 dt = A->ms() - t0;
  if (elapsed_us) *elapsed_us = dt * 1000u;
  return MDM_B4 <= 0xFFFFu;
}

typedef struct {
  int32_t minL, maxL, meanL, rmsL;
  int32_t minH, maxH, meanH, rmsH;
  int32_t corr;                         /* sign-agreement % (-100..+100) between low16 & high16 */
} bt_stat_t;

static void bt_buf_stats(u32 words, bt_stat_t *s) {
  int32_t sumL = 0, sumH = 0;
  int32_t mnL = 32767, mxL = -32768, mnH = 32767, mxH = -32768;
  for (u32 i = 0; i < words; i++) {
    int32_t w = bt_buf[i];
    int32_t a = (int16_t)(w & 0xFFFF);
    int32_t b = (int16_t)(w >> 16);
    sumL += a;
    sumH += b;
    if (a < mnL) mnL = a;
    if (a > mxL) mxL = a;
    if (b < mnH) mnH = b;
    if (b > mxH) mxH = b;
  }
  int32_t mL = sumL / (int32_t)words;
  int32_t mH = sumH / (int32_t)words;
  u32 sqL = 0u, sqH = 0u;
  int32_t agree = 0;
  for (u32 i = 0; i < words; i++) {
    int32_t w = bt_buf[i];
    int32_t a = (int16_t)(w & 0xFFFF) - mL;
    int32_t b = (int16_t)(w >> 16) - mH;
    int32_t as = a >> 2, bs = b >> 2;
    sqL += (u32)(as * as);
    sqH += (u32)(bs * bs);
    if ((a >= 0 && b >= 0) || (a < 0 && b < 0)) agree++;
    else agree--;
  }
  s->minL = mnL;
  s->maxL = mxL;
  s->meanL = mL;
  s->rmsL = (int32_t)(bt_isqrt(sqL / words) << 2);
  s->minH = mnH;
  s->maxH = mxH;
  s->meanH = mH;
  s->rmsH = (int32_t)(bt_isqrt(sqH / words) << 2);
  s->corr = (agree * 100) / (int32_t)words;
}

/* Scale samples so the largest sits near 2047 (left shift for weak noise, right for strong):
   the DFT sums then fit int32 and their squares u32 (run mini-btsdr-c: fixed >>3/>>6 shifts left
   noise at 0 and snr10 at -999). */
static int32_t bt_scale(int32_t v, int sh) { return sh >= 0 ? v << sh : v >> -sh; }

static int bt_norm_shift(u32 n_words, int32_t m0, int32_t m1) {
  int32_t mx = 1;
  for (u32 i = 0; i < n_words; i++) {
    int32_t a = (int16_t)(bt_buf[i] & 0xFFFF) - m0;
    int32_t b = (int16_t)(bt_buf[i] >> 16) - m1;
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    if (a > mx) mx = a;
    if (b > mx) mx = b;
  }
  int sh = 0;
  while ((mx << 1) <= 2047 && sh < 8) mx <<= 1, sh++;
  while (mx > 2047) mx >>= 1, sh--;
  return sh;
}

/* 64-bin non-coherent real DFT over 2*words sequential int16 samples (low16 then high16).
   Returns peak bin (1..31), peak power, median/mean floor, and snr10 (dB x 10). */
typedef struct {
  int32_t pk_bin;
  int32_t snr10;
  u32 pk_p;
  u32 flr_p;
} bt_spec_t;

static void bt_real_dft64(u32 words, bt_spec_t *out) {
  u32 blocks = (words * 2u) / 64u;
  if (blocks > 32u) blocks = 32u;
  int32_t mean = 0;
  u32 n_tot = blocks * 32u;
  for (u32 i = 0; i < n_tot; i++) {
    int32_t w = bt_buf[i];
    mean += (int16_t)(w & 0xFFFF);
    mean += (int16_t)(w >> 16);
  }
  mean /= (int32_t)(n_tot * 2u);

  int sh = bt_norm_shift(n_tot, mean, mean);
  u32 bins[32];
  u32 best_p = 0u, sum_p = 0u;
  int32_t best_k = 1;
  for (int k = 1; k < 32; k++) {
    u32 acc = 0u;
    for (u32 bl = 0; bl < blocks; bl++) {
      int32_t re = 0, im = 0;
      const int32_t *wp = bt_buf + bl * 32u;
      for (int n = 0; n < 32; n++) {
        int32_t w = wp[n];
        int32_t s0 = bt_scale((int16_t)(w & 0xFFFF) - mean, sh);
        int32_t s1 = bt_scale((int16_t)(w >> 16) - mean, sh);
        int p0 = (k * (2 * n)) & 63;
        int p1 = (k * (2 * n + 1)) & 63;
        re += (s0 * bt_sin64(p0 + 16) + s1 * bt_sin64(p1 + 16)) >> 10;
        im -= (s0 * bt_sin64(p0) + s1 * bt_sin64(p1)) >> 10;
      }
      re >>= 2;
      im >>= 2;
      acc += ((u32)(re * re) >> 5) + ((u32)(im * im) >> 5);
    }
    bins[k] = acc;
    sum_p += acc;
    if (acc > best_p) best_p = acc, best_k = k;
  }
  u32 flr = (sum_p > best_p) ? (sum_p - best_p) / 30u : 1u;
  if (!flr) flr = 1u;
  out->pk_bin = best_k;
  out->pk_p = best_p;
  out->flr_p = flr;
  out->snr10 = bt_db10(best_p, flr);
  (void)bins;
}

/* 64-bin non-coherent COMPLEX DFT treating each 32-bit word as (I = low16, Q = high16).
   Compares +k vs -k peak to test for true simultaneous quadrature I/Q sideband rejection. */
typedef struct {
  int32_t pk_bin;                       /* signed -31..+31 */
  int32_t snr10;
  int32_t img_db10;                     /* +pk / -pk ratio in dB x 10 (~0 for real, >150 for IQ) */
  u32 pk_p;
  u32 img_p;
} bt_cspec_t;

static void bt_cplx_dft64(u32 words, bt_cspec_t *out) {
  u32 blocks = words / 64u;
  if (blocks > 16u) blocks = 16u;
  if (!blocks) blocks = 1u;
  int32_t mi = 0, mq = 0;
  u32 n_tot = blocks * 64u;
  for (u32 i = 0; i < n_tot; i++) {
    int32_t w = bt_buf[i];
    mi += (int16_t)(w & 0xFFFF);
    mq += (int16_t)(w >> 16);
  }
  mi /= (int32_t)n_tot;
  mq /= (int32_t)n_tot;

  int sh = bt_norm_shift(n_tot, mi, mq);
  u32 pwr[64];
  u32 best_p = 0u, sum_p = 0u;
  int best_k = 1;
  pwr[0] = 0u;
  for (int k = 1; k < 64; k++) {
    u32 acc = 0u;
    for (u32 bl = 0; bl < blocks; bl++) {
      int32_t re = 0, im = 0;
      const int32_t *wp = bt_buf + bl * 64u;
      for (int n = 0; n < 64; n++) {
        int32_t w = wp[n];
        int32_t ar = bt_scale((int16_t)(w & 0xFFFF) - mi, sh);
        int32_t ai = bt_scale((int16_t)(w >> 16) - mq, sh);
        int ph = (k * n) & 63;
        int32_t c = bt_sin64(ph + 16), s = bt_sin64(ph);
        re += (ar * c + ai * s) >> 10;
        im += (ai * c - ar * s) >> 10;
      }
      re >>= 3;
      im >>= 3;
      acc += ((u32)(re * re) >> 5) + ((u32)(im * im) >> 5);
    }
    pwr[k] = acc;
    if (k != 32) {
      sum_p += acc;
      if (acc > best_p) best_p = acc, best_k = k;
    }
  }
  int img_k = (64 - best_k) & 63;
  u32 img_p = pwr[img_k] ? pwr[img_k] : 1u;
  u32 flr = (sum_p > best_p) ? (sum_p - best_p) / 61u : 1u;
  if (!flr) flr = 1u;
  out->pk_bin = best_k < 32 ? best_k : best_k - 64;
  out->pk_p = best_p;
  out->img_p = img_p;
  out->snr10 = bt_db10(best_p, flr);
  out->img_db10 = bt_db10(best_p, img_p);
}

/* ---- Live-RX analog/modem preset selector (16 candidates for Trial 2) ---- */
/* JieLi's rxtrim_analog_init after bt_analog_part_init (analog.c.o; chip version = 0x1E0200 & 15,
   as mod/bt/bt_os.c reads it). Preset 16 = this alone, 17 = this + btrx_dctrim's PGA gain. */
static void bt_rxtrim_init(void) {
  u32 cv = R(0x1E0200u) & 15u;
  WLA6 = (WLA6 & ~0x01FFC000u) | 0x4000u;
  WLA2 &= ~0x7000u;
  WLA1 &= ~0x03C00000u;
  WLA3 &= ~0xF7Cu;
  WLA2 |= cv ? 0x5000u : 0x6000u;
  WLA1 |= cv ? 0x01000000u : 0x00C00000u;
  WLA3 |= cv ? 0x424u : 0xB24u;
  WLA1 &= ~0x40000u;
  WLA1 |= 0x80000u;
  WLA2 |= 0x80u;
  WLA0 |= 0x40000u;
  WLA5 |= 7u;
  WLA5 |= 0x840u;
  if (cv) WLA6 |= 0x2000u;
  else WLA6 &= ~0x2000u;
}

static void bt_apply_rx_cfg(int cfg) {
  if (cfg >= 16) {
    WLA0 = 0x00448725u;
    WLA1 = 0x0C1C0000u;
    WLA2 = 0x0F718000u;
    WLA3 = 0x3A3A0E25u;
    WLA4 = 0x00000219u;
    WLA5 = 0x08B60DCEu;
    WLA6 = 0x1FFFF520u;
    bt_rxtrim_init();
    if (cfg == 17) {
      WLA2 = (WLA2 & ~(7u << 12)) | (7u << 12) | 0x80u;
      WLA3 = (WLA3 & ~(0xFu << 8)) | 0xA01u;
    }
    MDM_50 |= 0x40u;
    MDM_24 = 0x7C6DA040u | 0x80000000u;
    MDM_50 &= ~0x40u;
    bt_dma_prep();
    A->delay_us(2000);
    return;
  }
  /* Restore bt_analog_part_init RX defaults first */
  WLA0 = 0x00448725u;
  WLA1 = 0x0C1C0000u;
  WLA2 = 0x0F718000u;
  WLA3 = 0x3A3A0E25u;
  MDM_24 = 0x7C6DA040u;
  MDM_50 &= ~0x40u;
  /* Max PGA gain as btrx_dctrim sets WLA2[14:12]=7, bit 7=1, WLA3[11:8]=0xA, bit 0=1 */
  WLA2 = (WLA2 & ~(7u << 12)) | (7u << 12) | 0x80u;
  WLA3 = (WLA3 & ~(0xFu << 8)) | 0xA01u;
  if (BT_W0_18) WLA0 |= 1u << 18;       /* rxtrim/txtrim_analog_init both set it */

  /* cfg bit 0: WLA2 bit 24 (0 = keep LNA/mixer on [part_init], 1 = clear [btrx_dctrim]) */
  if (cfg & 1) WLA2 &= ~(1u << 24);
  else WLA2 |= (1u << 24);

  /* cfg bits 2:1: WLA1[19:18] (00 = 10 rxtrim, 01 = 01 dctrim, 10 = 11 both, 11 = 00 neither) */
  WLA1 &= ~(3u << 18);
  int m1 = (cfg >> 1) & 3;
  if (m1 == 0) WLA1 |= (2u << 18);
  else if (m1 == 1) WLA1 |= (1u << 18);
  else if (m1 == 2) WLA1 |= (3u << 18);

  /* cfg bit 3: close_zeroif() toggle (0 = zero-IF bit set, 1 = cleared) */
  if (cfg & 8) {
    MDM_50 |= 0x40u;
    MDM_24 &= ~0x80000000u;
    MDM_50 &= ~0x40u;
  } else {
    MDM_50 |= 0x40u;
    MDM_24 |= 0x80000000u;
    MDM_50 &= ~0x40u;
  }
  bt_dma_prep();
  A->delay_us(2000);
}

/* ---- Mode 1: 128-bank VCO2 map + 0x1CFCB4 DMA baseline & tap sweep (NO TX) ---- */
static void bt_vcomap_dma(void) {
  static const u32 chk_d[3] = {
      0u,
      119u,
      254u,
  };
  for (int c = 0; c < 2; c++) {
    ln_start("bt vc ");
    ln_raw(c ? "on" : "off");
    for (int i = 0; i < 3; i++) {
      u32 vt = bt_probe_int(64u, chk_d[i], c);
      ln_int((int32_t)(2321u + chk_d[i]));
      ln_raw(":");
      lp = mm_int(lp, (int32_t)vt);
    }
    ln_end();
  }

  /* Full 128-bank integer-N scan across 2321-2576 MHz */
  bt_scan_banks(1);
  ln_start("bt vco");
  ln_int((int32_t)bt_vlo);
  ln_int((int32_t)bt_vhi);
  ln_int((int32_t)bt_bfound);
  ln_end();

  /* Fractional-N boundary scan across 1800-3000 MHz on representative banks */
  static const u8 fb[8] = {
      0u,
      1u,
      15u,
      16u,
      48u,
      80u,
      112u,
      127u,
  };
  for (int i = 0; i < 8 && !bt_stop; i++) {
    u8 b = fb[i];
    u32 vt_lo = bt_tune_frac(1800000u, b, 1);
    u32 vt_hi = bt_tune_frac(3000000u, b, 1);
    u32 lo = 0u, hi = 0u, hit = 0u;
    if (vt_lo == 2u && vt_hi == 1u) {
      u32 a = 1800u, c = 3000u;
      for (int it = 0; it < 14 && a <= c; it++) {
        u32 mid = (a + c) >> 1;
        u32 vt = bt_tune_frac(mid * 1000u, b, 1);
        if (vt == 0u) {
          hit = mid;
          break;
        }
        if (vt == 2u) a = mid + 1u;
        else if (vt == 1u) c = mid - 1u;
        else break;
      }
      if (hit) {
        lo = hi = hit;
        for (int k = 0; k < 40 && lo > 1800u; k++) {
          if (bt_tune_frac((lo - 2u) * 1000u, b, 1) != 0u) break;
          lo -= 2u;
        }
        for (int k = 0; k < 40 && hi < 2998u; k++) {
          if (bt_tune_frac((hi + 2u) * 1000u, b, 1) != 0u) break;
          hi += 2u;
        }
      }
    }
    ln_start("bt vf");
    ln_int(b);
    ln_int((int32_t)lo);
    ln_int((int32_t)hi);
    ln_int((int32_t)vt_lo);
    ln_int((int32_t)vt_hi);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }

  /* DMA burst-size & sample-rate benchmark at BT_LISTEN_KHZ */
  u8 b2405 = bt_pick_bank(BT_LISTEN_KHZ / 1000u);
  bt_tune_frac(BT_LISTEN_KHZ, b2405, 0);
  bt_apply_rx_cfg(0);
  static const u32 lens[4] = {
      64u,
      256u,
      1024u,
      4096u,
  };
  for (int li = 0; li < 4 && !bt_stop; li++) {
    u32 n = lens[li];
    for (u32 i = 0; i < n; i++) bt_buf[i] = 0;
    int reps = (n <= 256u) ? 200 : (n <= 1024u) ? 100 : 25;
    int ok = 1;
    u32 t0 = A->ms();
    for (int r = 0; r < reps && ok; r++) {
      MDM_B8 = (u32)bt_buf;
      MDM_B4 = (n << 16);
      u32 spin = 0u;
      while (MDM_B4 > 0xFFFFu && ++spin < 2000000u) {}
      if (MDM_B4 > 0xFFFFu) ok = 0;
      if ((r & 31) == 31 && A->poll()) {
        bt_stop = 1;
        break;
      }
    }
    u32 dt_ms = A->ms() - t0;
    bt_stat_t st;
    bt_buf_stats(n, &st);
    ln_start("bt dma");
    ln_int((int32_t)n);
    ln_int(reps);
    ln_int(ok);
    ln_int((int32_t)dt_ms);
    ln_int(st.minL);
    ln_int(st.maxL);
    ln_int(st.meanL);
    ln_int(st.rmsL);
    ln_int(st.meanH);
    ln_int(st.rmsH);
    ln_int(st.corr);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }

  /* Sweep MDM_B4[15:0] tap modes 0..15 and single bits 4..15 */
  for (u32 m = 0u; m < 16u && !bt_stop; m++) {
    u32 us = 0u;
    int ok = bt_dma_grab(256u, m, &us);
    bt_stat_t st;
    bt_buf_stats(256u, &st);
    ln_start("bt dm");
    ln_int((int32_t)m);
    ln_int(ok);
    ln_int(st.minL);
    ln_int(st.maxL);
    ln_int(st.meanL);
    ln_int(st.rmsL);
    ln_int(st.meanH);
    ln_int(st.rmsH);
    ln_int(st.corr);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }
  for (int bit = 4; bit < 16 && !bt_stop; bit++) {
    u32 m = 1u << bit;
    int ok = bt_dma_grab(256u, m, 0);
    bt_stat_t st;
    bt_buf_stats(256u, &st);
    ln_start("bt dmb");
    ln_int(bit);
    ln_int(ok);
    ln_int(st.meanL);
    ln_int(st.rmsL);
    ln_int(st.meanH);
    ln_int(st.rmsH);
    ln_int(st.corr);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }
}

/* ---- Mode 2: Live-antenna RX config hunt + 3-offset LO tracking check ---- */
static void bt_rx_hunt(void) {
  bt_scan_banks(0);
  u32 lo_khz = (u32)((int32_t)BT_LISTEN_KHZ - BT_OFF_KHZ);
  u8 b = bt_pick_bank(lo_khz / 1000u);
  u32 vt = bt_tune_frac(lo_khz, b, 1);
  bt_comp_en(0);
  ln_start("bt rx base");
  ln_int((int32_t)lo_khz);
  ln_int(b);
  ln_int((int32_t)vt);
  ln_end();

  int best_cfg = 0;
  int32_t best_snr = -999;
  for (int cfg = 0; cfg < 18 && !bt_stop; cfg++) {
    bt_apply_rx_cfg(cfg);
    int okI = bt_dma_grab(1024u, 0u, 0);
    bt_stat_t sI;
    bt_spec_t spI;
    bt_buf_stats(1024u, &sI);
    bt_real_dft64(1024u, &spI);
    int okQ = bt_dma_grab(1024u, 1u, 0);
    bt_stat_t sQ;
    bt_spec_t spQ;
    bt_buf_stats(1024u, &sQ);
    bt_real_dft64(1024u, &spQ);
    u32 rssi = MDM_RSSI;
    int32_t snr = spI.snr10 > spQ.snr10 ? spI.snr10 : spQ.snr10;
    if (okI && okQ && snr > best_snr) best_snr = snr, best_cfg = cfg;
    ln_start("bt rx");
    ln_int(cfg);
    ln_int(okI & okQ);
    ln_int(sI.rmsL);
    ln_int(sQ.rmsL);
    ln_int(spI.pk_bin);
    ln_int(spI.snr10);
    ln_int(spQ.pk_bin);
    ln_int(spQ.snr10);
    ln_hex(rssi, 8);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }

  /* 3-offset LO tracking proof on best_cfg */
  static const int32_t offs[3] = {
      -BT_OFF_KHZ,
      BT_OFF_KHZ,
      BT_OFF_KHZ * 2,
  };
  bt_apply_rx_cfg(best_cfg);
  for (int i = 0; i < 3 && !bt_stop; i++) {
    u32 f = (u32)((int32_t)BT_LISTEN_KHZ + offs[i]);
    u8 bk = bt_pick_bank(f / 1000u);
    u32 v = bt_tune_frac(f, bk, 1);
    bt_comp_en(0);
    A->delay_us(2000);
    bt_dma_grab(1024u, 0u, 0);
    bt_stat_t sI;
    bt_spec_t spI;
    bt_buf_stats(1024u, &sI);
    bt_real_dft64(1024u, &spI);
    bt_dma_grab(1024u, 1u, 0);
    bt_stat_t sQ;
    bt_spec_t spQ;
    bt_buf_stats(1024u, &sQ);
    bt_real_dft64(1024u, &spQ);
    ln_start("bt off");
    ln_int(best_cfg);
    ln_int(offs[i]);
    ln_int((int32_t)v);
    ln_int(sI.rmsL);
    ln_int(spI.pk_bin);
    ln_int(spI.snr10);
    ln_int(sQ.rmsL);
    ln_int(spQ.pk_bin);
    ln_int(spQ.snr10);
    ln_hex(MDM_RSSI, 8);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }
}

/* ---- Mode 3: Simultaneous (I, Q) sideband-rejection hunt + DMA throughput ---- */
static void bt_iq_hunt(void) {
  bt_scan_banks(0);
  bt_apply_rx_cfg(BT_RX_CFG);
  u32 f_neg = (u32)((int32_t)BT_LISTEN_KHZ - BT_OFF_KHZ);
  u32 f_pos = (u32)((int32_t)BT_LISTEN_KHZ + BT_OFF_KHZ);
  u8 b_neg = bt_pick_bank(f_neg / 1000u);
  u8 b_pos = bt_pick_bank(f_pos / 1000u);

  for (int idx = 0; idx < 28 && !bt_stop; idx++) {
    u32 m = (idx < 16) ? (u32)idx : (1u << (idx - 12));
    bt_tune_frac(f_neg, b_neg, 0);
    A->delay_us(1000);
    int ok1 = bt_dma_grab(1024u, m, 0);
    bt_cspec_t c1;
    bt_cplx_dft64(1024u, &c1);

    bt_tune_frac(f_pos, b_pos, 0);
    A->delay_us(1000);
    int ok2 = bt_dma_grab(1024u, m, 0);
    bt_cspec_t c2;
    bt_cplx_dft64(1024u, &c2);

    ln_start("bt iq");
    ln_hex(m, 4);
    ln_int(ok1 & ok2);
    ln_int(c1.pk_bin);
    ln_int(c1.snr10);
    ln_int(c1.img_db10);
    ln_int(c2.pk_bin);
    ln_int(c2.snr10);
    ln_int(c2.img_db10);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }

  /* 100-burst sustained throughput benchmark (1024 words/burst = 2048 int16 samples/burst) */
  bt_tune_frac(f_neg, b_neg, 0);
  u32 t0 = A->ms();
  int ok = 0;
  for (int i = 0; i < 100 && !bt_stop; i++) {
    MDM_B8 = (u32)bt_buf;
    MDM_B4 = (1024u << 16);
    u32 spin = 0u;
    while (MDM_B4 > 0xFFFFu && ++spin < 2000000u) {}
    if (MDM_B4 <= 0xFFFFu) ok++;
    if ((i & 15) == 15 && A->poll()) bt_stop = 1;
  }
  u32 dt_ms = A->ms() - t0;
  ln_start("bt rate");
  ln_int(ok);
  ln_int((int32_t)dt_ms);
  ln_end();
}

/* ---- Mode 4: Passive 13 cm / 2.4 GHz spectrum sweep (NO TX) ---- */
static void bt_passive_sweep(void) {
  bt_scan_banks(0);
  bt_apply_rx_cfg(BT_RX_CFG);
  ln_start("bt sw hdr");
  ln_int((int32_t)bt_vlo);
  ln_int((int32_t)bt_vhi);
  ln_int((int32_t)bt_bfound);
  ln_end();
  for (u32 mhz = BT_SWEEP_LO; mhz <= BT_SWEEP_HI && !bt_stop; mhz += BT_SWEEP_STEP) {
    u8 bk = bt_pick_bank(mhz);
    u32 vt = bt_tune_frac(mhz * 1000u, bk, 1);
    bt_comp_en(0);
    A->delay_us(500);
    bt_dma_grab(1024u, 0u, 0);
    bt_stat_t sI;
    bt_spec_t pI;
    bt_buf_stats(1024u, &sI);
    bt_real_dft64(1024u, &pI);
    bt_dma_grab(1024u, 1u, 0);
    bt_stat_t sQ;
    bt_buf_stats(1024u, &sQ);
    ln_start("bt sw");
    ln_int((int32_t)mhz);
    ln_int(bk);
    ln_int((int32_t)vt);
    ln_int(sI.rmsL);
    ln_int(sQ.rmsL);
    ln_int(sI.maxL - sI.minL);
    ln_int(pI.pk_bin);
    ln_int(pI.snr10);
    ln_hex(MDM_RSSI, 8);
    ln_end();
    if (A->poll()) bt_stop = 1;
  }
}

/* ---- Mode 5: the direct receive path's spectra (the tap read as I/Q at 6 MS/s, as btrx found) ----
 * The tap's word is complex: I in the low 16 bits, Q in the high (btrx, 12-13). Each step holds
 * one config (BT_M5_CFGS) and one tap mode for BT_M5_STEP_MS, the LO at BT_LISTEN_KHZ less the
 * offset (BT_OFF_KHZ, then 3x it every other round, so a real signal moves and a spur does not),
 * takes 512-word grabs, a 512-point FFT each (iqpan_core.h, 11.7 kHz a bin), and says the mean
 * dB a bin as btrx's "brf" lines (khz= cfg*1000000 + mode*100000 + offset kHz). "bt man s=N"
 * every second; runs BT_M5_S seconds. */
#ifndef BT_M5_S
#define BT_M5_S 200u
#endif
#ifndef BT_M5_STEP_MS
#define BT_M5_STEP_MS 1500u
#endif
#if BT_MODE == 5
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "iqpan_core.h"
#pragma clang diagnostic pop
static int32_t m5_fx[2u * IQ_N];
static int32_t m5_acc[IQ_N];
static int m5_n, m5_no;
static void m5_take(void) {
  int32_t si = 0, sq = 0, mi, mq;
  for (uint32_t n = 0; n < IQ_N; n++) {
    u32 w = (u32)bt_buf[n];
    int32_t i = (int16_t)(w & 0xFFFFu), q = (int16_t)(w >> 16);
    m5_fx[2u * n] = i;
    m5_fx[2u * n + 1u] = q;
    si += i;
    sq += q;
  }
  int sh = iq_prep(m5_fx, m5_fx, si / (int32_t)IQ_N, sq / (int32_t)IQ_N, &mi, &mq);
  iq_fft_sw(m5_fx);
  for (uint32_t k = 0; k < IQ_N; k++) m5_acc[k] += iq_db8(m5_fx[2u * k], m5_fx[2u * k + 1u], sh);
  m5_n++;
}
static void m5_say(int32_t sec, int32_t khz) {
  int32_t n = m5_n ? m5_n : 1, base = 0x7FFFFFFF;
  for (uint32_t k = 0; k < IQ_N; k++)
    if (m5_acc[k] / n < base) base = m5_acc[k] / n;
  ln_start("brf");
  ln_int(m5_no);
  ln_raw(" s=");
  lp = mm_int(lp, sec);
  ln_raw(" khz=");
  lp = mm_int(lp, khz);
  ln_raw(" n=");
  lp = mm_int(lp, m5_n);
  ln_raw(" base=");
  lp = mm_int(lp, base);
  ln_end();
  for (uint32_t l = 0; l < IQ_N / 64u; l++) {
    ln_start("brf");
    ln_int(m5_no);
    ln_int((int32_t)l);
    *lp++ = ' ';
    for (uint32_t j = 0; j < 64u; j++) {
      uint32_t k = (l * 64u + j + IQ_N / 2u) % IQ_N;
      int32_t v = (m5_acc[k] / n - base) / 4;
      if (v > 255) v = 255;
      lp = mm_hex(lp, (u32)v, 2);
    }
    ln_end();
  }
  for (uint32_t k = 0; k < IQ_N; k++) m5_acc[k] = 0;
  m5_n = 0;
  m5_no++;
}
static void bt_man_scope(void) {
  static const u8 cfgs[] = {
      0,
      4,
      8,
      12,
      16,
  };
  const u32 ncfg = sizeof cfgs / sizeof cfgs[0];
  iq_tables();
  bt_scan_banks(0);
  u32 t0 = A->ms(), last_s = 0xFFFFFFFFu, step = 0;
  while (!bt_stop) {
    u32 s = (A->ms() - t0) / 1000u;
    if (s >= BT_M5_S) break;
    u32 round = step / (2u * ncfg);
    int cfg = cfgs[(step >> 1) % ncfg];
    u32 mode = step & 1u;
    int32_t off = (round & 1u) ? 3 * BT_OFF_KHZ : BT_OFF_KHZ;
    u32 lo = (u32)((int32_t)BT_LISTEN_KHZ - off);
    bt_apply_rx_cfg(cfg);
    u8 b = bt_pick_bank(lo / 1000u);
    u32 vt = bt_tune_frac(lo, b, 1);
    bt_comp_en(0);
    A->delay_us(2000);
    u32 te = A->ms() + BT_M5_STEP_MS;
    u32 ok = 0, tries = 0;
    while ((int32_t)(A->ms() - te) < 0 && !bt_stop) {
      tries++;
      if (bt_dma_grab(IQ_N, mode, 0)) {
        ok++;
        m5_take();
      }
      A->delay_us(20000);
      u32 s2 = (A->ms() - t0) / 1000u;
      if (s2 != last_s) {
        last_s = s2;
        ln_start("bt man s=");
        lp = mm_int(lp, (int32_t)s2);
        ln_end();
      }
      if (A->poll()) bt_stop = 1;
    }
    ln_start("bt m5");
    ln_int((int32_t)step);
    ln_int(cfg);
    ln_int((int32_t)mode);
    ln_int(off);
    ln_int(b);
    ln_int((int32_t)vt);
    ln_int((int32_t)ok);
    ln_int((int32_t)tries);
    ln_end();
    m5_say((int32_t)((A->ms() - t0) / 1000u), cfg * 1000000 + (int32_t)mode * 100000 + off);
    step++;
  }
}
#endif

/* ---- Mode 6: back-to-back grabs (is the tap a stream? for 13 cm SSB) ----
 * The LO BT_M6_OFF_KHZ under BT_LISTEN_KHZ (a carrier there turns BT_M6_OFF_KHZ a sample-time),
 * then at each of BT_M6_AT seconds BT_M6_K grabs of BT_M6_W words straight after each other into
 * one buffer (the next started the moment the last ends), each one's spin count, then the words
 * as "bw6 D I w w ..." lines (D the dump, I the word index) for the host to check the carrier's
 * phase across the joins. "bt man s=N" every second as mode 5. */
#ifndef BT_M6_OFF_KHZ
#define BT_M6_OFF_KHZ 1000
#endif
#ifndef BT_M6_W
#define BT_M6_W 512u
#endif
#ifndef BT_M6_K
#define BT_M6_K 8u
#endif
#ifndef BT_M6_S
#define BT_M6_S 150u
#endif
#if BT_MODE == 6
static uint32_t m6_buf[BT_M6_W * BT_M6_K];
/* burst d: BT_M6_K grabs, gap[d % 4] nops between the end of one and the start of the next
   (none at all hung the radio twice, runs mini-13cm-join-a/b: the longest gap first) */
static void bt_m6_burst(int d) {
  static const u16 gaps[4] = {
      2000,
      200,
      20,
      0,
  };
  u32 spins[BT_M6_K], left[BT_M6_K];
  for (u32 i = 0; i < BT_M6_W * BT_M6_K; i++) m6_buf[i] = 0;
  for (u32 k = 0; k < BT_M6_K; k++) {
    u32 spin = 0;
    MDM_B8 = (u32)(m6_buf + k * BT_M6_W);
    MDM_B4 = (BT_M6_W << 16) | 1u;
    while (MDM_B4 > 0xFFFFu && ++spin < 30000u) {}
    spins[k] = spin;
    left[k] = MDM_B4 >> 16;
    bt_delay(gaps[d & 3]);
  }
  A->delay_us(100);
  ln_start("bw6 spins");
  ln_int(d);
  ln_int(gaps[d & 3]);
  for (u32 k = 0; k < BT_M6_K; k++) ln_int((int32_t)spins[k]), ln_int((int32_t)left[k]);
  ln_end();
  ln_start("bw6 zeros");
  ln_int(d);
  for (u32 k = 0; k < BT_M6_K; k++) {
    u32 z = 0;
    for (u32 i = 0; i < BT_M6_W; i++) z += m6_buf[k * BT_M6_W + i] == 0u;
    ln_int((int32_t)z);
  }
  ln_end();
  if (d < 4 || d > 7) return;           /* the words around the first three joins (Pluto on) */
  for (u32 j = 1; j < 4u; j++)
    for (u32 i = j * BT_M6_W - 64u; i < j * BT_M6_W + 64u; i += 16u) {
      ln_start("bw6");
      ln_int(d);
      ln_int((int32_t)i);
      for (u32 k = 0; k < 16u; k++) ln_hex(m6_buf[i + k], 8);
      ln_end();
      A->delay_us(2000);
    }
}
static void bt_m6_join(void) {
  u32 lo = (u32)((int32_t)BT_LISTEN_KHZ - BT_M6_OFF_KHZ), d = 0;
  bt_scan_banks(0);
  bt_apply_rx_cfg(0);
  u8 b = bt_pick_bank(lo / 1000u);
  u32 vt = bt_tune_frac(lo, b, 1);
  bt_comp_en(0);
  ln_start("bt m6 lo");
  ln_int((int32_t)lo);
  ln_int(b);
  ln_int((int32_t)vt);
  ln_end();
  u32 t0 = A->ms(), last_s = 0xFFFFFFFFu;
  while (!bt_stop) {
    u32 s = (A->ms() - t0) / 1000u;
    if (s >= BT_M6_S) break;
    if (s != last_s) {
      last_s = s;
      ln_start("bt man s=");
      lp = mm_int(lp, (int32_t)s);
      ln_end();
      if (s >= 6u && (s % 6u) == 0u && d < 16u) bt_m6_burst((int)d++);   /* 0-3 quiet, 4-15 Pluto on */
    }
    A->delay_us(20000);
    if (A->poll()) bt_stop = 1;
  }
}
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[3] = {
      "BT SDR PROBE",
      "RECEIVE",
      "ONLY",
  };
  (void)ram, (void)ram_len;
  A = api;
  bt_stop = 0;
  api->lines(text, 3);

  ln_start("bt start mode");
  ln_int(BT_MODE);
  ln_hex(WLA8, 8);
  ln_hex(CLK_CON1, 8);
  ln_end();

  for (u32 i = 0; i < BT_START_S * 20u && !bt_stop; i++) {
    A->delay_us(50000);
    if (A->poll()) bt_stop = 1;
  }

  if (!bt_stop) {
    bt_hw_init();
    if (BT_MODE == 1) bt_vcomap_dma();
    else if (BT_MODE == 2) bt_rx_hunt();
    else if (BT_MODE == 3) bt_iq_hunt();
    else if (BT_MODE == 4) bt_passive_sweep();
#if BT_MODE == 5
    else if (BT_MODE == 5) bt_man_scope();
#endif
#if BT_MODE == 6
    else if (BT_MODE == 6) bt_m6_join();
#endif
    bt_hw_close();
  }

  ln_start("bt done");
  ln_int(bt_stop);
  ln_end();

  if (BT_RESET_END) {
    api->say("bt end reset");
    api->delay_us(300000);
    for (;;) {}
  }
  return 0;
}
