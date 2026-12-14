/* datv.c: Digital Fast-Scan Amateur TV (DATV-OFDM) receiver on 13 cm for the Baofeng UV-5R Mini
 * (docs/uv5rmini-fstv-plan.md, Section 10). Strictly receive-only: opens the AC695N 2.4 GHz RX
 * chain via mod/bt13_rx.h (TX never switched on), tunes LO 1.500 MHz under the carrier so the
 * 3 MS/s OFDM signal sits at exact bin +128 of the AC695N's 512-pt hardware JL_FFT (0x102000,
 * mod/hw_fft.h), decodes Golay (24,12) + CRC-16 + 4-color DXT1 128x4 strips, and blasts each
 * clean strip directly to the ST7735S RGB565 LCD via SPI1 DMA.
 *
 * Build:
 *   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
 *     --level 6 --opt 2 -o datv.m5u
 *
 * Flags:
 *   -D DATV_KHZ=2410000    carrier frequency in kHz
 *   -D DATV_CPU_MHZ=120    CPU speed via mod/cpu_clk.h (0/48/96/120; restored on exit)
 *   -D DATV_RUN_S=60       run duration in seconds
 *   -D DATV_WAIT_S=0       wait after "datv ready" (for Pluto MCW ID)
 *   -D DATV_WORDS=16384    tap burst words (16384 = 2.73 ms = 2.03x packet -> >=1 pkt/grab)
 *   -D DATV_HW_FFT=1       1: use JL_FFT hardware block (with startup self-test & SW fallback)
 *   -D DATV_LCD=1          1: SPI1 DMA strip draw; 0: A->px_put fallback
 *   -D DATV_PROF=1         add "datv prof stf= fft= eq= fec=" (ms of demod per 2 s, Timer 2) lines
 *   -D DATV_DUMP=1         keep each strip's last clean DXT1 payload (+7.7 KB statics) and say them
 *                          at the end as "datv dx S Q HEX" (strip S, quarter Q: 64 bytes, 128 hex);
 *                          radios/uv5rmini/tools/fstv_lines.py makes PREFIX-datv.png of them
 *   -D DATV_DUMP_FRESH_S=0 DATV_DUMP: say only strips decoded in the last N s (0: every strip), so
 *                          a run stopped from the cable (runner "stop") shows its last step's picture
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#define DV_COLD __attribute__((minsize))
#define DV_SMALL DV_COLD

#ifndef DATV_KHZ
#define DATV_KHZ 2410000u
#endif
#ifndef DATV_CPU_MHZ
#define DATV_CPU_MHZ 120
#endif
#ifndef DATV_RUN_S
#define DATV_RUN_S 60u
#endif
#ifndef DATV_WAIT_S
#define DATV_WAIT_S 0u
#endif
#ifndef DATV_WORDS
#define DATV_WORDS 16384u
#endif
#ifndef DATV_HW_FFT
#define DATV_HW_FFT 1
#endif
#ifndef DATV_LCD
#define DATV_LCD 1
#endif
#ifndef DATV_DUMP
#define DATV_DUMP 0
#endif
#ifndef DATV_DUMP_FRESH_S
#define DATV_DUMP_FRESH_S 0u
#endif
#ifndef DATV_LCD_BAUD
#define DATV_LCD_BAUD 3
#endif

static const mm_api_t *A;
#define B13_API A
#include "bt13_rx.h"
#if DATV_CPU_MHZ
#include "cpu_clk.h"
#endif
#if DATV_HW_FFT
#include "hw_fft.h"
#endif
#ifndef DATV_PROF
#define DATV_PROF 0
#endif
#if DATV_PROF
#define DV_PROF_NOW() (*(volatile uint32_t *)0x1E0604u & 0xFFFFu)
#define DV_PROF_MASK 0xFFFFu
#endif
#include "datv_core.h"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#include "surf_fonts.h"
#pragma clang diagnostic pop

/* ---- Timer 2 (24 MHz / 512 = 46.875 kHz, 21.33 us/tick), read only ---- */
#define T2_CNT (*(volatile uint32_t *)0x1E0604u)
static uint32_t t2_hi, t2_last;
static uint32_t t2_now(void) {
  uint32_t c = T2_CNT & 0xFFFFu;
  if (c < t2_last) t2_hi += 0x10000u;
  t2_last = c;
  return t2_hi | c;
}

/* ---- Cable logging ---- */
static char ln_buf[200], *lp;
static void ln_start(const char *s) { lp = mm_put(ln_buf, s); }
static void ln_kv(const char *k, int32_t v) {
  *lp++ = ' ';
  lp = mm_put(lp, k);
  *lp++ = '=';
  lp = mm_int(lp, v);
}
static void ln_end(void) { A->say(ln_buf); }

