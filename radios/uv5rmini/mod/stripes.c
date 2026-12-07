/* stripes.c: which way the Mini's colour stripes run, asked of the person who looks at it.
 *
 * The UV-21's 5 x 5 capitals (radios/uv21/base/font55.h, drawn by base/text.c) are drawn on the panel's
 * colour stripes: two stripes a font column, so a character is four pixels wide, 32 across
 * this glass instead of 21. That only reads well when the stripes of a pixel lie side by
 * side in the order the text was made for. The Mini's panel is driven turned (MADCTL 0xA8
 * exchanges rows and columns), so its stripes may as well lie above one another, and no
 * read-back can tell: an eye can. Test 1, four samples of the same text:
 *
 *   1  stripes side by side, red left    (the UV-21's text as it is)
 *   2  stripes side by side, blue left
 *   3  stripes above one another, red on top    (the 5 x 7 capitals with their rows on the
 *   4  stripes above one another, blue on top    stripes: a line is 6 pixels instead of 8)
 *
 * The one that is sharp and free of colour fringes names the panel. On Jeff's radio
 * (2026-12-07, his eye and a macro photo): the stripes lie above one another, blue on top;
 * 4 is better than 3, and both are too wide. With the stripes that way the columns are whole
 * pixels, so narrower text takes narrower letters. Test 2 (-D STRIPES_TEST=2), the rows on
 * the stripes blue on top in all three, the same four lines in each:
 *
 *   1  letters three dots wide, 4 pixels a character: 32 a line
 *   2  letters four dots wide, 5 pixels a character: 25 a line
 *   3  the 5 x 7 capitals, 6 pixels a character: 21 a line    (test 1's sample 4)
 *
 * Jeff: "Both 1 and 2 looked good but 1 was still nice and readable": SURF's small text
 * (mod/surf.c) is sample 1. Test 3 (-D STRIPES_TEST=3) asks the same of SURF's level bars: a
 * made-up band three ways, a bin a pixel row (as SURF drew it), two stripes a bin, one stripe
 * a bin. A bar on one stripe has that stripe's colour and no other, so the colour stops
 * saying what a bar is and says where in its row it lies (Jeff: "I'm willing to sacrifice
 * color fidelity to gain resolution").
 *
 * The screen says which keys answer and waits, with no end of its own, for one (test 1: 1 to
 * 4; tests 2 and 3: 1 to 3; 0 when none will do). Then it says "pick N" on the cable, shows the
 * pick for three seconds and returns N. The pick is also left in the last words of the
 * arena, where the same source built with -D STRIPES_PEEK -D MM_KEEP_ARENA finds it later
 * ("peek test T pick N"): the answer keeps when nobody listened on the cable at the press,
 * and asking does not disturb a test that still waits (the image refuses a load while a
 * module runs).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "surf_fonts.h"

#define W 128
#define PICK_MAGIC 0x5354524Bu            /* "STRK" */
#define NO_PICK (-1)
#ifndef STRIPES_TEST
#define STRIPES_TEST 1
#endif

#ifndef STRIPES_PEEK
static const mm_api_t *M;

static const uint8_t *g55(int c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  return SF_55[c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20];
}

/* the plain 5 x 7 capitals, 6 pixels a character */
static void plain(int x, int y, const char *s, uint16_t fg, uint16_t bg) {
  uint16_t row[W];
  int n = 0, r, i;
  while (s[n]) n++;
  if (n > (W - x) / 6) n = (W - x) / 6;
  M->px_begin(x, y, n * 6, 7);
  for (r = 0; r < 7; r++) {
    for (i = 0; i < n * 6; i++) {
      int c = (uint8_t)s[i / 6];
      uint32_t bits = (uint32_t)SF_CAPS[c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20][r] << 1;
      row[i] = (bits >> (5 - i % 6)) & 1u ? fg : bg;
    }
    M->px_put(row, n * 6);
  }
  M->px_end();
}

