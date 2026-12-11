/* fmprobe.c: how far the AC695N's own FM broadcast receiver tunes, receive only (Jeff, 2026-12-09:
 * "let's see if we can hack that receiver").
 *
 * The chip's FM receiver (JieLi's fm_inside, cpu.a: fm_rf.c.o, fm_init.c.o, fm_scan.c.o, linked
 * here; Apache-2.0, see NOTICE) is a low-IF receiver whose converter writes raw samples into a
 * 1,024-word ping-pong buffer in RAM (fm_adc_dat); JieLi demodulates them in software. Its local
 * oscillator is a VCO near 4 GHz divided by 4 x dy: JieLi's fm_set_freq only ever picks dy 9 to 15
 * (dividers 36 to 60, the broadcast band), from edges that vco_trim_freq measures at start-up
 * (vco_min, vco_max, DY_9 .. DY_15), and tunes the VCO's capacitor bank from a table its bank scan
 * measures (bta_pll_bank_limit, fm_cap; 80 banks). The divider field (WLA_CON23 bits 7-10) holds
 * dy 1 to 15, so dy 7 (28) would put 144-148 MHz at a VCO of about 4.1 GHz.
 *
 * What it does, in order, nothing transmitted and the BK4829 never touched:
 *   1. the clock tree as the headset modules set it (JieLi's clk_early_init from the 24 MHz
 *      crystal through the PLL, the system clock left at 48 MHz), then the FM receiver's clocks,
 *      JieLi's fm_rf_init (LDO trim if the chip wants it, the VCO's bank scan: its own lines come
 *      out as "fp lib ..."), JieLi's default configuration, fm_hw_init and fm_agc, as fm_init
 *      does it, without the receiver's interrupt (never requested: the samples are read from the
 *      buffer by polling) and without JieLi's demodulator
 *   2. "fp vco": vco_min, vco_max, the dy edges, and the bank table, compactly
 *   3. "fp vs": dy 7, the VCO stepped from FP_VCO_LO to FP_VCO_HI MHz: the bank chosen, the
 *      PLL's window comparators (WLA_CON30 bits 5-6, the bits JieLi's bank scan reads: 0 = locked
 *      inside the bank), the hardware's power and noise estimates
 *   4. "fp fb": the broadcast band with JieLi's own fm_set_freq (the known-good path)
 *   5. "fp ws": FP_WIDE_LO to FP_WIDE_HI MHz in 1 MHz steps by our own tuner (fp_tune below, the
 *      same register writes as fm_set_freq, any dy 1-15), dy chosen to keep the VCO nearest the
 *      middle of the bank table
 *   6. "fp f2": 2 m in 25 kHz steps, and NOAA's 162.40-162.55
 *   7. "fp iq": the buffer's rate (half-buffer switches in 200 ms) and 512 raw words, at the
 *      strongest broadcast channel, a quiet one, the strongest 2 m and NOAA points
 * Then it ends by the watchdog's reset (as mod/clk.c and the headset modules), so the image comes
 * back at the bootloader's clocks with the Bluetooth/FM analog registers as the chip starts them.
 *
 * Power and noise: JieLi's own estimate (FM ADC_CON bits 31-24 and 23-16, signed, read 2 ms
 * after bit 4 is set again, as fm_scan.c's get_fm_scan_data); bigger power = stronger.
 * Link: --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 *       --jl-lib cpu.a:fm_rf.c.o --jl-lib cpu.a:fm_init.c.o --jl-lib cpu.a:fm_scan.c.o
 *       --jl-lib cpu.a:fm_inside_api.c.o
 * Run: "expect": "hung" (the reset at the end), seconds 300.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"
#include <stdarg.h>

#ifndef FP_VCO_LO
#define FP_VCO_LO 3000u                 /* MHz, the VCO sweep (step 3) */
#endif
#ifndef FP_VCO_HI
#define FP_VCO_HI 5600u
#endif
#ifndef FP_VCO_STEP
#define FP_VCO_STEP 20u
#endif
#ifndef FP_WIDE_LO
#define FP_WIDE_LO 40u                  /* MHz, the wide sweep (step 5) */
#endif
#ifndef FP_WIDE_HI
#define FP_WIDE_HI 600u
#endif
#ifndef FP_IQ
#define FP_IQ 1                         /* 1: step 7 (the raw grabs) */
#endif
#ifndef FP_RESET_END
#define FP_RESET_END 1
#endif
#ifndef FP_MODE
#define FP_MODE 0                       /* 0: the survey (steps 3-7); 1: the watch (fp_watch);
                                           2: a reset only (the watchdog), after a watch that returned;
                                           3: the known-signal listen (fp_listen);
                                           4: the divider hunt (fp_hunt);
                                           5: the parks (fp_park), a Pluto listening for the LO;
                                           6: the buffer's format (fp_fmt), the Pluto keying CW;
                                           7: audio (fp_audio), the buffer decimated, the Pluto
                                              sending a tone;
                                           8: the bank map (fp_bankmap), receive only;
                                           9: the lock check (fp_lockchk), receive only;
                                           10: the bank calibration above the table (fp_bankcal);
                                           11: the debug tap (fp_dbgtap), the Pluto keying CW;
                                           12: the bit hunt (fp_bithunt), the Pluto keying CW;
                                          13: the channel filter (fp_chanfilt), a Pluto tone ladder;
                                          14: the ADC_CON sweep + HF_DRAM reads (fp_adcsweep);
                                          15: 223.440 through the LO's harmonics (fp_harm223);
                                          16: filter retune + fast signal meter (fp_meter);
                                          17: the register corners (fp_regcorners), PR 465's run 1;
                                          18: the envelope (fp_envelope), PR 465's run 2;
                                          19: frequency-range expansion (fp_range), FP_RNG_SUB 1-5 */
#endif
#ifndef FP_LISTEN_KHZ
#define FP_LISTEN_KHZ 146520u           /* mode 3: where the Pluto sends (Jeff's OK, bench_jeff_ok.py) */
#endif
#ifndef FP_DWELL_KHZ
#define FP_DWELL_KHZ 144390u            /* the watch's long listen: 2 m APRS */
#endif
#ifndef FP_DWELL_S
#define FP_DWELL_S 120u
#endif
#ifndef FP_HARM_S
#define FP_HARM_S 100u                  /* the watch's harmonic sweeps (a Pluto on 440.850 beside it) */
#endif
#define FP_IF_KHZ 2143u                 /* JieLi's IF for fs 1 (fm_set_freq), the receiver's (config IF 1) */

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t s8;

static const mm_api_t *A;

/* ---- the registers (JieLi's br23.h; addresses as fm_rf.c.o and fm_init.c.o write them) ---- */
#define R(a) (*(volatile u32 *)(a))
#define CLK_CON1 R(0x1E0010u)
#define PLL_CON1 R(0x1E0044u)
#define WLA19 R(0x1E194Cu)
#define WLA21 R(0x1E1954u)
#define WLA22 R(0x1E1958u)
#define WLA23 R(0x1E195Cu)
#define WLA24 R(0x1E1960u)
#define WLA26 R(0x1E1968u)
#define WLA27 R(0x1E196Cu)
#define WLA30 R(0x1E1978u)
#define FM_CON R(0x1F1700u)
#define FM_BASE R(0x1F1704u)
#define FM_ADC_CON R(0x1F1708u)
#define FM_ADC_CON1 R(0x1F170Cu)
#define FM_HF_CON0 R(0x1F1710u)
#define FM_HF_CON1 R(0x1F1714u)
#define FM_LF_CON R(0x1F1724u)
#define FM_RX_CON4 R(0x1F172Cu)
#define FM_RX_CON5 R(0x1F1730u)
#define FM_TX_FREQ R(0x1F1750u)
#define ADC_CON R(0x1E3100u)
#define ADC_RES R(0x1E3104u)
#define ANA_WLA_CON4 R(0x1E1910u)
#define ANA_WLA_CON25 R(0x1E1964u)
#define ANA_ADA_CON3 R(0x1E19C0u)

/* ---- JieLi's code that this module calls ---- */
void clk_init_osc_ldos(u8 sel);
void clk_init_osc_cap(u8 sel_l, u8 sel_r);
void clk_voltage_init(u8 mode, u8 sys_dvdd, u8 pwr_mode, u8 vdc13);
int clk_early_init(u8 sys_in, u32 input_freq, u32 out_freq);
int clk_get(const char *name);
u32 get_chip_version(void);
void fm_rf_init(u8 mode);
u8 fm_set_freq(u32 khz, u8 fs, u8 pll_mode);
u8 fm_bank_get(u32 vco_mhz);
void fm_hw_init(void);
void fm_agc(void);
void fm_inside_default_config(void);
extern int32_t fm_adc_dat[1024];
extern int32_t *fm_adc_dat_t;
extern void *fm_config_dat_t;
extern void *fm_dem_buf_t;
extern u16 vco_min, vco_max, DY_9, DY_10, DY_11, DY_12, DY_13, DY_14, DY_15;
extern int32_t bta_pll_bank_limit[80];
extern u8 fm_cap[80];

/* ---- what that code calls back (the headset modules' set for clock.c.o, plus the FM files') ---- */
void local_irq_disable(void) {}
void local_irq_enable(void) {}
void delay(unsigned n) {                /* as JieLi's: a loop of nops (uart.c.o) */
  while (n--) __asm__ volatile("nop");
}
void delay_2ms(u32 n) { A->delay_us(2000u * n); }
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
void printf_buf(const void *p, int n) { (void)p; (void)n; }
void cpu_assert_debug(void) {}
const int config_asser = 0;
int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (u8)*a - (u8)*b;
}
const char log_tag_const_v_CLOCK = 0, log_tag_const_i_CLOCK = 0, log_tag_const_d_CLOCK = 0,
           log_tag_const_w_CLOCK = 0, log_tag_const_e_CLOCK = 0;
const char log_tag_const_i_FM = 1, log_tag_const_e_FM = 1;
void P33_CON_SET(u16 addr, u8 start, u8 len, u8 data);
void p33_soft_reset(void) { P33_CON_SET(0xA0, 4, 1, 1); }
char boot_info[64];
static void fp_nop(void) {}             /* the cable UART stays at 48 MHz (mod/clk.c run 2) */
struct clock_critical_handler {
  void (*enter)(void);
  void (*exit)(void);
};
const struct clock_critical_handler clock_critical_handler_begin[1] = {{fp_nop, fp_nop}};
__asm__(".global clock_critical_handler_end\n"
        ".set clock_critical_handler_end, clock_critical_handler_begin + 8");
/* the receiver's interrupt is never taken: nothing to register */
void request_irq(u8 idx, u8 prio, void (*h)(void), u8 cpu) { (void)idx, (void)prio, (void)h, (void)cpu; }
void unrequest_irq(u8 idx) { (void)idx; }
u8 get_fm_scan_status(void) { return 0; }
int fm_dem(void *a, void *b, void *c) {  /* JieLi's demodulator (fm_dem.S.o): never reached */
  (void)a, (void)b, (void)c;
  return 0;
}
void fm_sample_output_handler(void *p, int n) { (void)p, (void)n; }

/* a small heap for what fm_scan.c.o might ask (it should not: none of its allocating calls run) */
static u8 heap[256] __attribute__((aligned(8)));
static u32 heap_at;
void *malloc(u32 n) {
  n = (n + 7u) & ~7u;
  if (heap_at + n > sizeof heap) return 0;
  heap_at += n;
  return heap + heap_at - n;
}
void *zalloc(u32 n) {
  u8 *p = malloc(n);
  if (p) memset(p, 0, n);
  return p;
}
void free(void *p) { (void)p; }

/* the SARADC for the FM LDO trim (fm_rf.c.o get_fm_ldo_voltage): JieLi's adc_sample starts a
 * conversion and gives back the one before (its interrupt stored it); here the one before is
 * waited for and read the same way. Channels and the mux as cpu/br23/adc_api.c (facts only). */
void adc_pmu_detect_en(u32 en);
void adc_pmu_ch_select(u32 ch);
u32 get_vbg_trim(void);
static u32 adc_last;
u32 adc_sample(u32 ch) {
  u32 had = adc_last;
  if (ADC_CON & (1u << 4)) {
    for (int k = 0; k < 400 && !(ADC_CON & (1u << 7)); k++) A->delay_us(5);
    had = adc_last = ADC_RES & 0x3FFu;
  }
  u32 con = 6u | 15u << 12 | (ch & 15u) << 8 | 1u << 3 | 1u << 6;
  if ((ch & 0xFFFFu) == 0xFu) {
    P33_CON_SET(4, 0, 1, 0);
    ANA_ADA_CON3 = (ANA_ADA_CON3 & ~(0x7Fu << 24)) | 0x73u << 24;
    PLL_CON1 &= ~(1u << 18);
    ANA_WLA_CON25 &= ~(1u << 19);
    ANA_WLA_CON4 &= ~(1u << 6);
    switch ((ch >> 16) & 15u) {
      case 0: adc_pmu_detect_en(1); adc_pmu_ch_select(ch >> 20); break;
      case 3: ANA_WLA_CON25 = (ANA_WLA_CON25 | 1u << 19) & ~(7u << 21); ANA_WLA_CON25 |= ((ch >> 20) & 7u) << 21; break;
      case 4: ANA_WLA_CON4 |= 1u << 6; break;
      default: break;
    }
  }
  ADC_CON = con;
  ADC_CON |= 1u << 4;
  ADC_CON |= 1u << 6;
  return had;
}
u32 adc_value_to_voltage(u32 vbg, u32 val) {      /* as cpu/br23/adc_api.c: CENTER 1168, 3.2 mV a step */
  u32 t = get_vbg_trim(), c = (t & 0x20u) ? 1168u * 10u - (t & 0x1Fu) * 32u : 1168u * 10u + (t & 0x1Fu) * 32u;
  return vbg ? val * c / 10u / vbg : 0;
}

/* ---- the cable lines ---- */
static char line[200];
static char *lp;
static void ln_start(const char *s) { lp = mm_put(line, s); }
static void ln_int(int32_t v) { lp = mm_int(mm_put(lp, " "), v); }
static void ln_hex(u32 v, int d) { lp = mm_hex(mm_put(lp, " "), v, d); }
static void ln_raw(const char *s) { lp = mm_put(lp, s); }
static void ln_end(void) {
  A->say(line);
  A->poll();
}

/* JieLi's own log lines (the bank scan, the trim): "fp lib" and the text, %d %x %s only */
void log_print(int level, const char *tag, const char *fmt, ...) {
  va_list ap;
  (void)level, (void)tag;
  va_start(ap, fmt);
  ln_start("fp lib ");
  for (const char *f = fmt; *f && lp < line + sizeof line - 16; f++) {
    if (*f == '\r' || *f == '\n') continue;
    if (*f != '%') {
      *lp++ = *f;
      *lp = 0;
      continue;
    }
    f++;
    if (*f == 'd') lp = mm_int(lp, va_arg(ap, int));
    else if (*f == 'x') lp = mm_hex(lp, (u32)va_arg(ap, int), 8);
    else if (*f == 's') lp = mm_put(lp, va_arg(ap, const char *));
    else if (!*f) break;
  }
  va_end(ap);
  ln_end();
}

/* ---- the receiver ---- */
static u8 cfg[36] __attribute__((aligned(4)));   /* JieLi's FM_CONFIG_DAT (fm_inside_default_config) */

/* power and noise, JieLi's estimate (get_fm_scan_data): two signed bytes */
static void fp_level(int *pw, int *nz) {
  FM_ADC_CON &= ~16u;
  delay(10);
  FM_ADC_CON |= 16u;
  A->delay_us(2000);
  u32 v = FM_ADC_CON;
  *pw = (s8)(v >> 24);
  *nz = (s8)(v >> 16);
}

/* the PLL's window comparators, as the bank scan reads them (three reads OR'd, bits 5-6) */
static u32 fp_vt(void) {
  u32 v = WLA30;
  v |= WLA30;
  v |= WLA30;
  return (v >> 5) & 3u;
}

/* receive at khz with the divider 4 x dy (1..15): fm_set_freq's writes for fs 1, pll mode 2,
 * with dy given instead of chosen from DY_9..DY_15. Returns the bank. */
static u8 fp_tune_vco(u32 x, u32 dy, u32 x23, int bank_force) {
  CLK_CON1 = (CLK_CON1 & ~0xC00000u) | 0x400000u;
  FM_ADC_CON &= ~0xCu;
  delay(10);
  FM_ADC_CON |= 4u;
  delay(10);
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 &= ~0x38F00000u;
  delay(1);
  WLA23 |= 0x10200000u;
  WLA24 &= ~0x103FB8u;
  delay(1);
  WLA24 |= 0x100620u;
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 |= (dy & 15u) << 7;
  WLA23 ^= x23;                                   /* the divider hunt's experiment (0: JieLi's bits) */
  u8 bank = bank_force >= 0 ? (u8)bank_force : fm_bank_get(x / 1000u);
  WLA22 |= (u32)bank << 26;
  WLA23 |= (bank >> 6) & 1u;
  u32 n = x / 48000u, rem = x % 48000u;           /* the 48 MHz reference: integer and 24-bit fraction */
  u32 q1 = (rem << 12) / 48000u, r1 = (rem << 12) % 48000u;
  u32 frac = (q1 << 12) | ((r1 << 12) / 48000u);
  WLA26 &= ~0xFFF0u;
  WLA27 &= 0xFF000000u;
  WLA26 |= (n << 4) & 0xFFF0u;
  WLA27 |= frac & 0xFFFFFFu;
  FM_TX_FREQ = n << 24 | (frac & 0xFFFFFFu);
  WLA24 &= ~0x4000u;
  delay(50);
  WLA24 |= 0x4000u;
  delay(1000);
  return bank;
}
static u8 fp_tune(u32 khz, u32 dy) { return fp_tune_vco(4u * dy * (khz - FP_IF_KHZ), dy, 0, -1); }

static u32 bank_lo, bank_hi;                      /* MHz: the table's lowest and highest limit */
/* the dy (1..15) that keeps the VCO nearest the table's middle, 0 when none lands inside it */
static u32 fp_dy(u32 khz) {
  u32 mid = (bank_lo + bank_hi) / 2u, best = 0, bd = 0xFFFFFFFFu;
  for (u32 dy = 1; dy <= 15; dy++) {
    u32 v = 4u * dy * (khz - FP_IF_KHZ) / 1000u;
    if (v < bank_lo || v > bank_hi) continue;
    u32 d = v > mid ? v - mid : mid - v;
    if (d < bd) bd = d, best = dy;
  }
  return best;
}

/* ---- step 7: the buffer ---- */
static int32_t grab[512];
static void fp_grab(const char *what, u32 khz, u32 dy, int pw, int nz);
static void fp_iq(const char *what, u32 khz, int jieli) {
  u32 dy = jieli ? 0 : fp_dy(khz);
  if (jieli) fm_set_freq(khz, 1, 2);
  else if (dy) fp_tune(khz, dy);
  else return;
  int pw, nz;
  fp_level(&pw, &nz);
  fp_grab(what, khz, dy, pw, nz);
}

/* the buffer's rate (half-buffer switches in 200 ms, 0 to skip) and the 512 words of the half
 * just filled, as "fp iq WHAT KHZ DY PW NZ con1 X sw200ms N" and 32 "fp w" lines */
static void fp_grab_n(const char *what, u32 khz, u32 dy, int pw, int nz, int rate) {
  u32 t0, toggles = 0, b, was;
  was = FM_HF_CON1;
  b = was & 0x20u;
  t0 = A->ticks();
  while (rate && A->ticks() - t0 < 2000u) {       /* 200 ms */
    u32 now = FM_HF_CON1 & 0x20u;
    if (now != b) toggles++, b = now;
  }
  t0 = A->ticks();                                /* the next switch, then the half just filled */
  while ((FM_HF_CON1 & 0x20u) == b && A->ticks() - t0 < 500u) {}
  const int32_t *src = (FM_HF_CON1 & 0x20u) ? fm_adc_dat : fm_adc_dat + 512;
  for (int i = 0; i < 512; i++) grab[i] = src[i];
  ln_start("fp iq ");
  ln_raw(what);
  ln_int((int32_t)khz);
  ln_int((int32_t)dy);
  ln_int(pw);
  ln_int(nz);
  ln_raw(" con1");
  ln_hex(was, 8);
  ln_raw(" sw200ms");
  ln_int((int32_t)toggles);
  ln_end();
  for (int i = 0; i < 512; i += 16) {
    ln_start("fp w");
    ln_hex((u32)i, 3);
    for (int k = 0; k < 16; k++) ln_hex((u32)grab[i + k], 8);
    ln_end();
  }
}
static void fp_grab(const char *what, u32 khz, u32 dy, int pw, int nz) { fp_grab_n(what, khz, dy, pw, nz, 1); }

