/* chat_host.c: the PC's test of mod/chat_core.h (the keyboard chat module's radio-free part).
 *
 *   cc -std=c99 -Wall -Wextra -I radios/uv5rmini/mod -o /tmp/chat_host radios/uv5rmini/mod/host/chat_host.c
 *   /tmp/chat_host            (prints "chat_host: N checks PASS", exits 1 on the first failure)
 *
 * Checks the line editor, the gears' limits, boot reports into keys, the keypad's multi-tap,
 * pieces: cut, put back in every order with copies, frames interleaved, stale ones dropped;
 * and mod/ragtime.h against Ragtime's own worked example (docs/uv5rmini-chat.md).
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../chat_core.h"
#include "../ragtime.h"

static int checks;
#define CHECK(c)                                                         \
  do {                                                                   \
    checks++;                                                            \
    if (!(c)) {                                                          \
      fprintf(stderr, "chat_host: FAIL line %d: %s\n", __LINE__, #c);   \
      exit(1);                                                           \
    }                                                                    \
  } while (0)

static void type(chat_t *c, const char *s) {
  while (*s) chat_key(c, (unsigned char)*s++);
}

static void editor(void) {
  chat_t c;
  char out[CHAT_MAX + 1];
  chat_init(&c);
  CHECK(chat_key(&c, CK_ENTER) == CA_NONE);         /* nothing to send */
  type(&c, "helo");
  CHECK(chat_key(&c, CK_LEFT) == CA_DRAW);
  CHECK(chat_key(&c, 'l') == CA_DRAW);
  CHECK(strcmp(c.line, "hello") == 0 && c.cur == 4);
  chat_key(&c, CK_END);
  type(&c, " world");
  chat_key(&c, CK_HOME);
  CHECK(chat_key(&c, CK_DEL) == CA_DRAW);
  CHECK(strcmp(c.line, "ello world") == 0 && c.cur == 0);
  CHECK(chat_key(&c, CK_BS) == CA_NONE);            /* at the start */
  chat_key(&c, CK_END);
  chat_key(&c, CK_BS);
  CHECK(strcmp(c.line, "ello worl") == 0 && c.len == 9 && c.cur == 9);
  CHECK(chat_key(&c, CK_DEL) == CA_NONE);           /* at the end */
  CHECK(chat_key(&c, CK_ENTER) == CA_SEND);
  CHECK(chat_take(&c, out) == 9 && strcmp(out, "ello worl") == 0 && c.len == 0 && c.cur == 0);
  for (int i = 0; i < CHAT_MAX + 5; i++) chat_key(&c, 'x');
  CHECK(c.len == CHAT_MAX && (int)strlen(c.line) == CHAT_MAX);
  CHECK(chat_key(&c, CK_ESC) == CA_DRAW && c.len == 0 && c.line[0] == 0);
  CHECK(chat_key(&c, CK_QUIT) == CA_QUIT);
}

static void gears(void) {
  chat_t c;
  chat_init(&c);
  CHECK(c.gear == CHAT_GEAR_DEFAULT);
  CHECK(chat_gears[c.gear].baud == 2400);
  CHECK(chat_key(&c, CK_DOWN) == CA_GEAR && chat_gears[c.gear].baud == 1200);
  CHECK(chat_key(&c, CK_DOWN) == CA_NONE && c.gear == 0);
  while (chat_key(&c, CK_UP) == CA_GEAR) {}
  CHECK(c.gear == CHAT_GEAR_TOP);
  for (int g = 0; g < CHAT_GEARS; g++) {             /* REG_72 = baud x 10.32444, rounded */
    long want = (chat_gears[g].baud * 258111l + 12500l) / 25000l;
    if (want > 65535) want = 65535;
    CHECK(labs(want - chat_gears[g].reg72) <= 6);      /* (6347: the register's end, 0xFFFF) */
    CHECK(chat_gears[g].pkts >= 1 && chat_gears[g].pkts <= 15);
  }
}

