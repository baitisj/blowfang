/* The UV-32 base in C: SURF's two fonts here, drawn straight to the panel one window a line (no
 * frame buffer). Font 1 is the 6x10 monospace, font 2 the 10x20, whose table holds only the
 * characters a frequency needs; anything else in font 2 is the 6x10 doubled, its cell cut to 10
 * columns (the glyph's own 5 columns survive whole; the gap after it goes). The glyphs are the
 * UV-21 base's (../../uv21/base/mono_glyphs.h), and so is the way they are drawn
 * (../../uv21/base/text.c, which also has the 5x5 subpixel capitals: too small to read on this
 * panel's finer dots, so they are left out here). SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"
#include "../../uv21/base/mono_glyphs.h"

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
  uint32_t s = small_row(c, r / 2), v = 0;
  for (int col = 0; col < 10; col++) v = v << 1 | (s >> (5 - col / 2) & 1);
  return v;
}

int text_draw(int x, int y, const char *str, uint16_t fg, uint16_t bg, int font) {
  const unsigned char *s = (const unsigned char *)str;
  int n = 0;
  while (n < 64 && s[n]) n++;
  int tall = font == 2, cw = tall ? 10 : 6, ch = tall ? 20 : 10, total = n * cw;
  if (x >= LCD_W || y >= LCD_H || x <= -total || y <= -ch) return total;   /* (nothing on screen) */
  int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  int x1 = x + total < LCD_W ? x + total : LCD_W, y1 = y + ch < LCD_H ? y + ch : LCD_H;
  if (x1 <= x0 || y1 <= y0) return total;
  panel_window(x0, y0, x1 - x0, y1 - y0);
  for (int py = y0; py < y1; py++) {
    for (int ci = 0; ci < n; ci++) {
      int cx0 = x + ci * cw;
      if (cx0 + cw <= x0 || cx0 >= x1) continue;
      uint32_t bits = row_bits(s[ci], tall, py - y);
      for (int col = 0; col < cw; col++) {
        int p = cx0 + col;
        if (p >= x0 && p < x1) {
          uint16_t c = bits >> (cw - 1 - col) & 1 ? fg : bg;
          panel_put(&c, 1);
        }
      }
    }
  }
  panel_end();
  return total;
}
