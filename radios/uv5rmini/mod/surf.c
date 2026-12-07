/* surf.c: band surfing on the UV-5R Mini, as a RAM module. Receive only.
 *
 * This is the UV-21's SURF (radios/uv21/surf/uv21_surf.c: the K6's SURF turned on its side,
 * the frequency axis down the screen with the highest frequency at the top), on the Mini's
 * 128 x 128 glass. Jeff, 2026-12-07: "Since we only have up and down keys, the frequency axis
 * needs to run vertically here." The sweep, the floor, the carets, the jumps, the history
 * strip and every key's meaning are that file's, included below and not copied; what is the
 * Mini's own is here:
 *
 *   The screen. This panel's colour stripes lie above one another, blue on top, then green,
 *   then red (Jeff's eye and his macro photo, 2026-12-07, with mod/stripes.c), so a pixel row
 *   is three rows of stripes, and SURF draws on those:
 *     - A bin is two stripes, not the UV-21's two pixel rows: 127 bins (the UV-21 has 63) in
 *       85 pixel rows, twice the detail along the frequency axis on a smaller glass. A bar
 *       lights its two stripes and nothing else, so a bar's colour no longer says how strong
 *       it is (its length does) but where in its row it lies. Jeff picked this of three
 *       samples and said: "I'm willing to sacrifice color fidelity to gain resolution".
 *     - The history strip has the same 127 bins: a bin's two stripes are as bright as the
 *       signal was strong (his words: "multiply the pixel bin values to produce some degree
 *       of grayscale colors which represent the signal intensity and then can be drawn as a
 *       waterfall on the right"). A wide signal is grey to white; a narrow one takes the
 *       colour of its stripes.
 *     - The small text (the title, the bottom line, the axis's labels) is 32 letters a line
 *       as on the UV-21, by its means turned a quarter: the UV-21's 5 x 5 letters put their
 *       columns on its panel's stripes; here the rows go on the stripes, two a font row, and
 *       the columns are whole pixels: letters three dots wide in a cell of 4 x 6 pixels (his
 *       pick of three widths: "1 was still nice and readable").
 *   The frequency is in the tall digits.
 *
 *   The keys. The keypad's keys do what the UV-21's do (the list at the top of uv21_surf.c).
 *   The Mini has no three side keys but two PTT keys and one side key, and this image cannot
 *   transmit, so down the radio's side: the upper PTT jumps to the next peak up, the lower
 *   PTT is the next band (held: CUSTOM centred here), the side key jumps to the next peak
 *   down. The minus key in the top row is the next band too (where Jeff looked for it,
 *   2026-12-07). UP and DOWN repeat while held; # MENU, minus and the lower PTT have a long
 *   press (1 s).
 *
 *   The receiver. The image's tune (the only way a module may move the chip) takes 30 ms and
 *   switches the audio off each time, so a sweep is slower than the UV-21's (a bin about
 *   35 ms) and the audio is put back after a tune when SURF had it on. A quicker tune for
 *   modules is the image's to give, at its next flash.
 *
 * It runs until the cable asks it to stop (BFMX) or the radio is switched off (built with
 * -D SURF_RUN_S=n, for n seconds), and returns the listening frequency in kHz. Lines on the cable are SURF's own ("surf 70cm 440.850 25k",
 * "sel ...", "wake ...", "end sw=N").
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "surf_fonts.h"

/* ---- the screen: 128 x 128 (uv21_surf.c says what each of these is) ---- */
#define SURF_LAYOUT
#define SCR_H 128
#define BH 1
#define TITLE_H 8
#define TITLE_CH 31
#define TITLE_PRE "SURF "
#define FREQ_Y 9
#define FREQ_H 21
#define FREQ_FONT 2
#define DBX 94
#define LVL_OFF "\ndBm"
#define LVL_ON "\nRX"
#define LBL_FONT 0
#define LBL_UP 3
#define BY 33
#define MSG_Y 120
#define MSG_H 8
#define TUNE_HINT "*-POINT #-ENTER DN-DEL EXIT-QUIT"

/* the bins: two colour stripes each, so three bins in two pixel rows. 127 of them take 254
   stripes, the 85 rows from BY. The scale's two tables for that many bins are from
   tools/surf_lens.py (fit 63 16; its check reads them here): the last bin on the span, bin
   16 on 20 kHz (20.5 at +-5 MHz, 21 at +-10, 19.5 at +-25). */