static void hid(void) {
  chat_t c;
  int ev[8], n;
  uint8_t r0[8] = {0}, ra[8] = {0, 0, 0x04, 0, 0, 0, 0, 0}, rab[8] = {0x02, 0, 0x04, 0x05, 0, 0, 0, 0};
  uint8_t rent[8] = {0, 0, 0x28, 0, 0, 0, 0, 0}, rup[8] = {0, 0, 0x52, 0, 0, 0, 0, 0};
  uint8_t rq[8] = {0x01, 0, 0x14, 0, 0, 0, 0, 0}, rerr[8] = {0, 0, 1, 1, 1, 1, 1, 1};
  chat_init(&c);
  n = chat_hid(&c, ra, ev, 8);
  CHECK(n == 1 && ev[0] == 'a');
  n = chat_hid(&c, ra, ev, 8);                       /* still held: nothing new */
  CHECK(n == 0);
  n = chat_hid(&c, rab, ev, 8);                      /* shift, and b joins: only B is new */
  CHECK(n == 1 && ev[0] == 'B');
  CHECK(chat_hid(&c, r0, ev, 8) == 0);
  CHECK(chat_hid(&c, rent, ev, 8) == 1 && ev[0] == CK_ENTER);
  CHECK(chat_hid(&c, rup, ev, 8) == 1 && ev[0] == CK_UP);
  CHECK(chat_hid(&c, rq, ev, 8) == 1 && ev[0] == CK_QUIT);
  CHECK(chat_hid(&c, rerr, ev, 8) == 0);             /* rollover error */
  CHECK(chat_hid_usage(0x1E, 0) == '1' && chat_hid_usage(0x1E, 0x20) == '!');
  CHECK(chat_hid_usage(0x2C, 0) == ' ' && chat_hid_usage(0x38, 0x02) == '?');
  CHECK(chat_hid_usage(0x37, 0) == '.' && chat_hid_usage(0x2D, 0x02) == '_');
  CHECK(chat_hid_usage(0x51, 0) == CK_DOWN && chat_hid_usage(0x2A, 0) == CK_BS);
  CHECK(chat_hid_key(0x04, 0) == CK_NONE && chat_hid_key(0x14, 0x01) == CK_QUIT && chat_hid_key(0x28, 0) == CK_ENTER);
}

static void pad(void) {
  chat_t c;
  int ev[4], n;
  chat_init(&c);
  /* "hi": 4 twice (h), then 4 three times later (i) */
  n = chat_pad(&c, 0x23, 0, 1000, ev, 4);
  CHECK(n == 1 && ev[0] == 'g');
  for (int i = 0; i < n; i++) chat_key(&c, ev[i]);
  n = chat_pad(&c, 0x23, 0, 1300, ev, 4);
  CHECK(n == 2 && ev[0] == CK_BS && ev[1] == 'h');
  for (int i = 0; i < n; i++) chat_key(&c, ev[i]);
  n = chat_pad(&c, 0x23, 0, 3000, ev, 4);            /* past the tap time: a new letter */
  for (int i = 0; i < n; i++) chat_key(&c, ev[i]);
  n = chat_pad(&c, 0x23, 0, 3200, ev, 4);
  for (int i = 0; i < n; i++) chat_key(&c, ev[i]);
  n = chat_pad(&c, 0x23, 0, 3400, ev, 4);
  for (int i = 0; i < n; i++) chat_key(&c, ev[i]);
  CHECK(strcmp(c.line, "hi") == 0);
  CHECK(chat_pad(&c, 0x30, 0, 4000, ev, 4) == 0 && c.tap_shift);   /* * : capitals */
  n = chat_pad(&c, 0x20, 0, 4100, ev, 4);
  CHECK(n == 1 && ev[0] == ' ');
  n = chat_pad(&c, 0x31, 0, 4200, ev, 4);
  CHECK(n == 1 && ev[0] == 'D');
  CHECK(chat_pad(&c, 0x02, 0, 5000, ev, 4) == 1 && ev[0] == CK_UP);
  CHECK(chat_pad(&c, 0x01, 0, 5000, ev, 4) == 1 && ev[0] == CK_DOWN);
  CHECK(chat_pad(&c, 0x03, 0, 5000, ev, 4) == 1 && ev[0] == CK_ENTER);
  CHECK(chat_pad(&c, 0x00, 1, 5000, ev, 4) == 1 && ev[0] == CK_ESC);
  CHECK(chat_pad(&c, 0x23, 1, 5000, ev, 4) == 0);    /* a digit held long: nothing more */
}

