/* hamtext.h: Ragtime's text table 0 (HamText), for mod/chat.c: a fixed canonical Huffman code
 * over the 95 printable bytes, 42 common phrases, ESC (the next 8 bits are a raw byte) and
 * EMPTY. The coder is written here from the table's rules; the table itself (the 42 phrases
 * and the 139 code lengths) is data copied exactly from Ragtime, under its licence:
 *
 *   MIT License
 *
 *   Copyright (c) 2026 Jeffrey Baitis
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a copy of this
 *   software and associated documentation files (the "Software"), to deal in the Software
 *   without restriction, including without limitation the rights to use, copy, modify, merge,
 *   publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons
 *   to whom the Software is furnished to do so, subject to the following conditions:
 *
 *   The above copyright notice and this permission notice shall be included in all copies or
 *   substantial portions of the Software.
 *
 *   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
 *   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
 *   PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE
 *   FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 *   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 *   DEALINGS IN THE SOFTWARE.
 *
 * Rules: codes are canonical by length (symbols of one length in ascending order), each sent
 * with all its bits inverted, most significant bit first, bytes filled from bit 7; a coded run
 * is padded with zero bits, which decode to nothing (EMPTY is the all-zeros longest code).
 * The encoder is greedy: the longest phrase starting here (ties in table order), else the byte.
 * No libc, no divide: builds for the radio and the PC alike.
 * SPDX-License-Identifier: MIT */
#ifndef HAMTEXT_H
#define HAMTEXT_H
#include <stdint.h>

#define HT_SYMBOLS 139
#define HT_PRINTABLE 95
#define HT_FIRST_PHRASE 95
#define HT_PHRASES 42
#define HT_ESC 137
#define HT_EMPTY 138
#define HT_MAX_BITS 16

static const char *const ht_phrases[HT_PHRASES] = {
    "CQ CQ",
    " the",
    " you",
    " and",
    " to",
    " is",
    " for",
    " your",
    " with",
    " have",
    " here",
    " good",
    " very",
    " nice",
    "thanks",
    "Thanks",
    " name",
    " report",
    " copy",
    " signal",
    " weather",
    " today",
    " tonight",
    " rig",
    " pwr",
    " power",
    "qsy",
    " ant",
    "agn",
    " de",
    " pse",
    "fb",
    "73",
    " antenna",
    "ing",
    "in",
    "nd",
    " on",
    "es",
    "at",
    "tion",
    "re",
};

/* the code length of symbols 0 .. 138; one row a group of ten */
static const uint8_t ht_bits[HT_SYMBOLS] = {
    3, 9, 11, 14, 13, 11, 13, 9, 10, 10,
    13, 12, 6, 8, 6, 10, 6, 7, 8, 8,
    8, 8, 9, 7, 8, 8, 9, 11, 13, 13,
    13, 7, 13, 7, 8, 7, 9, 8, 9, 7,
    8, 8, 9, 8, 8, 8, 8, 8, 7, 8,
    7, 7, 7, 8, 10, 7, 8, 8, 10, 13,
    13, 13, 13, 13, 13, 5, 7, 6, 6, 4,
    6, 6, 6, 5, 12, 7, 5, 6, 5, 4,
    6, 9, 5, 5, 5, 6, 8, 6, 10, 6,
    9, 13, 13, 13, 13, 11, 7, 8, 9, 8,
    7, 8, 10, 10, 10, 8, 10, 10, 10, 10,
    10, 10, 10, 9, 9, 10, 10, 10, 10, 10,
    10, 10, 10, 10, 8, 10, 10, 9, 10, 7,
    7, 7, 8, 7, 7, 10, 7, 12, 14,
};

typedef struct {
  uint16_t count[HT_MAX_BITS + 1];
  uint16_t first[HT_MAX_BITS + 1];
  uint8_t offset[HT_MAX_BITS + 1];
  uint8_t max_bits;
  uint8_t sorted[HT_SYMBOLS];
  uint16_t code[HT_SYMBOLS];            /* as sent: inverted */
} ht_table_t;