/* a sample's number, the 10 x 20 digit */
__attribute__((unused)) static void number(int x, int y, int c) {       /* (test 1 only) */
  uint16_t row[10];
  int r, i;
  M->px_begin(x, y, 10, SF_TALL_ROWS);
  for (r = 0; r < SF_TALL_ROWS; r++) {
    uint32_t bits = SF_TALL[c - '0'][r];
    for (i = 0; i < 10; i++) row[i] = (bits >> (9 - i)) & 1u ? 0xFFE0 : 0x0000;
    M->px_put(row, 10);
  }
  M->px_end();
}

/* white on black from the three stripes' filter sums, f[0] the first stripe of the pixel */
static uint16_t stripes_px(const uint8_t *f, int blue_first) {
  uint32_t a = SF_55_GAMMA[f[blue_first ? 2 : 0]], g = SF_55_GAMMA[f[1]], b = SF_55_GAMMA[f[blue_first ? 0 : 2]];
  return (uint16_t)((a * 31u / 255u) << 11 | (g * 63u / 255u) << 5 | (b * 31u / 255u));
}

/* is stripe st of a run lit: 12 stripes a cell, two a dot, five dots (the sixth is the gap) */
static int lit(const uint8_t *rows5, int st) {
  int dot = (st % 12) / 2;
  return dot < 5 && ((rows5[0] >> (4 - dot)) & 1u);
}

/* samples 1 and 2: one line of text, its columns on stripes that lie side by side */
__attribute__((unused)) static void across(int x, int y, const char *s, int blue_first) {   /* (test 1 only) */
  uint16_t row[W];
  int n = 0, w, r, px, k;
  while (s[n]) n++;
  if (n > (W - 1 - x) / 4) n = (W - 1 - x) / 4;
  w = n * 4 + 1;                          /* (the last dot's filter spills one pixel) */
  M->px_begin(x, y, w, 5);
  for (r = 0; r < 5; r++) {
    for (px = 0; px < w; px++) {
      uint8_t f[3];
      for (k = 0; k < 3; k++) {
        int st = 3 * px + k, d, sum = 0;
        for (d = -2; d <= 2; d++) {
          int at = st + d;
          if (at >= 0 && at < n * 12 && lit(&g55((uint8_t)s[at / 12])[r], at)) sum += 3 - (d < 0 ? -d : d);
        }
        f[k] = (uint8_t)sum;
      }
      row[px] = stripes_px(f, blue_first);
    }
    M->px_put(row, w);
  }
  M->px_end();
}

/* One line with its rows on stripes that lie above one another: two stripes a font row, so
   a glyph's seven rows take 4 2/3 pixel rows and a line is 6 pixels (18 stripes: two for the
   filter's spill, fourteen of rows, two more) instead of 8. The columns are whole pixels.
   font 0: the 5 x 7 capitals, 6 pixels a character (test 1's samples 3 and 4); 3: SF_N3,
   4 pixels; 4: SF_N4, 5 pixels. */
static void down(int x, int y, const char *s, int blue_first, int font) {
  uint16_t row[W];
  int cw = font == 3 ? 4 : font == 4 ? 5 : 6, n = 0, w, py, px, k;
  while (s[n]) n++;
  if (n > (W - x) / cw) n = (W - x) / cw;
  w = n * cw;
  M->px_begin(x, y, w, 6);
  for (py = 0; py < 6; py++) {
    for (px = 0; px < w; px++) {
      int c = (uint8_t)s[px / cw], i = c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20;
      const uint8_t *g = font == 3 ? SF_N3[i] : font == 4 ? SF_N4[i] : SF_CAPS[i];
      uint8_t f[3];
      for (k = 0; k < 3; k++) {
        int st = 3 * py + k - 2, d, sum = 0;
        for (d = -2; d <= 2; d++) {
          int at = st + d;
          if (at >= 0 && at < 14 && px % cw < cw - 1 && ((g[at / 2] >> (cw - 2 - px % cw)) & 1u))
            sum += 3 - (d < 0 ? -d : d);
        }
        f[k] = (uint8_t)sum;
      }
      row[px] = stripes_px(f, blue_first);
    }
    M->px_put(row, w);
  }
  M->px_end();
}