static void pieces(void) {
  uint8_t f[255], g[255], out[CHAT_PIECES_MAX][CHAT_PIECE_MAX], len[CHAT_PIECES_MAX];
  chat_rx_t r;
  int n, got;
  for (int i = 0; i < 255; i++) f[i] = (uint8_t)(i * 7 + 3);
  /* sizes: 1 byte, one whole piece, one byte over, the largest frame */
  int sizes[] = {1, 38, 39, 100, 255};
  for (unsigned s = 0; s < sizeof sizes / sizeof *sizes; s++) {
    int fn = sizes[s];
    n = chat_pieces(f, fn, 0x40 + (int)s, CHAT_PIECE_DATA, out, len);
    CHECK(n == (fn + 37) / 38);
    for (int i = 0; i < n; i++) {
      CHECK(out[i][0] == 0x40 + s && (out[i][1] >> 4) == i && (out[i][1] & 15) == n);
      CHECK(len[i] >= 3 && len[i] <= CHAT_PIECE_MAX);
    }
    memset(&r, 0, sizeof r);
    got = 0;
    for (int i = n - 1; i >= 0; i--)                 /* backwards, each twice */
      for (int k = 0; k < 2; k++) {
        int m = chat_rx_piece(&r, out[i], len[i], 100, g);
        if (m) {
          CHECK(!got && m == fn && memcmp(f, g, (size_t)fn) == 0);
          got = 1;
        }
      }
    CHECK(got && r.n_frames == 1);
    CHECK(chat_rx_piece(&r, out[0], len[0], 200, g) == 0);       /* a late copy is not given again */
  }
  CHECK(chat_pieces(f, 0, 1, 38, out, len) == 0);
  CHECK(chat_pieces(f, 255, 1, 16, out, len) == 0);  /* 16 pieces: too many */
  CHECK(chat_pieces(f, 240, 1, 16, out, len) == 15);

  /* two frames interleaved, one never finished and dropped as stale */
  {
    uint8_t a[CHAT_PIECES_MAX][CHAT_PIECE_MAX], b[CHAT_PIECES_MAX][CHAT_PIECE_MAX], la[15], lb[15];
    int na = chat_pieces(f, 120, 5, 38, a, la), nb = chat_pieces(f + 10, 80, 6, 38, b, lb), m;
    memset(&r, 0, sizeof r);
    CHECK(na == 4 && nb == 3);
    CHECK(chat_rx_piece(&r, a[0], la[0], 0, g) == 0);
    CHECK(chat_rx_piece(&r, b[2], lb[2], 10, g) == 0);
    CHECK(chat_rx_piece(&r, b[0], lb[0], 20, g) == 0);
    CHECK(chat_rx_piece(&r, b[1], lb[1], 30, g) == 80 && memcmp(g, f + 10, 80) == 0);
    m = chat_rx_piece(&r, a[1], la[1], CHAT_RX_MS + 1000, g);    /* a's first piece is stale now */
    CHECK(m == 0 && r.n_dropped == 1);
    CHECK(chat_rx_piece(&r, a[2], la[2], CHAT_RX_MS + 1100, g) == 0);
    CHECK(chat_rx_piece(&r, a[3], la[3], CHAT_RX_MS + 1200, g) == 0);
    CHECK(chat_rx_piece(&r, a[0], la[0], CHAT_RX_MS + 1300, g) == 120 && memcmp(g, f, 120) == 0);
    uint8_t bad[3] = {1, 0x30, 9};                   /* index 3 of 0 */
    CHECK(chat_rx_piece(&r, bad, 3, 0, g) == 0 && r.n_bad == 1);
  }
}