#define SF_BINS
#define NB 128
#define NV 127
#define C 63
#define KI 16
static const uint16_t LK[] = {39, 165, 246, 323, 420, 491, 560, 665};
static const uint16_t LG[] = {62591, 11597, 6668, 4334, 2742, 2050, 1601, 982};
#define SF_SUB_EVEN             /* (with twice the bins, twice as many are 20 to 40 kHz wide) */
#define BINS_H 85
#define BINY(i) (BY + 2 * (NV - 1 - (i)) / 3)   /* the row of bin i's first stripe */
#define SURF_OWN_ROWS

/* the image's 30 ms tune: a look at the listening frequency and at the wake channel cost a
   sweep more than they do on the UV-21, so they come less often */
#define CHK_MS 400
#define WAKE_MS 2000

#include "../../uv21/surf/uv21_surf.c"

#define WAKE_HZ 440850000u      /* the bench's wake channel, as on the UV-21 and the K6 */
#define SCR_W 128
#define KEY_GAP_MS 8u           /* two scans this far apart and alike: a key's state */
#define LONG_MS 1000u
#define REPEAT_FIRST_MS 400u    /* UP and DOWN held, as the image's own screen repeats them */
#define REPEAT_MS 100u

static const mm_api_t *M;
static uint16_t af47 = 0x6040u; /* register 0x47 as SURF last wrote it */
#if MM_NEED_LEVEL < 2
static uint8_t spk;             /* the speaker as SURF last asked (image 4's tune switches it off) */
#endif

/* ---- the chip ---- */
static uint16_t u_fd_read(uint8_t reg) { return M->fd_read(reg); }

static void u_fd_write(uint8_t reg, uint16_t v) {
  if (reg == 0x47u) af47 = v;
  M->fd_write(reg, v);
}

/* the image's switch sets its own FM audio word: SURF's (AM, DSB) goes back over it */
static void u_speaker(int on) {
#if MM_NEED_LEVEL < 2
  spk = (uint8_t)(on != 0);
#endif
  M->speaker(on);
  if (on) M->fd_write(0x47u, af47);
}

/* Built for image 5 (--level 2): a hop, which writes the frequency alone and leaves the audio
   as it is; SURF waits for the level itself. On image 4 the image's tune, which takes its
   30 ms and leaves the audio off: on again if SURF has it on. */
static void u_tune(uint32_t hz, int wide) {
#if MM_NEED_LEVEL >= 2
  (void)wide;
  M->hop(hz, 0);
#else
  M->tune(hz, wide);
  if (spk) u_speaker(1);
#endif
}

static void u_delay_us(uint32_t us) { M->delay_us(us); }
static uint32_t u_ms(void) { return M->ms(); }
static void u_say(const char *line) { M->say(line); }

/* -D SURF_RUN_S=n: it ends by itself after n seconds (a trial run through tools that wait for
   a module's end, and the simulator's) */
#ifdef SURF_RUN_S
static uint32_t t_start;
static int u_poll(void) { return M->poll() || M->ms() - t_start >= 1000u * (SURF_RUN_S); }
#else
static int u_poll(void) { return M->poll(); }
#endif

static void u_wake(uint32_t hz, int dbm, int floor) { (void)hz, (void)dbm, (void)floor; }
static int u_front_end(int step) { (void)step; return 0; }
static void u_fill(int x, int y, int w, int h, uint16_t c) { M->fill(x, y, w, h, c); }
static void u_px_begin(int x, int y, int w, int h) { M->px_begin(x, y, w, h); }
static void u_px_put(const uint16_t *px, int n) { M->px_put(px, n); }
static void u_px_end(void) { M->px_end(); }

/* ---- the keys ---- */
/* what is down, as SURF's code (uv21_surf.h), 0 for nothing or for more than one thing */
static int key_now(void) {
  static const struct {
    uint8_t code, key;
  } MAP[] = {
      {0x00, 'X'}, {0x01, 'D'}, {0x02, 'U'}, {0x03, 'M'},
      {0x33, '1'}, {0x32, '2'}, {0x31, '3'}, {0x30, '*'},
      {0x23, '4'}, {0x22, '5'}, {0x21, '6'}, {0x20, '0'},
      {0x13, '7'}, {0x12, '8'}, {0x11, '9'}, {0x10, '#'},
      {0xD3, 'V'}, {0xD1, 'W'},
      {0xD2, 'N'},                       /* minus: the next band, as the lower PTT (Jeff's guess) */
      {0xD0, 'B'},                       /* the side key: the next peak down */
  };
  uint32_t k = M->keys(), code = k & 0xFFu, ptt = k & (MM_PTT_A | MM_PTT_B);
  unsigned i;
  if (ptt) {
    if (code != MM_KEY_NONE) return 0;
    return ptt == MM_PTT_A ? 'A' : ptt == MM_PTT_B ? 'N' : 0;   /* peak up; the band */
  }
  for (i = 0; i < sizeof MAP / sizeof MAP[0]; i++)
    if (MAP[i].code == code) return MAP[i].key;
  return 0;
}