#if STRIPES_TEST == 3
/* Test 3: a level bar on one stripe. The same made-up band three ways, each in 30 pixel rows:
   a bin a row (30 bins, SURF's green), two stripes a bin (45), a stripe a bin (90). A bar on
   a stripe has that stripe's colour and no other: the colour says where in the row it is. */
#define PICKS 3
#define ASK "stripes 3: 1-3 the bars to use in SURF, 0 none; waiting for the key"
#define FINE 90
static uint8_t band[FINE];                /* a bar's length at each stripe, from the top */

static void make_band(void) {
  static const uint8_t C[][2] = {
      {5, 100},                                     /* one strong carrier */
      {14, 80}, {16, 70},                           /* two with one stripe between them */
      {25, 75}, {29, 60},                           /* two with three between */
      {40, 30}, {41, 55}, {42, 70}, {43, 74}, {44, 72}, {45, 58}, {46, 34},   /* a wide signal */
      {54, 90}, {58, 84}, {62, 78}, {66, 72}, {70, 66}, {74, 60},             /* every fourth */
      {80, 24}, {84, 18},                           /* weak ones, just over the floor */
  };
  uint32_t s = 2026u;
  unsigned i;
  for (i = 0; i < FINE; i++) {
    s = s * 1103515245u + 12345u;
    band[i] = (uint8_t)(6u + ((s >> 16) & 3u));     /* the floor and its noise */
  }
  for (i = 0; i < sizeof C / sizeof C[0]; i++) band[C[i][0]] = C[i][1];
}

/* 30 rows of bars at (0, y), per stripes a bin: a bin is as long as its strongest stripe */
static void bars(int y, int per) {
  uint16_t row[W];
  int r, x, k;
  M->px_begin(0, y, W, 30);
  for (r = 0; r < 30; r++) {
    uint8_t len[3];
    for (k = 0; k < 3; k++) {
      int st = 3 * r + k, j = st - st % per, e = j + per, m = 0;
      for (; j < e && j < FINE; j++)
        if (band[j] > m) m = band[j];
      len[k] = (uint8_t)m;
    }
    for (x = 0; x < W; x++)
      row[x] = per == 3 ? (x < len[0] ? 0x064Bu : 0u)
                        : (uint16_t)((x < len[0] ? 0x001Fu : 0u) | (x < len[1] ? 0x07E0u : 0u) |
                                     (x < len[2] ? 0xF800u : 0u));
    M->px_put(row, W);
  }
  M->px_end();
}