static void scrollback(void) {
  chat_t c;
  char t[8];
  chat_init(&c);
  CHECK(chat_sb_get(&c, 0) == 0);
  for (int i = 0; i < CHAT_SB + 3; i++) {
    snprintf(t, sizeof t, "%d", i);
    chat_sb_add(&c, CL_RX, "AG7EW-2", t);
  }
  CHECK(c.sb_n == CHAT_SB);
  CHECK(strcmp(chat_sb_get(&c, 0)->text, "AG7EW-2: 26") == 0);
  CHECK(strcmp(chat_sb_get(&c, CHAT_SB - 1)->text, "AG7EW-2: 3") == 0);
  CHECK(chat_sb_get(&c, CHAT_SB) == 0);
  chat_sb_add(&c, CL_NOTE, 0, "gear 2400");
  CHECK(strcmp(chat_sb_get(&c, 0)->text, "gear 2400") == 0 && chat_sb_get(&c, 0)->kind == CL_NOTE);
  chat_sb_add(&c, CL_TX, 0, "hi");
  CHECK(strcmp(chat_sb_get(&c, 0)->text, "> hi") == 0);
  {                                                  /* word wrap at 21 columns */
    static const char *w = "AG7EW-5: CQ CQ de AG7EW-5 and a verylongwordthatdoesnotfitatall x";
    int len = (int)strlen(w), at = 0, next, n;
    n = chat_wrap(w, len, at, 21, &next);
    CHECK(n == 17 && memcmp(w, "AG7EW-5: CQ CQ de", 17) == 0 && next == 18);
    n = chat_wrap(w, len, at = next, 21, &next);
    CHECK(n == 13 && memcmp(w + at, "AG7EW-5 and a", 13) == 0);
    n = chat_wrap(w, len, at = next, 21, &next);
    CHECK(n == 21 && memcmp(w + at, "verylongwordthatdoesn", 21) == 0);
    n = chat_wrap(w, len, at = next, 21, &next);
    CHECK(n == 12 && memcmp(w + at, "otfitatall x", 12) == 0);
    CHECK(chat_wrap(w, len, next, 21, &next) == 0);
    CHECK(chat_wrap_rows(w, len, 21) == 4 && chat_wrap_rows("", 0, 21) == 1);
    CHECK(chat_wrap_rows("exactly twenty-one ch", 21, 21) == 1);
  }
  CHECK(chat_key(&c, CK_PGUP) == CA_DRAW && c.scroll == 1);
  CHECK(chat_key(&c, CK_PGDN) == CA_DRAW && chat_key(&c, CK_PGDN) == CA_NONE);
}