static uint32_t *cap;
static uint32_t cap_words;
static int32_t fft_buf[2 * DV_N_RX] __attribute__((aligned(8))); /* 4 KB JL_FFT scratch */
static uint16_t strip_px[4 * DV_W] __attribute__((aligned(4)));  /* 1 KB RGB565 strip buffer */
static dv_rx_t dv_rx;
#if DATV_DUMP
static uint8_t dump_dx[DV_STRIPS][DV_PAYLOAD_BYTES];   /* each strip's last CRC-clean DXT1 payload */
static uint32_t dump_mask, dump_ms[DV_STRIPS];

DV_COLD static void dump_say(void) {
  static const char hx[] = "0123456789abcdef";
  uint32_t now = A->ms();
  for (int sy = 0; sy < DV_STRIPS; sy++) {
    if (!((dump_mask >> sy) & 1u)) continue;
    if (DATV_DUMP_FRESH_S && now - dump_ms[sy] > DATV_DUMP_FRESH_S * 1000u) continue;
    for (int q = 0; q < DV_PAYLOAD_BYTES / 64; q++) {
      ln_start("datv dx");
      *lp++ = ' ';
      lp = mm_int(lp, sy);
      *lp++ = ' ';
      lp = mm_int(lp, q);
      *lp++ = ' ';
      const uint8_t *b = dump_dx[sy] + 64 * q;
      for (int i = 0; i < 64; i++) {
        *lp++ = hx[b[i] >> 4];
        *lp++ = hx[b[i] & 15];
      }
      *lp = 0;
      ln_end();
    }
  }
}
#endif

/* ---- Hardware JL_FFT wrapper + startup self-test against dv_fft512_sw ---- */
static int hw_fft_ok;
#if DATV_HW_FFT
static uint32_t hw_fft_cfg;

static void datv_fft_hw(int32_t *buf) {
  if (hw_fft_ok) {
    if (hwfft_run(hw_fft_cfg, buf, buf) == 0) return;
    hw_fft_ok = 0;
    A->say("datv fft hw lost: sw fallback");
  }
  dv_fft512_sw(buf);
}

DV_COLD static void datv_fft_selftest(void) {
  dv_init_tables();
  hw_fft_cfg = hwfft_config(DV_N_RX, DV_LOG2_RX, 1, 0, 0);
  /* Single complex tone at bin +37, amplitude 1024 -> SW reference first, then HW JL_FFT */
  for (int n = 0; n < DV_N_RX; n++) {
    uint32_t a = ((uint32_t)n * 37u * 2u) & 1023u;
    fft_buf[2 * n] = dv_cos1024(a) >> 5;
    fft_buf[2 * n + 1] = dv_sin1024(a) >> 5;
  }
  dv_fft512_sw(fft_buf);
  int32_t sw_re = fft_buf[2 * 37];
  for (int n = 0; n < DV_N_RX; n++) {
    uint32_t a = ((uint32_t)n * 37u * 2u) & 1023u;
    fft_buf[2 * n] = dv_cos1024(a) >> 5;
    fft_buf[2 * n + 1] = dv_sin1024(a) >> 5;
  }
  uint32_t t0 = t2_now();
  int rc = hwfft_run(hw_fft_cfg, fft_buf, fft_buf);
  uint32_t dt_tk = t2_now() - t0;
  int best = 0;
  int32_t best_m = -1;
  if (!rc) {
    for (int k = 0; k < DV_N_RX; k++) {
      int32_t m = dv_abs(fft_buf[2 * k]) + dv_abs(fft_buf[2 * k + 1]);
      if (m > best_m) best_m = m, best = k;
    }
  }
  hw_fft_ok = (!rc && best == 37);
  ln_start("datv fft");
  ln_kv("hw", hw_fft_ok);
  ln_kv("rc", rc);
  ln_kv("bin", best);
  ln_kv("us", (int32_t)(dt_tk * 21u));
  ln_kv("hw_re", fft_buf[2 * 37]);
  ln_kv("sw_re", sw_re);
  ln_end();
}
#endif

/* ---- SPI1 DMA LCD strip draw ---- */
#if DATV_LCD
#define LS_CON  (*(volatile uint32_t *)0x1E1D00u)
#define LS_BAUD (*(volatile uint32_t *)0x1E1D04u)
#define LS_ADR  (*(volatile uint32_t *)0x1E1D0Cu)
#define LS_CNT  (*(volatile uint32_t *)0x1E1D10u)
#define LS_IN     0x1000u
#define LS_CLRPND 0x4000u
#define LS_PND    0x8000u
static int lcd_dma_bad;

