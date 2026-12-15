/* datv.c: Digital Fast-Scan Amateur TV (DATV-OFDM) receiver on 13 cm for the Baofeng UV-5R Mini
 * (docs/uv5rmini-fstv-plan.md, Section 10). Strictly receive-only: opens the AC695N 2.4 GHz RX
 * chain via mod/bt13_rx.h (TX never switched on), tunes LO 1.500 MHz under the carrier so the
 * 3 MS/s OFDM signal sits at exact bin +128 of the AC695N's 512-pt hardware JL_FFT (0x102000,
 * mod/hw_fft.h), decodes Soft-Decision Chase-2 Golay (24,12) + CRC-16 + 4-color DXT1 128x4
 * strips, and blasts each clean strip to the ST7735S RGB565 LCD via overlapped SPI1 DMA.
 *
 * Build:
 *   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
 *     --level 6 --opt 2 -o datv.m5u
 *
 * Flags:
 *   -D DATV_KHZ=2410000    carrier frequency in kHz
 *   -D DATV_CPU_MHZ=120    CPU speed via mod/cpu_clk.h (0/48/96/120; restored on exit)
 *   -D DATV_RUN_S=60       run duration in seconds
 *   -D DATV_ARM=0          1: arm first (docs/armed-tests.md, mod/arm_mini.h): DATV / ARMED / PRESS UP /
 *                          OR DTMF 1, backlight flashing, up to DATV_ARM_S (1,800 s); the go starts the
 *                          receiver and its "datv ready" line (a job's Pluto send waits for it)
 *   -D DATV_WAIT_S=0       wait after "datv ready" (for Pluto MCW ID)
 *   -D DATV_WORDS=16384    full acquisition burst words (flywheel grabs shrink to 8,576 words)
 *   -D DATV_HW_FFT=1       1: use JL_FFT hardware block (with startup self-test & SW fallback)
 *   -D DATV_FLYWHEEL=1     1: T2 packet+strip flywheel (30-bit todo mask, 8,576-word grabs,
 *                          narrow 448-word STF search, kc +- 1 CFO hint); 0: async full grabs
 *   -D DV_CHASE=1          1: soft-decision Chase-2 Golay rescue (+2..2.5 dB); 0: hard Golay
 *   -D DATV_CHASE_ADAPT=1  1: skip 4,224 dv_crel writes after 8 clean high-SNR packets (saves
 *                          ~0.5 ms/pkt for L=3 / 8.3 fps), auto-re-enabling on any error or low m
 *   -D DATV_FRAME_BUF=1    1: tear-free frame_id staging buffer (7.7 KB, shared with DATV_DUMP);
 *                          blasts complete frames top-to-bottom strictly while the tap is idle
 *                          (PR #517 rule); 0: instant strip-by-strip draw
 *   -D DATV_FRAME_MIN=24   DATV_FRAME_BUF: min strips to flush a partial frame on frame_id change
 *   -D DATV_AFC=1          1: steer the LO onto the carrier (mean CFO of 8 clean packets, Hz
 *                          steps, +-40 kHz at most) and copy, not de-rotate, symbols under 366 Hz
 *                          of CFO (DV_DEROT_MIN 2048); 0: LO fixed, every symbol de-rotated
 *   -D DATV_STREAM=1       1: start the tap and demodulate the burst while it fills (each step
 *                          waits for its samples by Timer 2: grab and demod overlap); 0: grab, then demod
 *   -D DV_DEC2=1           1: half-band filter + halve each symbol to 3 MS/s, 256-point FFT (same
 *                          bins, about half the FFT time); 0: 512-point FFT at 6 MS/s
 *   -D DATV_SPITEST=0      1: the tap-corruption test (needs DATV_STREAM, DATV_LCD_OVERLAP): bursts take
 *                          turns at mode 0 (the LCD idle while the tap runs), 1 (a strip by SPI1 DMA
 *                          during the tap) and 2 (the same bytes by the CPU, SPI1_BUF byte by byte);
 *                          the picture is not drawn; "datv spi mode=M b= stf= crc= m= gbad= tap_us="
 *                          per mode every 2 s. Corrupt in 1 only: the DMAs collide; in 1 and 2: the
 *                          SPI lines couple into the 2.4 GHz front end
 *   -D DATV_LCD=1          1: SPI1 DMA strip draw; 0: A->px_put fallback
 *   -D DATV_LCD_OVERLAP=1  1: overlap 1 KB SPI1 DMA strip draw with next burst demod (0 ms draw)
 *   -D DATV_PROF=1         add "datv prof stf= fft= eq= fec= ltf=" lines: ms of demod per 2 s (Timer 2);
 *                          ltf = the LTF + channel-estimate part of eq, poll = A->poll() + key
 *                          scans, say = the last window's log lines + status
 *   -D DATV_DUMP=1         keep each strip's last clean DXT1 payload (+7.7 KB statics) and say them
 *                          at the end as "datv dx S Q HEX" (strip S, quarter Q: 64 bytes, 128 hex);
 *                          radios/uv5rmini/tools/fstv_lines.py makes PREFIX-datv.png of them
 *   -D DATV_DUMP_FRESH_S=0 DATV_DUMP: say only strips decoded in the last N s (0: every strip)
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
#ifndef DATV_ARM
#define DATV_ARM 0
#endif
#ifndef DATV_ARM_S
#define DATV_ARM_S 1800u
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
#ifndef DATV_FLYWHEEL
#define DATV_FLYWHEEL 1
#endif
#ifndef DATV_CHASE_ADAPT
#define DATV_CHASE_ADAPT 1
#endif
#ifndef DATV_AFC
#define DATV_AFC 1
#endif
#if DATV_AFC && !defined(DV_DEROT_MIN)
#define DV_DEROT_MIN 2048
#endif
#ifndef DATV_STREAM
#define DATV_STREAM 1
#endif
#ifndef DATV_SPITEST
#define DATV_SPITEST 0
#endif
#ifndef DATV_FRAME_BUF
#define DATV_FRAME_BUF (!DATV_SPITEST)
#endif
#if DATV_SPITEST && DATV_FRAME_BUF
#undef DATV_FRAME_BUF
#define DATV_FRAME_BUF 0
#endif
#ifndef DATV_FRAME_MIN
#define DATV_FRAME_MIN 24
#endif
#ifndef DV_DEC2
#define DV_DEC2 1
#endif
#ifndef DATV_LCD
#define DATV_LCD 1
#endif
#ifndef DATV_LCD_OVERLAP
#define DATV_LCD_OVERLAP DATV_LCD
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
/* DATV_FRAME_BUF: a whole frame goes to the panel a strip at a time in the gaps between taps (from a
   second copy of the frame, by SPI1 DMA, kicked from dv_need once the tap is done) instead of in one
   ~27 ms block that stops the tap. 0: the one-block draw (draw_frame_atomic) */