static void screen(void) {
  static const char *const H[3] = {"1: A BIN A ROW, 30 BINS", "2: TWO STRIPES A BIN, 45 BINS",
                                   "3: ONE STRIPE A BIN, 90 BINS"};
  int b;
  make_band();
  M->fill(0, 0, W, 128, 0x0000);
  down(0, 1, "TEST 3: THE SAME BAND THREE WAYS", 1, 3);
  M->poll();
  down(0, 7, "KEY 1-3: THE ONE TO USE. 0: NONE", 1, 3);
  for (b = 0; b < 3; b++) {
    int y = 14 + 38 * b;
    down(0, y + 1, H[b], 1, 3);
    M->poll();
    bars(y + 8, 3 - b);
    M->poll();
  }
}
#elif STRIPES_TEST == 2
#define PICKS 3
#define ASK "stripes 2: 1-3 the narrowest text that reads well, 0 none; waiting for the key"
static void screen(void) {
  static const char *const T[4] = {"SURF 70CM 440.8500 25K SQL-W 3/9", "THE QUICK BROWN FOX JUMPS OVER A",
                                   "LAZY DOG 0123456789 -107 DBM S9+", "*-POINT #-ENTER DN-DEL EXIT-QUIT"};
  static const char *const H[3] = {"1: 32 LETTERS A LINE", "2: 25 LETTERS A LINE", "3: 21 LETTERS A LINE"};
  static const uint8_t FONT[3] = {3, 4, 0};
  int b, l;
  M->fill(0, 0, W, 128, 0x0000);
  M->fill(0, 0, W, 26, 0x118C);
  plain(1, 1, "TEST 2: THE NARROWEST", 0xFFFF, 0x118C);
  plain(1, 9, "YOU CAN READ? KEY 1-3", 0xFFFF, 0x118C);
  plain(1, 17, "KEY 0: NONE OF THEM", 0xFFFF, 0x118C);
  for (b = 0; b < 3; b++) {
    int y = 28 + 33 * b;
    plain(0, y, H[b], 0xFFE0, 0x0000);
    for (l = 0; l < 4; l++) {
      down(0, y + 9 + 6 * l, T[l], 1, FONT[b]);
      M->poll();
    }
  }
}
#else
#define PICKS 4
#define ASK "stripes: 1-4 the sharpest text, 0 none; waiting for the key"
static void screen(void) {
  static const char *const A[3] = {"THE QUICK BROWN FOX JUMPS", "OVER THE LAZY DOG 0123456789", "440.850 MHZ -107 DBM SQ 3"};
  static const char *const D[3] = {"THE QUICK BROWN FOX", "JUMPS OVER LAZY DOG", "440.850 MHZ -107DBM"};
  int b, l;
  M->fill(0, 0, W, 128, 0x0000);
  M->fill(0, 0, W, 26, 0x118C);
  plain(1, 1, "FONT TEST: WHICH TEXT", 0xFFFF, 0x118C);
  plain(1, 9, "IS SHARPEST? KEY 1-4", 0xFFFF, 0x118C);
  plain(1, 17, "KEY 0: NONE OF THEM", 0xFFFF, 0x118C);
  for (b = 0; b < 4; b++) {
    int y = 28 + 25 * b;
    number(1, y + 3, '1' + b);
    for (l = 0; l < 3; l++) {
      if (b < 2) across(14, y + 2 + 7 * l, A[l], b & 1);
      else down(14, y + 3 + 6 * l, D[l], b & 1, 0);
      M->poll();
    }
  }
}
#endif

/* the key that is down as a pick: 1 to PICKS, 0, or NO_PICK */
static int pick_now(void) {
  int p;
  switch (M->keys() & 0x3FFu) {
  case 0x33: p = 1; break;
  case 0x32: p = 2; break;
  case 0x31: p = 3; break;
  case 0x23: p = 4; break;
  case 0x20: p = 0; break;
  default: p = NO_PICK; break;
  }
  return p <= PICKS ? p : NO_PICK;
}
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  uint32_t *left = (uint32_t *)(void *)(ram + ram_len - 8);   /* the arena's last two words */
  char t[64], *p;
#ifdef STRIPES_PEEK
  int pick = left[0] == PICK_MAGIC && (left[1] & 0xFFu) <= 4 ? (int)(left[1] & 0xFFu) : NO_PICK;
  p = mm_put(t, "peek ");
  if (pick == NO_PICK) {
    p = mm_put(p, "none");
  } else {
    p = mm_int(mm_put(p, "test "), (int)(left[1] >> 8));
    p = mm_int(mm_put(p, " pick "), pick);
  }
  api->say(t);
  return pick;
#else
  int pick = NO_PICK, was = NO_PICK, same = 0;
  uint32_t t0;
  M = api;
  screen();
  api->say(ASK);
  while (pick == NO_PICK) {
    int now;
    if (api->poll()) return -2;           /* the cable asked to stop: no pick */
    api->delay_us(10000);
    now = pick_now();
    same = now == was ? same + 1 : 0;
    was = now;
    if (now != NO_PICK && same >= 3) pick = now;   /* the same key for 40 ms */
  }
  left[1] = (uint32_t)pick | STRIPES_TEST << 8;
  left[0] = PICK_MAGIC;
  p = mm_int(mm_put(t, "pick "), pick);
  api->say(t);
  api->fill(0, 0, W, 26, 0x0400);
  p = mm_put(t, "GOT KEY ");
  *p++ = (char)('0' + pick);
  mm_put(p, ". THANK YOU");
  plain(1, 9, t, 0xFFFF, 0x0400);
  for (t0 = api->ms(); api->ms() - t0 < 3000u;) {
    if (api->poll()) break;
    api->delay_us(10000);
  }
  return pick;
#endif
}