static int has_long(int k) { return k == '#' || k == 'M' || k == 'N'; }

/* the next key event: UP and DOWN on the press and while held; a key with a long press on its
   release, or once it has been down LONG_MS (its code | UV_LONG); the others on the press */
static int u_key(void) {
  static uint32_t t_scan, t_down, t_rep;
  static uint8_t seen, held, fired;
  uint32_t now = M->ms();
  int raw, was;
  if (now - t_scan < KEY_GAP_MS) return 0;
  t_scan = now;
  raw = key_now();
  if (raw != seen) {                      /* (once is not yet a state) */
    seen = (uint8_t)raw;
    return 0;
  }
  if (raw == held) {
    if (!held) return 0;
    if (held == 'U' || held == 'D') {
      if ((int32_t)(now - t_rep) < 0) return 0;
      t_rep = now + REPEAT_MS;
      return held;
    }
    if (has_long(held) && !fired && now - t_down >= LONG_MS) {
      fired = 1;
      return held | UV_LONG;
    }
    return 0;
  }
  was = held;
  if (was && raw) raw = 0, seen = 0;      /* (one key straight to another: a release between) */
  held = (uint8_t)raw;
  t_down = now;
  t_rep = now + REPEAT_FIRST_MS;
  if (was && has_long(was) && !fired) {   /* a short press of a key that has a long one */
    fired = 0;
    return was;
  }
  fired = 0;
  return raw && !has_long(raw) ? raw : 0;
}

/* ---- text ---- */
static uint32_t small_row(int c, int r) {
  uint64_t g = SF_SMALL[c >= 0x20 && c < 0x80 ? c - 0x20 : '?' - 0x20];
  uint32_t lo = (uint32_t)g, hi = (uint32_t)(g >> 32);
  int sh = 5 * r;
  uint32_t v = sh < 32 ? lo >> sh : hi >> (sh - 32);
  if (sh < 32 && sh > 27) v |= hi << (32 - sh);
  return (v & 0x1Fu) << 1;
}

static int index_of(const char *set, int c) {
  int i;
  for (i = 0; set[i]; i++)
    if (set[i] == c) return i;
  return -1;
}

/* row r of c's cell in font 1 (6 bits) or 2 (10), the highest bit the left column */
static uint32_t glyph_row(int font, int c, int r) {
  uint32_t s, v = 0;
  int i, col;
  if (font == 1) return small_row(c, r);
  if ((i = index_of(SF_TALL_CHARS, c)) >= 0) {
    r -= SF_TALL_TOP;
    return r >= 0 && r < SF_TALL_ROWS ? SF_TALL[i][r] : 0;
  }
  s = small_row(c, r / 2);                /* the small font doubled, its gap column cut */
  for (col = 0; col < 10; col++) v = v << 1 | ((s >> (5 - col / 2)) & 1u);
  return v;
}

/* n characters in one window at (x, y), every cell whole, cut at the glass's right edge */
static void text_run(int x, int y, const char *s, int n, int font, int cw, int ch, uint16_t fg, uint16_t bg) {
  uint16_t row[SCR_W];
  int w = n * cw, r, i;
  if (x < 0 || y < 0 || x >= SCR_W || y + ch > SCR_H) return;
  if (w > SCR_W - x) w = SCR_W - x;
  if (w <= 0) return;
  M->px_begin(x, y, w, ch);
  for (r = 0; r < ch; r++) {
    uint32_t bits = 0;
    for (i = 0; i < w; i++) {
      if (i % cw == 0) bits = glyph_row(font, (uint8_t)s[i / cw], r);
      row[i] = (bits >> (cw - 1 - i % cw)) & 1u ? fg : bg;
    }
    M->px_put(row, w);
  }
  M->px_end();
}

