/* ragtime.h: Ragtime broadcast frames for a small sender (mod/chat.c), written fresh from the
 * facts read from Ragtime's protocol notes (Ragtime is MIT); what CHAT sends: docs/uv5rmini-chat.md.
 *
 * A frame is 0xA0 and whole records back to back, at most 255 bytes, no length, no check of
 * its own. A record is: type (1), length of the rest (unsigned LEB128, 1 or 2 bytes), the
 * call sign packed in radix 40, a 3-byte sequence number and 4-byte Unix time (both
 * big-endian), then the body. A Text (0x10) body is a flags byte (bits 0-3 the text's coding:
 * 0 Ragtime's Huffman table 0 (mod/hamtext.h), 15 raw UTF-8) and the text. As Ragtime does,
 * this sender codes the text both ways and sends the shorter, table 0 on a tie; a receiver
 * reads both.
 *
 * No libc, no divide by a variable: builds for the radio and the PC alike.
 * SPDX-License-Identifier: MIT */
#ifndef RAGTIME_H
#define RAGTIME_H
#include <stdint.h>
#include "hamtext.h"

#define RT_FRAME_BYTE 0xA0u
#define RT_FRAME_MAX 255
#define RT_HELLO 0x01u
#define RT_TEXT 0x10u
#define RT_TEXT_RAW 0x0Fu               /* Text flags: coding 15, unaddressed */
#define RT_TEXT_T0 0x00u                /* Text flags: coding 0 (table 0), unaddressed */
#define RT_CALL_MAX 10                  /* characters */
#define RT_SEQ_MAX 0xFFFFFFu

/* radix 40: A-Z 1-26, 0-9 27-36, '/' 37, '-' 38, 0 the end mark */
static inline int rt_c40(int ch) {
  if (ch >= 'a' && ch <= 'z') ch -= 32;
  if (ch >= 'A' && ch <= 'Z') return ch - 'A' + 1;
  if (ch >= '0' && ch <= '9') return ch - '0' + 27;
  if (ch == '/') return 37;
  if (ch == '-') return 38;
  return -1;
}

static inline int rt_c40_char(int v) {
  if (v >= 1 && v <= 26) return 'A' + v - 1;
  if (v >= 27 && v <= 36) return '0' + v - 27;
  if (v == 37) return '/';
  if (v == 38) return '-';
  return 0;
}

/* the packed call sign into out (2 to 8 bytes): its length, or 0 for a call that cannot be
 * packed (empty, longer than 10, or a character outside the set) */
static inline int rt_put_call(uint8_t *out, const char *call) {
  int v[12], n = 0, i, len;
  while (call[n]) {
    if (n >= RT_CALL_MAX || (v[n] = rt_c40(call[n])) < 0) return 0;
    n++;
  }
  if (!n) return 0;
  v[n++] = 0;                           /* the end mark, then end marks to a multiple of three */
  while (n % 3) v[n++] = 0;
  for (i = 0, len = 0; i < n; i += 3) {
    uint32_t g = ((uint32_t)v[i] * 40u + (uint32_t)v[i + 1]) * 40u + (uint32_t)v[i + 2];
    out[len++] = (uint8_t)(g >> 8);
    out[len++] = (uint8_t)g;
  }
  return len;
}

/* a packed call sign at p (up to avail bytes) into call (11 bytes): the bytes it took, or 0 */
static inline int rt_get_call(const uint8_t *p, int avail, char *call) {
  int at = 0, n = 0;
  while (at + 2 <= avail) {
    uint32_t g = (uint32_t)p[at] << 8 | p[at + 1], d[3];
    at += 2;
    if (g >= 64000u) return 0;
    d[2] = g % 40u, g /= 40u;           /* constant divisors: no divide routine needed */
    d[1] = g % 40u, d[0] = g / 40u;
    for (int k = 0; k < 3; k++) {
      if (!d[k]) {
        call[n] = 0;
        return n ? at : 0;
      }
      if (n >= RT_CALL_MAX || !rt_c40_char((int)d[k])) return 0;
      call[n++] = (char)rt_c40_char((int)d[k]);
    }
  }
  return 0;
}

static inline uint8_t *rt_be(uint8_t *p, uint32_t v, int bytes) {
  while (bytes--) *p++ = (uint8_t)(v >> (8 * bytes));
  return p;
}

/* One record into out: type, length, call, seq, time, body. Returns its size, or 0 when it
 * does not fit in room bytes or the call cannot be packed. */
static inline int rt_record(uint8_t *out, int room, int type, const char *call, uint32_t seq, uint32_t time,
                            const uint8_t *body, int body_len) {
  uint8_t pc[8], *p = out;
  int cl = rt_put_call(pc, call), rest;
  if (!cl || body_len < 0) return 0;
  rest = cl + 3 + 4 + body_len;
  if (rest > 0x3FFF || 1 + (rest < 128 ? 1 : 2) + rest > room) return 0;
  *p++ = (uint8_t)type;
  if (rest < 128) {
    *p++ = (uint8_t)rest;
  } else {
    *p++ = (uint8_t)(0x80u | (rest & 0x7F));
    *p++ = (uint8_t)(rest >> 7);
  }
  for (int i = 0; i < cl; i++) *p++ = pc[i];
  p = rt_be(p, seq & RT_SEQ_MAX, 3);
  p = rt_be(p, time, 4);
  for (int i = 0; i < body_len; i++) *p++ = body[i];
  return (int)(p - out);
}