static int lcd_dma(const void *out, uint32_t n) {
  uint32_t baud = LS_BAUD, k = 0;
  LS_CON |= LS_CLRPND;
  LS_CON &= ~LS_IN;
  LS_BAUD = DATV_LCD_BAUD;
  LS_ADR = (uint32_t)(uintptr_t)out;
  LS_CNT = n;
  while (!(LS_CON & LS_PND))
    if (++k > 2000000u) break;
  LS_CON |= LS_CLRPND;
  LS_BAUD = baud;
  return k <= 2000000u;
}
#endif

static void draw_strip(int strip_y, const uint8_t *dxt1_256) {
#if DATV_LCD
  int dma = !lcd_dma_bad;
#else
  int dma = 0;
#endif
  dv_dxt1_decode_strip(dxt1_256, strip_px, dma);
  A->px_begin(0, strip_y * 4, DV_W, 4);
#if DATV_LCD
  if (dma && !lcd_dma(strip_px, sizeof strip_px)) {
    lcd_dma_bad = 1;
    A->say("datv lcd dma fail: px_put fallback");
    dma = 0;
    dv_dxt1_decode_strip(dxt1_256, strip_px, 0);
  }
#endif
  if (!dma) A->px_put(strip_px, 4 * DV_W);
  A->px_end();
}

DV_COLD static void clear_screen(void) {
  for (int i = 0; i < 4 * DV_W; i++) strip_px[i] = 0;
  for (int sy = 0; sy < DV_STRIPS; sy++) {
    A->px_begin(0, sy * 4, DV_W, 4);
    A->px_put(strip_px, 4 * DV_W);
    A->px_end();
  }
}

DV_COLD static void status(const char *s) {
  static uint16_t row[DV_W];
  int len = 0;
  while (s[len] && len < DV_W / 6) len++;
  A->px_begin(0, DV_H, DV_W, 8);
  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < DV_W; x++) {
      int c = x / 6, dx = x % 6, gy = y - 2, on = 0;
      if (c < len && dx < 5 && gy >= 0 && gy < 5 && s[c] >= ' ' && s[c] <= '_')
        on = SF_55[s[c] - ' '][gy] >> (4 - dx) & 1;
      row[x] = on ? 0x07FFu : 0x0841u;   /* cyan text on dark bar for DATV */
    }
    A->px_put(row, DV_W);
  }
  A->px_end();
}

DV_COLD static char *put_khz(char *p, uint32_t khz) {
  p = mm_int(p, (int32_t)(khz / 1000u));
  *p++ = '.';
  p = mm_int(p, (int32_t)(khz % 1000u / 100u));
  *p = 0;
  return p;
}

static int stop_asked(void) { return A->poll() != 0 || (A->keys() & 0xFFu) == MM_KEY_EXIT; }

DV_COLD int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  int rc = 0;
  A = api;
  cap = (uint32_t *)(((uintptr_t)ram + 7u) & ~(uintptr_t)7u);
  cap_words = (ram_len - 8u) / 4u;
  if (cap_words > DATV_WORDS) cap_words = DATV_WORDS;
  t2_last = T2_CNT & 0xFFFFu;
#if DATV_CPU_MHZ
  int mhz_now = cpu_clk_set(A, DATV_CPU_MHZ);
#endif
  dv_init_tables();
#if DATV_HW_FFT
  datv_fft_selftest();
  dv_fft512_fn fft_fn = hw_fft_ok ? datv_fft_hw : dv_fft512_sw;
#else
  dv_fft512_fn fft_fn = dv_fft512_sw;
#endif
  b13_open();
  b13_tune(DATV_KHZ - DV_IF_HZ / 1000u);
  ln_start("datv ready");
  ln_kv("khz", (int32_t)DATV_KHZ);
  ln_kv("lo", (int32_t)(DATV_KHZ - DV_IF_HZ / 1000u));
  ln_kv("words", (int32_t)cap_words);
  ln_kv("ram", (int32_t)ram_len);
  ln_kv("hwfft", hw_fft_ok);
#if DATV_CPU_MHZ
  ln_kv("mhz", mhz_now);
