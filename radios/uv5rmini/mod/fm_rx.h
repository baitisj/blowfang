/* fm_rx.h: the AC695N's own FM receiver as a second receiver for a module (receive only).
 *
 * What mod/fmprobe.c found (12-09/12-11, thread "Hack the Mini's FM receiver for SDR"), as a
 * small library: the chip's FM broadcast receiver tunes about 65-194 MHz (2 m on the VCO / 28,
 * with a fast comparator-driven 128-bank VCO scan across ~3.77-4.61 GHz), and 1.25 m on its
 * local oscillator's 3rd harmonic (3 LO - IF: 223.440 at a tuning of 77.337); its output is an
 * FM discriminator at 601.6 kS/s (or complex I/Q via HF_CON1 bit 1, up to 752 kS/s); its channel
 * filter is a symmetric 64-tap FIR we load ourselves (the n5 lowpass: ~8-9 dB more sensitive on
 * narrow FM than JieLi's 75 kHz broadcast filter); its power estimate (FM ADC_CON bits 31-24)
 * runs freely while bit 4 stays set, refreshed every 40-65 us and settled 1-2 ms after a tune.
 *
 * Use: fmrx_init(api) once (the clock tree as the headset modules set it, JieLi's fm_rf_init,
 * then our 128-bank window-comparator scan: ~3.5 s total), fmrx_tune(khz), fmrx_pw() (bigger =
 * stronger, ~1 dB a step, not dBm). The clock change stays until the radio resets: a module
 * using this ends by the watchdog's reset (fmrx_end). JieLi's code linked (cpu.a, Apache-2.0,
 * see NOTICE):
 *   --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 *   --jl-lib cpu.a:fm_rf.c.o --jl-lib cpu.a:fm_init.c.o --jl-lib cpu.a:fm_scan.c.o
 *   --jl-lib cpu.a:fm_inside_api.c.o
 * SPDX-License-Identifier: MIT */
#ifndef FM_RX_H
#define FM_RX_H
#include "mini_mod.h"
#include "mm_libc.h"

#define FX_R(a) (*(volatile uint32_t *)(a))
#define FX_CLK_CON1 FX_R(0x1E0010u)
#define FX_PLL_CON1 FX_R(0x1E0044u)
#define FX_WLA22 FX_R(0x1E1958u)
#define FX_WLA23 FX_R(0x1E195Cu)
#define FX_WLA24 FX_R(0x1E1960u)
#define FX_WLA26 FX_R(0x1E1968u)
#define FX_WLA27 FX_R(0x1E196Cu)
#define FX_WLA30 FX_R(0x1E1978u)
#define FX_CON FX_R(0x1F1700u)
#define FX_BASE FX_R(0x1F1704u)
#define FX_ADC_CON FX_R(0x1F1708u)
#define FX_ADC_CON1 FX_R(0x1F170Cu)
#define FX_HF_CON1 FX_R(0x1F1714u)
#define FX_HF_CRAM FX_R(0x1F1718u)
#define FX_TX_FREQ FX_R(0x1F1750u)
#define FX_SAR_CON FX_R(0x1E3100u)
#define FX_SAR_RES FX_R(0x1E3104u)
#define FX_WLA_CON4 FX_R(0x1E1910u)
#define FX_WLA_CON25 FX_R(0x1E1964u)
#define FX_ADA_CON3 FX_R(0x1E19C0u)
#define FX_IF_KHZ 2143u                 /* the receiver's low IF (JieLi's fm_set_freq, fs 1) */

static const mm_api_t *FX;

#ifndef FX_EARLY
#define FX_EARLY 1      /* 0: fmrx_init leaves out JieLi's clk_early_init. Runs mini-13cm-fmdiag-a..d
                           (mod/b13fmdiag.c): that call (the PLL's reference 24/12 MHz instead of the
                           boot's 24/2, LSB halved, the crystal's words) makes the 2.4 GHz receiver
                           (mod/bt13_rx.h) deaf for good, and no register put back cures it; without
                           it the FM receiver works the same (every half, power estimate up 15 dB on a
                           145.750 carrier) and the 2.4 GHz receiver keeps hearing */
#endif

