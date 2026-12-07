/* The UV-21 Pro base in C: SURF's three fonts, drawn straight to the panel one window a line
 * (no frame buffer: 16 KB of RAM). SPDX-License-Identifier: MIT
 *
 * Font 0: 5x5 capitals on the panel's subpixels ("5x5 RGB2", Jeff's choice of 2026-11-23). The
 * panel's stripes run R, G, B left to right and each font column takes two stripes, so a cell
 * (five columns and a gap) is four pixels wide; a 1-2-3-2-1 filter over the stripes, through a
 * gamma table, keeps the colour fringes down. A line is six rows: five of glyph, one gap.
 * Fonts 1 and 2: 6x10 and 10x20 monospace (mono_glyphs.h); font 2 keeps only TUNE's digits and
 * draws anything else as font 1 doubled.
 *
 * The same pixels as the Rust port's ui/font55.rs and ui/mono.rs (this project's own code),
 * which sim/uv21/equiv.py compares pixel by pixel on the panel. */
#include "base.h"
#include "hw.h"
#include "mono_glyphs.h"

#define SW LCD_W
#define SH LCD_H

static void px(uint16_t c) { panel_put(&c, 1); }

/* ---- font 0 ---- */

static const uint8_t gamma9[10] = {0, 94, 129, 155, 176, 195, 212, 228, 242, 255};

/* ' ' to '_'; five rows top down, bit 4 the leftmost column; '?' for what the font lacks */
#define Q {0x0e, 0x11, 0x06, 0x00, 0x04}
static const uint8_t glyph55[64][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x04, 0x04, 0x04, 0x00, 0x04}, Q,
    {0x0a, 0x1f, 0x0a, 0x1f, 0x0a}, Q, {0x11, 0x02, 0x04, 0x08, 0x11}, Q,
    {0x04, 0x04, 0x00, 0x00, 0x00}, {0x02, 0x04, 0x04, 0x04, 0x02}, {0x08, 0x04, 0x04, 0x04, 0x08},
    {0x00, 0x15, 0x0e, 0x15, 0x00}, {0x00, 0x04, 0x0e, 0x04, 0x00}, {0x00, 0x00, 0x00, 0x04, 0x08},
    {0x00, 0x00, 0x0e, 0x00, 0x00}, {0x00, 0x00, 0x00, 0x00, 0x04}, {0x01, 0x02, 0x04, 0x08, 0x10},
    {0x0e, 0x13, 0x15, 0x19, 0x0e}, {0x04, 0x0c, 0x04, 0x04, 0x0e}, {0x1e, 0x01, 0x0e, 0x10, 0x1f},
    {0x1e, 0x01, 0x0e, 0x01, 0x1e}, {0x12, 0x12, 0x1f, 0x02, 0x02}, {0x1f, 0x10, 0x1e, 0x01, 0x1e},
    {0x0e, 0x10, 0x1e, 0x11, 0x0e}, {0x1f, 0x01, 0x02, 0x04, 0x04}, {0x0e, 0x11, 0x0e, 0x11, 0x0e},
    {0x0e, 0x11, 0x0f, 0x01, 0x0e}, {0x00, 0x04, 0x00, 0x04, 0x00}, Q,
    {0x02, 0x04, 0x08, 0x04, 0x02}, {0x00, 0x0e, 0x00, 0x0e, 0x00}, {0x08, 0x04, 0x02, 0x04, 0x08},
    Q, Q,
    {0x0e, 0x11, 0x1f, 0x11, 0x11}, {0x1e, 0x11, 0x1e, 0x11, 0x1e}, {0x0f, 0x10, 0x10, 0x10, 0x0f},
    {0x1e, 0x11, 0x11, 0x11, 0x1e}, {0x1f, 0x10, 0x1e, 0x10, 0x1f}, {0x1f, 0x10, 0x1e, 0x10, 0x10},
    {0x0f, 0x10, 0x13, 0x11, 0x0e}, {0x11, 0x11, 0x1f, 0x11, 0x11}, {0x1f, 0x04, 0x04, 0x04, 0x1f},
    {0x1f, 0x02, 0x02, 0x12, 0x0c}, {0x11, 0x12, 0x1c, 0x12, 0x11}, {0x10, 0x10, 0x10, 0x10, 0x1f},
    {0x11, 0x1b, 0x15, 0x11, 0x11}, {0x11, 0x19, 0x15, 0x13, 0x11}, {0x0e, 0x11, 0x11, 0x11, 0x0e},
    {0x1e, 0x11, 0x1e, 0x10, 0x10}, {0x0e, 0x11, 0x15, 0x12, 0x0d}, {0x1e, 0x11, 0x1e, 0x12, 0x11},
    {0x0f, 0x10, 0x0e, 0x01, 0x1e}, {0x1f, 0x04, 0x04, 0x04, 0x04}, {0x11, 0x11, 0x11, 0x11, 0x0e},
    {0x11, 0x11, 0x11, 0x0a, 0x04}, {0x11, 0x11, 0x15, 0x1b, 0x11}, {0x11, 0x0a, 0x04, 0x0a, 0x11},
    {0x11, 0x0a, 0x04, 0x04, 0x04}, {0x1f, 0x02, 0x04, 0x08, 0x1f}, Q, Q, Q, Q,
    {0x00, 0x00, 0x00, 0x00, 0x1f},
};

static const uint8_t *g55(unsigned c) {
  if (c >= 'a' && c <= 'z') c -= 32;
  return glyph55[c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20];
}

static int mix(int bg, int fg, int v) { return bg + (fg - bg) * v / 255; }

