/* The UV-32 base in C: SURF, the radio's only screen for now. It is the UV-21's SURF
 * (../../uv21/surf/uv21_surf.c, on the shared receive core: c/common/surf_rx1.inc, bk_rx.inc),
 * included here with this radio's layout, as the UV-5R Mini's module includes it with its own.
 * SPDX-License-Identifier: MIT
 *
 * The screen is 240 x 320 and its dots are about half the UV-21's size, so everything is drawn
 * larger: 63 bins of 4 rows each (the UV-21's 63 of 2), the title, the axis's labels and the
 * bottom line in the 6x10 font where the UV-21 uses its 5x5, the frequency and its level in the
 * 10x20. Left to right: the labels, the ticks and the axis, the bars (60 dots at most: SURF keeps
 * a bar's length in 6 bits), a divider, and the history strip, 136 sweeps wide.
 *
 * No frame buffer (16 KB of RAM): every fill, line of text and strip column goes straight to the
 * panel, each a window opened and closed, so the key rows it shares with the panel's data lines
 * are free between any two.
 *
 * poll takes what the cable sent (con.c: '?', command 42) and says it is alive every 10 s, in a
 * line that starts with the banner's first words, so tools/uv21_kdh.py identify knows the radio
 * from that line too. */
#define SURF_LAYOUT
#define SCR_W 240
#define SCR_H 320
#define BH 4                    /* a bin: this many rows */
#define TITLE_H 12              /* the title bar: one line of 6x10 */
#define TITLE_CH 31
#define TITLE_PRE "SURF "
#define FREQ_Y 14               /* the listening frequency and its level, 10x20 */
#define FREQ_H 22
#define FREQ_FONT 2
#define DBX 104                 /* the level, right of the frequency on its line */
#define LBL_FONT 0
#define LBL_UP 3
#define BY 42                   /* the top bin's first row */
#define MSG_Y 306               /* the bottom line, 6x10 */
#define MSG_H 12
#define TUNE_HINT "*-POINT #-ENTER DN-DEL BACK-QUIT"
#define SURF_COLS
#define LX 0                    /* the span's labels: 5 characters of 6x10 */
#define TX0 32                  /* the ticks */
#define AXX 36                  /* the axis line */
#define BX 37                   /* the bars start here */
#define BW 60                   /* and reach BX + BW at most */
#define BEND 99                 /* the divider */
#define HX 101                  /* the history strip: HN columns from here */
#define HN 136
#define CW 3
#include "../../uv21/surf/uv21_surf.c"

#include "base.h"
#include "hw.h"

_Static_assert(HX + HN <= SCR_W && BX + BW < BEND && BY + BH * NV <= MSG_Y, "the layout fits");
_Static_assert(BW < 64, "a bar's length and its caret are kept in 6 bits each");

/* SURF's state and its remembered peaks */
static uint64_t state[(sizeof(sf_t) + 8u * NPM + 7u) / 8u];

static uint32_t t_alive;

static uint32_t ms(void) {                  /* wraps at 2^32 / 10: SURF only ever takes differences */
  static uint32_t last, now, rem;
  uint32_t t = uptime_ticks(), d = t - last + rem;
  last = t;
  while (d >= 10u) {
    d -= 10u;
    now++;
  }
  rem = d;
  return now;
}

static uint16_t fd_read(uint8_t reg) { return bk_read_reg(reg); }
static void fd_write(uint8_t reg, uint16_t v) { bk_write_reg(reg, v); }
static void tune(uint32_t hz, int wide) { bk_tune(hz, wide); }
static void delay(uint32_t us) { delay_us(us); }
static int key(void) { return keys_next(); }

/* the speaker amplifier, and the receive lamp with it */
static void speaker(int on) {
  gpio_set(SPEAKER_AMP, on != 0);
  gpio_set(LAMP_RX, on != 0);
}

static void say(const char *line) {
  int n = 0;
  while (n < 64 && line[n]) con_putc(line[n++]);
  con_nl();
}

static void fill(int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0 || x >= LCD_W || y >= LCD_H) return;   /* (so x + w cannot overflow) */
  int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  int x1 = w < LCD_W - x ? x + w : LCD_W, y1 = h < LCD_H - y ? y + h : LCD_H;
  if (x1 <= x0 || y1 <= y0) return;
  panel_fill(x0, y0, x1 - x0, y1 - y0, c);
}

/* SURF's font 0 (the UV-21's 5x5) is the 6x10 here, its font 1 the 10x20; 2 stays the 10x20 */
static int text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font) {
  return text_draw(x, y, s, fg, bg, font == 0 ? 1 : 2);
}

/* a pixel window only if it fits; pixels and the end only into a window that was opened */
static int px_open;

static void px_begin(int x, int y, int w, int h) {
  px_open = !(x < 0 || y < 0 || w <= 0 || h <= 0 || w > LCD_W - x || h > LCD_H - y);
  if (px_open) panel_window(x, y, w, h);
}

static void px_put(const uint16_t *px, int n) {
  if (px_open && px && n > 0) panel_put(px, n);
}

static void px_end(void) {
  if (px_open) panel_end();
  px_open = 0;
}

static int front_end(int step) {            /* one way to switch the receive paths here */
  (void)step;
  return 1;
}

static int poll(void) {
  wdt_kick();
  con_service();
  uint32_t now = ms();
  if (now - t_alive >= 10000u) {
    t_alive = now;
    con_puts("blowfang uv32 base 1 alive");
    con_kv_hex("s", now / 1000u, 4);
    con_kv_hex("stk", stack_spare(), 4);
    con_kv_dec("bat_adc", adc_read(ADC_BATT));
    con_nl();
  }
  return 0;
}

static void wake(uint32_t hz, int dbm, int floor) {
  con_puts("uv32 wake");
  con_kv_hex("hz", hz, 8);
  con_kv_hex("dbm", (uint32_t)dbm & 0xFFFFu, 4);
  con_kv_hex("floor", (uint32_t)floor & 0xFFFFu, 4);
  con_nl();
}

uint32_t surf_run(uint32_t start_hz) {
  static uint32_t wake_hz = 440850000u;     /* the bench's wake channel, as on the UV-21 and the K6 */
  t_alive = ms();
  px_open = 0;
  uv_api_t api = {fd_read, fd_write, tune, delay, ms, key, speaker, say, fill, text, poll, wake,
                  front_end, px_begin, px_put, px_end, wake_hz, start_hz};
  con_puts("surf ram");
  con_kv_hex("need", uv21_surf_state_size() + 8u * NPM, 4);
  con_kv_hex("room", (uint32_t)sizeof state, 4);
  con_nl();
  uint32_t cen = uv21_surf(&api, state, (uint32_t)sizeof state);
  wake_hz = api.wake_hz;
  return cen;
}