static void fp_regs(const char *what) {
  ln_start("fp reg ");
  ln_raw(what);
  ln_raw(" con");
  ln_hex(FM_CON, 8);
  ln_raw(" base");
  ln_hex(FM_BASE, 8);
  ln_raw(" adc");
  ln_hex(FM_ADC_CON, 8);
  ln_raw(" adc1");
  ln_hex(FM_ADC_CON1, 8);
  ln_raw(" hf0");
  ln_hex(FM_HF_CON0, 8);
  ln_raw(" hf1");
  ln_hex(FM_HF_CON1, 8);
  ln_raw(" lf");
  ln_hex(FM_LF_CON, 8);
  ln_raw(" rx4");
  ln_hex(FM_RX_CON4, 8);
  ln_raw(" rx5");
  ln_hex(FM_RX_CON5, 8);
  ln_end();
  ln_start("fp reg wla19");
  ln_hex(WLA19, 8);
  ln_raw(" 22");
  ln_hex(WLA22, 8);
  ln_raw(" 23");
  ln_hex(WLA23, 8);
  ln_raw(" 24");
  ln_hex(WLA24, 8);
  ln_raw(" 26");
  ln_hex(WLA26, 8);
  ln_raw(" 27");
  ln_hex(WLA27, 8);
  ln_raw(" 30");
  ln_hex(WLA30, 8);
  ln_raw(" clk1");
  ln_hex(CLK_CON1, 8);
  ln_raw(" pll1");
  ln_hex(PLL_CON1, 8);
  ln_end();
}

/* a sweep by our tuner: one point "khz/dy/bank/vt/pw/nz", six to a line */
static int best_pw;
static u32 best_khz;
static void fp_sweep(const char *tag, u32 lo_khz, u32 hi_khz, u32 step_khz, u32 fixed_dy) {
  int n = 0;
  best_pw = -128;
  best_khz = 0;
  for (u32 k = lo_khz; k <= hi_khz; k += step_khz) {
    u32 dy = fixed_dy ? fixed_dy : fp_dy(k);
    if (!n) ln_start(tag);
    if (!dy) {
      ln_raw(" ");
      lp = mm_int(lp, (int32_t)k);
      ln_raw("/-");
    } else {
      u32 bank = fp_tune(k, dy), vt = fp_vt();
      int pw, nz;
      fp_level(&pw, &nz);
      if (vt == 0 && pw > best_pw) best_pw = pw, best_khz = k;
      ln_raw(" ");
      lp = mm_int(lp, (int32_t)k);
      ln_raw("/");
      lp = mm_int(lp, (int32_t)dy);
      ln_raw("/");
      lp = mm_int(lp, (int32_t)bank);
      ln_raw("/");
      lp = mm_int(lp, (int32_t)vt);
      ln_raw("/");
      lp = mm_int(lp, pw);
      ln_raw("/");
      lp = mm_int(lp, nz);
    }
    if (++n == 6) ln_end(), n = 0;
  }
  if (n) ln_end();
  ln_start(tag);
  ln_raw(" best");
  ln_int((int32_t)best_khz);
  ln_int(best_pw);
  ln_end();
}


/* ---- the watch (FP_MODE 1) ----
 * a. FP_DWELL_S seconds on FP_DWELL_KHZ: "fp dw S" lines of 20 power reads 50 ms apart, so packet
 *    bursts show against the floor if the tuner really locks there.
 * b. FP_HARM_S seconds of sweeps where a carrier on 440.850 lands in the IF through the LO's 3rd
 *    or 5th harmonic (LO = f - IF, IF 2143 kHz either side): "fp hN LO_KHZ STEP pw..." lines. */
static int fp_stop;                               /* the cable asked the module to end */
static void fp_hsweep_step(const char *tag, u32 lo_khz, u32 hi_khz, u32 step) {
  int n = 0;
  for (u32 k = lo_khz; k <= hi_khz && !fp_stop; k += step) {
    u32 dy = fp_dy(k);
    int pw = -128, nz;
    if (dy) {
      fp_tune(k, dy);
      fp_level(&pw, &nz);
    }
    if (!n) {
      ln_start(tag);
      ln_int((int32_t)k);
    }
    ln_int(pw);
    if (++n == 20) ln_end(), n = 0;
    if (A->poll()) fp_stop = 1;
  }
  if (n) ln_end();
}
static void fp_hsweep(const char *tag, u32 lo_khz, u32 hi_khz) { fp_hsweep_step(tag, lo_khz, hi_khz, 10u); }

/* ---- the known-signal listen (FP_MODE 3) ----
 * FP_HARM_S seconds of rounds while the Pluto sends on FP_LISTEN_KHZ: "fp 2w" FP_LISTEN_KHZ +-5.5 MHz
 * in 100 kHz steps (catches an IF on the other side: the image 2 x 2143 kHz away) and "fp 2f" +-200 kHz
 * in 10 kHz steps; "fp r2 ROUND T100MS" before each. Ends early when the cable asks. */
static void fp_listen(void) {
  u32 t0 = A->ms(), round = 0;
  while (!fp_stop && A->ms() - t0 < FP_HARM_S * 1000u) {
    ln_start("fp r2");
    ln_int((int32_t)round++);
    ln_int((int32_t)((A->ms() - t0) / 100u));
    ln_end();
    fp_hsweep_step("fp 2w", FP_LISTEN_KHZ - 5500u, FP_LISTEN_KHZ + 5500u, 100u);
    fp_hsweep_step("fp 2f", FP_LISTEN_KHZ - 200u, FP_LISTEN_KHZ + 200u, 10u);
  }
}

static void fp_watch(void) {
  u32 dy = fp_dy(FP_DWELL_KHZ);
  ln_start("fp dw tune");
  ln_int((int32_t)FP_DWELL_KHZ);
  ln_int((int32_t)dy);
  ln_end();
  if (dy) {
    fp_tune(FP_DWELL_KHZ, dy);
    for (u32 s = 0; s < FP_DWELL_S && !fp_stop; s++) {
      ln_start("fp dw");
      ln_int((int32_t)s);
      for (int i = 0; i < 20; i++) {
        int pw, nz;
        fp_level(&pw, &nz);
        ln_int(pw);
        A->delay_us(46000);
        if (A->poll()) fp_stop = 1;
      }
      ln_end();
    }
  }
  /* 440850 = 3 x LO +- 2143 -> LO 146236 / 147664 -> tuned 148379 / 149807;
   * 5 x LO +- 2143 -> LO 87741 / 88599 -> tuned 89884 / 90742 */
  u32 t0 = A->ms(), round = 0;
  while (A->ms() - t0 < FP_HARM_S * 1000u) {
    ln_start("fp hr");
    ln_int((int32_t)round++);
    ln_int((int32_t)((A->ms() - t0) / 100u));
    ln_end();
    fp_hsweep("fp h3a", 148199u, 148559u);
    fp_hsweep("fp h3b", 149627u, 149987u);
    fp_hsweep("fp h5a", 89784u, 89984u);
    fp_hsweep("fp h5b", 90642u, 90842u);
  }
}

/* ---- the divider hunt (FP_MODE 4) ----
 * Where does the broadcast band land when the divider field or JieLi's other PLL bits change? For
 * each experiment (x23: bits XOR'd into WLA23 after JieLi's own: 0, then each of bits 20-23 and
 * 27-29, which JieLi's two PLL modes set differently) and each divider field dy 0..15, the VCO is
 * swept over the bank table in 5 MHz steps: "fp hv X23 DY pw..." (20 to a line). With JieLi's bits
 * the 87.5-108 MHz stations sit at VCO = 4 dy (f - 2143 kHz), so a station cluster at another VCO
 * gives the real ratio. Then "fp lo DY pw..": the VCO under the table (3300-3760 MHz, bank 127),
 * where dy 9 and 10 put the band, to see whether the oscillator runs lower than JieLi's table. */
static void fp_vsweep(const char *tag, u32 x23, u32 dy, u32 lo_mhz, u32 hi_mhz, int bank_force) {
  int n = 0;
  for (u32 v = lo_mhz; v <= hi_mhz && !fp_stop; v += 5u) {
    int pw, nz;
    fp_tune_vco(v * 1000u, dy, x23, bank_force);
    fp_level(&pw, &nz);
    if (!n) {
      ln_start(tag);
      ln_hex(x23, 8);
      ln_int((int32_t)dy);
      ln_int((int32_t)v);
    }
    ln_int(pw);
    if (++n == 20) ln_end(), n = 0;
    if (A->poll()) fp_stop = 1;
  }
  if (n) ln_end();
}

static void fp_hunt(void) {
  static const u32 bits[8] = {0, 1u << 20, 1u << 21, 1u << 22, 1u << 23, 1u << 27, 1u << 28, 1u << 29};
  for (int b = 0; b < 8 && !fp_stop; b++)
    for (u32 dy = 0; dy <= 15 && !fp_stop; dy++)
      fp_vsweep("fp hv", bits[b], dy, bank_lo, bank_hi, -1);
  for (u32 dy = 9; dy <= 10 && !fp_stop; dy++)
    fp_vsweep("fp lo", 0, dy, 3300u, 3760u, 127);
}

/* ---- the parks (FP_MODE 5) ----
 * The tuner held still on a few settings, each FP_PARK_S[i] seconds, while the Pluto (receive
 * only) listens for its local oscillator and the LO's harmonics: the LO's real frequency, so the
 * formula (VCO = 4 dy (f - IF), LO = VCO / 4 dy) and the dy 0-7 aliases are seen directly, not
 * through the broadcast band. "fp pk I VCO_KHZ DY BANK T100MS" at each start, then each second
 * "fp pd I S pw.." (10 power reads 100 ms apart). Ends early when the cable asks. The first park
 * starts ~42 s after the mod step (run mini-fmpark-a, 12-10).
 *   0: VCO 4,055,996 kHz, dy 7 (28): LO 144.857 MHz (tuned 147.000), 2 LO 289.714, 3 LO 434.571
 *   1: the same VCO, dy 5: LO 202.800 if the divider is 20, 144.857 if dy 5 acts as dy 7 (28)
 *   2: VCO 4,028,568 kHz, dy 6 (24): LO 167.857 MHz (tuned 170.000, by the "168 MHz spur"),
 *      3 LO 503.571 */
static void fp_park(void) {
  static const u32 vco[3] = {4055996u, 4055996u, 4028568u};
  static const u32 dys[3] = {7u, 5u, 6u};
  static const u32 secs[3] = {150u, 90u, 120u};   /* run a: the third ended before its captures */
  u32 t0 = A->ms();
  for (int i = 0; i < 3 && !fp_stop; i++) {
    u8 bank = fp_tune_vco(vco[i], dys[i], 0, -1);
    ln_start("fp pk");
    ln_int(i);
    ln_int((int32_t)vco[i]);
    ln_int((int32_t)dys[i]);
    ln_int(bank);
    ln_int((int32_t)((A->ms() - t0) / 100u));
    ln_end();
    for (u32 s = 0; s < secs[i] && !fp_stop; s++) {
      ln_start("fp pd");
      ln_int(i);
      ln_int((int32_t)s);
      for (int k = 0; k < 10; k++) {
        int pw, nz;
        fp_level(&pw, &nz);
        ln_int(pw);
        A->delay_us(96000);
        if (A->poll()) fp_stop = 1;
      }
      ln_end();
    }
  }
}

/* ---- the buffer's format (FP_MODE 6) ----
 * What do fm_adc_dat's words hold: real samples of a low IF, real baseband, or interleaved I/Q?
 * The Pluto keys a slow CW carrier (dashes) on FP_LISTEN_KHZ (the standing 145.750 channel); the
 * tuner is set FP_FMT_OFF[i] kHz from it in turn, waits (up to 6 s) for the key-down (power at
 * FP_FMT_THR or more) and grabs one half-buffer then ("fp iq on.OFF ...") and one at key-up
 * ("fp iq off.OFF ...", power FP_FMT_THR - 6 or less). Where the carrier lands in each grab's
 * spectrum, as the offset moves, gives the format and the IF. Rounds until FP_HARM_S; ends early
 * when the cable asks. */
#ifndef FP_FMT_THR
#define FP_FMT_THR (-48)
#endif
static int fp_wait_level(int on, u32 ms, int *pw, int *nz) {
  u32 t0 = A->ms();
  while (A->ms() - t0 < ms) {
    fp_level(pw, nz);
    if (on ? *pw >= FP_FMT_THR : *pw <= FP_FMT_THR - 6) return 1;
    if (A->poll()) {
      fp_stop = 1;
      return 0;
    }
  }
  return 0;
}
static void fp_fmt(void) {
  static const int off[7] = {0, 10, 30, -10, -30, 60, -60};
  static const char *const on_tag[7] = {"on.0", "on.+10", "on.+30", "on.-10", "on.-30", "on.+60", "on.-60"};
  static const char *const off_tag[7] = {"off.0", "off.+10", "off.+30", "off.-10", "off.-30", "off.+60", "off.-60"};
  u32 t0 = A->ms(), round = 0;
  while (!fp_stop && A->ms() - t0 < FP_HARM_S * 1000u) {
    ln_start("fp fr");
    ln_int((int32_t)round++);
    ln_int((int32_t)((A->ms() - t0) / 100u));
    ln_end();
    for (int i = 0; i < 7 && !fp_stop; i++) {
      u32 khz = (u32)((int32_t)FP_LISTEN_KHZ + off[i]), dy = fp_dy(khz);
      int pw, nz;
      fp_tune(khz, dy);
      if (fp_wait_level(1, 6000u, &pw, &nz)) fp_grab_n(on_tag[i], khz, dy, pw, nz, 0);
      else {
        ln_start("fp fmiss on");
        ln_int(off[i]);
        ln_int(pw);
        ln_end();
      }
      if (fp_wait_level(0, 3000u, &pw, &nz)) fp_grab_n(off_tag[i], khz, dy, pw, nz, 0);
    }
  }
}

/* ---- audio (FP_MODE 7) ----
 * The buffer is the FM discriminator's output (run mini-fmfmt-a, 12-10: 601.6 kS/s, about 337
 * counts a kHz, the carrier's offset as its mean), so narrow FM is a low-pass and a decimation.
 * FP_AUD_N times: wait (up to FP_AUD_WAIT_S) for power at FP_AUD_THR or more, skip 300 ms, then
 * FP_AUD_S seconds of each half-buffer's 512 words in 8 boxcar means of 64 (9.4 kS/s, s16) into
 * RAM, never calling the cable while it runs; then "fp au N SAMPLES HALVES TICKS" and the samples
 * as "fp a N IDX" lines of 46 four-digit hex words. Ends early when the cable asks. */