static inline void ht_init(ht_table_t *t) {
  uint32_t next = 0;
  int n = 0;
  for (int l = 0; l <= HT_MAX_BITS; l++) t->count[l] = 0;
  t->max_bits = 0;
  for (int s = 0; s < HT_SYMBOLS; s++) {
    t->count[ht_bits[s]]++;
    if (ht_bits[s] > t->max_bits) t->max_bits = ht_bits[s];
  }
  for (int l = 1; l <= t->max_bits; l++) {
    t->offset[l] = (uint8_t)n;
    for (int s = 0; s < HT_SYMBOLS; s++)
      if (ht_bits[s] == l) t->sorted[n++] = (uint8_t)s;
  }
  for (int l = 1; l <= t->max_bits; l++) {
    if (l > 1) next = (next + t->count[l - 1]) << 1;
    t->first[l] = (uint16_t)next;
    for (int i = 0; i < t->count[l]; i++)
      t->code[t->sorted[t->offset[l] + i]] = (uint16_t)(~(next + (uint32_t)i) & ((1u << l) - 1u));
  }
}

static inline int ht_bit(const uint8_t *b, int at) { return (b[at >> 3] >> (7 - (at & 7))) & 1; }

/* coded bytes (n) into text (out, out_max with the NUL): its length; -1 when out is too small
 * (what fitted is kept). Bytes outside printable ASCII come out as they were coded. */
static inline int ht_decode(const ht_table_t *t, const uint8_t *b, int n, char *out, int out_max) {
  int at = 0, end = n * 8, k = 0;
  while (at < end) {
    uint32_t v = 0;
    int sym = -1;
    for (int l = 1; l <= t->max_bits && at < end; l++) {
      int idx;
      v = (v << 1) | (uint32_t)(1 - ht_bit(b, at++));
      idx = (int)v - (int)t->first[l];
      if (idx >= 0 && idx < t->count[l]) {
        sym = t->sorted[t->offset[l] + idx];
        break;
      }
    }
    if (sym < 0 || sym == HT_EMPTY) break;
    if (sym == HT_ESC) {
      int c = 0;
      if (end - at < 8) break;
      for (int i = 0; i < 8; i++) c = c << 1 | ht_bit(b, at++);
      if (k >= out_max - 1) return out[k] = 0, -1;
      out[k++] = (char)c;
    } else if (sym >= HT_FIRST_PHRASE) {
      for (const char *p = ht_phrases[sym - HT_FIRST_PHRASE]; *p; p++) {
        if (k >= out_max - 1) return out[k] = 0, -1;
        out[k++] = *p;
      }
    } else {
      if (k >= out_max - 1) return out[k] = 0, -1;
      out[k++] = (char)(0x20 + sym);
    }
  }
  out[k] = 0;
  return k;
}

static inline void ht_put(uint8_t *b, int *at, uint32_t v, int bits) {
  while (bits--) {
    if ((v >> bits) & 1u) b[*at >> 3] |= (uint8_t)(0x80u >> (*at & 7));
    (*at)++;
  }
}

/* text (n bytes) coded into b (room bytes, zeroed here): the coded length in bytes, or -1 when
 * it does not fit */
static inline int ht_encode(const ht_table_t *t, const char *s, int n, uint8_t *b, int room) {
  int at = 0, i = 0;
  for (int k = 0; k < room; k++) b[k] = 0;
  while (i < n) {
    int best = -1, blen = 0, sym, bits;
    for (int p = 0; p < HT_PHRASES; p++) {           /* the longest phrase here, ties in table order */
      const char *q = ht_phrases[p];
      int m = 0;
      while (q[m] && i + m < n && s[i + m] == q[m]) m++;
      if (!q[m] && m > blen) best = p, blen = m;
    }
    if (best >= 0) {
      sym = HT_FIRST_PHRASE + best;
      i += blen;
    } else {
      int c = (unsigned char)s[i++];
      sym = c >= 0x20 && c < 0x7F ? c - 0x20 : -1;
      if (sym < 0) {                                 /* ESC and the raw byte */
        bits = ht_bits[HT_ESC] + 8;
        if (at + bits > room * 8) return -1;
        ht_put(b, &at, t->code[HT_ESC], ht_bits[HT_ESC]);
        ht_put(b, &at, (uint32_t)c, 8);
        continue;
      }
    }
    bits = ht_bits[sym];
    if (at + bits > room * 8) return -1;
    ht_put(b, &at, t->code[sym], bits);
  }
  return (at + 7) >> 3;
}

#endif