static void hamtext(void) {
  /* Ragtime's two goldens for table 0, both ways, and the code space filled exactly */
  static const uint8_t g1[8] = {0x00, 0xc2, 0x1d, 0x32, 0x45, 0x04, 0x27, 0xc0};
  static const uint8_t g2[7] = {0x05, 0x04, 0x8e, 0x02, 0x50, 0xf0, 0x88};
  ht_table_t t;
  uint8_t b[64];
  char out[128];
  double kraft = 0;
  int n;
  ht_init(&t);
  for (int s = 0; s < HT_SYMBOLS; s++) kraft += 1.0 / (double)(1u << ht_bits[s]);
  CHECK(kraft == 1.0 && t.max_bits == 14);
  CHECK(t.code[HT_EMPTY] == 0 && t.code[0] == 7);    /* the longest all zeros; space, the shortest, all ones */
  n = ht_encode(&t, "CQ CQ de AG7EW", 14, b, sizeof b);
  CHECK(n == 8 && memcmp(b, g1, 8) == 0);
  n = ht_encode(&t, "Thanks for the report, 73", 25, b, sizeof b);
  CHECK(n == 7 && memcmp(b, g2, 7) == 0);
  CHECK(ht_decode(&t, g1, 8, out, sizeof out) == 14 && strcmp(out, "CQ CQ de AG7EW") == 0);
  CHECK(ht_decode(&t, g2, 7, out, sizeof out) == 25 && strcmp(out, "Thanks for the report, 73") == 0);
  /* a byte outside printable ASCII rides behind ESC; every printable byte round trips */
  n = ht_encode(&t, "a\tb", 3, b, sizeof b);
  CHECK(n > 0 && ht_decode(&t, b, n, out, sizeof out) == 3 && strcmp(out, "a\tb") == 0);
  {
    char all[96];
    uint8_t big[160];
    for (int i = 0; i < 95; i++) all[i] = (char)(0x20 + i);
    all[95] = 0;
    n = ht_encode(&t, all, 95, big, sizeof big);
    CHECK(n > 0 && ht_decode(&t, big, n, out, sizeof out) == 95 && strcmp(out, all) == 0);
  }
  CHECK(ht_encode(&t, "CQ CQ de AG7EW", 14, b, 7) == -1);        /* does not fit */
  CHECK(ht_decode(&t, g2, 7, out, 10) == -1 && strlen(out) == 9);
}