#ifndef DATV_FRAME_SPREAD
#define DATV_FRAME_SPREAD (DATV_FRAME_BUF && DATV_STREAM && DATV_LCD && DATV_LCD_OVERLAP)
#endif

static const mm_api_t *A;
#if DATV_ARM
#include "arm_mini.h"
#endif
#define B13_API A
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* DATV_STREAM runs the tap itself */
#include "bt13_rx.h"
#pragma clang diagnostic pop

#if DATV_AFC
/* b13_tune to lo_khz + off_hz with the fraction to the hertz (f = (N + frac / 2^24) x 24 MHz,
   frac = rem_hz x 2^24 / 24e6 = rem_hz x 32,768 / 46,875); the same steps as b13_tune_in */
static void datv_tune(uint32_t lo_khz, int32_t off_hz) {
  int32_t k = off_hz / 1000, h = off_hz % 1000;
  if (h < 0) h += 1000, k--;
  uint32_t khz = lo_khz + (uint32_t)k;
  uint32_t n = khz / 24000u, rem = (khz % 24000u) * 1000u + (uint32_t)h;
  uint32_t frac = (rem / 46875u) * 32768u + ((rem % 46875u) * 32768u) / 46875u;
  uint32_t b = b13_bank(khz / 1000u);
  B13_WLA(11) = ((b & 0x7Fu) << 22) | 0x6526u;
  B13_WLA(12) = ((n & 0xFFu) << 18) | 0x0377u;
  B13_WLA(13) = frac & 0xFFFFFFu;
  b13_comp(1);
  B13_WLA(9) |= 0x20u;
  B13_WLA(9) &= ~0x80u;
  A->delay_us(15);
  B13_WLA(9) |= 0x80u;
  A->delay_us(150);
  b13_comp(0);
  A->delay_us(2000);
}
#endif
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
#if DATV_STREAM
static void dv_need(int t);
#define DV_NEED(t) dv_need(t)
#endif
#include "datv_core.h"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#include "surf_fonts.h"
#pragma clang diagnostic pop

/* ---- Timer 2 (24 MHz / 512 = 46.875 kHz, 21.33 us/tick = exact 128 tap words/tick) ---- */
#define T2_CNT (*(volatile uint32_t *)0x1E0604u)
static uint32_t t2_hi, t2_last;
static uint32_t t2_now(void) {
  uint32_t c = T2_CNT & 0xFFFFu;
  if (c < t2_last) t2_hi += 0x10000u;
  t2_last = c;
  return t2_hi | c;
}
#if DATV_STREAM
/* The tap fills the burst in real time from its start (T2 Q8 ticks: the tick read just before the
   kick, + 1 tick for that read's floor, + 30 = the measured start latency), 2 Q8 ticks a word. A
   step that needs forward-time samples 0..t-1 waits until the tick count (a floor) says the last
   of them has landed, with 64 more Q8 ticks (32 words) to spare, or until the tap says done */
static uint32_t dv_tap_q8;
static int dv_tap_nw;
static uint32_t dv_need_ticks;
static int dv_lcd_due;
static void dv_tap_done(void);
static void dv_need(int t) {
  if (dv_lcd_due && B13_TAP <= 0xFFFFu) dv_tap_done();
  if (t > dv_tap_nw) t = dv_tap_nw;
  uint32_t due = dv_tap_q8 + 2u * (uint32_t)t + 64u;
  if ((int32_t)((t2_now() << 8) - due) >= 0) return;
  uint32_t t0 = t2_now();
  while ((int32_t)((t2_now() << 8) - due) < 0 && B13_TAP > 0xFFFFu) {}
  dv_need_ticks += t2_now() - t0;
}
#endif
/* 1 OFDM packet = 8,064 tap words = exact 63.000 T2 ticks = 16,128 Q8 ticks */
#define DV_TQ_PKT (63u * 256u)
#define DV_FW_WORDS 8576u                /* 224 lead + 8,064 pkt + 288 rear margin (1.429 ms) */
#define DV_FW_LEAD_Q8 (224u * 2u)        /* 224 tap words = 1.75 T2 ticks before STF */
#define DV_FW_SEARCH 448                 /* narrow STF search window when flywheel locked */

/* ---- Cable logging ---- */
static char ln_buf[240], *lp;
static void ln_start(const char *s) { lp = mm_put(ln_buf, s); }
static void ln_kv(const char *k, int32_t v) {
  *lp++ = ' ';
  lp = mm_put(lp, k);
  *lp++ = '=';
  lp = mm_int(lp, v);
}
/* say_q (level 5 on): the line goes out by DMA while the demod goes on. say holds the caller about
   1 ms a character at 9,600 baud, which was 235 ms of every 2 s window (run e2a) */
static void ln_end(void) { A->say_q(ln_buf); }