/* ---- JieLi's code ---- */
void clk_init_osc_ldos(uint8_t sel);
void clk_init_osc_cap(uint8_t sel_l, uint8_t sel_r);
void clk_voltage_init(uint8_t mode, uint8_t sys_dvdd, uint8_t pwr_mode, uint8_t vdc13);
int clk_early_init(uint8_t sys_in, uint32_t input_freq, uint32_t out_freq);
void fm_rf_init(uint8_t mode);
uint8_t fm_bank_get(uint32_t vco_mhz);
void fm_agc(void);
void fm_inside_default_config(void);
extern int32_t fm_adc_dat[1024];
extern int32_t *fm_adc_dat_t;
extern void *fm_config_dat_t;
extern void *fm_dem_buf_t;
extern uint16_t vco_min, vco_max;
extern int32_t bta_pll_bank_limit[80];

/* ---- what that code calls back (as mod/fmprobe.c); a headset module has the clock's own
   already (mod/hs_clk.h, included first) ---- */
#ifndef HS_CLK_H
void local_irq_disable(void) {}
void local_irq_enable(void) {}
void delay(unsigned n) {
  while (n--) __asm__ volatile("nop");
}
#endif
void delay_2ms(uint32_t n) { FX->delay_us(2000u * n); }
#ifndef HS_CLK_H
int printf(const char *fmt, ...) { (void)fmt; return 0; }
#endif
int puts(const char *s) { (void)s; return 0; }
#ifndef HS_CLK_H
void printf_buf(const void *p, int n) { (void)p, (void)n; }
void cpu_assert_debug(void) {}
const int config_asser = 0;
int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (uint8_t)*a - (uint8_t)*b;
}
const char log_tag_const_v_CLOCK = 0, log_tag_const_i_CLOCK = 0, log_tag_const_d_CLOCK = 0,
           log_tag_const_w_CLOCK = 0, log_tag_const_e_CLOCK = 0;
#endif
const char log_tag_const_i_FM = 0, log_tag_const_e_FM = 0;
#ifndef HS_CLK_H
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level, (void)tag, (void)fmt; }
void P33_CON_SET(uint16_t addr, uint8_t start, uint8_t len, uint8_t data);
void p33_soft_reset(void) { P33_CON_SET(0xA0, 4, 1, 1); }
char boot_info[64];
static void fx_nop(void) {}
struct clock_critical_handler {
  void (*enter)(void);
  void (*exit)(void);
};
const struct clock_critical_handler clock_critical_handler_begin[1] = {{fx_nop, fx_nop}};
__asm__(".global clock_critical_handler_end\n"
        ".set clock_critical_handler_end, clock_critical_handler_begin + 8");
#endif
void request_irq(uint8_t idx, uint8_t prio, void (*h)(void), uint8_t cpu) { (void)idx, (void)prio, (void)h, (void)cpu; }
void unrequest_irq(uint8_t idx) { (void)idx; }
uint8_t get_fm_scan_status(void) { return 0; }
int fm_dem(void *a, void *b, void *c) { (void)a, (void)b, (void)c; return 0; }
void fm_sample_output_handler(void *p, int n) { (void)p, (void)n; }
static uint8_t fx_heap[256] __attribute__((aligned(8)));
static uint32_t fx_heap_at;
void *malloc(uint32_t n) {
  n = (n + 7u) & ~7u;
  if (fx_heap_at + n > sizeof fx_heap) return 0;
  fx_heap_at += n;
  return fx_heap + fx_heap_at - n;
}
void *zalloc(uint32_t n) {
  uint8_t *p = malloc(n);
  if (p) memset(p, 0, n);
  return p;
}
void free(void *p) { (void)p; }
void adc_pmu_detect_en(uint32_t en);
void adc_pmu_ch_select(uint32_t ch);
uint32_t get_vbg_trim(void);
static uint32_t fx_adc_last;
uint32_t adc_sample(uint32_t ch) {      /* the FM LDO trim's SARADC reads (mod/fmprobe.c) */
  uint32_t had = fx_adc_last;
  if (FX_SAR_CON & (1u << 4)) {
    for (int k = 0; k < 400 && !(FX_SAR_CON & (1u << 7)); k++) FX->delay_us(5);
    had = fx_adc_last = FX_SAR_RES & 0x3FFu;
  }
  uint32_t con = 6u | 15u << 12 | (ch & 15u) << 8 | 1u << 3 | 1u << 6;
  if ((ch & 0xFFFFu) == 0xFu) {
    P33_CON_SET(4, 0, 1, 0);
    FX_ADA_CON3 = (FX_ADA_CON3 & ~(0x7Fu << 24)) | 0x73u << 24;
    FX_PLL_CON1 &= ~(1u << 18);
    FX_WLA_CON25 &= ~(1u << 19);
    FX_WLA_CON4 &= ~(1u << 6);
    switch ((ch >> 16) & 15u) {
      case 0: adc_pmu_detect_en(1); adc_pmu_ch_select(ch >> 20); break;
      case 3: FX_WLA_CON25 = (FX_WLA_CON25 | 1u << 19) & ~(7u << 21); FX_WLA_CON25 |= ((ch >> 20) & 7u) << 21; break;
      case 4: FX_WLA_CON4 |= 1u << 6; break;
      default: break;
    }
  }
  FX_SAR_CON = con;
  FX_SAR_CON |= 1u << 4;
  FX_SAR_CON |= 1u << 6;
  return had;
}
uint32_t adc_value_to_voltage(uint32_t vbg, uint32_t val) {
  uint32_t t = get_vbg_trim(), c = (t & 0x20u) ? 11680u - (t & 0x1Fu) * 32u : 11680u + (t & 0x1Fu) * 32u;
  return vbg ? val * c / 10u / vbg : 0;
}