#endif
  ln_end();
  for (uint32_t t = A->ms(); A->ms() - t < DATV_WAIT_S * 1000u;)
    if (stop_asked()) break;

  clear_screen();
  status("2410.0 DATV SCAN");
  uint32_t khz = DATV_KHZ;
  uint32_t t_end = A->ms() + DATV_RUN_S * 1000u, t_say = A->ms() + 2000u;
  uint32_t bursts = 0, stf_n = 0, crc_ok = 0, gbad_tot = 0, crc_said = 0;
  uint32_t t_grab = 0, t_dsp = 0, t_draw = 0;
  int32_t last_cfo = 0, last_m = 0;
  int k_prev = 0, hold = 0;
  uint32_t strip_mask = 0;

  while ((int32_t)(A->ms() - t_end) < 0) {
    if (A->poll()) { rc = 1; break; }
    uint32_t key = A->keys();
    int k = (int)(key & 0xFFu);
    if (k != k_prev && k != (int)MM_KEY_NONE) {
      if (k == (int)MM_KEY_EXIT) break;
      if (k == (int)MM_KEY_UP || k == (int)MM_KEY_DOWN) {
        khz += k == (int)MM_KEY_UP ? 100u : (uint32_t)-100;
        b13_tune(khz - DV_IF_HZ / 1000u);
      }
    }
    k_prev = k;
    hold = (key & MM_PTT_A) != 0;
    if (hold) continue;

    uint32_t tb0 = t2_now();
    if (!b13_grab(cap, cap_words)) { rc = -2; break; }
    t_grab += t2_now() - tb0;
    bursts++;

    /* Scan all complete OFDM packets inside this tap burst (1-2 packets per 16,384-word grab) */
    int t_cur = 0;
    while (t_cur <= (int)cap_words - DV_PKT_WORDS + DV_CP_RX) {
      tb0 = t2_now();
      int ok = dv_demod_packet(cap, (int)cap_words, t_cur, fft_buf, fft_fn, &dv_rx);
      t_dsp += t2_now() - tb0;
      if (dv_rx.stf_found) {
        stf_n++;
        last_m = dv_rx.stf_m100;
        gbad_tot += (uint32_t)dv_rx.golay_bad;
      }
      if (ok) {
        crc_ok++;
        last_cfo = dv_rx.cfo_hz;
        strip_mask |= 1u << dv_rx.strip_y;
#if DATV_DUMP
        for (int i = 0; i < DV_PAYLOAD_BYTES; i++) dump_dx[dv_rx.strip_y][i] = dv_rx.pkt[4 + i];
        dump_mask |= 1u << dv_rx.strip_y;
        dump_ms[dv_rx.strip_y] = A->ms();
#endif
        tb0 = t2_now();
        draw_strip(dv_rx.strip_y, dv_rx.pkt + 4);
        t_draw += t2_now() - tb0;
        t_cur = dv_rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else if (dv_rx.stf_found) {
        t_cur = dv_rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else {
        break;
      }
    }

    if ((int32_t)(A->ms() - t_say) >= 0) {
      /* Approximate equivalent full-frame rate (x10) from CRC-clean strips/s / 30 */
      uint32_t dc = crc_ok - crc_said;
      crc_said = crc_ok;
      int32_t f10 = (int32_t)(dc * 5u / DV_STRIPS);  /* (dc / 2 s) / 30 * 10 = dc / 6 */
      int cov = 0;
      for (int s = 0; s < DV_STRIPS; s++) cov += (int)((strip_mask >> s) & 1u);
      strip_mask = 0;
      t_say += 2000u;
      ln_start("datv");
      ln_kv("fps", f10);
      ln_kv("bursts", (int32_t)bursts);
      ln_kv("stf", (int32_t)stf_n);
      ln_kv("crc", (int32_t)crc_ok);
      ln_kv("cov", cov);
      ln_kv("m", last_m);
      ln_kv("cfo", last_cfo);
      ln_kv("gbad", (int32_t)gbad_tot);
      ln_kv("grab", (int32_t)(t_grab * 2133u / 100000u));
      ln_kv("dsp", (int32_t)(t_dsp * 2133u / 100000u));
      ln_kv("draw", (int32_t)(t_draw * 2133u / 100000u));
      t_grab = t_dsp = t_draw = 0;
      ln_end();
#if DATV_PROF
      ln_start("datv prof");
      ln_kv("stf", (int32_t)(dv_prof[0] * 2133u / 100000u));
      ln_kv("fft", (int32_t)(dv_prof[1] * 2133u / 100000u));
      ln_kv("eq", (int32_t)(dv_prof[2] * 2133u / 100000u));
      ln_kv("fec", (int32_t)(dv_prof[3] * 2133u / 100000u));
      for (int i = 0; i < 4; i++) dv_prof[i] = 0;
      ln_end();
#endif
      char st[32], *p = put_khz(st, khz);
      p = mm_put(p, " DV ");
      p = mm_int(p, f10 / 10);
      *p++ = '.';
      p = mm_int(p, f10 % 10);
      p = mm_put(p, " C");
      mm_int(p, (int32_t)dc);
      status(st);
    }
  }
  b13_close();
#if DATV_CPU_MHZ
  cpu_clk_restore(A);
#endif
#if DATV_DUMP
  dump_say();
#endif
  ln_start("datv end");
  ln_kv("rc", rc);
  ln_kv("crc", (int32_t)crc_ok);
  ln_end();
  return rc;
}