static uint32_t *cap;
static uint32_t cap_words;
static int32_t fft_buf[2 * DV_N_RX] __attribute__((aligned(8))); /* 4 KB JL_FFT scratch */
static uint16_t strip_px[4 * DV_W] __attribute__((aligned(4)));  /* 1 KB RGB565 strip buffer */
#if DATV_FRAME_BUF && DATV_LCD && DATV_LCD_OVERLAP
static uint16_t strip_px2[4 * DV_W] __attribute__((aligned(4))); /* 1 KB ping-pong for atomic blit */
#endif
static dv_rx_t dv_rx;
#if DATV_FRAME_BUF || DATV_DUMP
static uint8_t frame_dx[DV_STRIPS][DV_PAYLOAD_BYTES] __attribute__((aligned(4)));  /* 7.7 KB: shared by FRAME_BUF and DUMP */
#endif
#if DATV_FRAME_SPREAD
static uint32_t show_dx[DV_STRIPS][DV_PAYLOAD_BYTES / 4];  /* 7.7 KB: the frame being drawn */
static uint32_t show_mask, show_strips;                    /* its strips still to draw; drawn */
static int show_slot, show_next;
#endif
#if DATV_DUMP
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
      const uint8_t *b = frame_dx[sy] + 64 * q;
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

/* ---- Hardware JL_FFT wrapper + startup self-test against dv_fft_sw ---- */
static int hw_fft_ok;
#if DATV_HW_FFT
static uint32_t hw_fft_cfg;

static void datv_fft_hw(int32_t *buf) {
  if (hw_fft_ok) {
    if (hwfft_run(hw_fft_cfg, buf, buf) == 0) return;
    hw_fft_ok = 0;
    A->say("datv fft hw lost: sw fallback");
  }
  dv_fft_sw(buf);
}