/* ---- the receiver ---- */
static uint8_t fx_cfg[36] __attribute__((aligned(4)));
static uint32_t fx_bank_lo, fx_bank_hi;   /* MHz: the VCO bank table's edges */
static uint16_t fx_blo[128];              /* MHz: measured lock-window floor per VCO bank */
static uint8_t fx_bspan[128];             /* MHz: measured lock-window width per VCO bank */
static uint8_t fx_bscan_ok;               /* 1 when fx_bank_scan() populated fx_blo[] */

/* the n5 channel filter (remez, 64 taps, pass 5 / stop 24 kHz at 601.6 kS/s): taps 0-31, two a
   word, the hardware mirrors the rest (mod/fmprobe.c FP_MODE 13, run mini-fmcf-b) */
static const uint32_t fx_cs_n5[16] = {
    0xFFC1FF5Au,
    0xFFB4FFB9u,
    0xFFB3FFB1u,
    0xFFC6FFB9u,
    0xFFF4FFD9u,
    0x00410016u,
    0x00B10075u,
    0x014400F6u,
    0x01F30198u,
    0x02B80254u,
    0x0385031Eu,
    0x044E03EBu,
    0x050204ABu,
    0x05940550u,
    0x05F805CCu,
    0x06240615u,
};

/* PLL window comparator (WLA_CON30[6:5], active while WLA_CON24[25,19] are set):
   0 = locked inside the bank's window, 2 = target below window, 1 = target above window */
static uint32_t fx_vt(void) {
  uint32_t v = FX_WLA30;
  v |= FX_WLA30;
  v |= FX_WLA30;
  return (v >> 5) & 3u;
}

static uint32_t fx_vco_probe(uint8_t bank, uint32_t vco_mhz) {
  uint32_t x = vco_mhz * 1000u;
  uint32_t n = x / 48000u, rem = x % 48000u;
  uint32_t q1 = (rem << 12) / 48000u, r1 = (rem << 12) % 48000u;
  uint32_t frac = (q1 << 12) | ((r1 << 12) / 48000u);
  FX_WLA22 = (FX_WLA22 & 0x03FFFFFFu) | ((uint32_t)bank << 26);
  FX_WLA23 = (FX_WLA23 & ~1u) | ((bank >> 6) & 1u);
  FX_WLA26 = (FX_WLA26 & ~0xFFF0u) | ((n << 4) & 0xFFF0u);
  FX_WLA27 = (FX_WLA27 & 0xFF000000u) | (frac & 0xFFFFFFu);
  FX_TX_FREQ = (n << 24) | (frac & 0xFFFFFFu);
  FX_WLA24 &= ~0x4000u;
  delay(50);
  FX_WLA24 |= 0x4000u;
  delay(2000);
  return fx_vt();
}

/* binary-search all 128 VCO banks using the PLL window comparator (JieLi's vco_trim_freq caps
   its scan at vco_min + 500 ~ 4.265 GHz; all 128 banks lock gaplessly across ~3.77-4.61 GHz,
   mod/fmprobe.c FP_MODE 19 run mini-fmrange1-a). Falls back cleanly to fm_bank_get() on error. */