/* ---- the small text, its rows on the colour stripes ----
   A pixel is three stripes above one another, blue on top, then green, then red. A font row
   is two stripes, so a glyph's seven rows are fourteen stripes, 4 2/3 pixel rows, in a line
   of six pixels (18 stripes: two above the glyph, two below, where the filter spills). Each
   stripe's brightness is the 1-2-3-2-1 sum of the lit stripes around it (the UV-21's filter,
   radios/uv21/base/text.c and font55.h, and its table from the sum to a brightness), which keeps
   the three colours of any neighbourhood in balance: white letters and no colour fringes. */
#define SP_W 4                  /* a character: three dots and a gap */
#define SP_H 6

static void stripe_run(int x, int y, const char *s, int n, uint16_t fg, uint16_t bg) {
  /* five stripes' bits (the top one bit 0) to the filter's sum */
  static const uint8_t sum5[32] = {0, 1, 2, 3, 3, 4, 5, 6, 2, 3, 4, 5, 5, 6, 7, 8,
                                   1, 2, 3, 4, 4, 5, 6, 7, 3, 4, 5, 6, 6, 7, 8, 9};
  uint16_t row[SCR_W], top[10], mid[10], low[10];
  int w = n * SP_W, r, i, k;
  if (x < 0 || y < 0 || x >= SCR_W || y + SP_H > SCR_H) return;
  if (w > SCR_W - x) w = SCR_W - x;
  if (w <= 0) return;
  for (i = 0; i < 10; i++) {    /* each stripe's colour at each sum, between bg and fg */
    int a = SF_55_GAMMA[i];
    int b0 = bg & 31, g0 = (bg >> 5) & 63, r0 = bg >> 11;
    top[i] = (uint16_t)(b0 + ((fg & 31) - b0) * a / 255);
    mid[i] = (uint16_t)((g0 + (((fg >> 5) & 63) - g0) * a / 255) << 5);
    low[i] = (uint16_t)((r0 + ((fg >> 11) - r0) * a / 255) << 11);
  }
  M->px_begin(x, y, w, SP_H);
  for (r = 0; r < SP_H; r++) {
    for (i = 0; i < w; i++) {
      int c = (uint8_t)s[i / SP_W], col = i % SP_W;
      const uint8_t *g;
      uint32_t cov = 0;         /* the column's lit stripes, the line's top stripe bit 2 */
      if (c >= 'a' && c <= 'z') c -= 32;
      g = SF_N3[c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20];
      if (col < 3)
        for (k = 0; k < 7; k++)
          if ((g[k] >> (2 - col)) & 1u) cov |= 3u << (4 + 2 * k);
      cov >>= 3 * r;            /* (bit 2 is now this pixel's blue stripe) */
      row[i] = (uint16_t)(top[sum5[cov & 31u]] | mid[sum5[(cov >> 1) & 31u]] | low[sum5[(cov >> 2) & 31u]]);
    }
    M->px_put(row, w);
  }
  M->px_end();
}

/* uv21_surf.h's text: font 0 the small capitals on the stripes (4 px a character, 6 rows),
   1 the 6 x 10 (a newline starts the next row), 2 the 10 x 20 */
static int u_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font) {
  int cw = font == 1 ? 6 : 10, ch = font == 1 ? 10 : 20, n, most, wide = 0;
  if (font != 1 && font != 2) {
    for (n = 0; s[n] && n < (SCR_W - x) / SP_W; n++) {}
    stripe_run(x, y, s, n, fg, bg);
    return n * SP_W;
  }
  most = (SCR_W - x) / cw;
  while (*s) {
    for (n = 0; s[n] && s[n] != '\n' && n < most; n++) {}
    text_run(x, y, s, n, font, cw, ch, fg, bg);
    if (n * cw > wide) wide = n * cw;
    s += n;
    if (*s != '\n') break;
    s++;
    y += ch + 1;
  }
  return wide;
}

/* ---- the bars and the history strip, two colour stripes a bin ----
   Stripe st of the bins' rows, counted from the top row's blue one, is stripe st % 3 of pixel
   row BY + st / 3 (blue, green, red) and belongs to bin NV - 1 - st / 2: the highest bin is
   at the top. A pixel is put together from the three stripes' bins, which are two bins. */

/* the bin on stripe st (-1: the last row's spare stripe) */
static int st_bin(int st) { return st < 2 * NV ? NV - 1 - st / 2 : -1; }