static void ragtime(void) {
  /* the worked example: AG7EW, item 7, time 1792627200, Text, table 0, 8 bytes of coded text */
  static const uint8_t gold[23] = {0xa0, 0x10, 0x14, 0x07, 0x7a, 0x22, 0xd8, 0x00, 0x00, 0x07, 0x6a, 0xd9,
                                   0x52, 0x00, 0x00, 0x00, 0xc2, 0x1d, 0x32, 0x45, 0x04, 0x27, 0xc0};
  uint8_t f[RT_FRAME_MAX], pc[8];
  char call[RT_CALL_MAX + 1], words[160];
  rt_rec_t r;
  ht_table_t ht;
  int n, at;
  ht_init(&ht);
  CHECK(rt_put_call(pc, "AG7EW") == 4 && memcmp(pc, gold + 3, 4) == 0);
  CHECK(rt_put_call(pc, "ag7ew") == 4 && memcmp(pc, gold + 3, 4) == 0);
  CHECK(rt_put_call(pc, "AG7EW-5") == 6);
  CHECK(rt_get_call(pc, 6, call) == 6 && strcmp(call, "AG7EW-5") == 0);
  CHECK(rt_put_call(pc, "AG7") == 4);                /* three characters: a whole group of end marks behind */
  CHECK(rt_get_call(pc, 4, call) == 4 && strcmp(call, "AG7") == 0);
  CHECK(rt_put_call(pc, "VE7/AG7EW") == 8 && rt_get_call(pc, 8, call) == 8 && strcmp(call, "VE7/AG7EW") == 0);
  CHECK(rt_put_call(pc, "") == 0 && rt_put_call(pc, "AG7EW_5") == 0 && rt_put_call(pc, "ABCDEFGHIJK") == 0);
  /* the same record, built here around the example's coded body */
  n = rt_record(f + 1, RT_FRAME_MAX - 1, RT_TEXT, "AG7EW", 7, 1792627200u, gold + 14, 9);
  f[0] = RT_FRAME_BYTE;
  CHECK(n + 1 == 23 && memcmp(f, gold, 23) == 0);
  /* and read back */
  at = 1;
  CHECK(rt_next(gold, 23, &at, &r) == 1 && r.type == RT_TEXT && strcmp(r.call, "AG7EW") == 0);
  CHECK(r.seq == 7 && r.time == 1792627200u && r.body_len == 9 && at == 23);
  CHECK(rt_text_words(&r, words, sizeof words, 0) > 0 && strcmp(words, "[coded 8 B]") == 0);
  CHECK(rt_text_words(&r, words, sizeof words, &ht) == 14 && strcmp(words, "CQ CQ de AG7EW") == 0);
  /* the whole worked example, built as CHAT builds a line: table 0 is the shorter */
  CHECK(rt_text_frame(f, "AG7EW", 7, 1792627200u, "CQ CQ de AG7EW", 14, 0, &ht) == 23 && memcmp(f, gold, 23) == 0);
  CHECK(rt_next(gold, 23, &at, &r) == 0);
  /* a raw line with a Hello in front */
  n = rt_text_frame(f, "AG7EW-5", 0x123456, 1792627201u, "hello from the Mini", 19, 1, 0);
  CHECK(n == 1 + (2 + 6 + 7 + 3) + (2 + 6 + 7 + 1 + 19));
  at = 1;
  CHECK(rt_next(f, n, &at, &r) == 1 && r.type == RT_HELLO && strcmp(r.call, "AG7EW-5") == 0 && r.seq == 0x123456);
  CHECK(r.body_len == 3 && r.body[2] == 0x01);
  CHECK(rt_next(f, n, &at, &r) == 1 && r.type == RT_TEXT && r.time == 1792627201u);
  CHECK(rt_text_words(&r, words, sizeof words, &ht) == 19 && strcmp(words, "hello from the Mini") == 0);
  CHECK(rt_next(f, n, &at, &r) == 0);
  /* a long line takes a two-byte length; one too long for a frame is refused */
  {
    char t[240];
    memset(t, 'x', sizeof t);
    n = rt_text_frame(f, "AG7EW-5", 2, 0, t, CHAT_MAX, 0, 0);
    CHECK(n == 1 + 1 + 2 + 6 + 7 + 1 + CHAT_MAX && f[2] == (0x80 | ((6 + 7 + 1 + CHAT_MAX) & 0x7F)));
    at = 1;
    CHECK(rt_next(f, n, &at, &r) == 1 && rt_text_words(&r, words, sizeof words, &ht) == CHAT_MAX);
    CHECK(rt_text_frame(f, "AG7EW-5", 2, 0, t, 239, 0, 0) == 0);
    /* the frame cut into link pieces and put back */
    uint8_t pcs[CHAT_PIECES_MAX][CHAT_PIECE_MAX], len[CHAT_PIECES_MAX], g[RT_FRAME_MAX];
    chat_rx_t rx;
    int k = chat_pieces(f, n, 9, CHAT_PIECE_DATA, pcs, len), m = 0;
    memset(&rx, 0, sizeof rx);
    CHECK(k == 4);
    for (int i = 0; i < k; i++) m = chat_rx_piece(&rx, pcs[i], len[i], 0, g);
    CHECK(m == n && memcmp(f, g, (size_t)n) == 0);
  }
  /* not Ragtime's, and a broken record */
  {
    uint8_t bad1[3] = {0xa1, 0x10, 0x00}, bad2[5] = {0xa0, 0x10, 0x30, 0x07, 0x7a};
    at = 1;
    CHECK(rt_next(bad1, 3, &at, &r) == -1);
    at = 1;
    CHECK(rt_next(bad2, 5, &at, &r) == -1);
  }
  /* an addressed raw Text */
  {
    uint8_t body[40], to[8];
    int tl = rt_put_call(to, "AG7EW");
    body[0] = 0x1F;
    memcpy(body + 1, to, (size_t)tl);
    memcpy(body + 1 + tl, "hi", 2);
    n = rt_record(f + 1, RT_FRAME_MAX - 1, RT_TEXT, "AG7EW-2", 3, 0, body, 1 + tl + 2);
    f[0] = RT_FRAME_BYTE;
    at = 1;
    CHECK(rt_next(f, n + 1, &at, &r) == 1 && rt_text_words(&r, words, sizeof words, &ht) > 0);
    CHECK(strcmp(words, "@AG7EW hi") == 0);
  }
}

int main(void) {
  editor();
  gears();
  hid();
  pad();
  pieces();
  scrollback();
  hamtext();
  ragtime();
  printf("chat_host: %d checks PASS\n", checks);
  return 0;
}