static int fx_bank_scan(void) {
  FX_WLA23 = (FX_WLA23 & ~(0x780u | 0x38F00000u)) | (7u << 7) | 0x10200000u;
  FX_WLA24 = (FX_WLA24 & ~0x103FB8u) | 0x100620u | (1u << 25) | (1u << 19);
  delay(100);
  if (fx_vco_probe(64u, 3000u) != 2u || fx_vco_probe(64u, 5000u) != 1u) {
    FX_WLA24 &= ~((1u << 25) | (1u << 19));
    fx_bscan_ok = 0;
    return 0;
  }
  uint32_t slo = 0xFFFFFFFFu, shi = 0, found = 0;
  for (uint32_t b = 0; b < 128u; b++) {
    fx_blo[b] = 0;
    fx_bspan[b] = 0;
    uint32_t a = 3300u, c = 5100u, hit = 0;
    for (int it = 0; it < 16 && a <= c; it++) {
      uint32_t mid = (a + c) >> 1;
      uint32_t vt = fx_vco_probe((uint8_t)b, mid);
      if (vt == 3u) {
        delay(500);
        vt = fx_vt();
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
    if (hit) {
      uint32_t wlo = hit, whi = hit;
      for (int k = 0; k < 24 && wlo >= 3302u; k++) {
        if (fx_vco_probe((uint8_t)b, wlo - 2u) != 0u) break;
        wlo -= 2u;
      }
      for (int k = 0; k < 24 && whi <= 5098u; k++) {
        if (fx_vco_probe((uint8_t)b, whi + 2u) != 0u) break;
        whi += 2u;
      }
      uint32_t span = whi - wlo;
      fx_blo[b] = (uint16_t)wlo;
      fx_bspan[b] = (uint8_t)(span > 255u ? 255u : span);
      if (wlo < slo) slo = wlo;
      if (whi > shi) shi = whi;
      found++;
    }
    if ((b & 7u) == 7u) FX->poll();
  }
  FX_WLA24 &= ~((1u << 25) | (1u << 19));
  delay(100);
  if (found >= 32u && shi > slo + 300u) {
    fx_bank_lo = slo;
    fx_bank_hi = shi;
    fx_bscan_ok = 1;
    return 1;
  }
  fx_bscan_ok = 0;
  return 0;
}

static uint8_t fx_bank_get(uint32_t vco_mhz) {
  if (!fx_bscan_ok) return fm_bank_get(vco_mhz);
  uint8_t best = 0;
  int32_t best_m = -1;
  uint32_t best_d = 0xFFFFFFFFu;
  for (uint32_t b = 0; b < 128u; b++) {
    uint32_t lo = fx_blo[b];
    if (!lo) continue;
    uint32_t hi = lo + fx_bspan[b];
    if (vco_mhz >= lo && vco_mhz <= hi) {
      uint32_t dl = vco_mhz - lo, dh = hi - vco_mhz;
      int32_t m = (int32_t)(dl < dh ? dl : dh);
      if (m > best_m) best_m = m, best = (uint8_t)b;
    } else if (best_m < 0) {
      uint32_t mid = (lo + hi) >> 1;
      uint32_t d = mid > vco_mhz ? mid - vco_mhz : vco_mhz - mid;
      if (d < best_d) best_d = d, best = (uint8_t)b;
    }
  }
  return best;
}

/* the divider 4 x dy that keeps the VCO nearest the table's middle (dy 6 = 24 and up: below 6
   the field aliases to 24 / 28), 0 when none fits */
static uint32_t fx_dy(uint32_t khz) {
  uint32_t mid = (fx_bank_lo + fx_bank_hi) / 2u, best = 0, bd = 0xFFFFFFFFu;
  if (khz <= FX_IF_KHZ) return 0;
  for (uint32_t dy = 6; dy <= 15; dy++) {
    uint32_t v = 4u * dy * (khz - FX_IF_KHZ) / 1000u, d;
    if (v < fx_bank_lo || v > fx_bank_hi) continue;
    d = v > mid ? v - mid : mid - v;
    if (d < bd) bd = d, best = dy;
  }
  return best;
}

/* tune: fm_set_freq's writes (fs 1, pll mode 2) with our divider; 0 if out of reach (~250 us) */
static int fmrx_tune(uint32_t khz) {
  uint32_t dy = fx_dy(khz), x, n, rem, q1, r1, frac;
  uint8_t bank;
  if (!dy) return 0;
  x = 4u * dy * (khz - FX_IF_KHZ);
  FX_CLK_CON1 = (FX_CLK_CON1 & ~0xC00000u) | 0x400000u;
  FX_ADC_CON &= ~0xCu;
  delay(10);
  FX_ADC_CON |= 4u;
  delay(10);
  FX_WLA23 &= ~0x780u;
  FX_WLA22 &= 0x03FFFFFFu;
  FX_WLA23 &= ~1u;
  FX_WLA23 &= ~0x38F00000u;
  delay(1);
  FX_WLA23 |= 0x10200000u;
  FX_WLA24 &= ~0x103FB8u;
  delay(1);
  FX_WLA24 |= 0x100620u;
  FX_WLA23 &= ~0x780u;
  FX_WLA22 &= 0x03FFFFFFu;
  FX_WLA23 &= ~1u;
  FX_WLA23 |= (dy & 15u) << 7;
  bank = fx_bank_get((x + 500u) / 1000u);
  FX_WLA22 |= (uint32_t)bank << 26;
  FX_WLA23 |= (bank >> 6) & 1u;
  n = x / 48000u;
  rem = x % 48000u;
  q1 = (rem << 12) / 48000u;
  r1 = (rem << 12) % 48000u;
  frac = (q1 << 12) | ((r1 << 12) / 48000u);
  FX_WLA26 &= ~0xFFF0u;
  FX_WLA27 &= 0xFF000000u;
  FX_WLA26 |= (n << 4) & 0xFFF0u;
  FX_WLA27 |= frac & 0xFFFFFFu;
  FX_TX_FREQ = n << 24 | (frac & 0xFFFFFFu);
  FX_WLA24 &= ~0x4000u;
  delay(50);
  FX_WLA24 |= 0x4000u;
  delay(1000);
  return 1;
}

/* the power estimate, free-running (bit 4 left set): a register read */
static int fmrx_pw(void) { return (int8_t)(FX_ADC_CON >> 24); }

/* fm_hw_init's writes with the n5 filter (mod/fmprobe.c fp_load_cs), then fm_init's enables */
static void fx_hw_init_n5(void) {
  FX_CON = 0x4001u;
  delay(10);
  FX_CON |= 9u;
  delay(10);
  FX_ADC_CON1 |= 0x80000000u;
  for (int i = 0; i < 16; i++) {
    FX_HF_CRAM = fx_cs_n5[i];
    delay(2);
  }
  FX_ADC_CON = 30u;
  delay(10);
  FX_ADC_CON1 = 0x8007F9FEu;
  delay(10);
  FX_BASE = (uint32_t)fm_adc_dat_t;
  delay(10);
  FX_HF_CON1 = 1u;
  delay(10);
  FX_HF_CON1 |= 0x2000u;
  delay(10);
  FX_ADC_CON |= 1u;
  FX_CON |= 16u;
  delay(10);
  FX_CON |= 1u;
  delay(10);
  FX_ADC_CON |= 16u;
  delay(10);
  fm_agc();
}

/* the clock tree (the headset modules' steps, the system clock left at 48 MHz), JieLi's
   configuration and VCO trim, our 128-bank comparator scan, and the receiver with the n5 filter;
   0 if the bank table is empty */
static int fmrx_init(const mm_api_t *api) {
  FX = api;
#ifdef HS_CLK_H
  if (!clk_up)                          /* (hs_clk_start has set the same tree, the CPU at 96 MHz) */
#endif
  {
    clk_init_osc_ldos(3);
    clk_init_osc_cap(11, 11);
    clk_voltage_init(0, 0, 2, 0);
#if FX_EARLY
    clk_early_init(7, 24000000u, 48000000u);
#endif
  }
  fm_config_dat_t = fx_cfg;
  fm_inside_default_config();
  fm_adc_dat_t = fm_adc_dat;
  fm_dem_buf_t = 0;
  FX_PLL_CON1 |= 1u << 24;
  FX_CLK_CON1 = (FX_CLK_CON1 & ~0xC00000u) | 0x400000u;
  fm_rf_init(0);
  api->poll();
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
  api->poll();
  fx_hw_init_n5();
  api->poll();
  return fx_bank_hi > fx_bank_lo;
}

/* the receiver off and the radio reset by its watchdog (the clock tree back to the boot's) */
static void fmrx_end(void) {
  FX_CON &= ~1u;
  FX->say("fm end reset");
  FX->delay_us(300000);
  for (;;) {}
}

/* where a frequency can be heard: the fundamental (~65-194 MHz), or 1.25 m on the LO's 3rd
   harmonic (3 LO - IF); returns the tuning in kHz, 0 if neither */
static uint32_t fmrx_reach(uint32_t khz) {
  if (khz >= 220000u && khz <= 226000u) {
    uint32_t t = (khz + FX_IF_KHZ + 1u) / 3u + FX_IF_KHZ;
    return fx_dy(t) ? t : 0;
  }
  return fx_dy(khz) ? khz : 0;
}
#endif