#ifndef FP_AUD_S
#define FP_AUD_S 3u
#endif
#ifndef FP_AUD_N
#define FP_AUD_N 2
#endif
#ifndef FP_AUD_THR
#define FP_AUD_THR (-50)
#endif
#ifndef FP_AUD_WAIT_S
#define FP_AUD_WAIT_S 240u
#endif
#define FP_AUD_LEN (FP_AUD_S * 9400u)
static int16_t aud[FP_AUD_LEN];
#ifndef FP_AUD_N5
#define FP_AUD_N5 0                                 /* 1: the n5 channel filter first (fp_load_cs) */
#endif
static void fp_load_n5(u32 khz, u32 dy);
static void fp_audio(void) {
  u32 khz = FP_LISTEN_KHZ, dy = fp_dy(khz);
  fp_tune(khz, dy);
  if (FP_AUD_N5) fp_load_n5(khz, dy);
  for (int n = 0; n < FP_AUD_N && !fp_stop; n++) {
    int pw = -128, nz = 0;
    u32 t0 = A->ms();
    while (!fp_stop && A->ms() - t0 < FP_AUD_WAIT_S * 1000u) {
      fp_level(&pw, &nz);
      if (pw >= FP_AUD_THR) break;
      if (A->poll()) fp_stop = 1;
    }
    ln_start("fp aw");
    ln_int(n);
    ln_int(pw);
    ln_int((int32_t)((A->ms() - t0) / 100u));
    ln_end();
    if (fp_stop || pw < FP_AUD_THR) break;
    A->delay_us(300000);
    u32 got = 0, halves = 0, b = FM_HF_CON1 & 0x20u, tk = A->ticks();
    while (got + 8u <= FP_AUD_LEN) {
      u32 now, spin = 0;
      while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
      if (now == b) break;                        /* the buffer stopped switching */
      b = now;
      const int32_t *src = now ? fm_adc_dat : fm_adc_dat + 512;
      for (int k = 0; k < 8; k++) {
        int32_t acc = 0;
        for (int i = 0; i < 64; i++) acc += src[k * 64 + i];
        acc /= 64;
        if (acc > 32767) acc = 32767;
        if (acc < -32768) acc = -32768;
        aud[got++] = (int16_t)acc;
      }
      halves++;
    }
    tk = A->ticks() - tk;
    ln_start("fp au");
    ln_int(n);
    ln_int((int32_t)got);
    ln_int((int32_t)halves);
    ln_int((int32_t)tk);
    ln_end();
    for (u32 i = 0; i < got && !fp_stop; i += 46u) {
      ln_start("fp a");
      ln_int(n);
      ln_int((int32_t)i);
      ln_raw(" ");
      for (u32 k = i; k < i + 46u && k < got; k++) lp = mm_hex(lp, (u16)aud[k], 4);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }
}

/* ---- the bank map (FP_MODE 8) ----
 * Which of the VCO's 128 capacitor banks (JieLi's table measures 80) reach which frequency? The
 * markers are signals that are always there: the strongest broadcast stations and the crystal's
 * 5th and 7th harmonics (120 and 168 MHz). Each marker with each divider whose VCO falls in
 * 3,300-4,720 MHz is a test point: the VCO set to R x (f - IF) with each bank forced in turn. A
 * bank that reaches it puts the marker in the passband (power well over the floor); one that
 * can't leaves the PLL railed elsewhere (the floor). "fp bm F DY V JLBANK Q pw x32" (Q: banks
 * 32 Q .. 32 Q + 31; JLBANK: JieLi's own table's choice, 255 off the table). Two passes. */
static void fp_bankmap(void) {
  static const u32 mk[20][2] = {
      {120000u, 7u}, {95800u, 9u}, {88100u, 10u}, {93700u, 10u}, {95800u, 10u}, {120000u, 8u},
      {88100u, 11u}, {107700u, 9u}, {168000u, 6u}, {95800u, 11u}, {107700u, 10u}, {120000u, 9u},
      {93700u, 12u}, {88100u, 13u}, {95800u, 12u}, {168000u, 7u}, {107700u, 11u}, {120000u, 10u},
      {145750u, 6u}, {145750u, 7u}};
  for (int pass = 0; pass < 2 && !fp_stop; pass++) {
    for (int m = 0; m < 20 && !fp_stop; m++) {
      u32 f = mk[m][0], dy = mk[m][1], r = dy == 6u ? 24u : dy == 7u ? 28u : 4u * dy;
      u32 v = r * (f - FP_IF_KHZ);
      u32 jl = (v >= bank_lo * 1000u && v <= bank_hi * 1000u) ? fm_bank_get(v / 1000u) : 255u;
      for (int q = 0; q < 4 && !fp_stop; q++) {
        ln_start("fp bm");
        ln_int((int32_t)f);
        ln_int((int32_t)dy);
        ln_int((int32_t)(v / 1000u));
        ln_int((int32_t)jl);
        ln_int(q);
        for (int b = q * 32; b < q * 32 + 32; b++) {
          int pw, nz;
          fp_tune_vco(v, dy, 0, b);
          fp_level(&pw, &nz);
          ln_int(pw);
        }
        ln_end();
        if (A->poll()) fp_stop = 1;
      }
    }
  }
}

/* ---- the lock check (FP_MODE 9) ----
 * The bank map (run mini-fmbank-a) heard stations with banks 0-25 at VCO 4,394-4,495 MHz, above
 * JieLi's table (to 4,263): locked there, or the VCO railed at a bank's edge that happens to land
 * on a station? The discriminator tells: locked on a station, the buffer's mean over 64 halves
 * (54 ms, the programme averages out) is near 0; railed, the station sits off-centre (mean =
 * -337 x offset kHz) or is not there. "fp lk F DY V BANK pw MEAN STD" per bank. */
static void fp_lockchk(void) {
  static const u32 pt[8][4] = {        /* f kHz, dy, first bank, last bank */
      {95800u, 11u, 40u, 75u},         /* VCO 4,120: inside the table (the reference) */
      {95800u, 12u, 0u, 20u},          /* 4,495 */
      {93700u, 12u, 0u, 30u},          /* 4,394 */
      {88100u, 13u, 0u, 20u},          /* 4,469 */
      {107700u, 11u, 50u, 75u},        /* 4,644: expected railed */
      {120000u, 9u, 20u, 60u},         /* 4,243: the crystal's 5th, unmodulated, inside */
      {120000u, 10u, 0u, 12u},         /* 4,714 */
      {95800u, 10u, 110u, 127u}};      /* 3,746: under the table */
  for (int i = 0; i < 8 && !fp_stop; i++) {
    u32 f = pt[i][0], dy = pt[i][1], r = 4u * dy, v = r * (f - FP_IF_KHZ);
    for (u32 b = pt[i][2]; b <= pt[i][3] && !fp_stop; b++) {
      int pw, nz;
      fp_tune_vco(v, dy, 0, (int)b);
      fp_level(&pw, &nz);
      int64_t sum = 0, sq = 0;
      u32 bb = FM_HF_CON1 & 0x20u, n = 0;
      for (int h = 0; h < 64; h++) {
        u32 now, spin = 0;
        while ((now = FM_HF_CON1 & 0x20u) == bb && ++spin < 4000000u) {}
        if (now == bb) break;
        bb = now;
        const int32_t *src = now ? fm_adc_dat : fm_adc_dat + 512;
        for (int k = 0; k < 512; k += 8) {
          int32_t x = src[k];
          sum += x;
          sq += (int64_t)x * x;
          n++;
        }
      }
      int32_t mean = n ? (int32_t)(sum / (int64_t)n) : 0;
      int64_t var = n ? sq / (int64_t)n - (int64_t)mean * mean : 0;
      u32 sd = 0;
      while ((int64_t)(sd + 64u) * (sd + 64u) <= var) sd += 64u;
      ln_start("fp lk");
      ln_int((int32_t)f);
      ln_int((int32_t)dy);
      ln_int((int32_t)(v / 1000u));
      ln_int((int32_t)b);
      ln_int(pw);
      ln_int(mean);
      ln_int((int32_t)sd);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }
}

/* ---- the bank calibration above the table (FP_MODE 10) ----
 * The lock check (run mini-fmlock-a, 12-10) showed the VCO locking to about 4,495 MHz with banks
 * 0-25, past JieLi's table (4,263). To pick a bank there, the broadcast band is the ruler: at
 * divider 44 the 98.8-105.8 MHz channels, at 48 the 90.7-97.1 MHz channels put the VCO at
 * 4,250-4,560 MHz. Each channel, banks 0-47 forced in turn: "fp cal R F H pw x24" (H 0: banks
 * 0-23, 1: 24-47). A station heard at its channel through a bank = that bank reaches that VCO. */
static void fp_bankcal(void) {
  static const u32 rr[2][3] = {{44u, 98800u, 105800u}, {48u, 90700u, 97100u}};
  for (int i = 0; i < 2 && !fp_stop; i++) {
    u32 r = rr[i][0], dy = r / 4u;
    for (u32 f = rr[i][1]; f <= rr[i][2] && !fp_stop; f += 100u) {
      u32 v = r * (f - FP_IF_KHZ);
      for (int h = 0; h < 2 && !fp_stop; h++) {
        ln_start("fp cal");
        ln_int((int32_t)r);
        ln_int((int32_t)f);
        ln_int(h);
        for (int b = h * 24; b < h * 24 + 24; b++) {
          int pw, nz;
          fp_tune_vco(v, dy, 0, b);
          fp_level(&pw, &nz);
          ln_int(pw);
        }
        ln_end();
        if (A->poll()) fp_stop = 1;
      }
    }
  }
}

/* ---- the debug tap (FP_MODE 11) ----
 * JieLi's fm_digital_set.c.o has fmrx_state_debug(), called by nothing: it waits for HF_CON0 bit 7,
 * clears it with bit 6, takes the half that HF_CON0 bit 5 names out of a buffer of 2 x 1,024 words
 * at fm_adc_dat_t (twice the size of the normal path's 2 x 512, which HF_CON1 bits 5-7 flag the
 * same way) and keeps every other word: a second DMA stream, wider, its enable not in the library.
 * HF_CON1 is enabled by JieLi as 1 then | 0x2000, so HF_CON0 is tried the same way. The buffer is
 * moved to our own 4,096 words, filled with a canary, so the stream's length shows and nothing of
 * the module's is overwritten. The Pluto keys CW on FP_LISTEN_KHZ; the tuner sits FP_TAP_OFF kHz
 * below it. Lines: "fp tp STEP hf0 hf1 sw0 sw1 ext pw" (switches of HF_CON0/1 bit 5 in 200 ms,
 * ext = the last word the DMA wrote) and "fp ts WHAT mean sd r1 r2 zc" (r: lag correlations x1000,
 * zc: zero crossings), raw dumps as "fp iq". Then single HF_CON0 bits, one at a time. */
#ifndef FP_TAP_OFF
#define FP_TAP_OFF 10
#endif
#define TAP_N 4096u
static int32_t tap[TAP_N];
static int32_t st_mean __attribute__((unused)), st_sd __attribute__((unused)), st_r1 __attribute__((unused));
static u32 tp_sw1 __attribute__((unused)), tp_ext;   /* the last fp_stats, the last fp_tapline */
static u32 fp_switches(volatile u32 *reg, u32 bit, u32 ms) {
  u32 t0 = A->ms(), n = 0, b = *reg & bit;
  while (A->ms() - t0 < ms) {
    u32 now = *reg & bit;
    if (now != b) n++, b = now;
  }
  return n;
}
static u32 fp_extent(void) {
  u32 e = 0;
  for (u32 i = 0; i < TAP_N; i++)
    if ((u32)tap[i] != 0x5A5A5A5Au) e = i + 1;
  return e;
}
static void fp_stats(const char *what, const int32_t *x, u32 n, u32 stride) {
  int64_t s = 0, s2 = 0, c1 = 0, c2 = 0;
  u32 m = n / stride, zc = 0;
  for (u32 i = 0; i < m; i++) s += x[i * stride];
  int32_t mean = (int32_t)(s / (int64_t)m);
  for (u32 i = 0; i < m; i++) {
    int64_t a = x[i * stride] - mean;
    s2 += a * a;
    if (i + 1 < m) {
      int64_t b = x[(i + 1) * stride] - mean;
      c1 += a * b;
      if ((a < 0) != (b < 0)) zc++;
    }
    if (i + 2 < m) c2 += a * (int64_t)(x[(i + 2) * stride] - mean);
  }
  int64_t var = s2 / (int64_t)m;
  u32 sd = 0;
  while ((int64_t)(sd + 16u) * (sd + 16u) <= var) sd += 16u;
  st_mean = mean;
  st_sd = (int32_t)sd;
  st_r1 = s2 ? (int32_t)(c1 * 1000 / s2) : 0;
  ln_start("fp ts ");
  ln_raw(what);
  ln_int(mean);
  ln_int((int32_t)sd);
  ln_int(s2 ? (int32_t)(c1 * 1000 / s2) : 0);
  ln_int(s2 ? (int32_t)(c2 * 1000 / s2) : 0);
  ln_int((int32_t)zc);
  ln_end();
}
static void fp_tapline(const char *step, int pw) {
  u32 s0 = fp_switches(&FM_HF_CON0, 0x20u, 200u);
  u32 s1 = fp_switches(&FM_HF_CON1, 0x20u, 200u);
  tp_sw1 = s1;
  tp_ext = fp_extent();
  ln_start("fp tp ");
  ln_raw(step);
  ln_hex(FM_HF_CON0, 8);
  ln_hex(FM_HF_CON1, 8);
  ln_int((int32_t)s0);
  ln_int((int32_t)s1);
  ln_int((int32_t)tp_ext);
  ln_int(pw);
  ln_end();
}
static void fp_canary(void) {
  for (u32 i = 0; i < TAP_N; i++) tap[i] = (int32_t)0x5A5A5A5Au;
}
/* one half of the debug stream, as fmrx_state_debug takes it (HF_CON0 bit 5 clear: the upper
 * 1,024 words) */
static int fp_dbg_half(int32_t *out) {
  u32 spin = 0;
  while (!(FM_HF_CON0 & 0x80u))
    if (++spin > 4000000u) return 0;
  FM_HF_CON0 |= 0x40u;
  const int32_t *src = (FM_HF_CON0 & 0x20u) ? tap : tap + 1024;
  for (int i = 0; i < 1024; i++) out[i] = src[i];
  return 1;
}
static void fp_dump(const char *what, const int32_t *x, u32 n, u32 khz, int pw) {
  ln_start("fp iq ");
  ln_raw(what);
  ln_int((int32_t)khz);
  ln_int(0);
  ln_int(pw);
  ln_int(0);
  ln_end();
  for (u32 i = 0; i < n; i += 16) {
    ln_start("fp w");
    ln_hex(i, 3);
    for (u32 k = 0; k < 16; k++) ln_hex((u32)x[i + k], 8);
    ln_end();
  }
}
static int32_t snap[1024];
static void fp_dbgtap(void) {
  u32 khz = (u32)((int32_t)FP_LISTEN_KHZ - FP_TAP_OFF), dy = fp_dy(khz);
  int pw, nz;
  fp_tune(khz, dy);
  fp_regs("tap tuned");
  fp_wait_level(1, 20000u, &pw, &nz);
  fp_grab_n("base", khz, dy, pw, nz, 1);           /* the normal path, as before */
  fp_canary();
  FM_BASE = (u32)tap;
  A->delay_us(20000);
  fp_wait_level(1, 6000u, &pw, &nz);
  fp_tapline("moved", pw);
  fp_stats("normal", tap, 1024, 1);
  u32 hf0 = FM_HF_CON0;
  fp_canary();
  FM_HF_CON0 = hf0 | 1u;
  A->delay_us(20000);
  fp_wait_level(1, 6000u, &pw, &nz);
  fp_tapline("hf0+1", pw);
  fp_canary();
  FM_HF_CON0 |= 0x2000u;
  A->delay_us(20000);
  fp_wait_level(1, 6000u, &pw, &nz);
  fp_tapline("hf0+2001", pw);
  for (int g = 0; g < 3 && !fp_stop; g++) {
    fp_wait_level(1, 6000u, &pw, &nz);
    if (!fp_dbg_half(snap)) {
      ln_start("fp tp nohalf");
      ln_int(g);
      ln_end();
      break;
    }
    fp_stats("dbg.all", snap, 1024, 1);
    fp_stats("dbg.even", snap, 1024, 2);
    fp_stats("dbg.odd", snap + 1, 1023, 2);
    if (g == 0) fp_dump("dbg", snap, 1024, khz, pw);
  }
  /* single bits of HF_CON0 on top of JieLi's style enable, then of HF_CON0 alone */
  for (int b = 1; b < 32 && !fp_stop; b++) {
    if (b == 5 || b == 6 || b == 7 || b == 13) continue;
    static const char *const nm[32] = {
        "b0", "b1", "b2", "b3", "b4", "b5", "b6", "b7", "b8", "b9", "b10", "b11", "b12", "b13", "b14", "b15",
        "b16", "b17", "b18", "b19", "b20", "b21", "b22", "b23", "b24", "b25", "b26", "b27", "b28", "b29",
        "b30", "b31"};
    fp_canary();
    FM_HF_CON0 = hf0 | 0x2001u | (1u << b);
    A->delay_us(20000);
    fp_wait_level(1, 3000u, &pw, &nz);
    fp_tapline(nm[b], pw);
    if (fp_dbg_half(snap)) {
      fp_stats(nm[b], snap, 1024, 2);
    }
    if (A->poll()) fp_stop = 1;
  }
  FM_HF_CON0 = hf0;
  fp_canary();
  A->delay_us(20000);
  fp_tapline("off", 0);
}

/* ---- the bit hunt (FP_MODE 12) ----
 * Run mini-fmtap-a (12-10): HF_CON0 reads back 0 whatever is written, so its stream needs
 * something else first. Here: HF_CON0 written with the converter off (ADC_CON bit 0 clear, as
 * fm_set_cs_coeff does), which bits of HF_CON0 / FMRX_CON4 / FMRX_CON5 / LF_CON hold at all, then
 * each bit of CON, ADC_CON1, FMRX_CON4 and FMRX_CON5 set (or cleared, where set) one at a time
 * with HF_CON0 = 0x2001 written after it. Each step: "fp tp" (HF_CON0 read back, HF_CON1, their
 * bit-5 switches in 200 ms, the canary's extent, power) and "fp ts" (the normal stream's half:
 * a raw IF or I/Q tap would show mean near 0, many zero crossings, r1 = cos(2 pi f / fs)). */
static void fp_normal_half(int32_t *out) {
  u32 b = FM_HF_CON1 & 0x20u, spin = 0, now;
  while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
  const int32_t *src = now ? tap : tap + 512;
  for (int i = 0; i < 512; i++) out[i] = src[i];
}
static const char *const bitnm[32] = {
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15",
    "16", "17", "18", "19", "20", "21", "22", "23", "24", "25", "26", "27", "28", "29", "30", "31"};
static char stepnm[24];
static void fp_hunt_step(const char *reg, int b, int pw) {
  char *q = mm_put(stepnm, reg);
  q = mm_put(q, ".");
  mm_put(q, bitnm[b]);
  fp_tapline(stepnm, pw);
  fp_normal_half(snap);
  fp_stats(stepnm, snap, 512, 1);
}
static void fp_holds(const char *what, volatile u32 *reg) {
  u32 was = *reg;
  *reg = 0xFFFFFFFFu;
  A->delay_us(1000);
  u32 ones = *reg;
  *reg = 0;
  A->delay_us(1000);
  u32 zeros = *reg;
  *reg = was;
  ln_start("fp holds ");
  ln_raw(what);
  ln_hex(was, 8);
  ln_hex(ones, 8);
  ln_hex(zeros, 8);
  ln_end();
}
/* the receiver started again after a bit that stopped it (run mini-fmbits-a: CON bit 3 stopped
 * the stream and restoring CON did not restart it): fm_init's order again, then the tune */
static void fp_reinit(u32 khz, u32 dy) {
  fm_hw_init();
  FM_CON |= 16u;
  delay(10);
  FM_CON |= 1u;
  delay(10);
  FM_ADC_CON |= 16u;
  delay(10);
  fm_agc();
  FM_BASE = (u32)tap;
  fp_tune(khz, dy);
  A->delay_us(20000);
}
static u32 fp_hold1(volatile u32 *reg) {
  u32 was = *reg;
  *reg = 0xFFFFFFFFu;
  A->delay_us(200);
  u32 ones = *reg;
  *reg = was;
  return ones;
}
#ifndef FP_HUNT_FROM
#define FP_HUNT_FROM 0                              /* register * 32 + bit to start at */
#endif
static void fp_bithunt(void) {
  u32 khz = (u32)((int32_t)FP_LISTEN_KHZ - FP_TAP_OFF), dy = fp_dy(khz);
  int pw, nz;
  fp_tune(khz, dy);
  fp_canary();
  FM_BASE = (u32)tap;
  A->delay_us(20000);
  fp_wait_level(1, 20000u, &pw, &nz);
  fp_tapline("start", pw);
  fp_normal_half(snap);
  fp_stats("start", snap, 512, 1);
  fp_dump("start", snap, 512, khz, pw);
  /* HF_CON0 with the converter off */
  u32 adc = FM_ADC_CON;
  FM_ADC_CON = adc & ~1u;
  A->delay_us(1000);
  FM_HF_CON0 = 0x2001u;
  A->delay_us(1000);
  u32 rb = FM_HF_CON0;
  FM_ADC_CON = adc;
  A->delay_us(20000);
  ln_start("fp hf0 off-write");
  ln_hex(rb, 8);
  ln_hex(FM_HF_CON0, 8);
  ln_end();
  fp_tapline("adcoff", 0);
  FM_HF_CON0 = 0;
  /* which bits hold (HF_CON0 and the registers JieLi never touches) */
  fp_holds("hf0", &FM_HF_CON0);
  fp_holds("lf", &FM_LF_CON);
  fp_holds("rx4", &FM_RX_CON4);
  fp_holds("rx5", &FM_RX_CON5);
  static volatile u32 *const regs[4] = {&FM_CON, &FM_ADC_CON1, &FM_RX_CON4, &FM_RX_CON5};
  static const char *const rn[4] = {"con", "adc1", "rx4", "rx5"};
  for (int r = 0; r < 4 && !fp_stop; r++) {
    for (int b = 0; b < 32 && !fp_stop; b++) {
      if (r == 0 && b == 0) continue;               /* the block's enable */
      if (r == 0 && b == 3) continue;               /* stops the stream (run mini-fmbits-a) */
      if (r == 0 && b == 14) continue;              /* stops the stream, then hangs (mini-fmbits-b) */
      if (r * 32 + b < FP_HUNT_FROM) continue;      /* resume a hunt part way */
      if (r >= 2 && !((r == 2 ? 0x13u : 0u) & (1u << b))) continue;   /* bits that hold only */
      u32 was = *regs[r];
      fp_canary();
      *regs[r] = was ^ (1u << b);
      u32 h0 = fp_hold1(&FM_HF_CON0), hl = fp_hold1(&FM_LF_CON);
      FM_HF_CON0 = 0x2001u;
      A->delay_us(20000);
      fp_level(&pw, &nz);
      fp_hunt_step(rn[r], b, pw);
      if (r == 0 && b == 10) fp_dump(stepnm, snap, 512, khz, pw);   /* sd x7 in mini-fmbits-b */
      ln_start("fp hh");
      ln_raw(stepnm);
      ln_hex(h0, 8);
      ln_hex(hl, 8);
      ln_end();
      *regs[r] = was;
      FM_HF_CON0 = 0;
      A->delay_us(5000);
      if (fp_switches(&FM_HF_CON1, 0x20u, 50u) == 0) {
        fp_reinit(khz, dy);
        ln_start("fp reinit");
        ln_raw(stepnm);
        ln_int((int32_t)fp_switches(&FM_HF_CON1, 0x20u, 100u));
        ln_end();
      }
      if (A->poll()) fp_stop = 1;
    }
  }
}

/* ---- the ADC_CON sweep (FP_MODE 14) ----
 * Jeff's list (12-10 7:28 AM PT): ADC_CON's low bits one at a time (bit 0, the converter's enable,
 * left on), then pairs of matching bits in [31:24] and [23:16] (JieLi reads those two bytes as
 * the power and noise estimates, get_fm_scan_data: if they hold a write, they are more than that),
 * and whether HF_DRAM (the filter's data RAM, which fm_set_cs_coeff clears by 256 writes) reads
 * back anything, with HF_CON1 bit 0 set and clear. The Pluto sends the 1 kHz tone FP_TAP_OFF kHz
 * above the tuner. Lines: "fp ac NAME was wrote readback" then the bit hunt's "fp tp" / "fp ts"
 * (the normal stream), "fp reinit NAME switches" where the stream stopped, "fp dr WHAT 16 words". */
static void fp_adc_probe(const char *nm, u32 mask, u32 khz, u32 dy) {
  int pw, nz;
  u32 was = FM_ADC_CON;
  fp_canary();
  FM_ADC_CON = was ^ mask;
  A->delay_us(20000);
  u32 rb = FM_ADC_CON;
  ln_start("fp ac ");
  ln_raw(nm);
  ln_hex(was, 8);
  ln_hex(was ^ mask, 8);
  ln_hex(rb, 8);
  ln_end();
  fp_level(&pw, &nz);
  fp_tapline(nm, pw);
  fp_normal_half(snap);
  fp_stats(nm, snap, 512, 1);
  FM_ADC_CON = was;
  A->delay_us(5000);
  if (fp_switches(&FM_HF_CON1, 0x20u, 50u) == 0) {
    fp_reinit(khz, dy);
    ln_start("fp reinit ");
    ln_raw(nm);
    ln_int((int32_t)fp_switches(&FM_HF_CON1, 0x20u, 100u));
    ln_end();
  }
}
#define FM_HF_DRAM R(0x1F1720u)
static void fp_dram(const char *what) {
  ln_start("fp dr ");
  ln_raw(what);
  for (int i = 0; i < 16; i++) ln_hex(FM_HF_DRAM, 8);
  ln_end();
}
/* run mini-fmadc-a: ADC_CON bit 2 cleared makes the halves come 293 / 235 times as often with
 * the tone's offset reading 0.83 x (a higher output rate), bit 3 set breaks the tone into noise
 * (sd x7). FP_ADC_DUMP 1: raw halves under each, the tuner 10 kHz below and then above the Pluto
 * (the offset's sign flips: a complex stream would show it as a tone on the other side) */
#ifndef FP_ADC_DUMP
#define FP_ADC_DUMP 0
#endif
static void fp_adcdump(void) {
  static const u32 mk[3] = {0u, 4u, 8u};
  static const char *const nm[3] = {"adc.none", "adc.2", "adc.3"};
  int pw, nz;
  for (int side = 0; side < 2 && !fp_stop; side++) {
    u32 khz = side ? FP_LISTEN_KHZ + FP_TAP_OFF : FP_LISTEN_KHZ - FP_TAP_OFF, dy = fp_dy(khz);
    fp_tune(khz, dy);
    A->delay_us(20000);
    for (int i = 0; i < 3 && !fp_stop; i++) {
      u32 was = FM_ADC_CON;
      FM_ADC_CON = was ^ mk[i];
      A->delay_us(20000);
      fp_level(&pw, &nz);
      fp_tapline(nm[i], pw);
      fp_normal_half(snap);
      fp_stats(nm[i], snap, 512, 1);
      fp_dump(nm[i], snap, 512, khz, pw);
      FM_ADC_CON = was;
      A->delay_us(5000);
      if (fp_switches(&FM_HF_CON1, 0x20u, 50u) == 0) fp_reinit(khz, dy);
      if (A->poll()) fp_stop = 1;
    }
  }
}
static void fp_adcsweep(void) {
  if (FP_ADC_DUMP) {
    int pw, nz;
    fp_tune(FP_LISTEN_KHZ - FP_TAP_OFF, fp_dy(FP_LISTEN_KHZ));
    FM_BASE = (u32)tap;
    A->delay_us(20000);
    fp_wait_level(1, 60000u, &pw, &nz);
    fp_adcdump();
    return;
  }
  static const char *const lo[16] = {"adc.0", "adc.1", "adc.2", "adc.3", "adc.4", "adc.5",
                                     "adc.6", "adc.7", "adc.8", "adc.9", "adc.10", "adc.11",
                                     "adc.12", "adc.13", "adc.14", "adc.15"};
  static const char *const pr[8] = {"adc.p16+24", "adc.p17+25", "adc.p18+26", "adc.p19+27",
                                    "adc.p20+28", "adc.p21+29", "adc.p22+30", "adc.p23+31"};
  u32 khz = (u32)((int32_t)FP_LISTEN_KHZ - FP_TAP_OFF), dy = fp_dy(khz);
  int pw, nz;
  fp_tune(khz, dy);
  fp_canary();
  FM_BASE = (u32)tap;
  A->delay_us(20000);
  fp_wait_level(1, 60000u, &pw, &nz);
  fp_tapline("start", pw);
  fp_normal_half(snap);
  fp_stats("start", snap, 512, 1);
  /* HF_DRAM first, while nothing has been changed */
  fp_dram("run");
  u32 h1 = FM_HF_CON1;
  FM_HF_CON1 = h1 & ~1u;
  A->delay_us(2000);
  fp_dram("hf1off");
  FM_HF_CON1 = h1;
  A->delay_us(5000);
  fp_dram("back");
  if (fp_switches(&FM_HF_CON1, 0x20u, 50u) == 0) {
    fp_reinit(khz, dy);
    ln_start("fp reinit dram");
    ln_int((int32_t)fp_switches(&FM_HF_CON1, 0x20u, 100u));
    ln_end();
  }
  /* the upper half: does it hold a write at all */
  fp_adc_probe("adc.hi1", ~FM_ADC_CON & 0xFFFF0000u, khz, dy);
  fp_adc_probe("adc.hi0", FM_ADC_CON & 0xFFFF0000u, khz, dy);
  for (int b = 1; b < 16 && !fp_stop; b++) {
    fp_adc_probe(lo[b], 1u << b, khz, dy);
    if (A->poll()) fp_stop = 1;
  }
  for (int b = 0; b < 8 && !fp_stop; b++) {
    fp_adc_probe(pr[b], 0x01010000u << b, khz, dy);
    if (A->poll()) fp_stop = 1;
  }
  fp_tapline("end", 0);
}

/* ---- the channel filter (FP_MODE 13) ----
 * Run mini-fmbits-a/-b/-c (12-10): no register bit gives I/Q or raw IF. But the channel filter is
 * ours to write: fm_hw_init loads cs75_coeff, 16 words, into HF_CRAM: taps 0-31 of a symmetric
 * 64-tap FIR, two s16 a word (tap 2k low half), the hardware mirrors the rest (JieLi's 64-word
 * cs_table_H75_LSEEK holds the same taps whole). At 601.6 kS/s its -3 dB edge is 78 kHz ("75"),
 * noise bandwidth ~69 kHz: broadcast FM. A 2 m FM signal (+-2.5 kHz deviation) needs ~+-8 kHz.
 * Two narrow sets (remez, 64 taps, same DC gain 35,300): n8 (pass 8, stop 30 kHz, noise bandwidth
 * 15 kHz), m15 (pass 15, stop 45, 25 kHz) and n5 (pass 5, stop 24, 10 kHz). Each is loaded by fm_hw_init's own sequence with our
 * table, then the tune. Lines:
 *  "fp rs FILT D pw": the Pluto fixed on FP_LISTEN_KHZ, the tuner D kHz off: the filter's shape
 *  "fp cf FILT pw ms tone mean": 2,048 audio samples (boxcar /64, 9.4 kS/s, 0.22 s): mean square
 *  after the mean, the 1 kHz tone's part of it (Goertzel), the mean (carrier offset). The three
 *  filters in turn, over and over, while the Pluto steps its level: SNR pairs at each level. */
#ifndef FP_CF_S
#define FP_CF_S 200u
#endif
#ifndef FP_CF_SET
#define FP_CF_SET 1                                 /* 0: stock, n8, m15 (mini-fmcf-a); 1: stock, n8, n5 */
#endif
static const u32 cs_stock[16] = {
    0xFFF4FFFAu,
    0x001EFFF9u,
    0x00F30073u,
    0x01A70171u,
    0x00820158u,
    0xFEC3FF78u,
    0xFFCCFEDCu,
    0x01C1010Cu,
    0xFFBB0148u,
    0xFD71FE07u,
    0x0152FEB5u,
    0x03B6039Fu,
    0xFC3600D2u,
    0xFA22F8E4u,
    0x0D84017Eu,
    0x21F81A06u,
};
static const u32 cs_n8[16] = {
    0xFFCBFFC1u,
    0xFFA1FFB7u,
    0xFF72FF8Au,
    0xFF4AFF5Cu,
    0xFF36FF3Cu,
    0xFF49FF3Au,
    0xFF94FF67u,
    0x0022FFD2u,
    0x00F70084u,
    0x020F017Cu,
    0x035602AEu,
    0x04B20404u,
    0x0600055Du,
    0x071A0695u,
    0x07E00789u,
    0x0839081Bu,
};
static const u32 cs_m15[16] = {
    0x00170002u,
    0x002F001Eu,
    0x00500040u,
    0x0060005Cu,
    0x00400058u,
    0xFFDB0017u,
    0xFF39FF90u,
    0xFE8DFEDFu,
    0xFE31FE4Eu,
    0xFE8FFE42u,
    0xFFF9FF20u,
    0x027A011Au,
    0x05BD040Cu,
    0x091E0777u,
    0x0BCD0A98u,
    0x0D190CA8u,
};
static const u32 cs_n5[16] = {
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
#define FM_HF_CRAM R(0x1F1718u)
/* fm_hw_init's writes (fm_init.c.o) with our table, then fm_init's enables, then the tune */
static void fp_load_cs(const u32 *w, u32 khz, u32 dy) {
  FM_CON = 0x4001u;
  delay(10);
  FM_CON |= 9u;
  delay(10);
  FM_ADC_CON1 |= 0x80000000u;
  for (int i = 0; i < 16; i++) {
    FM_HF_CRAM = w[i];
    delay(2);
  }
  FM_ADC_CON = 30u;
  delay(10);
  FM_ADC_CON1 = 0x8007F9FEu;
  delay(10);
  FM_BASE = (u32)fm_adc_dat_t;
  delay(10);
  FM_HF_CON1 = 1u;
  delay(10);
  FM_HF_CON1 |= 0x2000u;
  delay(10);
  FM_ADC_CON |= 1u;
  FM_CON |= 16u;
  delay(10);
  FM_CON |= 1u;
  delay(10);
  FM_ADC_CON |= 16u;
  delay(10);
  fm_agc();
  fp_tune(khz, dy);
  A->delay_us(30000);
}
#define CF_N 2048u
/* 2 cos(2 pi 1000 / 9400) in Q14 (run mini-fmcf-a had 25521 = 1,014 Hz: the tone 3 bins off) */
#define CF_GC 25716
static int fp_cf_measure(int32_t *ms, int32_t *tone, int32_t *mean) {
  u32 got = 0, b = FM_HF_CON1 & 0x20u;
  while (got < CF_N) {
    u32 now, spin = 0;
    while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
    if (now == b) return 0;
    b = now;
    const int32_t *src = now ? fm_adc_dat : fm_adc_dat + 512;
    for (int k = 0; k < 8 && got < CF_N; k++) {
      int32_t acc = 0;
      for (int i = 0; i < 64; i++) acc += src[k * 64 + i];
      aud[got++] = (int16_t)(acc / 64 > 32767 ? 32767 : acc / 64 < -32768 ? -32768 : acc / 64);
    }
  }
  int64_t s = 0;
  for (u32 i = 0; i < CF_N; i++) s += aud[i];
  int32_t m = (int32_t)(s / (int64_t)CF_N);
  int64_t e = 0, s1 = 0, s2 = 0;
  for (u32 i = 0; i < CF_N; i++) {
    int64_t x = aud[i] - m;
    e += x * x;
    int64_t s0 = x + ((CF_GC * s1) >> 14) - s2;
    s2 = s1;
    s1 = s0;
  }
  int64_t p = s1 * s1 + s2 * s2 - ((CF_GC * s1) >> 14) * s2;
  *ms = (int32_t)(e / (int64_t)CF_N);
  *tone = (int32_t)(2 * p / ((int64_t)CF_N * CF_N));
  *mean = m;
  return 1;
}
static void fp_chanfilt(void) {
  static const u32 *const all[4] = {cs_stock, cs_n8, cs_m15, cs_n5};
  static const char *const alln[4] = {"stock", "n8", "m15", "n5"};
  const u32 *tab[3];
  const char *fn[3];
  for (int i = 0; i < 3; i++) {
    int k = (FP_CF_SET == 1 && i == 2) ? 3 : i;
    tab[i] = all[k];
    fn[i] = alln[k];
  }
  static const int16_t off[12] = {0, 4, 8, 12, 16, 20, 25, 30, 40, 60, 80, -16};
  u32 khz = FP_LISTEN_KHZ, dy = fp_dy(khz);
  int pw, nz;
  fp_load_cs(cs_stock, khz, dy);
  fp_wait_level(1, 60000u, &pw, &nz);
  for (int f = 0; f < 3 && !fp_stop; f++) {
    fp_load_cs(tab[f], khz, dy);
    for (int i = 0; i < 12; i++) {
      fp_tune((u32)((int32_t)khz + off[i]), dy);
      A->delay_us(20000);
      fp_level(&pw, &nz);
      ln_start("fp rs ");
      ln_raw(fn[f]);
      ln_int(off[i]);
      ln_int(pw);
      ln_end();
    }
    if (A->poll()) fp_stop = 1;
  }
  u32 t0 = A->ms();
  while (!fp_stop && A->ms() - t0 < FP_CF_S * 1000u) {
    for (int f = 0; f < 3 && !fp_stop; f++) {
      int32_t ms = 0, tone = 0, mean = 0;
      fp_load_cs(tab[f], khz, dy);
      fp_level(&pw, &nz);
      int ok = fp_cf_measure(&ms, &tone, &mean);
      ln_start("fp cf ");
      ln_raw(fn[f]);
      ln_int(pw);
      ln_int(ok ? ms : -1);
      ln_int(tone);
      ln_int(mean);
      ln_end();
    }
    if (A->poll()) fp_stop = 1;
  }
  fp_load_cs(cs_stock, khz, dy);
}

static void fp_load_n5(u32 khz, u32 dy) { fp_load_cs(cs_n5, khz, dy); }

/* ---- 1.25 m through the LO's harmonics (FP_MODE 15) ----
 * Gemini's idea (job 1b8fcb2f, 12-10): the divided LO is a square wave, so its 3rd harmonic mixes
 * 3 LO +- IF to the IF (the sign may flip in a quadrature mixer). The Pluto sends on 223.440 MHz
 * (Jeff's standing channel) in bursts with gaps; the n5 filter loaded; sweeps +-60 kHz in 5 kHz
 * around each tuning whose LO harmonic lands 223.440 on the IF: 3rd (77.337, 75.909 MHz) and 2nd
 * (114.935, 112.792 MHz). Lines "fp hm CENTER_KHZ round ms/100" then "fp hs KHZ pw x20".
 * (440.850 through the 3rd and 5th: no change, run mini-fmwatch-b 12-09.) */
#ifndef FP_HARM_SET
#define FP_HARM_SET 0
#endif
static void fp_harm223(void) {
#if FP_HARM_SET == 1   /* 440.850: 3rd harmonic (3 LO - IF, 3 LO + IF), 5th (5 LO + IF, 5 LO - IF) */
  static const u32 ctr[4] = {149807u, 148379u, 89884u, 90742u};
#else
  static const u32 ctr[4] = {77337u, 75909u, 114935u, 112792u};
#endif
  fp_load_cs(cs_n5, ctr[0], fp_dy(ctr[0]));
  u32 t0 = A->ms(), round = 0;
  while (!fp_stop && A->ms() - t0 < FP_HARM_S * 1000u) {
    for (int c = 0; c < 4 && !fp_stop; c++) {
      ln_start("fp hm");
      ln_int((int32_t)ctr[c]);
      ln_int((int32_t)round);
      ln_int((int32_t)((A->ms() - t0) / 100u));
      ln_end();
      fp_hsweep_step("fp hs", ctr[c] - 60u, ctr[c] + 60u, 5u);
    }
    round++;
  }
}

/* ---- filter retuning and the fast signal meter (FP_MODE 16) ----
 * Jeff 12-10 10:26 AM PT: retune with the channel filter alone and find the fastest signal meter.
 * B. meter traces (Pluto keying CW at 20 wpm, n5 loaded, tuned on it): "fp mt KIND us/sample hex"
 *    of the power byte ADC_CON[31:24]: KIND free = bit 4 left set, read every FP_MB_US; KIND trig =
 *    bit 4 cleared/set before each read, FP_MB_D us apart.
 * A. meter statistics (Pluto tone bursts, gaps): "fp ma D mean*10 sd*10 n" for the trigger-to-read
 *    delay D, "fp mf reads changes" (does the byte move with bit 4 left set: reads in 20 ms) and
 *    "fp mr V:N ..." (run lengths of the byte right after a trigger, 2,000 reads), "fp mv sd x4" (the
 *    discriminator's spread per half: FM quieting as a meter, 1,175 a second).
 * C. filter retune: the PLL parked FP_FR_OFF kHz below the Pluto. "fp fl WHAT us" (load times),
 *    "fp fr OFF pw ms tone mean" (bandpass at OFF kHz: tone and offset through it),
 *    "fp sc D us pw x41" (a sweep of all 41 bandpasses, 0-100 kHz in 2.5, by filter loads alone, D =
 *    meter delay), "fp sp D us pw x41" (the same span by PLL steps with n5, for comparison). */
#if FP_MODE == 16
#include "fmprobe_bp.h"
#ifndef FP_MB_US
#define FP_MB_US 100u
#endif
#ifndef FP_MB_D
#define FP_MB_D 200u
#endif
#ifndef FP_MA_S
#define FP_MA_S 100u
#endif
#ifndef FP_FR_OFF
#define FP_FR_OFF 50u
#endif
static u8 *const mbuf = (u8 *)tap;                  /* the tap buffer's 16 KB (FM_BASE is fm_adc_dat here) */
static int fp_pw_now(void) { return (s8)(FM_ADC_CON >> 24); }
static int fp_pw_trig(u32 d) {
  FM_ADC_CON &= ~16u;
  FM_ADC_CON |= 16u;
  if (d) A->delay_us(d);
  return fp_pw_now();
}
/* the filter alone: as fm_set_cs_coeff (converter off, HF_DRAM cleared), then the 16 words */
static void fp_cram(const u32 *w) {
  u32 adc = FM_ADC_CON;
  FM_ADC_CON = 0;
  delay(5);
  for (int i = 0; i < 256; i++) {
    FM_HF_DRAM = 0;
    delay(2);
  }
  for (int i = 0; i < 16; i++) {
    FM_HF_CRAM = w[i];
    delay(2);
  }
  FM_ADC_CON = adc;
}
static void fp_mtrace(const char *kind, int trig, u32 n) {
  u32 t0 = A->ms();
  for (u32 i = 0; i < n; i++) {
    mbuf[i] = (u8)(trig ? fp_pw_trig(FP_MB_D) : fp_pw_now());
    if (!trig) A->delay_us(FP_MB_US);
  }
  u32 us = (A->ms() - t0) * 1000u / n;
  for (u32 i = 0; i < n && !fp_stop; i += 90u) {
    ln_start("fp mt ");
    ln_raw(kind);
    ln_int((int32_t)us);
    ln_int((int32_t)i);
    ln_raw(" ");
    for (u32 k = i; k < i + 90u && k < n; k++) lp = mm_hex(lp, mbuf[k], 2);
    ln_end();
    if (A->poll()) fp_stop = 1;
  }
}
static void fp_mstats(void) {
  static const u16 ds[8] = {0, 20, 50, 100, 200, 500, 1000, 2000};
  for (int j = 0; j < 8; j++) {
    int32_t s = 0, s2 = 0;
    for (int i = 0; i < 16; i++) {
      int v = fp_pw_trig(ds[j]);
      s += v;
      s2 += v * v;
    }
    ln_start("fp ma");
    ln_int(ds[j]);
    ln_int(s * 10 / 16);
    ln_int((int32_t)(s2 * 100 / 16 - (s * 10 / 16) * (s * 10 / 16)));   /* variance x100 */
    ln_end();
  }
}
static void fp_mfree(void) {
  u32 t0 = A->ms(), reads = 0, ch = 0;
  int last = fp_pw_now();
  while (A->ms() - t0 < 20u) {
    int v = fp_pw_now();
    reads++;
    if (v != last) ch++, last = v;
  }
  ln_start("fp mf");
  ln_int((int32_t)reads);
  ln_int((int32_t)ch);
  ln_end();
  FM_ADC_CON &= ~16u;
  FM_ADC_CON |= 16u;
  for (u32 i = 0; i < 2000u; i++) mbuf[i] = (u8)fp_pw_now();
  ln_start("fp mr");
  u32 i = 0;
  while (i < 2000u && (u32)(lp - line) < 180u) {
    u32 k = i;
    while (k < 2000u && mbuf[k] == mbuf[i]) k++;
    ln_int((s8)mbuf[i]);
    ln_raw(":");
    lp = mm_int(lp, (int32_t)(k - i));
    i = k;
  }
  ln_end();
}
static u32 fp_isqrt(uint64_t v) {
  uint64_t r = 0, bit = (uint64_t)1 << 62;
  while (bit > v) bit >>= 2;
  while (bit) {
    if (v >= r + bit) v -= r + bit, r = (r >> 1) + bit;
    else r >>= 1;
    bit >>= 2;
  }
  return (u32)r;
}
static void fp_mvar(void) {
  ln_start("fp mv");
  for (int h = 0; h < 4; h++) {
    u32 b = FM_HF_CON1 & 0x20u, spin = 0, now;
    while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
    const int32_t *src = now ? fm_adc_dat : fm_adc_dat + 512;
    int64_t s = 0, s2 = 0;
    for (int i = 0; i < 512; i++) s += src[i], s2 += (int64_t)src[i] * src[i];
    int64_t m = s / 512, v = s2 / 512 - m * m;
    ln_int((int32_t)fp_isqrt(v > 0 ? (uint64_t)v : 0u));
  }
  ln_end();
}
static void fp_meter(void) {
  u32 khz = FP_LISTEN_KHZ, dy = fp_dy(khz);
  int pw, nz;
  fp_load_cs(bp_tab[0], khz, dy);
  /* B: traces while the Pluto keys CW */
  fp_wait_level(1, 40000u, &pw, &nz);
  fp_mtrace("free", 0, 9000u);
  fp_mtrace("trig", 1, 9000u);
  /* A: statistics over tone bursts and gaps */
  u32 t0 = A->ms(), cyc = 0;
  while (!fp_stop && A->ms() - t0 < FP_MA_S * 1000u) {
    u32 c0 = A->ms();
    ln_start("fp mc");
    ln_int((int32_t)cyc);
    ln_int((int32_t)((c0 - t0) / 100u));
    ln_end();
    fp_mstats();
    fp_mfree();
    fp_mvar();
    cyc++;
    while (A->ms() - c0 < 3000u) {}
    if (A->poll()) fp_stop = 1;
  }
  /* C: filter retune, the PLL FP_FR_OFF below the Pluto */
  u32 pk = khz - FP_FR_OFF;
  fp_load_cs(cs_stock, pk, dy);
  fp_wait_level(1, 60000u, &pw, &nz);
  fp_level(&pw, &nz);
  ln_start("fp fr stock");
  ln_int(pw);
  ln_end();
  u32 t1 = A->ms();
  for (int i = 0; i < 20; i++) fp_cram(bp_tab[0]);
  ln_start("fp fl cram20");
  ln_int((int32_t)((A->ms() - t1) * 50u));
  ln_end();
  t1 = A->ms();
  for (int i = 0; i < 20; i++) fp_tune(pk + (i & 1), dy);
  fp_tune(pk, dy);
  ln_start("fp fl tune20");
  ln_int((int32_t)((A->ms() - t1) * 50u));
  ln_end();
  static const u8 fi[8] = {0, 8, 16, 18, 20, 22, 24, 30};
  for (int j = 0; j < 8 && !fp_stop; j++) {
    int32_t ms = 0, tone = 0, mean = 0;
    fp_cram(bp_tab[fi[j]]);
    A->delay_us(5000);
    fp_level(&pw, &nz);
    int ok = fp_cf_measure(&ms, &tone, &mean);
    ln_start("fp fr");
    ln_int(fi[j] * 25);
    ln_int(pw);
    ln_int(ok ? ms : -1);
    ln_int(tone);
    ln_int(mean);
    ln_end();
  }
  static const u16 sd[3] = {2000, FP_MB_D, 50};
  for (int rep = 0; rep < 3 && !fp_stop; rep++) {
    for (int m = 0; m < 3 && !fp_stop; m++) {
      int v[41];
      u32 t2 = A->ms();
      for (int i = 0; i < 41; i++) {
        fp_cram(bp_tab[i]);
        v[i] = fp_pw_trig(sd[m]);
      }
      u32 us = (A->ms() - t2) * 1000u;
      ln_start("fp sc");
      ln_int(sd[m]);
      ln_int((int32_t)us);
      for (int i = 0; i < 41; i++) ln_int(v[i]);
      ln_end();
      fp_cram(bp_tab[0]);
      t2 = A->ms();
      for (int i = 0; i < 41; i++) {
        fp_tune(pk + (u32)i * 5u / 2u, dy);
        v[i] = fp_pw_trig(sd[m]);
      }
      us = (A->ms() - t2) * 1000u;
      fp_tune(pk, dy);
      ln_start("fp sp");
      ln_int(sd[m]);
      ln_int((int32_t)us);
      for (int i = 0; i < 41; i++) ln_int(v[i]);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }
}
#endif

/* ---- the register corners, run 1 of docs/uv5rmini-fm-iq-plan.md (FP_MODE 17) ----
 * Trials 1-3 of the plan (PR 465), receive only, the Pluto's 1 kHz tone on FP_LISTEN_KHZ and the
 * tuner FP_TAP_OFF kHz below it (as runs mini-fmbits-* and mini-fmadc-*). Safety: CON bit 14 (RX/TX
 * select: fmtx_init clears it) keeps its value in every write here (read-modify-write; fm_hw_init's
 * own 0x4001 sets it); the words past FMRX_CON5 (the FM transmitter's TX_CON0 .. TX_BASE_ADR and the
 * undocumented tail to 0x1F17FC) are read, never written. Each step: the canary, the write, 20 ms, then
 *   "fp tp NAME hf0 hf1 sw0 sw1 ext pw" and "fp ts NAME mean sd r1 r2 zc" (the bit hunt's lines),
 *   "fp r1 NAME pw nz odd" (odd: 1 extent, 2 rate, 4 mean, 8 spread, 16 r1 differ from the base;
 *   32 = every word 0), a raw half ("fp iq NAME" / "fp w") at the first FP_R1_DUMPS odd steps, and
 *   the same half with the tuner FP_TAP_OFF kHz above the Pluto ("NAME+"): an I/Q or IF stream
 *   shows the tone's line on the other side there, a discriminator only flips its mean.
 * First (after mini-fmcorner-a found HF_CON1 bit 1 = interleaved I/Q): "fp iql" still pictures of
 *   the buffer in I/Q mode (bits 1, 2, 1+2), the DMA stopped right after a half switch.
 * Trial 1: HF_CON1 (the live DMA control) "fp hm WHAT was ones zeros" hold masks, running, with
 *   HF_CON1 bit 0 clear and with ADC_CON bit 0 clear; then every bit that held (not 0, 5, 6, 7)
 *   toggled alone ("hf1.bN") and every neighbouring pair of them ("hf1.pN" = N and N+1).
 * Trial 2: FMRX_CON4 = 1, 2, 3, 0x10, 0x11, 0x12, 0x13 while running ("rx4.V", with HF_CON0,
 *   FMRX_CON5 and LF_CON hold masks and HF_DRAM read after each), then written before fm_hw_init
 *   and the enables ("rx4e.V", "fp rx4e V readback").
 * Trial 3: CON bits 1 and 2 together ("con.12"); CON's hold mask a bit at a time ("fp hb con
 *   was followed", bits 0, 3 and 14 left out); ADC_CON1, LF_RES and HF_CRAM2 hold masks, running
 *   and with ADC_CON bit 0 clear (then "cram2.held" and the stock filter again); ADC_CON1 = 0, 0x80000000, 0xFFFFFFFF running ("adc1.V") and
 *   written with the converter off ("adc1o.V"); HF_CRAM2 loaded with 16 zeros, then with JieLi's
 *   noise_coeff (fm_init.c.o), ADC_CON1 bit 31 set and the converter off ("cram2.zero",
 *   "cram2.noise"); then the stock filter again. Last, "fp rd ADDR x8": every word of the block's
 *   page read (not the three RAM ports HF_CRAM, HF_CRAM2, HF_DRAM), in case one faults. */
#if FP_MODE == 17
#ifndef FP_R1_DUMPS
#define FP_R1_DUMPS 8
#endif
#ifndef FP_R1_T1STEPS
#define FP_R1_T1STEPS 0                              /* trial 1's single bits and pairs (done in
                                                        mini-fmcorner-a; bits 2 and 1+2 fill tap[]) */
#endif
#ifndef FP_R1_ONLYIQ
#define FP_R1_ONLYIQ 0
#endif
#ifndef FP_R1_FLIP
#define FP_R1_FLIP 1
#endif
#define FM_HF_CRAM2 R(0x1F171Cu)
#define FM_LF_RES R(0x1F1728u)
extern const u32 noise_coeff[16];
static int32_t b_mean, b_sd, b_r1;
static u32 b_sw, b_ext, r1_khz, r1_dy;
static int r1_dumps;
static char r1nm[24];
static const char *r1_name(const char *head, u32 v, int hex) {
  char *q = mm_put(r1nm, head);
  if (hex) mm_hex(q, v, hex);
  else mm_int(q, (int32_t)v);
  return r1nm;
}
static int32_t r1_abs(int32_t v) { return v < 0 ? -v : v; }
/* the stream after a step's write: the lines, then a raw half (and the flipped side) if odd */
static void r1_measure(const char *nm, int base) {
  int pw, nz;
  A->delay_us(20000);
  fp_level(&pw, &nz);
  fp_tapline(nm, pw);
  fp_normal_half(snap);
  fp_stats(nm, snap, 512, 1);
  int odd = 0;
  if (!base) {
    if (tp_ext != b_ext) odd |= 1;
    if (r1_abs((int32_t)tp_sw1 - (int32_t)b_sw) * 10 > (int32_t)b_sw) odd |= 2;
    if (r1_abs(st_mean - b_mean) > 1500) odd |= 4;
    if (st_sd > 2 * b_sd || st_sd * 3 < b_sd) odd |= 8;
    if (r1_abs(st_r1 - b_r1) > 200) odd |= 16;
    if (st_sd == 0 && st_mean == 0) odd |= 32;
  }
  ln_start("fp r1 ");
  ln_raw(nm);
  ln_int(pw);
  ln_int(nz);
  ln_int(odd);
  ln_end();
  if (!(base || ((odd & 31) && !(odd & 32) && r1_dumps < FP_R1_DUMPS))) return;
  if (!base) r1_dumps++;
  fp_dump(nm, snap, 512, r1_khz, pw);
  if (!FP_R1_FLIP) return;
  int32_t m0 = st_mean, s0 = st_sd, c0 = st_r1;      /* the tuned side's, for the caller */
  u32 up = FP_LISTEN_KHZ + FP_TAP_OFF;
  fp_tune(up, fp_dy(up));
  A->delay_us(20000);
  fp_level(&pw, &nz);
  fp_normal_half(snap);
  char *q = mm_put(stepnm, nm);
  mm_put(q, "+");
  fp_stats(stepnm, snap, 512, 1);
  fp_dump(stepnm, snap, 512, up, pw);
  fp_tune(r1_khz, r1_dy);
  A->delay_us(20000);
  st_mean = m0, st_sd = s0, st_r1 = c0;
}
/* after a step's register is back: the stream still running, or fm_init's order again */
static void r1_check(const char *nm) {
  A->delay_us(5000);
  if (fp_switches(&FM_HF_CON1, 0x20u, 50u)) return;
  fp_reinit(r1_khz, r1_dy);
  ln_start("fp reinit ");
  ln_raw(nm);
  ln_int((int32_t)fp_switches(&FM_HF_CON1, 0x20u, 100u));
  ln_end();
}
/* all ones, then all zeros under MASK, back; the bits that followed both writes */
static u32 r1_holds(const char *what, volatile u32 *reg, u32 mask) {
  u32 was = *reg;
  *reg = was | mask;
  A->delay_us(1000);
  u32 ones = *reg;
  *reg = was & ~mask;
  A->delay_us(1000);
  u32 zeros = *reg;
  *reg = was;
  ln_start("fp hm ");
  ln_raw(what);
  ln_hex(was, 8);
  ln_hex(ones, 8);
  ln_hex(zeros, 8);
  ln_end();
  return (ones & ~zeros) & mask;
}
/* the trial's three states for a hold mask: running, REG2's bit 0 clear (if given), ADC_CON's */
static u32 r1_holds3(const char *nm, volatile u32 *reg, u32 mask, volatile u32 *reg2) {
  u32 w = r1_holds(r1_name(nm, 0, 0), reg, mask);
  r1_check(nm);
  if (reg2) {
    u32 was2 = *reg2;
    *reg2 = was2 & ~1u;
    A->delay_us(1000);
    w |= r1_holds(r1_name(nm, 1, 0), reg, reg2 == reg ? mask & ~1u : mask);
    *reg2 = was2;
    r1_check(nm);
  }
  u32 adc = FM_ADC_CON;
  FM_ADC_CON = adc & ~1u;
  A->delay_us(1000);
  w |= r1_holds(r1_name(nm, 2, 0), reg, mask);
  FM_ADC_CON = adc;
  r1_check(nm);
  return w;
}
/* one written value of REG for a step, then back */
static void r1_try(const char *nm, volatile u32 *reg, u32 v) {
  u32 was = *reg;
  fp_canary();
  *reg = v;
  r1_measure(nm, 0);
  *reg = was;
  r1_check(nm);
}
static void r1_iqlayout(const char *nm, u32 bits, u32 len, u32 n) {
  u32 h = FM_HF_CON1 & ~0x40u;
  fp_canary();
  FM_HF_CON1 = (h & ~0xFF00u) | (len << 8) | bits;
  A->delay_us(20000);
  u32 b = FM_HF_CON1 & 0x20u, spin = 0, now;
  while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
  FM_HF_CON1 = ((h & ~0xFF00u) | (len << 8) | bits) & ~1u;   /* the DMA stopped: a still picture */
  u32 hf = FM_HF_CON1;
  ln_start("fp iql ");
  ln_raw(nm);
  ln_hex(hf, 8);
  ln_int((int32_t)(now >> 5));
  ln_int((int32_t)fp_extent());
  ln_end();
  fp_dump(nm, tap, n, r1_khz, 0);
  (void)h;
  fp_reinit(r1_khz, r1_dy);                         /* mini-fmcorner-b hung on HF_CON1 = h here */
  r1_check(nm);
}
/* FP_R1_ONLYIQ: still pictures only, the Pluto keying CW --offset-hz a few hundred Hz off the
   channel: tuned on the channel the carrier turns slowly (a period longer than a half), so each
   8-pair block's phase gives its time; then 10 kHz below, and a half length of 0x10 */
static void r1_iqonly(void) {
  static const int32_t off[3] = {
      0,
      0,
      -10,
  };
  static const u32 len[3] = {
      0x20u,
      0x10u,
      0x20u,
  };
  static const char *const nm[3] = {
      "iqc.20",
      "iqc.10",
      "iqm10.20",
  };
  for (int k = 0; k < 3 && !fp_stop; k++) {
    int pw, nz;
    r1_khz = (u32)((int32_t)FP_LISTEN_KHZ + off[k]);
    r1_dy = fp_dy(r1_khz);
    fp_tune(r1_khz, r1_dy);
    A->delay_us(20000);
    fp_wait_level(1, 60000u, &pw, &nz);
    fp_normal_half(snap);
    fp_stats(nm[k], snap, 512, 1);                  /* the discriminator's mean: the offset */
    r1_iqlayout(nm[k], 2u, len[k], len[k] * 96u);
  }
}
/* FP_R1_IQSWEEP: the I/Q stream's sums at each tuning from -FP_R1_IQSPAN to +FP_R1_IQSPAN kHz
   around the Pluto's CW carrier, the DMA stopped right after a half switch as in r1_iqlayout:
   "fp iqs OFF dmean pw zz w.r w.i j1.r j1.i b1.r b1.i b2.r b2.i" over the 128 blocks of 8 pairs
   (2,048 words, each / 4): zz = mean |z|^2 / 16; w = sum z[n+1] conj z[n] inside blocks, j1 =
   the junction (z[k+1][0] conj z[k][7]), b1 / b2 = block to block at the same place
   (z[k+m][i] conj z[k][i]); products / 16. dmean = the discriminator's mean just before (the offset, ~337 a kHz). Run
   mini-fmcorner-b: inside a block the phase steps as 601.6 kS/s baseband, but block to block it
   turns by about -80 degrees more: these sums say how that turn depends on the tuning. */
#ifndef FP_R1_IQSWEEP
#define FP_R1_IQSWEEP 0
#endif
#ifndef FP_R1_IQSPAN
#define FP_R1_IQSPAN 20
#endif
/* int32 sums of the words / 4 (the pi32v2 compiler's int64 spill fault, pi32_lint) */
static int32_t r1q(int n) { return tap[n] >> 2; }
__attribute__((noinline)) static void r1_iqs_line(int32_t off, int32_t dmean, int pw) {
  int32_t zz = 0, w0 = 0, w1 = 0, j0 = 0, j1 = 0, b10 = 0, b11 = 0, b20 = 0, b21 = 0;
  for (int k = 0; k < 128; k++) {
    for (int i = 0; i < 8; i++) {
      int n = (k * 8 + i) * 2;
      int32_t ar = r1q(n), ai = r1q(n + 1);
      zz += (ar * ar + ai * ai) >> 4;
      if (i < 7) {
        int32_t br = r1q(n + 2), bi = r1q(n + 3);
        w0 += (br * ar + bi * ai) >> 4;
        w1 += (bi * ar - br * ai) >> 4;
      }
      if (k < 127) {
        int32_t br = r1q(n + 16), bi = r1q(n + 17);
        b10 += (br * ar + bi * ai) >> 4;
        b11 += (bi * ar - br * ai) >> 4;
        if (i == 7) {
          int32_t cr = r1q(n + 2), ci = r1q(n + 3);
          j0 += (cr * ar + ci * ai) >> 4;
          j1 += (ci * ar - cr * ai) >> 4;
        }
      }
      if (k < 126) {
        int32_t br = r1q(n + 32), bi = r1q(n + 33);
        b20 += (br * ar + bi * ai) >> 4;
        b21 += (bi * ar - br * ai) >> 4;
      }
    }
  }
  ln_start("fp iqs");
  ln_int(off);
  ln_int(dmean);
  ln_int(pw);
  ln_int(zz / 1024);
  ln_int(w0);
  ln_int(w1);
  ln_int(j0);
  ln_int(j1);
  ln_int(b10);
  ln_int(b11);
  ln_int(b20);
  ln_int(b21);
  ln_end();
}
static void r1_iqsweep(void) {
  for (int32_t off = -FP_R1_IQSPAN; off <= FP_R1_IQSPAN && !fp_stop; off++) {
    int pw, nz;
    r1_khz = (u32)((int32_t)FP_LISTEN_KHZ + off);
    r1_dy = fp_dy(r1_khz);
    fp_tune(r1_khz, r1_dy);
    A->delay_us(5000);
    fp_wait_level(1, 5000u, &pw, &nz);
    fp_normal_half(snap);
    int32_t sm = 0;
    for (int i = 0; i < 512; i++) sm += snap[i] >> 4;
    u32 h = FM_HF_CON1 & ~0x40u;
    fp_canary();
    FM_HF_CON1 = h | 2u;
    A->delay_us(3000);
    u32 b = FM_HF_CON1 & 0x20u, spin = 0;
    while ((FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
    FM_HF_CON1 = (h | 2u) & ~1u;
    r1_iqs_line(off, sm / 32, pw);
    fp_reinit(r1_khz, r1_dy);
  }
}
static void fp_regcorners(void) {
  int pw, nz;
  r1_khz = (u32)((int32_t)FP_LISTEN_KHZ - FP_TAP_OFF);
  r1_dy = fp_dy(r1_khz);
  fp_tune(r1_khz, r1_dy);
  fp_canary();
  FM_BASE = (u32)tap;
  A->delay_us(20000);
  fp_wait_level(1, 60000u, &pw, &nz);
  fp_canary();
  r1_measure("base", 1);
  b_mean = st_mean, b_sd = st_sd, b_r1 = st_r1, b_sw = tp_sw1, b_ext = tp_ext;
  ln_start("fp r1 base");
  ln_int(b_mean);
  ln_int(b_sd);
  ln_int(b_r1);
  ln_int((int32_t)b_sw);
  ln_int((int32_t)b_ext);
  ln_end();

  if (FP_R1_ONLYIQ) {
    r1_iqonly();
    return;
  }
  if (FP_R1_IQSWEEP) {
    r1_iqsweep();
    return;
  }
  /* the I/Q stream (HF_CON1 bit 1, run mini-fmcorner-a): the DMA stopped right after a half
     switch, so the buffer holds a still picture; "fp iql NAME hf1 half ext" then its words */
  r1_iqlayout("iq.b1", 2u, 0x20u, TAP_N);           /* 3,072 words in mini-fmcorner-a */
  r1_iqlayout("iq.b2", 4u, 0x10u, 2048u);           /* half length: bit 2 and 1+2 reached */
  r1_iqlayout("iq.b12", 6u, 0x10u, 2048u);          /* tap's end at 0x20 */

  /* trial 1: HF_CON1 */
  u32 w = r1_holds3("hf1.", &FM_HF_CON1, 0xFFFFFFFFu, &FM_HF_CON1);
  w &= ~0xFFE1u;                                     /* enable, half, clear, pending, and [15:8]:
                                                        the DMA length (mini-fmcorner-a: 0x00 and
                                                        0xA0 ran past tap[] and hung the module) */
  ln_start("fp r1 hf1 held");
  ln_hex(w, 8);
  ln_end();
  if (!FP_R1_T1STEPS) w = 0;
  for (int b = 1; b < 32 && !fp_stop; b++) {
    if (!(w & (1u << b))) continue;
    u32 h = FM_HF_CON1 & ~0x40u;
    r1_try(r1_name("hf1.b", (u32)b, 0), &FM_HF_CON1, h ^ (1u << b));
    if (A->poll()) fp_stop = 1;
  }
  for (int b = 1; b < 31 && !fp_stop; b++) {
    if ((w & (3u << b)) != (3u << b)) continue;
    u32 h = FM_HF_CON1 & ~0x40u;
    r1_try(r1_name("hf1.p", (u32)b, 0), &FM_HF_CON1, h ^ (3u << b));
    if (A->poll()) fp_stop = 1;
  }

  /* trial 2: FMRX_CON4, running, then before fm_hw_init */
  static const u32 rx4v[7] = {
      0x01u,
      0x02u,
      0x03u,
      0x10u,
      0x11u,
      0x12u,
      0x13u,
  };
  u32 was4 = FM_RX_CON4;
  for (int i = 0; i < 7 && !fp_stop; i++) {
    const char *nm = r1_name("rx4.", rx4v[i], 2);
    fp_canary();
    FM_RX_CON4 = rx4v[i];
    r1_measure(nm, 0);
    fp_holds("hf0", &FM_HF_CON0);
    fp_holds("rx5", &FM_RX_CON5);
    fp_holds("lf", &FM_LF_CON);
    fp_dram(nm);
    FM_RX_CON4 = was4;
    r1_check(nm);
    if (A->poll()) fp_stop = 1;
  }
  for (int i = 0; i < 7 && !fp_stop; i++) {
    const char *nm = r1_name("rx4e.", rx4v[i], 2);
    FM_ADC_CON &= ~1u;
    FM_HF_CON1 &= ~1u;
    FM_CON &= ~1u;                                   /* the block's enable only */
    delay(10);
    FM_RX_CON4 = rx4v[i];
    fp_reinit(r1_khz, r1_dy);
    ln_start("fp rx4e");
    ln_hex(rx4v[i], 2);
    ln_hex(FM_RX_CON4, 8);
    ln_end();
    fp_canary();
    r1_measure(nm, 0);
    FM_RX_CON4 = was4;
    r1_check(nm);
    if (A->poll()) fp_stop = 1;
  }

  /* trial 3: CON bits 1 + 2; CON's hold mask a bit at a time */
  if (!fp_stop) r1_try("con.12", &FM_CON, FM_CON | 6u);
  {
    u32 was = FM_CON, fol = 0;
    for (int b = 0; b < 32; b++) {
      if (b == 0 || b == 3 || b == 14) continue;
      FM_CON = was ^ (1u << b);
      A->delay_us(200);
      if ((FM_CON ^ was) & (1u << b)) fol |= 1u << b;
      FM_CON = was;
      A->delay_us(200);
    }
    ln_start("fp hb con");
    ln_hex(was, 8);
    ln_hex(fol, 8);
    ln_end();
    r1_check("con.hb");
  }
  /* hold masks: ADC_CON1, LF_RES, HF_CRAM2 (a write port: the stream after it, then the stock
     filter again in case it shares HF_CRAM's pointer) */
  if (!fp_stop) r1_holds3("adc1.", &FM_ADC_CON1, 0xFFFFFFFFu, 0);
  if (!fp_stop) r1_holds3("lfres.", &FM_LF_RES, 0xFFFFFFFFu, 0);
  if (!fp_stop) {
    r1_holds3("cram2.", &FM_HF_CRAM2, 0xFFFFFFFFu, 0);
    fp_canary();
    r1_measure("cram2.held", 0);
    fp_reinit(r1_khz, r1_dy);
  }
  /* ADC_CON1 extremes, running, then with the converter off */
  static const u32 a1v[3] = {
      0x00000000u,
      0x80000000u,
      0xFFFFFFFFu,
  };
  for (int i = 0; i < 3 && !fp_stop; i++) r1_try(r1_name("adc1.", a1v[i], 8), &FM_ADC_CON1, a1v[i]);
  for (int i = 0; i < 3 && !fp_stop; i++) {
    const char *nm = r1_name("adc1o.", a1v[i], 8);
    u32 was1 = FM_ADC_CON1, adc = FM_ADC_CON;
    fp_canary();
    FM_ADC_CON = adc & ~1u;
    A->delay_us(1000);
    FM_ADC_CON1 = a1v[i];
    A->delay_us(1000);
    FM_ADC_CON = adc;
    r1_measure(nm, 0);
    FM_ADC_CON1 = was1;
    r1_check(nm);
    if (A->poll()) fp_stop = 1;
  }
  /* HF_CRAM2 loads */
  for (int k = 0; k < 2 && !fp_stop; k++) {
    const char *nm = k ? "cram2.noise" : "cram2.zero";
    u32 was1 = FM_ADC_CON1, adc = FM_ADC_CON;
    fp_canary();
    FM_ADC_CON = adc & ~1u;
    FM_ADC_CON1 = was1 | 0x80000000u;
    A->delay_us(1000);
    for (int i = 0; i < 16; i++) {
      FM_HF_CRAM2 = k ? noise_coeff[i] : 0u;
      delay(2);
    }
    FM_ADC_CON1 = was1;
    FM_ADC_CON = adc;
    r1_measure(nm, 0);
    r1_check(nm);
  }
  fp_reinit(r1_khz, r1_dy);                          /* the stock filter (fm_hw_init's cs75) again */
  fp_canary();
  r1_measure("end", 0);

  /* the block's page, read only, last (a read that faults hangs: the watchdog ends the run) */
  for (u32 a = 0x1F1700u; a < 0x1F1800u; a += 32u) {
    ln_start("fp rd");
    ln_hex(a, 6);
    for (u32 k = 0; k < 32u; k += 4u) {
      u32 x = a + k;
      if (x == 0x1F1718u || x == 0x1F171Cu || x == 0x1F1720u) ln_raw(" -");
      else ln_hex(R(x), 8);
    }
    ln_end();
  }
}
#endif

/* ---- the envelope, run 2 of docs/uv5rmini-fm-iq-plan.md (FP_MODE 18) ----
 * Trial 5a, receive only, n5 loaded. The clock here is the stream itself: HF_CON1 bit 5 switches
 * 1,175 times a second (601.6 kS/s / 512), exactly, where A->ms runs slow in tight loops.
 *  Passes 1 and 2 (the Pluto: ID 3.7 s, then 4 s each of an FM tone at 100, 300, 1000, 2000 and
 *  3000 Hz, +-2.5 kHz, then 4 s of plain carrier, then ID): on the carrier, the middle of each
 *  segment is caught as ENV_N reads of the whole ADC_CON, one every ~FP_ENV_US. Pass 1 tuned on
 *  the carrier (constant envelope: what the estimator shows with no AM); pass 2 with the carrier
 *  FP_ENV_OFF kHz up n5's skirt, where the deviation becomes amplitude (slope AM at each tone).
 *  The ladder (the Pluto's 1 kHz tone at falling gains, ID before and after each): ADC_CON read as
 *  fast as the loop goes, kept as 200 ms bins.
 * Lines: "fp ep PASS K halves reads" (a capture: K, its time from the carrier in halves, the halves
 * it spanned, so the read rate is reads * 1175 / halves a second), then its words as "fp iq" / "fp w"
 * dumps, after the ladder; "fp el I pw nz b1 b75 sd ..." six bins a line: the means x8 of ADC_CON's
 * [31:24] and [23:16] (signed), [15:8] (unsigned), [7:5] x64, and pw's spread x8. */
#if FP_MODE == 18
#ifndef FP_ENV_OFF
#define FP_ENV_OFF 16
#endif
#ifndef FP_ENV_US
#define FP_ENV_US 40u
#endif
#ifndef FP_ENV_SKIP
#define FP_ENV_SKIP 6698u                            /* halves: ID 3.7 s + 2 s */
#endif
#ifndef FP_ENV_SEG
#define FP_ENV_SEG 4700u                             /* halves: 4 s */
#endif
#ifndef FP_LAD_BINS
#define FP_LAD_BINS 900u                             /* 180 s of 200 ms bins */
#endif
#define ENV_N 1024u
#define ENV_K 6
#define LAD_HALVES 235u
static u32 envb[(2u * ENV_K - 4u) * ENV_N];          /* captures 4-11; 0-3 in tap */
static u32 env_at[2 * ENV_K], env_h[2 * ENV_K];
static u16 lad[FP_LAD_BINS][5];
static u32 *env_ptr(int k) { return k < 4 ? (u32 *)tap + (u32)k * ENV_N : envb + (u32)(k - 4) * ENV_N; }
static u32 env_hb;
static int env_half(void) {
  u32 now = FM_HF_CON1 & 0x20u;
  if (now == env_hb) return 0;
  env_hb = now;
  return 1;
}
static u32 env_wait(u32 halves) {                   /* polls (the watchdog) every ~0.4 s */
  u32 n = 0;
  while (n < halves && !fp_stop) {
    if (env_half() && (++n & 511u) == 0 && A->poll()) fp_stop = 1;
  }
  return n;
}
static void env_pass(int pass, u32 khz, u32 dy) {
  int pw, nz;
  fp_tune(khz, dy);
  A->delay_us(20000);
  if (!fp_wait_level(1, 180000u, &pw, &nz)) {
    ln_start("fp ep nocarrier");
    ln_int(pass);
    ln_end();
    return;
  }
  if (pass) {
    u32 k2 = khz - FP_ENV_OFF;                       /* the tuner down = the carrier up the skirt */
    fp_tune(k2, fp_dy(k2));
  }
  env_hb = FM_HF_CON1 & 0x20u;
  u32 t = 0;
  for (int k = 0; k < ENV_K && !fp_stop; k++) {
    u32 to = FP_ENV_SKIP + (u32)k * FP_ENV_SEG;
    if (to > t) t += env_wait(to - t);
    u32 *p = env_ptr(pass * ENV_K + k), h = 0;
    for (u32 i = 0; i < ENV_N; i++) {
      p[i] = FM_ADC_CON;
      h += (u32)env_half();
      A->delay_us(FP_ENV_US);
    }
    env_at[pass * ENV_K + k] = t;
    env_h[pass * ENV_K + k] = h;
    t += h;
  }
  fp_tune(khz, dy);
  A->delay_us(20000);
  fp_wait_level(0, 30000u, &pw, &nz);
}
static void env_ladder(u32 khz, u32 dy) {
  int pw, nz;
  fp_tune(khz, dy);
  A->delay_us(20000);
  if (!fp_wait_level(1, 180000u, &pw, &nz)) {
    ln_start("fp el nocarrier");
    ln_end();
    return;
  }
  env_hb = FM_HF_CON1 & 0x20u;
  for (u32 b = 0; b < FP_LAD_BINS && !fp_stop; b++) {
    int64_t s3 = 0, s2 = 0, s1 = 0, s0 = 0, n = 0, q3 = 0;
    u32 h = 0;
    while (h < LAD_HALVES) {
      u32 v = FM_ADC_CON;
      int32_t a = (s8)(v >> 24);
      s3 += a;
      q3 += (int64_t)a * a;
      s2 += (s8)(v >> 16);
      s1 += (int32_t)((v >> 8) & 0xFFu);
      s0 += (int32_t)((v >> 5) & 7u);
      n++;
      h += (u32)env_half();
    }
    int32_t m3 = (int32_t)(s3 * 8 / n);
    int64_t var = q3 * 64 / n - (int64_t)m3 * m3;
    u32 sd = 0;
    while ((int64_t)(sd + 1u) * (sd + 1u) <= var) sd++;
    lad[b][0] = (u16)m3;
    lad[b][1] = (u16)(s2 * 8 / n);
    lad[b][2] = (u16)(s1 * 8 / n);
    lad[b][3] = (u16)(s0 * 64 / n);
    lad[b][4] = (u16)sd;
    if ((b & 3u) == 3u && A->poll()) fp_stop = 1;     /* the watchdog: every 0.8 s */
  }
}
static void fp_envelope(void) {
  u32 khz = FP_LISTEN_KHZ, dy = fp_dy(khz);
  fp_load_n5(khz, dy);
  FM_BASE = (u32)fm_adc_dat_t;
  env_pass(0, khz, dy);
  if (!fp_stop) env_pass(1, khz, dy);
  if (!fp_stop) env_ladder(khz, dy);
  fp_stop = 0;                                       /* the lines go out whatever stopped it */
  for (u32 b = 0; b < FP_LAD_BINS; b += 6u) {
    ln_start("fp el");
    ln_int((int32_t)b);
    for (u32 k = b; k < b + 6u && k < FP_LAD_BINS; k++) {
      ln_raw(" ");
      lp = mm_int(lp, (int16_t)lad[k][0]);
      ln_raw("/");
      lp = mm_int(lp, (int16_t)lad[k][1]);
      ln_raw("/");
      lp = mm_int(lp, lad[k][2]);
      ln_raw("/");
      lp = mm_int(lp, lad[k][3]);
      ln_raw("/");
      lp = mm_int(lp, lad[k][4]);
    }
    ln_end();
    A->poll();
  }
  for (int k = 0; k < 2 * ENV_K; k++) {
    ln_start("fp ep");
    ln_int(k / ENV_K);
    ln_int(k % ENV_K);
    ln_int((int32_t)env_at[k]);
    ln_int((int32_t)env_h[k]);
    ln_int((int32_t)ENV_N);
    ln_end();
    fp_dump(k < ENV_K ? "env0" : "env1", (const int32_t *)env_ptr(k), ENV_N, khz, k);
    A->poll();
  }
}
#endif

/* ---- frequency-range expansion probes, docs/uv5rmini-fm-range-plan.md (FP_MODE 19) ----
 * Receive only, selected by FP_RNG_SUB (default 1):
 *   1 (rg_vcomap):   re-enable the hardware VCO window comparator (WLA_CON24 bits 25 & 19, which
 *                    fm_pll_bank_scan clears at exit), map all 128 banks across FP_RNG_VLO..VHI
 *                    MHz, and sweep VCO1/DIV LDO trims (WLA_CON25[11:8]) and pll_mode 1 vs 2 on
 *                    the extreme banks. No external signal needed.
 *   2 (rg_divhunt):  hold masks on WLA_CON21..26, then toggle every untested bit of WLA_CON23,
 *                    WLA_CON26, WLA_CON22 and WLA_CON21 while reading WLA_CON30[6:5] and the
 *                    coherent 16-half I/Q detector (HF_CON1 bit 1). Optional FP_RG_WLA_SWEEP=1
 *                    sweeps VCO 3770-4490 MHz when a bit stays locked but loses the carrier.
 *   3 (rg_harm_iq):  coherent I/Q harmonic check at FP_RG_RF_KHZ (default 440850) via FP_RG_HARM
 *                    (3 = 3 LO - IF, 5 = 5 LO + IF, 1 = fundamental) across three BK4829 band
 *                    states (UHF / VHF / 1.25 m) and -5/0/+5 kHz offsets, plus WLA_CON19 LNA
 *                    tank bit sweep (FP_RG_LNA_SWEEP=1).
 *   4 (rg_direct_if): test all four (CLK_CON1[23:22], ADC_CON[3:2]) IF modes in I/Q mode
 *                    (2143 / 1875 / 1500 kHz and ~752 kS/s), locate the exact IF of ADC_CON[3:2]=00
 *                    on FP_LISTEN_KHZ, and probe direct-IF HF feedthrough (LO parked + LO bits off).
 *   5 (rg_wla26):    characterize WLA_CON26 bits 17-18 (VCO bank lock sweep across 800-9600 MHz
 *                    and carrier re-lock across candidate ref scalings), test WLA_CON26[31:20],
 *                    and check the BK4829 band switch on 2 m (FP_LISTEN_KHZ). */
#if FP_MODE == 19
#ifndef FP_RNG_SUB
#define FP_RNG_SUB 1
#endif
#ifndef FP_RNG_VLO
#define FP_RNG_VLO 3400u
#endif
#ifndef FP_RNG_VHI
#define FP_RNG_VHI 5200u
#endif
#ifndef FP_RNG_VSTEP
#define FP_RNG_VSTEP 10u
#endif
#ifndef FP_RG_WLA_SWEEP
#define FP_RG_WLA_SWEEP 0
#endif
#ifndef FP_RG_RF_KHZ
#define FP_RG_RF_KHZ 440850u
#endif
#ifndef FP_RG_HARM
#define FP_RG_HARM 3u
#endif
#ifndef FP_RG_LNA_SWEEP
#define FP_RG_LNA_SWEEP 1
#endif
#ifndef FP_RG_BANK
#define FP_RG_BANK (-1)
#endif
#ifndef FP_RG_OFF_KHZ
#define FP_RG_OFF_KHZ 2                 /* trial 3 tuner offsets (x3 in RF on the 3rd harmonic) */
#endif
#ifndef FP_RG_START_S
#define FP_RG_START_S 0                 /* wait this long first (a Pluto send started by the job) */
#endif
#ifndef FP_RG_DIV_KHZ
#define FP_RG_DIV_KHZ 0u                /* trial 2 tuning when nonzero (a /2 LO bit hunt: 2(f-IF)+IF) */
#endif
#ifndef FP_RG_DY
#define FP_RG_DY 0u                     /* trial 2/3 divider when nonzero (trial 3: a high VCO on purpose) */
#endif
#ifndef FP_RG_HF_ONLY
#define FP_RG_HF_ONLY 0                 /* trial 4: Part B only (an HF source, no 2 m one) */
#endif
#ifndef FP_RG_W21
#define FP_RG_W21 0                     /* WLA21 is shared with the BT analog: off unless asked */
#endif
#ifndef FP_RG_HF_TEST
#define FP_RG_HF_TEST 1
#endif

/* Q10 quarter-wave sine table (16 steps = pi/2), used by the int32 coherent I/Q detector */
static const int16_t rg_qsin[17] = {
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
static int32_t rg_sin64(int idx) {
  idx &= 63;
  if (idx <= 16) return rg_qsin[idx];
  if (idx <= 32) return rg_qsin[32 - idx];
  if (idx <= 48) return -rg_qsin[idx - 32];
  return -rg_qsin[64 - idx];
}
static int32_t rg_sin1024(int ph) {
  ph &= 1023;
  int idx = ph >> 4, f = ph & 15;
  int32_t a = rg_sin64(idx), b = rg_sin64(idx + 1);
  return a + (((b - a) * f) >> 4);
}
static int32_t rg_db10(u32 num, u32 den) {
  if (!num) return -999;
  if (!den) den = 1u;
  int32_t oct = 0;
  while (num >= (den << 1) && oct < 30) den <<= 1, oct++;
  while (num < den && oct > -30) num <<= 1, oct--;
  /* num/den in [1, 2): linear interp of 10*log10(1 + x) ~ 3.01 * x (accurate ~0.2 dB) */
  u32 frac = den ? ((num - den) * 30u) / den : 0u;
  return oct * 30 + (int32_t)frac;
}

/* VCO tune with selectable pll_mode (1 = 24 MHz ref, 2 = 48 MHz ref) and comparator kept on */
static u32 rg_tune_vco_pm(u32 vco_khz, u32 dy, int bank, int pll_mode, int comp_on) {
  u32 ref = (pll_mode == 1) ? 24000u : 48000u;
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 &= ~0x38F00000u;
  delay(1);
  WLA23 |= (pll_mode == 1) ? 0x28300000u : 0x10200000u;
  WLA24 &= ~0x103FB8u;
  delay(1);
  WLA24 |= (pll_mode == 1) ? 0x1006A0u : 0x100620u;
  if (comp_on) WLA24 |= (1u << 25) | (1u << 19);
  else WLA24 &= ~((1u << 25) | (1u << 19));
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 |= (dy & 15u) << 7;
  u8 b = bank >= 0 ? (u8)bank : fm_bank_get(vco_khz / 1000u);
  WLA22 |= (u32)b << 26;
  WLA23 |= (b >> 6) & 1u;
  u32 n = vco_khz / ref, rem = vco_khz % ref;
  u32 q1 = (rem << 12) / ref, r1 = (rem << 12) % ref;
  u32 frac = (q1 << 12) | ((r1 << 12) / ref);
  WLA26 &= ~0xFFF0u;
  WLA27 &= 0xFF000000u;
  WLA26 |= (n << 4) & 0xFFF0u;
  WLA27 |= frac & 0xFFFFFFu;
  FM_TX_FREQ = (n << 24) | (frac & 0xFFFFFFu);
  WLA24 &= ~0x4000u;
  delay(50);
  WLA24 |= 0x4000u;
  delay(1000);
  return fp_vt();
}

static void rg_comp_en(int on) {
  if (on) WLA24 |= (1u << 25) | (1u << 19);
  else WLA24 &= ~((1u << 25) | (1u << 19));
  delay(100);
}

/* 16 halves x 64 decimated I/Q pairs (8x boxcar -> ~75.2 kS/s, 13.6 ms, ~73 Hz bin); pure int32 */
static int16_t rg_iq[2048];
typedef struct {
  int32_t dmean;
  int32_t pk_hz;
  int32_t snr10;
  u32 pk_p;
  u32 flr_p;
  u32 missed;
} rg_iq_res_t;

static u32 rg_dft1024(int kf) {
  int32_t re = 0, im = 0;
  for (int n = 0; n < 1024; n++) {
    int ph = (kf * n) & 1023;
    int32_t c = rg_sin1024(ph + 256), s = rg_sin1024(ph);
    int32_t ar = rg_iq[2 * n], ai = rg_iq[2 * n + 1];
    re += (ar * c + ai * s) >> 10;
    im += (ai * c - ar * s) >> 10;
  }
  re >>= 8;
  im >>= 8;
  return (u32)(re * re + im * im);
}

static void rg_iq_enable(void) {
  FM_BASE = (u32)tap;
  if (!(FM_HF_CON1 & 2u)) FM_HF_CON1 = (FM_HF_CON1 & ~0x40u) | 2u;
  A->delay_us(5000);
}

__attribute__((noinline)) static void rg_iq_probe(rg_iq_res_t *out) {
  out->dmean = 0;
  out->pk_hz = 0;
  out->snr10 = -999;
  out->pk_p = 0;
  out->flr_p = 0;
  out->missed = 0;
  rg_iq_enable();
  u32 b = FM_HF_CON1 & 0x20u, spin = 0, now;
  while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
  if (now == b) {
    out->missed = 99u;
    return;
  }
  b = now;
  for (int h = 0; h < 16; h++) {
    spin = 0;
    while ((now = FM_HF_CON1 & 0x20u) == b && ++spin < 4000000u) {}
    if (now == b) {
      out->missed = 99u;
      return;
    }
    b = now;
    const int32_t *src = now ? tap : tap + 1024;
    if (h == 0) {
      const int32_t *ds = now ? tap + 2048 : tap + 2560;
      int32_t dm = 0;
      for (int i = 0; i < 512; i++) dm += ds[i] >> 4;
      out->dmean = dm / 32;
    }
    int16_t *dst = rg_iq + h * 128;
    for (int k = 0; k < 64; k++) {
      int32_t si = 0, sq = 0;
      const int32_t *p = src + k * 16;
      for (int j = 0; j < 8; j++) {
        si += p[2 * j];
        sq += p[2 * j + 1];
      }
      si >>= 1;
      sq >>= 1;
      if (si > 32767) si = 32767;
      if (si < -32767) si = -32767;
      if (sq > 32767) sq = 32767;
      if (sq < -32767) sq = -32767;
      dst[2 * k] = (int16_t)si;
      dst[2 * k + 1] = (int16_t)sq;
    }
    if ((FM_HF_CON1 & 0x20u) != b) out->missed++;
  }
  /* DC removal + amplitude normalization to |v| <= 2047 (int32 overflow-free DFT) */
  int32_t mi = 0, mq = 0;
  for (int n = 0; n < 1024; n++) mi += rg_iq[2 * n], mq += rg_iq[2 * n + 1];
  mi /= 1024;
  mq /= 1024;
  int32_t peak = 0;
  for (int n = 0; n < 1024; n++) {
    int32_t ar = rg_iq[2 * n] - mi, ai = rg_iq[2 * n + 1] - mq;
    rg_iq[2 * n] = (int16_t)ar;
    rg_iq[2 * n + 1] = (int16_t)ai;
    int32_t aa = ar < 0 ? -ar : ar, ab = ai < 0 ? -ai : ai;
    if (aa > peak) peak = aa;
    if (ab > peak) peak = ab;
  }
  if (!peak) return;
  int shl = 0, shr = 0;
  while (peak > 2047) peak >>= 1, shr++;
  while (peak < 1024 && shl < 8) peak <<= 1, shl++;
  if (shr) {
    for (int n = 0; n < 2048; n++) rg_iq[n] = (int16_t)(rg_iq[n] >> shr);
  } else if (shl) {
    for (int n = 0; n < 2048; n++) rg_iq[n] = (int16_t)(rg_iq[n] << shl);
  }
  /* stage 1: 64-bin non-coherent coarse search over all 16 halves (+-37.6 kHz) */
  u32 best_c = 0;
  int k0 = 0;
  for (int k = 0; k < 64; k++) {
    u32 acc = 0;
    for (int h = 0; h < 16; h++) {
      const int16_t *p = rg_iq + h * 128;
      int32_t re = 0, im = 0;
      for (int n = 0; n < 64; n++) {
        int idx = (k * n) & 63;
        int32_t c = rg_sin64(idx + 16), s = rg_sin64(idx);
        int32_t ar = p[2 * n], ai = p[2 * n + 1];
        re += (ar * c + ai * s) >> 10;
        im += (ai * c - ar * s) >> 10;
      }
      re >>= 4;
      im >>= 4;
      acc += (u32)(re * re + im * im) >> 4;
    }
    if (acc > best_c) best_c = acc, k0 = k;
  }
  /* stage 2: 17-bin coherent 1024-pt fine search (~73 Hz bin) around k0, plus 8 floor bins */
  u32 best_f = 0;
  int kf_best = k0 * 16;
  for (int d = -8; d <= 8; d++) {
    int kf = (k0 * 16 + d) & 1023;
    u32 p = rg_dft1024(kf);
    if (p > best_f) best_f = p, kf_best = kf;
  }
  static const int16_t foff[8] = {
      160,
      240,
      320,
      400,
      -160,
      -240,
      -320,
      -400,
  };
  u32 fsum = 0;
  for (int i = 0; i < 8; i++) fsum += rg_dft1024((kf_best + foff[i]) & 1023);
  u32 flr = fsum >> 3;
  if (!flr) flr = 1u;
  int ks = kf_best < 512 ? kf_best : kf_best - 1024;
  out->pk_hz = (ks * 75200) / 1024;
  out->pk_p = best_f;
  out->flr_p = flr;
  out->snr10 = rg_db10(best_f, flr);
}

/* ---- Trial 1 (FP_RNG_SUB 1): window comparator + 128-bank VCO map + LDO trims ---- */
static void rg_vcomap(void) {
  static const u32 chk[3] = {
      3000u,
      4000u,
      5000u,
  };
  for (int c = 0; c < 2; c++) {
    ln_start("fp vc ");
    ln_raw(c ? "on" : "off");
    for (int i = 0; i < 3; i++) {
      u32 vt = rg_tune_vco_pm(chk[i] * 1000u, 7u, 64, 2, c);
      ln_int((int32_t)chk[i]);
      ln_raw(":");
      lp = mm_int(lp, (int32_t)vt);
    }
    ln_end();
  }
  for (int b = 0; b < 128 && !fp_stop; b++) {
    u32 lo = 0, hi = 0, cnt = 0, vt_lo = 9, vt_hi = 9;
    for (u32 v = FP_RNG_VLO; v <= FP_RNG_VHI; v += FP_RNG_VSTEP) {
      u32 vt = rg_tune_vco_pm(v * 1000u, 7u, b, 2, 1);
      if (v == FP_RNG_VLO) vt_lo = vt;
      vt_hi = vt;
      if (vt == 0) {
        if (!lo) lo = v;
        hi = v;
        cnt++;
      }
    }
    ln_start("fp vb");
    ln_int(b);
    ln_int((int32_t)lo);
    ln_int((int32_t)hi);
    ln_int((int32_t)cnt);
    ln_int((int32_t)vt_lo);
    ln_int((int32_t)vt_hi);
    ln_end();
    if (A->poll()) fp_stop = 1;
  }
  /* extreme banks across VCO1 LDO [11:10], DIV LDO [9:8] and pll_mode 1 vs 2 */
  static const int eb[7] = {
      0,
      1,
      15,
      16,
      31,
      48,
      127,
  };
  u32 w25_was = ANA_WLA_CON25;
  for (int pm = 1; pm <= 2 && !fp_stop; pm++) {
    for (int tv = 0; tv <= 3 && !fp_stop; tv += 3) {
      for (int td = 1; td <= 3 && !fp_stop; td += 2) {
        ANA_WLA_CON25 = (w25_was & ~(0xFu << 8)) | ((u32)td << 8) | ((u32)tv << 10);
        delay(500);
        for (int i = 0; i < 7 && !fp_stop; i++) {
          u32 lo = 0, hi = 0;
          for (u32 v = FP_RNG_VLO; v <= FP_RNG_VHI; v += FP_RNG_VSTEP) {
            if (rg_tune_vco_pm(v * 1000u, 7u, eb[i], pm, 1) == 0) {
              if (!lo) lo = v;
              hi = v;
            }
          }
          ln_start("fp vl");
          ln_int(tv);
          ln_int(td);
          ln_int(pm);
          ln_int(eb[i]);
          ln_int((int32_t)lo);
          ln_int((int32_t)hi);
          ln_end();
        }
        if (A->poll()) fp_stop = 1;
      }
    }
  }
  ANA_WLA_CON25 = w25_was;
  rg_comp_en(0);
}

/* ---- Trial 2 (FP_RNG_SUB 2): untested divider / prescaler / BT-PLL bit hunt ---- */
static void rg_wla_holds(const char *nm, volatile u32 *reg, u32 skip) {
  u32 was = *reg, held = 0;
  for (int b = 0; b < 32; b++) {
    if (skip & (1u << b)) continue;
    *reg = was ^ (1u << b);
    A->delay_us(100);
    if ((*reg ^ was) & (1u << b)) held |= 1u << b;
    *reg = was;
    A->delay_us(100);
  }
  ln_start("fp rhm ");
  ln_raw(nm);
  ln_hex(was, 8);
  ln_hex(held, 8);
  ln_end();
}

static void rg_div_test_reg(const char *nm, volatile u32 *reg, u32 mask, u32 khz, u32 dy) {
  u32 was = *reg;
  for (int b = 0; b < 32 && !fp_stop; b++) {
    if (!(mask & (1u << b))) continue;
    *reg = was ^ (1u << b);
    rg_comp_en(1);
    A->delay_us(10000);
    u32 vt = fp_vt();
    int pw, nz;
    fp_level(&pw, &nz);
    rg_iq_res_t res;
    rg_iq_probe(&res);
    ln_start("fp rd ");
    ln_raw(nm);
    ln_int(b);
    ln_int((int32_t)vt);
    ln_int(pw);
    ln_int(res.dmean);
    ln_int(res.pk_hz);
    ln_int(res.snr10);
    ln_int((int32_t)res.pk_p);
    ln_int((int32_t)res.flr_p);
    ln_int((int32_t)res.missed);
    ln_end();
    if (FP_RG_WLA_SWEEP && vt == 0 && res.snr10 < 100) {
      int best_snr = -999;
      u32 best_v = 0;
      for (u32 v = 3770u; v <= 4490u && !fp_stop; v += 20u) {
        u32 w23_cur = WLA23;
        fp_tune_vco(v * 1000u, dy, 0, -1);
        if (reg == &WLA23) WLA23 = (WLA23 & ~(1u << b)) | (w23_cur & (1u << b));
        else *reg = was ^ (1u << b);
        A->delay_us(5000);
        rg_iq_res_t r2;
        rg_iq_probe(&r2);
        if (r2.snr10 > best_snr) best_snr = r2.snr10, best_v = v;
        if (A->poll()) fp_stop = 1;
      }
      ln_start("fp rds ");
      ln_raw(nm);
      ln_int(b);
      ln_int((int32_t)best_v);
      ln_int(best_snr);
      ln_end();
      fp_tune(khz, dy);
    }
    *reg = was;
    A->delay_us(5000);
    if (fp_switches(&FM_HF_CON1, 0x20u, 30u) == 0) {
      fp_reinit(khz, dy);
      rg_iq_enable();
    }
    if (A->poll()) fp_stop = 1;
  }
}

static void rg_divhunt(void) {
  u32 khz = (FP_LISTEN_KHZ > 65000u && FP_LISTEN_KHZ < 188000u) ? FP_LISTEN_KHZ - 10u : 147000u;
  if (FP_RG_DIV_KHZ) khz = FP_RG_DIV_KHZ;
  u32 dy = fp_dy(khz);
  if (!dy) khz = 147000u, dy = fp_dy(khz);
  if (FP_RG_DY) dy = FP_RG_DY;
  fp_tune(khz, dy);
  rg_comp_en(1);
  rg_iq_enable();
  int pw, nz;
  fp_level(&pw, &nz);
  rg_iq_res_t base;
  rg_iq_probe(&base);
  ln_start("fp rd base");
  ln_int((int32_t)khz);
  ln_int((int32_t)dy);
  ln_int((int32_t)fp_vt());
  ln_int(pw);
  ln_int(base.dmean);
  ln_int(base.pk_hz);
  ln_int(base.snr10);
  ln_int((int32_t)base.missed);
  ln_end();

  if (FP_RG_W21) rg_wla_holds("wla21", &WLA21, 0u);
  rg_wla_holds("wla22", &WLA22, 0xFC00201Fu);
  rg_wla_holds("wla23", &WLA23, 0x38F00781u);
  rg_wla_holds("wla24", &WLA24, 0x02084000u);
  rg_wla_holds("wla25", &ANA_WLA_CON25, 0u);
  rg_wla_holds("wla26", &WLA26, 0x0000FFF0u);

  /* untested bits around dy, N, LNA/mixer and BT-PLL cross-connect */
  rg_div_test_reg("w23", &WLA23, 0xC70FF87Eu, khz, dy);
  rg_div_test_reg("w26", &WLA26, 0x000F000Fu, khz, dy);
  rg_div_test_reg("w22", &WLA22, 0x03FFDFE0u, khz, dy);
  if (FP_RG_W21) rg_div_test_reg("w21", &WLA21, 0x0000FFFFu, khz, dy);
  rg_comp_en(0);
}

/* ---- Trial 3 (FP_RNG_SUB 3): coherent I/Q harmonic rolloff + WLA_CON19 LNA + BK4829 ---- */
static void rg_harm_iq(void) {
  u32 t_khz;
  if (FP_RG_HARM == 3u) t_khz = (FP_RG_RF_KHZ + FP_IF_KHZ + 1u) / 3u + FP_IF_KHZ;
  else if (FP_RG_HARM == 5u) t_khz = (FP_RG_RF_KHZ - FP_IF_KHZ + 2u) / 5u + FP_IF_KHZ;
  else t_khz = FP_RG_RF_KHZ;
  u32 dy = FP_RG_DY ? FP_RG_DY : fp_dy(t_khz);
  if (!dy) dy = 6u;
  fp_load_n5(t_khz, dy);
  rg_comp_en(1);
  rg_iq_enable();

  static const u32 bk_hz[3] = {
      440850000u,
      145750000u,
      223440000u,
  };
  static const int16_t offs[3] = {
      -FP_RG_OFF_KHZ,
      0,
      FP_RG_OFF_KHZ,
  };
  int best_bk = 0, best_snr = -999;

  for (int bk = 0; bk < 3 && !fp_stop; bk++) {
    A->tune(bk_hz[bk], 1);
    A->delay_us(20000);
    for (int oi = 0; oi < 3 && !fp_stop; oi++) {
      u32 k = (u32)((int32_t)t_khz + offs[oi]);
      u32 d = FP_RG_DY ? FP_RG_DY : fp_dy(k);
      if (!d) d = dy;
      u32 vco = 4u * d * (k - FP_IF_KHZ);
      u32 vt = rg_tune_vco_pm(vco, d, FP_RG_BANK, 2, 1);
      A->delay_us(15000);
      int pw, nz;
      fp_level(&pw, &nz);
      rg_iq_res_t res;
      rg_iq_probe(&res);
      if (oi == 1 && res.snr10 > best_snr) best_snr = res.snr10, best_bk = bk;
      ln_start("fp rh");
      ln_int(bk);
      ln_int(offs[oi]);
      ln_int((int32_t)k);
      ln_int((int32_t)d);
      ln_int((int32_t)vt);
      ln_int(pw);
      ln_int(res.pk_hz);
      ln_int((int32_t)res.pk_p);
      ln_int((int32_t)res.flr_p);
      ln_int(res.snr10);
      ln_int((int32_t)res.missed);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }

  if (FP_RG_LNA_SWEEP && !fp_stop) {
    A->tune(bk_hz[best_bk], 1);
    u32 vco = 4u * dy * (t_khz - FP_IF_KHZ);
    rg_tune_vco_pm(vco, dy, FP_RG_BANK, 2, 1);
    A->delay_us(15000);
    u32 w19_was = WLA19;
    ln_start("fp rl base");
    ln_hex(w19_was, 8);
    ln_int(best_bk);
    ln_end();
    for (int b = 0; b < 32 && !fp_stop; b++) {
      if (b >= 16 && b <= 18) continue;              /* lna_atten / lna_en (fm_agc_set) */
      WLA19 = w19_was ^ (1u << b);
      A->delay_us(10000);
      int pw, nz;
      fp_level(&pw, &nz);
      rg_iq_res_t res;
      rg_iq_probe(&res);
      ln_start("fp rl");
      ln_int(b);
      ln_int(pw);
      ln_int(res.pk_hz);
      ln_int(res.snr10);
      ln_int((int32_t)res.pk_p);
      ln_int((int32_t)res.flr_p);
      ln_end();
      WLA19 = w19_was;
      if (A->poll()) fp_stop = 1;
    }
  }
  rg_comp_en(0);
}

/* ---- Trial 4 (FP_RNG_SUB 4): direct-IF HF feedthrough + 752 kS/s I/Q check ---- */
static void rg_set_ifmode(int m) {
  /* m=0: fs1 2143k; m=1: fs2 1875k; m=2: fs0 1500k; m=3: ADC[3:2]=00 (~752 kS/s) */
  static const u32 clk_v[4] = {
      0x400000u,
      0x400000u,
      0x000000u,
      0x400000u,
  };
  static const u32 adc_v[4] = {
      0x4u,
      0xCu,
      0x8u,
      0x0u,
  };
  CLK_CON1 = (CLK_CON1 & ~0xC00000u) | clk_v[m];
  FM_ADC_CON = (FM_ADC_CON & ~0xCu) | adc_v[m];
  delay(20);
}

static void rg_direct_if(void) {
  static const u32 ifs[4] = {
      2143u,
      1875u,
      1500u,
      2500u,
  };
  u32 rf = FP_LISTEN_KHZ;
  rg_iq_enable();

  /* Part A: verify I/Q in all three JieLi IF modes at +-10 kHz around FP_LISTEN_KHZ */
  for (int m = 0; m < 3 && !fp_stop && !FP_RG_HF_ONLY; m++) {
    for (int side = -1; side <= 1 && !fp_stop; side += 2) {
      u32 lo = (u32)((int32_t)rf + side * 10 - (int32_t)ifs[m]);
      u32 dy = fp_dy(lo + FP_IF_KHZ);
      if (!dy) dy = 7u;
      fp_tune_vco(4u * dy * lo, dy, 0, -1);
      rg_set_ifmode(m);
      A->delay_us(15000);
      u32 sw = fp_switches(&FM_HF_CON1, 0x20u, 200u);
      int pw, nz;
      fp_level(&pw, &nz);
      rg_iq_res_t res;
      rg_iq_probe(&res);
      ln_start("fp rifm");
      ln_int(m);
      ln_int(side * 10);
      ln_int((int32_t)sw);
      ln_int(pw);
      ln_int(res.dmean);
      ln_int(res.pk_hz);
      ln_int(res.snr10);
      ln_int((int32_t)res.missed);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }

  /* Sweep assumed IF 1200..3200 kHz in 25 kHz steps for ADC_CON[3:2]=00 (~752 kS/s) */
  for (u32 ifk = 1200u; ifk <= 3200u && !fp_stop && !FP_RG_HF_ONLY; ifk += 25u) {
    u32 lo = rf - ifk;
    u32 dy = fp_dy(lo + FP_IF_KHZ);
    if (!dy) dy = 7u;
    fp_tune_vco(4u * dy * lo, dy, 0, -1);
    rg_set_ifmode(3);
    A->delay_us(8000);
    int pw, nz;
    fp_level(&pw, &nz);
    rg_iq_res_t res;
    rg_iq_probe(&res);
    if (res.snr10 >= 80 || pw > -50) {
      ln_start("fp rif00");
      ln_int((int32_t)ifk);
      ln_int(pw);
      ln_int(res.dmean);
      ln_int(res.pk_hz);
      ln_int(res.snr10);
      ln_int((int32_t)res.pk_p);
      ln_end();
    }
    if (A->poll()) fp_stop = 1;
  }

  /* Part B: direct-IF HF feedthrough (LO parked at 100 MHz, then WLA LO/PLL bits off) */
  if (FP_RG_HF_TEST && !fp_stop) {
    u32 park_dy = fp_dy(100000u);
    fp_tune(100000u, park_dy);
    u32 w23_was = WLA23, w24_was = WLA24;
    for (int m = 0; m < 4 && !fp_stop; m++) {
      rg_set_ifmode(m);
      for (int st = 0; st < 4 && !fp_stop; st++) {
        WLA23 = w23_was;
        WLA24 = w24_was;
        if (st == 1) WLA23 = w23_was & ~(1u << 11);
        else if (st == 2) WLA23 = w23_was & ~(1u << 14);
        else if (st == 3) WLA24 = w24_was & ~(1u << 14);
        A->delay_us(15000);
        u32 sw = fp_switches(&FM_HF_CON1, 0x20u, 200u);
        int pw, nz;
        fp_level(&pw, &nz);
        rg_iq_res_t res;
        rg_iq_probe(&res);
        ln_start("fp rif");
        ln_int(m);
        ln_int(st);
        ln_int((int32_t)sw);
        ln_int(pw);
        ln_int(res.pk_hz);
        ln_int(res.snr10);
        ln_int((int32_t)res.pk_p);
        ln_int((int32_t)res.flr_p);
        ln_end();
        if (A->poll()) fp_stop = 1;
      }
    }
    WLA23 = w23_was;
    WLA24 = w24_was;
    rg_set_ifmode(0);
  }
}

/* ---- Trial 5 (FP_RNG_SUB 5): WLA_CON26[18:17] & [31:20] + 2 m BK4829 band-switch check ---- */
static u32 rg_tune_vco_ref(u32 vco_khz, u32 dy, int bank, u32 ref_khz, int comp_on) {
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 &= ~0x38F00000u;
  delay(1);
  WLA23 |= 0x10200000u;
  WLA24 &= ~0x103FB8u;
  delay(1);
  WLA24 |= 0x100620u;
  if (comp_on) WLA24 |= (1u << 25) | (1u << 19);
  else WLA24 &= ~((1u << 25) | (1u << 19));
  WLA23 &= ~0x780u;
  WLA22 &= 0x03FFFFFFu;
  WLA23 &= ~1u;
  WLA23 |= (dy & 15u) << 7;
  u8 b = bank >= 0 ? (u8)bank : fm_bank_get(vco_khz / 1000u);
  WLA22 |= (u32)b << 26;
  WLA23 |= (b >> 6) & 1u;
  u32 n = vco_khz / ref_khz, rem = vco_khz % ref_khz;
  u32 q1 = (rem << 12) / ref_khz, r1 = (rem << 12) % ref_khz;
  u32 frac = (q1 << 12) | ((r1 << 12) / ref_khz);
  WLA26 &= ~0xFFF0u;
  WLA27 &= 0xFF000000u;
  WLA26 |= (n << 4) & 0xFFF0u;
  WLA27 |= frac & 0xFFFFFFu;
  FM_TX_FREQ = (n << 24) | (frac & 0xFFFFFFu);
  WLA24 &= ~0x4000u;
  delay(50);
  WLA24 |= 0x4000u;
  delay(1000);
  return fp_vt();
}

static int rg_find_lock_bank(u32 vco_khz, u32 dy, u32 ref_khz) {
  for (int seg = 0; seg < 128; seg += 16) {
    int lo = 0, hi = 15;
    while (lo <= hi) {
      int mid = (lo + hi) >> 1;
      u32 vt = rg_tune_vco_ref(vco_khz, dy, seg + mid, ref_khz, 1);
      if (vt == 0) return seg + mid;
      /* within each 16-bank family, frequency decreases as sub increases (0 = highest, 15 = lowest):
         vt == 2 (target below bank) -> try higher sub; vt == 1 (target above bank) -> lower sub */
      if (vt == 2) lo = mid + 1;
      else if (vt == 1) hi = mid - 1;
      else break;
    }
  }
  return -1;
}

static void rg_wla26(void) {
  u32 khz = (FP_LISTEN_KHZ > 65000u && FP_LISTEN_KHZ < 188000u) ? FP_LISTEN_KHZ - 10u : 145740u;
  if (FP_RG_DIV_KHZ) khz = FP_RG_DIV_KHZ;
  u32 dy = fp_dy(khz);
  if (!dy) khz = 145740u, dy = fp_dy(khz);
  if (FP_RG_DY) dy = FP_RG_DY;
  fp_tune(khz, dy);
  rg_comp_en(1);
  rg_iq_enable();

  u32 w26_base = WLA26;
  int pw, nz;
  fp_level(&pw, &nz);
  rg_iq_res_t base;
  rg_iq_probe(&base);
  ln_start("fp r26 base");
  ln_int((int32_t)khz);
  ln_int((int32_t)dy);
  ln_hex(w26_base, 8);
  ln_int((int32_t)fp_vt());
  ln_int(pw);
  ln_int(base.pk_hz);
  ln_int(base.snr10);
  ln_end();

  /* Part A: map locked VCO span across 800-9600 MHz for all 4 states of WLA_CON26[18:17] */
  static const int bk_list[7] = {
      0,
      1,
      16,
      48,
      58,
      112,
      127,
  };
  for (int m = 0; m < 4 && !fp_stop; m++) {
    WLA26 = (w26_base & ~(3u << 17)) | ((u32)m << 17);
    delay(200);
    for (int i = 0; i < 7 && !fp_stop; i++) {
      int b = bk_list[i];
      u32 vt_lo = rg_tune_vco_ref(800000u, dy, b, 48000u, 1);
      u32 vt_hi = rg_tune_vco_ref(9600000u, dy, b, 48000u, 1);
      u32 lo = 0, hi = 0, hit = 0;
      if (vt_lo == 2 && vt_hi == 1) {
        u32 a = 800u, c = 9600u;
        for (int it = 0; it < 18 && a <= c; it++) {
          u32 mid = (a + c) >> 1;
          u32 vt = rg_tune_vco_ref(mid * 1000u, dy, b, 48000u, 1);
          if (vt == 3) {
            delay(500);
            vt = fp_vt();
          }
          if (vt == 0) {
            hit = mid;
            break;
          }
          if (vt == 2) a = mid + 1u;
          else if (vt == 1) {
            if (!mid) break;
            c = mid - 1u;
          } else {
            break;
          }
        }
        if (hit) {
          lo = hi = hit;
          for (int k = 0; k < 40 && lo >= 805u; k++) {
            if (rg_tune_vco_ref((lo - 5u) * 1000u, dy, b, 48000u, 1) != 0) break;
            lo -= 5u;
          }
          for (int k = 0; k < 40 && hi <= 9595u; k++) {
            if (rg_tune_vco_ref((hi + 5u) * 1000u, dy, b, 48000u, 1) != 0) break;
            hi += 5u;
          }
        }
      } else {
        for (u32 v = 800u; v <= 9600u; v += 100u) {
          if (rg_tune_vco_ref(v * 1000u, dy, b, 48000u, 1) == 0) {
            if (!lo) lo = v;
            hi = v;
          }
        }
      }
      ln_start("fp r26b");
      ln_int(m);
      ln_int(b);
      ln_int((int32_t)lo);
      ln_int((int32_t)hi);
      ln_int((int32_t)vt_lo);
      ln_int((int32_t)vt_hi);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }
  WLA26 = w26_base;

  /* Part B: carrier re-lock check on khz across WLA_CON26[18:17] and candidate ref scalings */
  static const u32 refs[9] = {
      12000u,
      16000u,
      24000u,
      32000u,
      36000u,
      48000u,
      64000u,
      72000u,
      96000u,
  };
  u32 vco_nom = 4u * dy * (khz - FP_IF_KHZ);
  for (int m = 0; m < 4 && !fp_stop; m++) {
    WLA26 = (w26_base & ~(3u << 17)) | ((u32)m << 17);
    delay(200);
    for (int ri = 0; ri < 9 && !fp_stop; ri++) {
      u32 n_est = vco_nom / refs[ri];
      if (n_est < 16u || n_est > 250u) continue;
      int bl = rg_find_lock_bank(vco_nom, dy, refs[ri]);
      if (bl < 0) continue;
      u32 vt = rg_tune_vco_ref(vco_nom, dy, bl, refs[ri], 1);
      A->delay_us(10000);
      fp_level(&pw, &nz);
      rg_iq_res_t res;
      rg_iq_probe(&res);
      ln_start("fp r26c");
      ln_int(m);
      ln_int((int32_t)(refs[ri] / 1000u));
      ln_int(bl);
      ln_int((int32_t)vt);
      ln_int(pw);
      ln_int(res.dmean);
      ln_int(res.pk_hz);
      ln_int(res.snr10);
      ln_int((int32_t)res.pk_p);
      ln_int((int32_t)res.flr_p);
      ln_end();
      if (A->poll()) fp_stop = 1;
    }
  }
  WLA26 = w26_base;
  fp_tune(khz, dy);
  rg_comp_en(1);
  rg_iq_enable();

  /* Part C: untested upper bits WLA_CON26[31:20] */
  rg_div_test_reg("w26", &WLA26, 0xFFF00000u, khz, dy);

  /* Part D: 2 m BK4829 band-switch coupling check on khz */
  static const u32 bk_hz[3] = {
      440850000u,
      145750000u,
      223440000u,
  };
  WLA26 = w26_base;
  fp_tune(khz, dy);
  rg_comp_en(1);
  rg_iq_enable();
  for (int bk = 0; bk < 3 && !fp_stop; bk++) {
    A->tune(bk_hz[bk], 1);
    A->delay_us(20000);
    u32 vt = fp_vt();
    fp_level(&pw, &nz);
    rg_iq_res_t res;
    rg_iq_probe(&res);
    ln_start("fp r26bk");
    ln_int(bk);
    ln_int((int32_t)khz);
    ln_int((int32_t)vt);
    ln_int(pw);
    ln_int(res.dmean);
    ln_int(res.pk_hz);
    ln_int(res.snr10);
    ln_int((int32_t)res.pk_p);
    ln_int((int32_t)res.flr_p);
    ln_int((int32_t)res.missed);
    ln_end();
    if (A->poll()) fp_stop = 1;
  }
  rg_comp_en(0);
}

static void fp_range(void) {
  ln_start("fp rng sub");
  ln_int(FP_RNG_SUB);
  ln_end();
  for (u32 i = 0; i < FP_RG_START_S * 20u && !fp_stop; i++) {
    A->delay_us(50000);
    if (A->poll()) fp_stop = 1;
  }
  if (FP_RNG_SUB == 1) rg_vcomap();
  else if (FP_RNG_SUB == 2) rg_divhunt();
  else if (FP_RNG_SUB == 3) rg_harm_iq();
  else if (FP_RNG_SUB == 4) rg_direct_if();
  else if (FP_RNG_SUB == 5) rg_wla26();
}
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[3] = {"FM PROBE", "RECEIVE", "ONLY"};
  (void)ram, (void)ram_len;
  A = api;
  api->lines(text, 3);
  if (FP_MODE == 2) {                             /* the clock tree back to the image's: a reset */
    api->say("fp reset");
    api->delay_us(300000);
    for (;;) {}
  }
  ln_start("fp start chip");
  ln_hex(get_chip_version(), 8);
  ln_end();
  fp_regs("before");

  /* 1. the clock tree (hs_clk.h's steps, the system clock left at 48 MHz), then fm_init's order */
  clk_init_osc_ldos(3);
  clk_init_osc_cap(11, 11);
  clk_voltage_init(0, 0, 2, 0);
  clk_early_init(7, 24000000u, 48000000u);
  ln_start("fp clk sys");
  ln_int(clk_get("sys") / 1000);
  ln_end();
  fm_config_dat_t = cfg;
  fm_inside_default_config();
  fm_adc_dat_t = fm_adc_dat;
  fm_dem_buf_t = 0;
  PLL_CON1 |= 1u << 24;
  CLK_CON1 = (CLK_CON1 & ~0xC00000u) | 0x400000u;
  fm_rf_init(0);
  A->poll();
  fm_hw_init();
  FM_CON |= 16u;
  delay(10);
  FM_CON |= 1u;
  delay(10);
  FM_ADC_CON |= 16u;
  delay(10);
  fm_agc();
  A->poll();
  fp_regs("after init");

  /* 2. the VCO's range and the bank table */
  bank_lo = 0xFFFFFFFFu;
  bank_hi = 0;
  for (int i = 0; i < 80; i++) {
    u32 v = (u32)bta_pll_bank_limit[i];
    if (!v) continue;
    if (v < bank_lo) bank_lo = v;
    if (v > bank_hi) bank_hi = v;
  }
  if (bank_hi == 0) bank_lo = vco_min, bank_hi = vco_max;
  ln_start("fp vco min");
  ln_int(vco_min);
  ln_raw(" max");
  ln_int(vco_max);
  ln_raw(" banks");
  ln_int((int32_t)bank_lo);
  ln_int((int32_t)bank_hi);
  ln_raw(" dy9-15");
  ln_int(DY_9);
  ln_int(DY_10);
  ln_int(DY_11);
  ln_int(DY_12);
  ln_int(DY_13);
  ln_int(DY_14);
  ln_int(DY_15);
  ln_end();
  for (int i = 0; i < 80; i += 10) {
    ln_start("fp bank");
    ln_int(i);
    for (int k = 0; k < 10; k++) {
      ln_int(bta_pll_bank_limit[i + k]);
      ln_raw("/");
      lp = mm_int(lp, fm_cap[i + k]);
    }
    ln_end();
  }

  if (FP_MODE == 1) {
    fp_watch();
    goto done;
  }
  if (FP_MODE == 3) {
    fp_listen();
    goto done;
  }
  if (FP_MODE == 4) {
    fp_hunt();
    goto done;
  }
  if (FP_MODE == 5) {
    fp_park();
    goto done;
  }
  if (FP_MODE == 6) {
    fp_fmt();
    goto done;
  }
  if (FP_MODE == 7) {
    fp_audio();
    goto done;
  }
  if (FP_MODE == 8) {
    fp_bankmap();
    goto done;
  }
  if (FP_MODE == 9) {
    fp_lockchk();
    goto done;
  }
  if (FP_MODE == 10) {
    fp_bankcal();
    goto done;
  }
  if (FP_MODE == 11) {
    fp_dbgtap();
    goto done;
  }
  if (FP_MODE == 12) {
    fp_bithunt();
    goto done;
  }
  if (FP_MODE == 13) {
    fp_chanfilt();
    goto done;
  }
  if (FP_MODE == 14) {
    fp_adcsweep();
    goto done;
  }
  if (FP_MODE == 15) {
    fp_harm223();
    goto done;
  }
#if FP_MODE == 16
  fp_meter();
  goto done;
#endif
#if FP_MODE == 17
  fp_regcorners();
  goto done;
#endif
#if FP_MODE == 18
  fp_envelope();
  goto done;
#endif
#if FP_MODE == 19
  fp_range();
  goto done;
#endif

  /* 3. dy 7: the VCO from FP_VCO_LO to FP_VCO_HI */
  {
    int n = 0;
    for (u32 v = FP_VCO_LO; v <= FP_VCO_HI; v += FP_VCO_STEP) {
      u32 khz = v * 1000u / 28u + FP_IF_KHZ;
      u32 bank = fp_tune(khz, 7), vt = fp_vt();
      int pw, nz;
      fp_level(&pw, &nz);
      if (!n) ln_start("fp vs");
      ln_raw(" ");
      lp = mm_int(lp, (int32_t)v);
      ln_raw("/");
      lp = mm_int(lp, (int32_t)bank);
      ln_raw("/");
      lp = mm_int(lp, (int32_t)vt);
      ln_raw("/");
      lp = mm_int(lp, pw);
      if (++n == 10) ln_end(), n = 0;
    }
    if (n) ln_end();
  }

  /* 4. the broadcast band, JieLi's own tuner */
  u32 fb_best, fb_quiet;
  {
    int n = 0, bp = -128, lp_ = 127;
    u32 bk = 87500u, qk = 87500u;
    for (u32 k = 87500u; k <= 108000u; k += 100u) {
      int pw, nz;
      fm_set_freq(k, 1, 2);
      fp_level(&pw, &nz);
      if (pw > bp) bp = pw, bk = k;
      if (pw < lp_) lp_ = pw, qk = k;
      if (!n) {
        ln_start("fp fb");
        ln_int((int32_t)k);
      }
      ln_raw(" ");
      lp = mm_int(lp, pw);
      ln_raw("/");
      lp = mm_int(lp, nz);
      if (++n == 12) ln_end(), n = 0;
    }
    if (n) ln_end();
    ln_start("fp fb best");
    ln_int((int32_t)bk);
    ln_int(bp);
    ln_raw(" quiet");
    ln_int((int32_t)qk);
    ln_int(lp_);
    ln_end();
    fb_best = bk;
    fb_quiet = qk;
  }

  /* 5. the wide sweep, our own tuner */
  fp_sweep("fp ws", FP_WIDE_LO * 1000u, FP_WIDE_HI * 1000u, 1000u, 0);
  /* 6. 2 m and NOAA */
  fp_sweep("fp f2", 143000u, 149000u, 25u, 0);
  u32 m2_best = best_khz;
  fp_sweep("fp nw", 162400u, 162550u, 25u, 0);
  u32 nw_best = best_khz;

  /* 7. the raw buffer */
  if (FP_IQ) {
    fp_iq("fbbest", fb_best, 1);
    fp_iq("fbquiet", fb_quiet, 1);
    fp_iq("fbbest-ours", fb_best, 0);
    if (m2_best) fp_iq("2m", m2_best, 0);
    if (nw_best) fp_iq("noaa", nw_best, 0);
  }
done:
  fp_regs("end");
  FM_CON &= ~1u;                                  /* the receiver off, should the module return */
  api->say("fp done");
  if (FP_RESET_END) {
    api->say("fp end reset");
    api->delay_us(300000);
    for (;;) {}                                   /* no more feeding: the watchdog resets */
  }
  return 0;
}