#define COV_BITS (SW * 3 + 4)
static uint8_t cov[(COV_BITS + 7) / 8];

static void pack_cov(const unsigned char *s, int n, int r) {
  for (unsigned i = 0; i < sizeof cov; i++) cov[i] = 0;
  for (int k = 0; k < n; k++) {
    uint32_t bits = g55(s[k])[r];
    for (int col = 0; col < 5; col++) {
      if (bits & (0x10u >> col)) {
        int st = (k * 6 + col) * 2 + 2;
        if (st + 1 < COV_BITS) {
          cov[st >> 3] |= (uint8_t)(1u << (st & 7));
          cov[(st + 1) >> 3] |= (uint8_t)(1u << ((st + 1) & 7));
        }
      }
    }
  }
}

static int bit(int i) { return i >= 0 && i < COV_BITS ? cov[i >> 3] >> (i & 7) & 1 : 0; }

static int len64(const char *s) {
  int n = 0;
  while (n < 64 && s[n]) n++;
  return n;
}

static int font55(int x, int y, const unsigned char *s, int n, uint16_t fg, uint16_t bg) {
  int w = n * 4 + 1;
  if (n == 0 || x >= SW) return 0;
  if (x < -w) return w;                   /* (all of it left of the screen; and SW - x fits) */
  if (w > SW - x) w = SW - x;
  if (y >= SH || y <= -6) return w;
  int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  int x1 = x + w < SW ? x + w : SW, y1 = y + 6 < SH ? y + 6 : SH;
  if (x1 <= x0 || y1 <= y0) return w;
  int skip = x < 0 ? -x / 4 : 0;          /* characters wholly left of the screen: the coverage is
                                             the screen's width, from the first one still on it */
  s += skip, n -= skip, x += 4 * skip;
  int fr = fg >> 11 & 31, fgc = fg >> 5 & 63, fb = fg & 31;
  int br = bg >> 11 & 31, bgc = bg >> 5 & 63, bb = bg & 31;
  panel_window(x0, y0, x1 - x0, y1 - y0);
  for (int py = y0; py < y1; py++) {
    int r = py - y;
    if (r >= 5) {
      for (int i = x0; i < x1; i++) px(bg);
      continue;
    }
    pack_cov(s, n, r);
    for (int pxx = x0; pxx < x1; pxx++) {
      int base = 3 * (pxx - x) + 2, f[3];
      for (int k = 0; k < 3; k++) {
        int i = base + k;
        f[k] = bit(i - 2) + 2 * bit(i - 1) + 3 * bit(i) + 2 * bit(i + 1) + bit(i + 2);
      }
      uint32_t r5 = (uint8_t)mix(br, fr, gamma9[f[0]]), g6 = (uint8_t)mix(bgc, fgc, gamma9[f[1]]),
               b5 = (uint8_t)mix(bb, fb, gamma9[f[2]]);
      px((uint16_t)(r5 << 11 | g6 << 5 | b5));
    }
  }
  panel_end();
  return w;
}

/* ---- fonts 1 and 2 ---- */

static uint32_t small_row(unsigned c, int r) {
  uint32_t i = c >= 0x20 && c < 0x80 ? c - 0x20 : '?' - 0x20;
  uint32_t lo = (uint32_t)mono_small[i], hi = (uint32_t)(mono_small[i] >> 32), sh = 5u * (uint32_t)r;
  uint32_t v = sh >= 32u ? hi >> (sh - 32u) : sh ? lo >> sh | hi << (32u - sh) : lo;   /* (no 64-bit shift helper) */
  return (v & 0x1Fu) << 1;
}

static uint32_t row_bits(unsigned c, int tall, int r) {
  if (!tall) return small_row(c, r);
  for (int i = 0; i < 14; i++) {
    if ((unsigned char)mono_tall_chars[i] == c) {
      int k = r - MONO_TALL_TOP;
      return k >= 0 && k < 14 ? mono_tall[i][k] : 0;
    }
  }
  uint32_t s = small_row(c, r / 2), v = 0;          /* font 1 doubled, cut to 10 columns */
  for (int col = 0; col < 10; col++) v = v << 1 | (s >> (5 - col / 2) & 1);
  return v;
}

static int mono(int x, int y, const unsigned char *s, int n, uint16_t fg, uint16_t bg, int font) {
  int tall = font == 2, cw = tall ? 10 : 6, ch = tall ? 20 : 10, total = n * cw;
  if (x >= SW || y >= SH || x <= -total || y <= -ch) return total;   /* (nothing on screen) */
  int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  int x1 = x + total < SW ? x + total : SW, y1 = y + ch < SH ? y + ch : SH;
  if (x1 <= x0 || y1 <= y0) return total;
  panel_window(x0, y0, x1 - x0, y1 - y0);
  for (int py = y0; py < y1; py++) {
    for (int ci = 0; ci < n; ci++) {
      int cx0 = x + ci * cw;
      if (cx0 + cw <= x0 || cx0 >= x1) continue;
      uint32_t bits = row_bits(s[ci], tall, py - y);
      for (int col = 0; col < cw; col++) {
        int p = cx0 + col;
        if (p >= x0 && p < x1) px(bits >> (cw - 1 - col) & 1 ? fg : bg);
      }
    }
  }
  panel_end();
  return total;
}

int text_draw(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font) {
  int n = len64(s);
  if (font == 0) return font55(x, y, (const unsigned char *)s, n, fg, bg);
  return mono(x, y, (const unsigned char *)s, n, fg, bg, font);
}