/* A frame for one typed line: [Hello +] Text. seq is the line's item number (1..0xFFFFFF);
 * the Hello, when asked, carries the same number (the newest item's) and says it takes Text
 * only. ht: table 0 to code the text with when that is shorter (0: raw always). Returns the
 * frame's size, or 0 when the line does not fit in one frame. */
static inline int rt_text_frame(uint8_t *f, const char *call, uint32_t seq, uint32_t time, const char *text,
                                int text_len, int hello, const ht_table_t *ht) {
  uint8_t body[RT_FRAME_MAX];
  int n = 1, r, coded = -1;
  if (text_len < 0 || text_len > RT_FRAME_MAX - 16) return 0;
  f[0] = RT_FRAME_BYTE;
  if (hello) {
    static const uint8_t hb[3] = {0, 0, 0x01};   /* version 0, no flags, takes Text/Ack */
    r = rt_record(f + n, RT_FRAME_MAX - n, RT_HELLO, call, seq, time, hb, 3);
    if (!r) return 0;
    n += r;
  }
  if (ht) coded = ht_encode(ht, text, text_len, body + 1, text_len);   /* -1 unless shorter or as long */
  if (coded >= 0) {
    body[0] = RT_TEXT_T0;
  } else {
    body[0] = RT_TEXT_RAW;
    for (int i = 0; i < text_len; i++) body[1 + i] = (uint8_t)text[i];
    coded = text_len;
  }
  r = rt_record(f + n, RT_FRAME_MAX - n, RT_TEXT, call, seq, time, body, 1 + coded);
  if (!r) return 0;
  return n + r;
}

/* ---- reading a frame ---- */
typedef struct {
  int type;
  char call[RT_CALL_MAX + 1];
  uint32_t seq, time;
  const uint8_t *body;
  int body_len;
} rt_rec_t;

/* The next record of frame f (n bytes) from *at (start at 1): 1 with it in r, 0 at the end,
 * -1 for a frame that is not Ragtime's or a record that does not parse (the rest is skipped). */
static inline int rt_next(const uint8_t *f, int n, int *at, rt_rec_t *r) {
  int p = *at, rest, cl;
  if (n < 1 || f[0] != RT_FRAME_BYTE) return -1;
  if (p >= n) return 0;
  if (n - p < 2 || !f[p]) return -1;
  r->type = f[p++];
  rest = f[p] & 0x7F;
  if (f[p++] & 0x80) {
    if (p >= n || (f[p] & 0x80)) return -1;
    rest |= f[p++] << 7;
  }
  if (rest > n - p) return -1;
  cl = rt_get_call(f + p, rest, r->call);
  if (!cl || rest < cl + 7) return -1;
  r->seq = (uint32_t)f[p + cl] << 16 | (uint32_t)f[p + cl + 1] << 8 | f[p + cl + 2];
  r->time = (uint32_t)f[p + cl + 3] << 24 | (uint32_t)f[p + cl + 4] << 16 | (uint32_t)f[p + cl + 5] << 8 |
            f[p + cl + 6];
  r->body = f + p + cl + 7;
  r->body_len = rest - cl - 7;
  *at = p + rest;
  return 1;
}

/* A Text record's words into out (out_max bytes with the NUL): raw and table-0 text decoded
 * (bytes outside printable ASCII shown as '?'), a later table's as "[coded N B]", addressed
 * text with "@CALL " in front. ht: table 0 (0: table-0 text too as "[coded N B]"). Returns the
 * length, or -1 when the record is not a Text. */
static inline int rt_text_words(const rt_rec_t *r, char *out, int out_max, const ht_table_t *ht) {
  int flags, at = 1, n = 0, coding;
  if (r->type != RT_TEXT || r->body_len < 1 || out_max < 16) return -1;
  flags = r->body[0];
  coding = flags & 15;
  if (flags & 0x10) {                   /* addressed: the packed call it is for */
    char to[RT_CALL_MAX + 1];
    int cl = rt_get_call(r->body + 1, r->body_len - 1, to);
    if (!cl) return -1;
    at += cl;
    out[n++] = '@';
    for (int i = 0; to[i] && n < out_max - 2; i++) out[n++] = to[i];
    out[n++] = ' ';
  }
  if (coding == 15 || (coding == 0 && ht)) {
    int start = n;
    if (coding == 15) {
      for (int i = at; i < r->body_len && n < out_max - 1; i++) out[n++] = (char)r->body[i];
    } else {
      int k = ht_decode(ht, r->body + at, r->body_len - at, out + n, out_max - n);
      n += k < 0 ? (int)(out_max - n - 1) : k;
    }
    for (int i = start; i < n; i++)
      if ((unsigned char)out[i] < 0x20 || (unsigned char)out[i] >= 0x7F) out[i] = '?';
  } else {
    static const char tag[] = "[coded ";
    int b = r->body_len - at, d[4], k = 0;
    for (int i = 0; tag[i] && n < out_max - 8; i++) out[n++] = tag[i];
    do d[k++] = b % 10; while ((b /= 10) && k < 4);
    while (k && n < out_max - 4) out[n++] = (char)('0' + d[--k]);
    out[n++] = ' ', out[n++] = 'B', out[n++] = ']';
  }
  out[n] = 0;
  return n;
}

#endif