/* the bars and their carets: a pixel row is drawn again, whole, when a bin on it changed */
static void rows_draw(sf_t *s, const uint8_t *top) {
  static const uint16_t CH[3] = {0x001Fu, 0x07E0u, 0xF800u};
  const uv_api_t *api = s->api;
  uint16_t ns[NV], px[BEND - BX];   /* each bin now: its bar's length | its caret's x << 6 */
  int i, r, k, x;
  for (i = 0; i < NV; i++) {
    int len = heat_q(s, i) != HUNK ? bar_len(s, i) : 0, cx = 0;   /* (not read yet: no bar) */
    if (top[i]) {
      cx = 1 + (int)((uint32_t)top[i] * (BW - CW - 2) / HMAX);
      if (cx < len + 2) cx = len + 2;         /* (it rides on its bar, never inside it) */
      if (cx > BW - CW) cx = BW - CW;
    }
    ns[i] = (uint16_t)((unsigned)len | (unsigned)cx << 6);
  }
  for (r = 0; r < BINS_H; r++) {
    int b[3], same = !s->sdirty;
    for (k = 0; k < 3; k++) {
      b[k] = st_bin(3 * r + k);
      if (b[k] >= 0 && ns[b[k]] != s->srow[b[k]]) same = 0;
    }
    if (same) continue;
    for (x = 0; x < BEND - BX; x++) {
      unsigned c = 0;
      for (k = 0; k < 3; k++) {
        int len, cx;
        if (b[k] < 0) continue;
        len = ns[b[k]] & 63;
        cx = ns[b[k]] >> 6;
        if (x < len || (cx && x >= cx && x < cx + CW)) c |= CH[k];
      }
      px[x] = (uint16_t)c;
    }
    api->px_begin(BX, BY + r, BEND - BX, 1);
    api->px_put(px, BEND - BX);
    api->px_end();
  }
  for (i = 0; i < NV; i++) s->srow[i] = ns[i];
  M->poll();                    /* (the image's watchdog is fed there) */
}

/* the strip (uv21_surf.c says what it keeps and how a column is put on the scale on screen):
   a column a window, each stripe as bright as its bin's level over the floor, 3 dB a step */
static void hist_draw(sf_t *s) {
  static const uint8_t LUM[16] = {2, 5, 8, 11, 14, 17, 20, 22, 24, 26, 27, 28, 29, 30, 31,
                                  0};       /* (none yet: dark) */
  const uv_api_t *api = s->api;
  uint8_t v[NV];
  uint16_t px[BINS_H];
  int c, k, r, j;
  (void)HEAT;                   /* (the UV-21's colours: a stripe has its own) */
  hist_sync(s);
  if (s->sdirty) api->fill(BEND, BY, 1, BINS_H, DIV);
  if (s->hcen != s->cen) s->hcen = s->cen, s->hdirty = 1;
  if (!s->hdirty && !s->sdirty) return;
  s->hdirty = 0;
  for (c = 0; c < HN; c++) {
    k = s->hhead - c;
    if (k < 0) k += HN;
    hist_col(s, k, v);
    for (r = 0; r < BINS_H; r++) {
      unsigned q[3];
      for (j = 0; j < 3; j++) {
        int b = st_bin(3 * r + j);
        q[j] = b < 0 ? 0u : LUM[v[b]];
      }
      px[r] = (uint16_t)(q[0] | (q[1] << 1 | q[1] >> 4) << 5 | q[2] << 11);
    }
    api->px_begin(HX + c, BY, 1, BINS_H);
    api->px_put(px, BINS_H);
    api->px_end();
    if ((c & 7) == 7) M->poll();            /* (a long draw: the image's watchdog is fed there) */
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  uv_api_t u;
  uint32_t hz;
  M = api;
  u.fd_read = u_fd_read;
  u.fd_write = u_fd_write;
  u.tune = u_tune;
  u.delay_us = u_delay_us;
  u.ms = u_ms;
  u.key = u_key;
  u.speaker = u_speaker;
  u.say = u_say;
  u.fill = u_fill;
  u.text = u_text;
  u.poll = u_poll;
  u.wake = u_wake;
  u.front_end = u_front_end;
  u.px_begin = u_px_begin;
  u.px_put = u_px_put;
  u.px_end = u_px_end;
  u.wake_hz = WAKE_HZ;
  u.start_hz = api->rx_hz();
#ifdef SURF_RUN_S
  t_start = api->ms();
#endif
  hz = uv21_surf(&u, ram, ram_len);
  return hz ? (int)(hz / 1000u) : -1;     /* (-1: no room for its state) */
}