DV_COLD static void datv_fft_selftest(void) {
  dv_init_tables();
  hw_fft_cfg = hwfft_config(DV_N_FFT, DV_LOG2_FFT, 1, 0, 0);
  for (int n = 0; n < DV_N_FFT; n++) {
    uint32_t a = ((uint32_t)n * 37u * (1024u / DV_N_FFT)) & 1023u;
    fft_buf[2 * n] = dv_cos1024(a) >> 5;
    fft_buf[2 * n + 1] = dv_sin1024(a) >> 5;
  }
  dv_fft_sw(fft_buf);
  int32_t sw_re = fft_buf[2 * 37];
  for (int n = 0; n < DV_N_FFT; n++) {
    uint32_t a = ((uint32_t)n * 37u * (1024u / DV_N_FFT)) & 1023u;
    fft_buf[2 * n] = dv_cos1024(a) >> 5;
    fft_buf[2 * n + 1] = dv_sin1024(a) >> 5;
  }
  uint32_t t0 = t2_now();
  int rc = hwfft_run(hw_fft_cfg, fft_buf, fft_buf);
  uint32_t dt_tk = t2_now() - t0;
  int best = 0;
  int32_t best_m = -1;
  if (!rc) {
    for (int k = 0; k < DV_N_FFT; k++) {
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

/* ---- SPI1 DMA LCD strip draw (sync or overlapped with demod; NEVER while tap runs: run z1a) ---- */
#if DATV_LCD
#define LS_CON  (*(volatile uint32_t *)0x1E1D00u)
#define LS_BAUD (*(volatile uint32_t *)0x1E1D04u)
#define LS_ADR  (*(volatile uint32_t *)0x1E1D0Cu)
#define LS_CNT  (*(volatile uint32_t *)0x1E1D10u)
#define LS_IN     0x1000u
#define LS_CLRPND 0x4000u
#define LS_PND    0x8000u
static int lcd_dma_bad;

#if DATV_LCD_OVERLAP
static int lcd_as_active;
static uint32_t lcd_as_baud;
#if !DATV_FRAME_BUF
static int pend_strip = -1;
static uint8_t pend_dx[DV_PAYLOAD_BYTES];
#endif

static void lcd_async_finish(void) {
  if (!lcd_as_active) return;
  uint32_t k = 0;
  while (!(LS_CON & LS_PND))
    if (++k > 2000000u) break;
  LS_CON |= LS_CLRPND;
  LS_BAUD = lcd_as_baud;
  A->px_end();
  lcd_as_active = 0;
  if (k > 2000000u) {
    lcd_dma_bad = 1;
    A->say("datv lcd dma fail: px_put fallback");
  }
}

static void lcd_async_kick_buf(int strip_y, uint16_t *px, const uint8_t *dxt1_256) {
  if (lcd_dma_bad) {
    lcd_async_finish();
    dv_dxt1_decode_strip(dxt1_256, px, 0);
    A->px_begin(0, strip_y * 4, DV_W, 4);
    A->px_put(px, 4 * DV_W);
    A->px_end();
    return;
  }
  /* Decode into px while the previous strip's SPI1 DMA is still clocking out of the other buffer */
  dv_dxt1_decode_strip(dxt1_256, px, 1);
  lcd_async_finish();
  A->px_begin(0, strip_y * 4, DV_W, 4);
  lcd_as_baud = LS_BAUD;
  LS_CON |= LS_CLRPND;
  LS_CON &= ~LS_IN;
  LS_BAUD = DATV_LCD_BAUD;
  LS_ADR = (uint32_t)(uintptr_t)px;
  LS_CNT = sizeof strip_px;
  lcd_as_active = 1;
}

#if !DATV_FRAME_BUF
static void lcd_async_kick(int strip_y, const uint8_t *dxt1_256) {
  lcd_async_finish();
  lcd_async_kick_buf(strip_y, strip_px, dxt1_256);
}
#endif
#if DATV_STREAM
/* The tap is done: the last clean strip's DMA may start (its DXT1 decode counts as dsp) */
static void dv_tap_done(void) {
  dv_lcd_due = 0;
#if DATV_FRAME_SPREAD
  if (!show_mask) return;
  if (lcd_as_active && !(LS_CON & LS_PND)) {   /* the last strip is still going out: next call */
    dv_lcd_due = 1;
    return;
  }
  /* One strip a burst, the sweep's next one (top to bottom, wrapping): it is out long before the
     next tap, and 30 bursts draw a frame at about the rate whole frames come in */
  int sy = show_next;
  while (!((show_mask >> sy) & 1u)) sy = sy + 1 < DV_STRIPS ? sy + 1 : 0;
  show_mask &= ~(1u << sy);
  show_next = sy + 1 < DV_STRIPS ? sy + 1 : 0;
  lcd_async_kick_buf(sy, show_slot ? strip_px2 : strip_px, (const uint8_t *)show_dx[sy]);
  show_slot ^= 1;
  show_strips++;
#elif !DATV_FRAME_BUF
  if (pend_strip < 0) return;
  lcd_async_kick(pend_strip, pend_dx);
  pend_strip = -1;
#endif
}
#endif
#if DATV_SPITEST
#define LS_BUF (*(volatile uint32_t *)0x1E1D08u)
/* mode 2: strip_px's 1,024 bytes to the panel by the CPU at the DMA's baud (the same SPI1 lines and
   clock, no DMA) */
static void spi_cpu_strip(int strip_y) {
  A->px_begin(0, strip_y * 4, DV_W, 4);
  uint32_t baud = LS_BAUD;
  LS_CON |= LS_CLRPND;
  LS_CON &= ~LS_IN;
  LS_BAUD = DATV_LCD_BAUD;
  const uint8_t *b = (const uint8_t *)strip_px;
  for (uint32_t i = 0; i < sizeof strip_px; i++) {
    LS_BUF = b[i];
    uint32_t k = 0;
    while (!(LS_CON & LS_PND))
      if (++k > 20000u) break;
    LS_CON |= LS_CLRPND;
  }
  LS_BAUD = baud;
  A->px_end();
}
#endif
#else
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
#endif

#if DATV_STREAM && !(DATV_LCD && DATV_LCD_OVERLAP)
static void dv_tap_done(void) { dv_lcd_due = 0; }
#endif
#if !(DATV_LCD && DATV_LCD_OVERLAP)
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
#endif

#if DATV_FRAME_BUF
#if !DATV_FRAME_SPREAD
/* Blast staged frame strips top-to-bottom strictly while the 2.4 GHz tap is idle (PR #517 rule).
   With SPI1 DMA overlap, ping-pongs strip_px/strip_px2 so CPU DXT1 decode hides behind SPI DMA. */
static void draw_frame_atomic(uint32_t mask) {
#if DATV_LCD && DATV_LCD_OVERLAP
  int slot = 0;
  for (int sy = 0; sy < DV_STRIPS; sy++) {
    if (!((mask >> sy) & 1u)) continue;
    lcd_async_kick_buf(sy, slot ? strip_px2 : strip_px, frame_dx[sy]);
    slot ^= 1;
  }
  lcd_async_finish();
#else
  for (int sy = 0; sy < DV_STRIPS; sy++) {
    if (!((mask >> sy) & 1u)) continue;
    draw_strip(sy, frame_dx[sy]);
  }
#endif
}

#endif

#if DATV_FRAME_SPREAD
/* A finished frame: its strips to the drawing copy. The sweep goes on from where it is (a strip it has
   not reached yet shows the newer frame), and the panel gets them from dv_tap_done, a strip a burst,
   only while the tap is idle */
static void show_frame(uint32_t mask) {
  for (int sy = 0; sy < DV_STRIPS; sy++) {
    if (!((mask >> sy) & 1u)) continue;
    const uint32_t *src = (const uint32_t *)frame_dx[sy];
    for (int i = 0; i < DV_PAYLOAD_BYTES / 4; i++) show_dx[sy][i] = src[i];
  }
  show_mask |= mask;
  dv_lcd_due = 1;
  if (B13_TAP <= 0xFFFFu) dv_tap_done();
}
#endif

static int dv_popcnt30(uint32_t m) {
  int c = 0;
  for (int s = 0; s < DV_STRIPS; s++) c += (int)((m >> s) & 1u);
  return c;
}
#endif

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
#if DATV_ARM
  {
    arm_t a;
    arm_cfg_t c;
    c.name = "DATV";
    c.wait_s = DATV_ARM_S;
    c.hz = 440850000u;
    c.dtmf = 1;
    c.clear_dbm = 0;
    c.cue = 0;
    c.cable_out = 0;
    arm_init(&a, api);
    if (arm_go(&a, &c) == ARM_NO) return -3;      /* nothing of the test has run */
  }
#endif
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
  dv_fft512_fn fft_fn = hw_fft_ok ? datv_fft_hw : dv_fft_sw;
#else
  dv_fft512_fn fft_fn = dv_fft_sw;
#endif
  b13_open();
  b13_tune(DATV_KHZ - DV_IF_HZ / 1000u);
  ln_start("datv ready");
  ln_kv("khz", (int32_t)DATV_KHZ);
  ln_kv("lo", (int32_t)(DATV_KHZ - DV_IF_HZ / 1000u));
  ln_kv("words", (int32_t)cap_words);
  ln_kv("ram", (int32_t)ram_len);
  ln_kv("hwfft", hw_fft_ok);
  ln_kv("fw", DATV_FLYWHEEL);
  ln_kv("chase", DV_CHASE);
  ln_kv("cadapt", DV_CHASE && DATV_CHASE_ADAPT);
  ln_kv("fbuf", DATV_FRAME_BUF);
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
  uint32_t bursts = 0, stf_n = 0, crc_ok = 0, gbad_tot = 0, ch_tot = 0, crc_said = 0;
  uint32_t fw_hits = 0, fw_fb = 0;
  uint32_t t_wait = 0, t_grab = 0, t_dsp = 0, t_draw = 0;
#if DATV_SPITEST
  uint32_t sp_b[3] = {0, 0, 0}, sp_stf[3] = {0, 0, 0}, sp_crc[3] = {0, 0, 0};
  uint32_t sp_m[3] = {0, 0, 0}, sp_gbad[3] = {0, 0, 0}, sp_tap[3] = {0, 0, 0};
  int sp_mode = 0;
  for (int i = 0; i < DV_PAYLOAD_BYTES; i++) pend_dx[i] = (uint8_t)(i & 3 ? 0x55 : 0xF8);
#endif
#if DATV_PROF
  uint32_t t_poll = 0, t_say2 = 0;
#endif
  int32_t last_cfo = 0, last_m = 0;
  int32_t last_hb[3] = {0, 0, 0};
  int k_prev = 0, hold = 0;
  uint32_t loops = 0;
#if DATV_STREAM
  uint32_t key_due = 0;
#endif
#if DATV_AFC
  int32_t afc_hz = 0, afc_sum = 0, afc_n = 0;   /* LO offset now; CFO sum of clean packets */
#endif
#if DV_CHASE && DATV_CHASE_ADAPT
  int clean_streak = 0;
#endif
#if DATV_FRAME_BUF
  const uint32_t all_strips = (1u << DV_STRIPS) - 1u;
  uint32_t stg_mask = 0, frames_drawn = 0, frames_said = 0;
  int stg_fid = -1, shown_fid = -1, short_fids = 0;
#endif
  uint32_t strip_mask = 0;
  /* T2 packet & 30-strip flywheel state */
  uint32_t phi_frame = 0, per_pkt = DV_TQ_PKT, last_pkt_t = 0;
#if DATV_FLYWHEEL
  uint32_t todo = (1u << DV_STRIPS) - 1u;
#endif
  int have_phi = 0, fw_miss = 0;
  dv_hint_t cfo_hint = {0, 0, 0};

  while ((int32_t)(A->ms() - t_end) < 0) {
#if DATV_PROF
    uint32_t tp0 = t2_now();
#endif
    /* With DATV_STREAM the cable poll and key scan run in the tap's first wait (the STF window's
       samples), and what they ask for is done once the tap is over; else here */
#if DATV_STREAM
    /* The key scan stays out of the tap: inside it, every scanned burst was ruined (run h4a). One
       is due every 4th burst; the flywheel does it in its wait for the next packet when that wait
       is long enough, so it costs the loop nothing; else here, at the latest 4 bursts late */
    if ((loops++ & 3u) == 0u) key_due++;
    int pk_stop = 0, pk_scan = 0;
    uint32_t pk_key = 0;
    if (hold || key_due > 4u || (key_due && !(have_phi && cap_words >= DV_FW_WORDS))) {
      pk_scan = 1;
      pk_key = A->keys();
      key_due = 0;
    }
    if (hold) pk_stop = A->poll();
#else
    int pk_stop = A->poll();
    int pk_scan = (loops++ & 3u) == 0u;
    uint32_t pk_key = pk_scan ? A->keys() : 0u;
#endif
#if DATV_PROF
    t_poll += t2_now() - tp0;
#endif
    /* A key scan costs about 0.54 ms (a tenth of a packet's demod): every 4th burst (well under
       the image's own 100 ms scan) is often enough for EXIT, UP/DOWN and PTT */
#define DV_KEYS_APPLY()                                                                          \
    if (pk_stop) { rc = 1; break; }                                                              \
    if (pk_scan) {                                                                               \
      uint32_t key = pk_key;                                                                     \
      int k = (int)(key & 0xFFu);                                                                \
      if (k != k_prev && k != (int)MM_KEY_NONE) {                                                \
        if (k == (int)MM_KEY_EXIT) break;                                                        \
        if (k == (int)MM_KEY_UP || k == (int)MM_KEY_DOWN) {                                      \
          khz += k == (int)MM_KEY_UP ? 100u : (uint32_t)-100;                                    \
          b13_tune(khz - DV_IF_HZ / 1000u);                                                      \
          DV_KEYS_RETUNE_RESET();                                                                \
          have_phi = 0;                                                                          \
          cfo_hint.have_kc = 0;                                                                  \
        }                                                                                        \
      }                                                                                          \
      k_prev = k;                                                                                \
      hold = (key & MM_PTT_A) != 0;                                                              \
    }
#if DATV_AFC && DV_CHASE && DATV_CHASE_ADAPT
#define DV_KEYS_RETUNE_RESET() (afc_hz = afc_sum = afc_n = 0, clean_streak = 0, cfo_hint.skip_rel = 0)
#elif DATV_AFC
#define DV_KEYS_RETUNE_RESET() (afc_hz = afc_sum = afc_n = 0)
#elif DV_CHASE && DATV_CHASE_ADAPT
#define DV_KEYS_RETUNE_RESET() (clean_streak = 0, cfo_hint.skip_rel = 0)
#else
#define DV_KEYS_RETUNE_RESET() ((void)0)
#endif
#if DATV_STREAM
    if (hold) {
      DV_KEYS_APPLY()
      continue;
    }
#else
    DV_KEYS_APPLY()
    if (hold) continue;
#endif

    uint32_t bw = cap_words;
    int use_fw = 0;
#if DATV_FLYWHEEL
    if (have_phi && cap_words >= DV_FW_WORDS) {
      uint32_t now = t2_now() << 8;
      uint32_t per_frame = (uint32_t)DV_STRIPS * per_pkt;
      int32_t min_lead = 2 * 256;
      int32_t best_a = 0x7FFFFFFF;
      uint32_t target = now + (uint32_t)min_lead;
      if (!todo) todo = (1u << DV_STRIPS) - 1u;
      for (int s = 0; s < DV_STRIPS; s++) {
        if (!((todo >> s) & 1u)) continue;
        uint32_t tg = phi_frame + (uint32_t)s * per_pkt - DV_FW_LEAD_Q8;
        int32_t a = (int32_t)(tg - now);
        while (a < min_lead) a += (int32_t)per_frame, tg += per_frame;
        while (a >= (int32_t)per_frame + min_lead) a -= (int32_t)per_frame, tg -= per_frame;
        if (a < best_a) best_a = a, target = tg;
      }
      if (best_a > 6 * (int32_t)per_pkt) {
        /* Remaining todo strip is >8 ms away: grab the next packet boundary on air instead of idling */
        uint32_t tg = phi_frame - DV_FW_LEAD_Q8;
        int32_t a = (int32_t)(tg - now) % (int32_t)per_pkt;
        while (a < min_lead) a += (int32_t)per_pkt;
        target = now + (uint32_t)a;
      }
#if DATV_STREAM
      if (key_due && (int32_t)(target - (t2_now() << 8)) >= 32 * 256) {
#if DATV_PROF
        uint32_t tk0 = t2_now();
#endif
        pk_scan = 1;
        pk_key = A->keys();
        key_due = 0;
#if DATV_PROF
        t_poll += t2_now() - tk0;
#endif
      }
#endif
      uint32_t tw0 = t2_now();
      while ((int32_t)((t2_now() << 8) - target) < 0) {}
      t_wait += t2_now() - tw0;
      bw = DV_FW_WORDS;
      use_fw = 1;
    }
#endif

    uint32_t ts = t2_now();
#if DATV_STREAM
    /* Start the tap and demodulate behind it (dv_need) */
#if DATV_FRAME_SPREAD
    if (lcd_as_active) {                 /* never SPI1 traffic during the tap (z1a) */
      uint32_t tf0 = t2_now();
      lcd_async_finish();
      t_draw += t2_now() - tf0;
    }
    dv_lcd_due = show_mask != 0u;
#endif
    B13_DST = (uint32_t)(uintptr_t)cap;
    B13_TAP = (bw << 16) | 1u;
    dv_tap_q8 = (ts << 8) + 256u + 30u;
    dv_tap_nw = (int)bw;
    {
#if DATV_PROF
      uint32_t tq0 = t2_now();
#endif
      pk_stop = A->poll();
#if DATV_PROF
      t_poll += t2_now() - tq0;
#endif
    }
#if DATV_SPITEST
    /* the test's SPI traffic during the tap, then the tap's whole length (T2 ticks, a floor) */
    sp_mode = (int)(bursts % 3u);
    if (sp_mode == 1) lcd_async_kick(15, pend_dx);
    else if (sp_mode == 2) {
      dv_dxt1_decode_strip(pend_dx, strip_px, 1);
      spi_cpu_strip(15);
    }
    while (B13_TAP > 0xFFFFu) {}
    sp_tap[sp_mode] += t2_now() - ts;
    lcd_async_finish();
    sp_b[sp_mode]++;
#endif
#else
    if (!b13_grab(cap, bw)) { rc = -2; break; }
    t_grab += t2_now() - ts;
#endif
    bursts++;

    /* Kick overlapped SPI1 DMA of previous CRC-clean strip right after grab completes (with
       DATV_STREAM, dv_need kicks it once the tap is done: any SPI1 traffic to the panel during the
       tap, by DMA or by the CPU, couples into the 2.4 GHz front end and ruins it, runs e7a, z1a) */
#if !DATV_FRAME_BUF && DATV_LCD && DATV_LCD_OVERLAP && DATV_STREAM
    dv_lcd_due = pend_strip >= 0;
#elif !DATV_FRAME_BUF && DATV_LCD && DATV_LCD_OVERLAP
    if (pend_strip >= 0) {
      uint32_t td0 = t2_now();
      lcd_async_kick(pend_strip, pend_dx);
      t_draw += t2_now() - td0;
      pend_strip = -1;
    }
#endif

    int t_cur = 0;
    int t_stop = use_fw ? DV_FW_SEARCH : 0;
    int got_any_stf = 0;
    while (t_cur <= (int)bw - DV_PKT_WORDS + DV_CP_RX) {
      uint32_t tb0 = t2_now();
#if DATV_STREAM
      uint32_t nt0 = dv_need_ticks;
#endif
      int ok = dv_demod_packet_ex(cap, (int)bw, t_cur, t_stop, &cfo_hint, fft_buf, fft_fn, &dv_rx);
      t_dsp += t2_now() - tb0;
#if DATV_STREAM
      t_dsp -= dv_need_ticks - nt0;      /* waits for the tap are grab time */
      t_grab += dv_need_ticks - nt0;
#endif
#if DATV_SPITEST
      if (dv_rx.stf_found) sp_stf[sp_mode]++, sp_m[sp_mode] += (uint32_t)dv_rx.stf_m100,
                           sp_gbad[sp_mode] += (uint32_t)dv_rx.golay_bad;
      if (ok) sp_crc[sp_mode]++;
#endif
      if (dv_rx.stf_found) {
        got_any_stf = 1;
        stf_n++;
        last_m = dv_rx.stf_m100;
        gbad_tot += (uint32_t)dv_rx.golay_bad;
        ch_tot += (uint32_t)dv_rx.chase_ok;
        last_hb[0] = dv_rx.h_band[0];
        last_hb[1] = dv_rx.h_band[1];
        last_hb[2] = dv_rx.h_band[2];
        if (use_fw) fw_hits++;
      }
      if (ok) {
        crc_ok++;
        last_cfo = dv_rx.cfo_hz;
#if DATV_AFC
        afc_sum += dv_rx.cfo_hz;
        afc_n++;
#endif
        cfo_hint.kc = dv_rx.k_cfo;
        cfo_hint.have_kc = 1;
#if DV_CHASE && DATV_CHASE_ADAPT
        if (dv_rx.golay_bad == 0 && dv_rx.chase_ok == 0 && dv_rx.stf_m100 >= 75) {
          if (++clean_streak >= 8) cfo_hint.skip_rel = 1;
        } else {
          clean_streak = 0;
          cfo_hint.skip_rel = 0;
        }
#endif
        strip_mask |= 1u << dv_rx.strip_y;
#if DATV_FLYWHEEL
        todo &= ~(1u << dv_rx.strip_y);
#endif
        /* Update T2 packet & frame flywheel phase (+30 Q8 ticks = measured tap start latency) */
        uint32_t t_pkt = (ts << 8) + 30u + 2u * (uint32_t)(dv_rx.stf_pos - 32);
        if (have_phi) {
          int32_t d = (int32_t)(t_pkt - last_pkt_t);
          int32_t np = (d + (int32_t)per_pkt / 2) / (int32_t)per_pkt;
          if (np >= 4 && np <= 256) {
            int32_t pn = d / np;
            if (pn > (int32_t)DV_TQ_PKT - 64 && pn < (int32_t)DV_TQ_PKT + 64)
              per_pkt = (uint32_t)((int32_t)per_pkt + (pn - (int32_t)per_pkt) / 4);
          }
        }
        phi_frame = t_pkt - (uint32_t)dv_rx.strip_y * per_pkt;
        last_pkt_t = t_pkt;
        have_phi = 1;
        fw_miss = 0;
#if DATV_FRAME_BUF
        {
          int fid = (int)dv_rx.frame_id, sy = (int)dv_rx.strip_y;
          if (fid != stg_fid) {
            if (stg_fid >= 0 && stg_fid != shown_fid) {
              if (dv_popcnt30(stg_mask) >= DATV_FRAME_MIN) {
                /* Flush completed/near-complete frame BEFORE overwriting frame_dx[sy] (tap idle) */
#if DATV_FRAME_SPREAD
                show_frame(stg_mask);
#else
#if DATV_STREAM
                {
                  uint32_t tg0 = t2_now();
                  while (B13_TAP > 0xFFFFu) {}
                  t_grab += t2_now() - tg0;
                }
#endif
                uint32_t td0 = t2_now();
                draw_frame_atomic(stg_mask);
                t_draw += t2_now() - td0;
#endif
                frames_drawn++;
                shown_fid = stg_fid;
                short_fids = 0;
                stg_fid = fid;
                stg_mask = 0;
#if DATV_FLYWHEEL
                todo = all_strips;
#endif
              } else if (++short_fids < 2) {
                /* Drop tiny startup partial and lock onto the new frame_id cleanly */
                stg_fid = fid;
                stg_mask = 0;
#if DATV_FLYWHEEL
                todo = all_strips;
#endif
              } else {
                /* Fast-changing frame_id (Pluto --hold 0): keep accumulating until all 30 strips */
                stg_fid = fid;
              }
            } else {
              stg_fid = fid;
              stg_mask = 0;
              short_fids = 0;
#if DATV_FLYWHEEL
              todo = all_strips;
#endif
            }
          }
          for (int i = 0; i < DV_PAYLOAD_BYTES; i++) frame_dx[sy][i] = dv_rx.pkt[4 + i];
#if DATV_DUMP
          dump_mask |= 1u << sy;
          dump_ms[sy] = A->ms();
#endif
          stg_mask |= 1u << sy;
#if DATV_FLYWHEEL
          todo &= ~(1u << sy);
#endif
          if (stg_mask == all_strips) {
#if DATV_FRAME_SPREAD
            show_frame(all_strips);
#else
#if DATV_STREAM
            {
              uint32_t tg0 = t2_now();
              while (B13_TAP > 0xFFFFu) {}
              t_grab += t2_now() - tg0;
            }
#endif
            uint32_t td0 = t2_now();
            draw_frame_atomic(all_strips);
            t_draw += t2_now() - td0;
#endif
            frames_drawn++;
            shown_fid = stg_fid;
            stg_mask = 0;
            short_fids = 0;
#if DATV_FLYWHEEL
            todo = all_strips;
#endif
          }
        }
#else
#if DATV_DUMP
        for (int i = 0; i < DV_PAYLOAD_BYTES; i++) frame_dx[dv_rx.strip_y][i] = dv_rx.pkt[4 + i];
        dump_mask |= 1u << dv_rx.strip_y;
        dump_ms[dv_rx.strip_y] = A->ms();
#endif
#if DATV_LCD && DATV_LCD_OVERLAP
        if (pend_strip >= 0) {
          uint32_t td0 = t2_now();
#if DATV_STREAM
          while (B13_TAP > 0xFFFFu) {}
          dv_lcd_due = 0;
#endif
          lcd_async_kick(pend_strip, pend_dx);
          t_draw += t2_now() - td0;
        }
        pend_strip = dv_rx.strip_y;
        for (int i = 0; i < DV_PAYLOAD_BYTES; i++) pend_dx[i] = dv_rx.pkt[4 + i];
#else
        {
          uint32_t td0 = t2_now();
          draw_strip(dv_rx.strip_y, dv_rx.pkt + 4);
          t_draw += t2_now() - td0;
        }
#endif
#endif
        if (use_fw) break;
        t_cur = dv_rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else if (dv_rx.stf_found) {
#if DV_CHASE && DATV_CHASE_ADAPT
        clean_streak = 0;
        cfo_hint.skip_rel = 0;
#endif
        if (have_phi) {
          uint32_t t_pkt = (ts << 8) + 30u + 2u * (uint32_t)(dv_rx.stf_pos - 32);
          int32_t err = (int32_t)(t_pkt - phi_frame) % (int32_t)per_pkt;
          if (err > (int32_t)per_pkt / 2) err -= (int32_t)per_pkt;
          else if (err < -(int32_t)per_pkt / 2) err += (int32_t)per_pkt;
          phi_frame += (uint32_t)(err / 2);
          fw_miss = 0;
        }
        if (use_fw) break;
        t_cur = dv_rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else {
        break;
      }
    }
#if DATV_STREAM
    /* The tap's end (before a retune, the LCD's DMA, A->poll or the next grab) */
    {
      uint32_t tg0 = t2_now();
      uint32_t spin = 0;
      while (B13_TAP > 0xFFFFu && ++spin < 2000000u) {}
      t_grab += t2_now() - tg0;
      if (B13_TAP > 0xFFFFu) { rc = -2; break; }
    }
    DV_KEYS_APPLY()
#endif
    if (use_fw && !got_any_stf) {
#if DV_CHASE && DATV_CHASE_ADAPT
      clean_streak = 0;
      cfo_hint.skip_rel = 0;
#endif
      fw_fb++;
      if (++fw_miss >= 3) {
        have_phi = 0;
        cfo_hint.have_kc = 0;
        fw_miss = 0;
      }
    }
#if DATV_AFC
    /* The carrier sits cfo_hz above where the LO puts it: move the LO up as much (the tap's
       timing, and so the flywheel, does not care; a step of a bin or more drops the kc hint) */
    if (afc_n >= 8) {
      int32_t step = afc_sum / afc_n;
      afc_sum = afc_n = 0;
      if (step > 150 || step < -150) {
        afc_hz += step;
        if (afc_hz > 40000) afc_hz = 40000;
        if (afc_hz < -40000) afc_hz = -40000;
        datv_tune(khz - DV_IF_HZ / 1000u, afc_hz);
        if (step > 8000 || step < -8000) cfo_hint.have_kc = 0;
      }
    }
#endif

#if !DATV_FRAME_BUF && DATV_SPITEST
    pend_strip = -1;                     /* the test draws only its own strip */
#endif
    /* Strictly finish overlapped SPI1 DMA before A->poll(), status(), or next grab */
#if DATV_LCD && DATV_LCD_OVERLAP
    {
      uint32_t td0 = t2_now();
      lcd_async_finish();
      t_draw += t2_now() - td0;
    }
#endif

#if DATV_PROF
    uint32_t ts0 = t2_now();
#endif
    if ((int32_t)(A->ms() - t_say) >= 0) {
      uint32_t dc = crc_ok - crc_said;
      crc_said = crc_ok;
      int32_t f10 = (int32_t)(dc * 5u / DV_STRIPS);  /* (dc / 2 s) / 30 * 10 = dc / 6 */
      int cov = 0;
      for (int s = 0; s < DV_STRIPS; s++) cov += (int)((strip_mask >> s) & 1u);
      strip_mask = 0;
      t_say += 2000u;
      ln_start("datv");
      ln_kv("fps", f10);
#if DATV_FRAME_BUF
      ln_kv("frm", (int32_t)(frames_drawn - frames_said));
      frames_said = frames_drawn;
#if DATV_FRAME_SPREAD
      ln_kv("shw", (int32_t)show_strips);
      show_strips = 0;
#endif
#endif
      ln_kv("bursts", (int32_t)bursts);
      ln_kv("stf", (int32_t)stf_n);
      ln_kv("crc", (int32_t)crc_ok);
      ln_kv("cov", cov);
      ln_kv("m", last_m);
      ln_kv("cfo", last_cfo);
#if DATV_AFC
      ln_kv("afc", afc_hz);
#endif
      ln_kv("gbad", (int32_t)gbad_tot);
      ln_kv("ch", (int32_t)ch_tot);
      ln_kv("fw", (int32_t)fw_hits);
      ln_kv("fb", (int32_t)fw_fb);
      lp = mm_put(lp, " hb=");
      lp = mm_int(lp, last_hb[0]);
      *lp++ = '/';
      lp = mm_int(lp, last_hb[1]);
      *lp++ = '/';
      lp = mm_int(lp, last_hb[2]);
      ln_kv("wait", (int32_t)(t_wait * 2133u / 100000u));
      ln_kv("grab", (int32_t)(t_grab * 2133u / 100000u));
      ln_kv("dsp", (int32_t)(t_dsp * 2133u / 100000u));
      ln_kv("draw", (int32_t)(t_draw * 2133u / 100000u));
      t_wait = t_grab = t_dsp = t_draw = 0;
      ln_end();
#if DATV_SPITEST
      for (int md = 0; md < 3; md++) {
        ln_start("datv spi");
        ln_kv("mode", md);
        ln_kv("b", (int32_t)sp_b[md]);
        ln_kv("stf", (int32_t)sp_stf[md]);
        ln_kv("crc", (int32_t)sp_crc[md]);
        ln_kv("m", sp_stf[md] ? (int32_t)(sp_m[md] / sp_stf[md]) : 0);
        ln_kv("gbad", (int32_t)sp_gbad[md]);
        ln_kv("tap_us", sp_b[md] ? (int32_t)(sp_tap[md] * 2133u / 100u / sp_b[md]) : 0);
        ln_end();
        sp_b[md] = sp_stf[md] = sp_crc[md] = sp_m[md] = sp_gbad[md] = sp_tap[md] = 0;
      }
#endif
#if DATV_PROF
      ln_start("datv prof");
      ln_kv("stf", (int32_t)(dv_prof[0] * 2133u / 100000u));
      ln_kv("fft", (int32_t)(dv_prof[1] * 2133u / 100000u));
      ln_kv("eq", (int32_t)(dv_prof[2] * 2133u / 100000u));
      ln_kv("fec", (int32_t)(dv_prof[3] * 2133u / 100000u));
      ln_kv("ltf", (int32_t)(dv_prof[4] * 2133u / 100000u));   /* the LTF + channel part of eq */
      ln_kv("poll", (int32_t)(t_poll * 2133u / 100000u));       /* A->poll() + key scans */
      ln_kv("say", (int32_t)(t_say2 * 2133u / 100000u));        /* last window's lines + status */
      t_poll = t_say2 = 0;
      for (int i = 0; i < 5; i++) dv_prof[i] = 0;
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
#if DATV_PROF
    t_say2 += t2_now() - ts0;
#endif
  }
#if DATV_LCD && DATV_LCD_OVERLAP
#if !DATV_FRAME_BUF
  if (pend_strip >= 0) lcd_async_kick(pend_strip, pend_dx);
#endif
  lcd_async_finish();
#endif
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
