/* chat.c: CHAT, the Mini as a Ragtime chat terminal (plan: Jeff 2026-12-08, "a simple Keyboard
 * driven chat buffer" sending Ragtime-compatible broadcasts, Up and Down shifting gears).
 *
 * A line typed on the radio's keypad (phone-style multi-tap) or, with -D CHAT_BT, on a BLE
 * keyboard (the shared Bluetooth layer's mod/bt/bt_kbd.h) is sent on Enter as a Ragtime Text
 * (mod/ragtime.h: table 0 or raw, whichever is shorter, a Hello in front of the first) cut into plain-KISS pieces
 * (mod/chat_core.h), one piece a link packet, over the link (mod/link.h: 440.850, plain FSK,
 * each packet twice, AG7EW in Morse at the end of every over, the image's 10 s and power caps).
 * Any unchanged Ragtime behind a KISS modem that hears the link (the Pluto's `pluto tnc`) shows
 * it. Pieces heard from others are put back together and their Text shown in the scrollback.
 *
 * Screen (128 x 128, the 6 x 10 font): a status line (gear, keyboard, battery, TX), eight lines
 * of scrollback, a rule with the characters left, two lines of the line being typed.
 * Keys: chat_core.h (keyboard: Up/Down gears, Enter send, PgUp/PgDn scroll, Esc clear, Ctrl+Q
 * end; radio: UP/DOWN gears, MENU or the upper PTT send, digits multi-tap, * capitals,
 * # space, EXIT delete (held: clear), side key scroll back, MINUS scroll forward).
 *
 * Build (level 4: image 7's tx_pa_max and battery): mini_mod.py build mod/chat.c --level 4
 *   -D CHAT_TIME0=$(date +%s)   Unix time at the build: the records' time is this plus the
 *                               seconds since the module started (the Mini has no clock)
 *   -D CHAT_CALL='"AG7EW-5"'    the call sign in the records (Ragtime hides its own call)
 *   -D CHAT_PA=0                the image's power step for an over (0: the chip's leak only)
 *   -D CHAT_SECONDS=n           end by itself after n s (0: until the cable says stop)
 *   -D CHAT_SELF='"line 1\nline 2\n"'   typed by itself, a character every CHAT_SELF_MS from
 *                               CHAT_SELF_AT ms ('\n' Enter, '\x01' gear up, '\x02' down)
 * Cable lines: `chat start ...`, `chat tx n= len= pcs= seq=`, `chat over r= pkts= bat=`,
 * `chat rx CALL seq= len=`, `chat gear n baud`, `chat bat n10 mv` (every 10 minutes), `chat end ...`.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#if MM_NEED_LEVEL < 4
#error "chat.c is built --level 4 (image 7: tx_pa_max, the battery)"
#endif
#ifndef LINK_GEARS
#define LINK_GEARS 1                    /* Up/Down change the link's rate while it runs */
#endif
#include "link.h"
#if !LINK_GEARS                         /* (-D LINK_GEARS=0: only the rate it was built with) */
#ifndef CHAT_GEAR_TOP
#define CHAT_GEAR_TOP 1
#endif
#ifndef CHAT_GEAR_BOTTOM
#define CHAT_GEAR_BOTTOM 1
#endif
#endif
#include "chat_core.h"
#include "ragtime.h"
#include "surf_fonts.h"
#ifdef CHAT_BT
#include "bt/bt.h"
#include "bt/bt_kbd.h"
#endif

#ifndef CHAT_DIAG
#define CHAT_DIAG 0                     /* bench bisection: 1 leaves the RF link out (no arm, no
                                           polls, no overs), 2 draws nothing after the start,
                                           4 reads no radio keys, 8 opens the keyboard with no
                                           autorepeat (bt_kbd_open(0), as the layer's own test) */
#endif
#ifndef CHAT_CALL
#define CHAT_CALL "AG7EW-5"
#endif
#ifndef CHAT_TIME0
#define CHAT_TIME0 0u
#endif
#ifndef CHAT_PA
#define CHAT_PA 0u
#endif
#ifndef CHAT_SECONDS
#define CHAT_SECONDS 0u
#endif
#ifndef CHAT_SELF_AT
#define CHAT_SELF_AT 2000u
#endif
#ifndef CHAT_SELF_MS
#define CHAT_SELF_MS 60u
#endif
#ifndef CHAT_HELLO
#define CHAT_HELLO 1
#endif
#define CHAT_BAT_MS 600000u              /* the bench's battery watch: a line every 10 minutes */
#define CHAT_LONG_MS 1000u               /* a radio key held this long is a long press */
#ifndef TXQ
#define TXQ 32                           /* pieces waiting to go out */
#endif

/* the screen */
#define COLS 21
#define ROW_H 10
#define Y_STATUS 0
#define Y_SB 12
#define SB_ROWS 8
#define Y_RULE 94
#define Y_EDIT 106
#define C_BG 0x0000u
#define C_STATUS_BG 0x0010u
#define C_RX 0xFFFFu
#define C_TX 0x07E0u
#define C_NOTE 0x8410u
#define C_EDIT 0xFFE0u
#define C_RULE 0x4208u
#define C_TXON 0xF800u

static chat_t C;
static link_t CH_LINK;
static link_tx_t CH_TX;
static chat_rx_t R;
static ht_table_t HT;                    /* Ragtime's text table 0, both ways */
static uint8_t chat_txq[TXQ][CHAT_PIECE_MAX], chat_txl[TXQ];
static int chat_txq_head, chat_txq_tail;
static uint32_t chat_link_seq, item_seq, frame_no, n_lines_tx, n_lines_rx, n_overs, chat_t0;
static int said_hello, keyed_shown;
static uint8_t dirty;                    /* D_* */
static int draw_row;                     /* the scrollback row to draw next */
static uint32_t bat_raw;                 /* the battery's last reading (16 ADC conversions each) */
#define D_STATUS 1u
#define D_SB 2u
#define D_EDIT 4u
#define D_RULE 8u

static const mm_api_t *CH_API;

/* ---- text on the glass ---- */
static int glyph_row(int c, int r) {     /* 6 bits, bit 5 the left column (surf.c's reading of SF_SMALL) */
  uint64_t g = SF_SMALL[c >= 0x20 && c < 0x80 ? c - 0x20 : '?' - 0x20];
  uint32_t lo = (uint32_t)g, hi = (uint32_t)(g >> 32), v;
  int sh = 5 * r;
  v = sh < 32 ? lo >> sh : hi >> (sh - 32);
  if (sh < 32 && sh > 27) v |= hi << (32 - sh);
  return (int)((v & 0x1Fu) << 1);
}

/* n characters of s (padded with spaces to cols) at (0, y); the character at inv (or -1) inverted */
static void text_row(int y, const char *s, int n, int cols, uint16_t fg, uint16_t bg, int inv) {
  uint16_t px[COLS * 6];
  CH_API->px_begin(0, y, cols * 6, ROW_H);
  for (int r = 0; r < ROW_H; r++) {
    for (int i = 0; i < cols; i++) {
      int bits = i < n ? glyph_row((unsigned char)s[i], r) : 0, iv = i == inv;
      for (int k = 0; k < 6; k++) {
        int on = (bits >> (5 - k)) & 1;
        px[i * 6 + k] = (uint16_t)(on ^ iv ? fg : bg);
      }
    }
    CH_API->px_put(px, cols * 6);
  }
  CH_API->px_end();
}

#ifndef CHAT_FLASH_MS
#define CHAT_FLASH_MS 1500u             /* a short word in the status line (no gear that way) */
#endif
static const char *flash_text;
static uint32_t flash_t;

static void draw_status(void) {
  char t[COLS + 3], *p = t;             /* (a 10 V reading would make the line 22 characters) */
  if (flash_text) {
    p = mm_put(p, flash_text);
    text_row(Y_STATUS, t, (int)(p - t), COLS, C_STATUS_BG, 0xFFFFu, -1);   /* (inverted) */
    return;
  }
  uint32_t b = bat_raw, mv = MM_BATT_MV(b);     /* (read at the start and every CHAT_BAT_MS) */
  p = mm_put(p, "G");
  p = mm_int(p, C.gear + 1);
  *p++ = ' ';
  p = mm_int(p, chat_gears[C.gear].baud);
#ifdef CHAT_BT
  {
    bt_kbd_status_t ks;
    bt_kbd_status(&ks);
    p = mm_put(p, ks.state == BT_KBD_READY ? " KB" : " KB?");
  }
#else
  p = mm_put(p, "   ");
#endif
  *p++ = ' ';
  p = mm_int(p, (int32_t)(mv / 1000u));
  *p++ = '.';
  p = mm_int(p, (int32_t)(mv % 1000u / 100u));
  *p++ = 'V';
  if (CH_TX.st != LT_IDLE) p = mm_put(p, CH_TX.st <= LT_CLEAR ? " WAIT" : " TX");
  else if (chat_txq_head != chat_txq_tail) p = mm_put(p, " Q");
  text_row(Y_STATUS, t, (int)(p - t), COLS, CH_TX.st > LT_CLEAR ? C_TXON : 0xFFFFu, C_STATUS_BG, -1);
}

/* the scrollback, newest at the bottom, lines wrapped at words (chat_wrap): row `row` (0 the
   top) */
static void draw_sb_row(int row) {
  int need = SB_ROWS - 1 - row, k = C.scroll, have = 0;     /* rows below this one */
  const chat_sbline_t *l;
  while ((l = chat_sb_get(&C, k)) != 0) {
    int len = 0, rows;
    while (l->text[len]) len++;
    rows = chat_wrap_rows(l->text, len, COLS);
    if (have + rows > need) {
      int r = rows - 1 - (need - have), at = 0, next, n;    /* which of this line's rows */
      while ((n = chat_wrap(l->text, len, at, COLS, &next)) != 0 && r--) at = next;
      uint16_t fg = l->kind == CL_TX ? C_TX : l->kind == CL_NOTE ? C_NOTE : C_RX;
      text_row(Y_SB + row * ROW_H, l->text + at, n, COLS, fg, C_BG, -1);
      return;
    }
    have += rows;
    k++;
  }
  text_row(Y_SB + row * ROW_H, "", 0, COLS, C_RX, C_BG, -1);
}

static void draw_rule(void) {
  char t[COLS + 1], *p = t;
  int left = CHAT_MAX - C.len;
  for (int i = 0; i < COLS - 4; i++) *p++ = C.scroll ? '^' : '-';
  if (left < 100) *p++ = '-';
  if (left < 10) *p++ = '-';
  p = mm_int(p, left);
  text_row(Y_RULE, t, (int)(p - t), COLS, C_RULE, C_BG, -1);
}

static void draw_edit(void) {
  int w = 2 * COLS, start = C.cur >= w ? C.cur - w + 1 : 0;
  for (int r = 0; r < 2; r++) {
    int at = start + r * COLS, n = C.len - at;
    int inv = C.cur - at;
    if (n < 0) n = 0;
    if (n > COLS) n = COLS;
    if (inv < 0 || inv >= COLS) inv = -1;
    text_row(Y_EDIT + r * ROW_H, C.line + at, n, COLS, C_EDIT, C_BG, inv);
  }
}

/* one piece of drawing a pass, so the loop never stands still long (Bluetooth's rule) */
static void draw_some(void) {
  if (dirty & D_STATUS) {
    dirty &= (uint8_t)~D_STATUS;
    draw_status();
  } else if (dirty & D_EDIT) {
    dirty &= (uint8_t)~D_EDIT;
    draw_edit();
  } else if (dirty & D_RULE) {
    dirty &= (uint8_t)~D_RULE;
    draw_rule();
  } else if (dirty & D_SB) {
    draw_sb_row(draw_row);
    if (++draw_row == SB_ROWS) draw_row = 0, dirty &= (uint8_t)~D_SB;
  }
}

static void sb_dirty(void) {
  dirty |= D_SB | D_RULE;
  draw_row = 0;
}

static void status_flash(const char *s) {
  flash_text = s;
  flash_t = CH_API->ms();
  dirty |= D_STATUS;
}

static void note(const char *s) {
  chat_sb_add(&C, CL_NOTE, 0, s);
  sb_dirty();
}

/* ---- sending ---- */
static uint32_t now_unix(void) {
  return CHAT_TIME0 ? CHAT_TIME0 + (CH_API->ms() - chat_t0) / 1000u : 0u;
}

static void send_line(void) {
  char text[CHAT_MAX + 1], t[80], *p;
  uint8_t f[RT_FRAME_MAX], pcs[CHAT_PIECES_MAX][CHAT_PIECE_MAX], len[CHAT_PIECES_MAX];
  int n = chat_take(&C, text), fl, k, room = (chat_txq_tail - chat_txq_head - 1 + TXQ) % TXQ;
  if (!n) return;
  if (++item_seq > RT_SEQ_MAX) item_seq = 1;
  fl = rt_text_frame(f, CHAT_CALL, item_seq, now_unix(), text, n, CHAT_HELLO && !said_hello, &HT);
  k = fl ? chat_pieces(f, fl, (int)(frame_no & 0xFFu), CHAT_PIECE_DATA, pcs, len) : 0;
  if (!k || k > room) {
    note(k ? "busy: line kept" : "line too long");
    for (int i = 0; i < n; i++) chat_key(&C, (unsigned char)text[i]);
    dirty |= D_EDIT | D_RULE;
    return;
  }
  said_hello = 1;
  frame_no++;
  for (int i = 0; i < k; i++) {
    for (int b = 0; b < len[i]; b++) chat_txq[chat_txq_head][b] = pcs[i][b];
    chat_txl[chat_txq_head] = len[i];
    chat_txq_head = (chat_txq_head + 1) % TXQ;
  }
  chat_sb_add(&C, CL_TX, 0, text);
  n_lines_tx++;
  sb_dirty();
  dirty |= D_EDIT | D_STATUS;
  p = mm_put(t, "chat tx n=");
  p = mm_int(p, (int32_t)n_lines_tx);
  p = mm_put(p, " len=");
  p = mm_int(p, n);
  p = mm_put(p, " frame=");
  p = mm_int(p, fl);
  p = mm_put(p, " pcs=");
  p = mm_int(p, k);
  p = mm_put(p, " seq=");
  p = mm_int(p, (int32_t)item_seq);
  CH_API->say(t);
}

static uint32_t pa_now(void) {
  uint32_t pa = CHAT_PA, top = CH_API->tx_pa_max();
  return pa > top ? top : pa;
}

/* The gear the link runs at: put in between overs, with the channel quiet, so neither an over
   of ours nor one coming in changes rate halfway. The Pluto's `tnc --baud auto` follows. */
static int gear_on = -1;
static int channel_quiet(uint32_t now);

static void gear_follow(uint32_t now) {
  if (gear_on == C.gear || CH_TX.st != LT_IDLE || !channel_quiet(now)) return;
#if LINK_GEARS
  {
    const link_gear_t *g = &LINK_GEAR[C.gear < LINK_GEAR_N ? C.gear : LINK_GEAR_HOME];
    link_gear(g->baud, g->reg72, g->txgain);
    link_arm(CH_API, &CH_LINK);
  }
#endif
  gear_on = C.gear;
  dirty |= D_STATUS;
}

/* the link's over: begun when pieces wait, fed more pieces while it runs, its end reported */
static void chat_link_run(void) {
  char t[80], *p;
  if (CH_TX.st == LT_IDLE) {
    if (chat_txq_head == chat_txq_tail || gear_on != C.gear) return;
    link_tx_begin(CH_API, &CH_TX, ML_DATA, (int)(chat_link_seq++ & 0xFFu), chat_txq[chat_txq_tail], chat_txl[chat_txq_tail], pa_now());
    chat_txq_tail = (chat_txq_tail + 1) % TXQ;
    link_tx_many(&CH_TX);
#if !LINK_GEARS
    if (CH_TX.many > chat_gears[C.gear].pkts) CH_TX.many = chat_gears[C.gear].pkts;
#endif
    dirty |= D_STATUS;
  }
  if (!CH_TX.has_next && chat_txq_head != chat_txq_tail &&
      link_tx_add(&CH_TX, ML_DATA, (int)(chat_link_seq & 0xFFu), chat_txq[chat_txq_tail], chat_txl[chat_txq_tail])) {
    chat_link_seq++;
    chat_txq_tail = (chat_txq_tail + 1) % TXQ;
  }
  if (CH_TX.st > LT_CLEAR && !keyed_shown) keyed_shown = 1, dirty |= D_STATUS;
  if (link_tx_step(CH_API, &CH_LINK, &CH_TX)) return;
  keyed_shown = 0;
  n_overs++;
  dirty |= D_STATUS;
  p = mm_put(t, "chat over r=");
  p = mm_int(p, CH_TX.r);
  p = mm_put(p, " pkts=");
  p = mm_int(p, CH_TX.pkts);
  p = mm_put(p, " pa=");
  p = mm_hex(p, CH_TX.pa, 2);
  p = link_tx_bat(p, CH_TX.bat_idle, CH_TX.bat_tx);
  CH_API->say(t);
  if (CH_TX.r == -2) note("channel busy");
  if (CH_TX.r == -3) note("TX refused");
}

/* ---- receiving ---- */
static void got_frame(const uint8_t *f, int n) {
  rt_rec_t r;
  int at = 1, k;
  char words[CHAT_SB_TEXT], t[80], *p;
  while ((k = rt_next(f, n, &at, &r)) == 1) {
    if (r.type != RT_TEXT) continue;
    {
      int same = 1;                      /* our own call: Ragtime drops it too */
      for (int i = 0; same && (r.call[i] || CHAT_CALL[i]); i++) same = r.call[i] == CHAT_CALL[i];
      if (same) continue;
    }
    if (rt_text_words(&r, words, sizeof words, &HT) < 0) continue;
    chat_sb_add(&C, CL_RX, r.call, words);
    n_lines_rx++;
    sb_dirty();
    p = mm_put(t, "chat rx ");
    p = mm_put(p, r.call);
    p = mm_put(p, " seq=");
    p = mm_int(p, (int32_t)r.seq);
    p = mm_put(p, " len=");
    p = mm_int(p, r.body_len - 1);
    CH_API->say(t);
  }
  if (k < 0) CH_API->say("chat rx frame not read");
}

/* Frames heard are read (cable line, scrollback) and the screen drawn only once the channel
   has been quiet CHAT_QUIET_MS: at 4800 baud the next packet's sync comes 113 ms after a
   packet ends and the chip holds 27 ms of it, so output between packets lost every second
   packet (the Mini thread's rate trials, linkrx.c LINK_LATE). */
#ifndef CHAT_QUIET_MS
#define CHAT_QUIET_MS 300u
#endif
#define HELD_N 3
static uint8_t held[HELD_N][RT_FRAME_MAX];
static uint16_t held_len[HELD_N];
static int helds;
static uint32_t t_heard;

static int channel_quiet(uint32_t now) {
  if (CH_LINK.rx.in_pkt) t_heard = now;
  return now - t_heard >= CHAT_QUIET_MS;
}

static void chat_link_listen(uint32_t now) {
  int n;
  if (helds && channel_quiet(now)) {
    for (int i = 0; i < helds; i++) got_frame(held[i], held_len[i]);
    helds = 0;
  }
  if (!link_tx_listening(&CH_TX)) return;
  if (!link_poll(CH_API, &CH_LINK)) return;
  t_heard = now;
  if (CH_LINK.pkt[1] != ML_DATA) return;
  n = CH_LINK.pkt[3];
  if (n > ML_MAX) return;
  if (helds == HELD_N) {                 /* (three frames in one over: read the oldest now) */
    got_frame(held[0], held_len[0]);
    for (int i = 1; i < HELD_N; i++) {
      for (int k = 0; k < held_len[i]; k++) held[i - 1][k] = held[i][k];
      held_len[i - 1] = held_len[i];
    }
    helds--;
  }
  n = chat_rx_piece(&R, CH_LINK.pkt + 4, n, now, held[helds]);
  if (n) held_len[helds++] = (uint16_t)n;
}

/* ---- keys ---- */
static int handle(int k) {
  int a = chat_key(&C, k);
  char t[40], *p;
  switch (a) {
    case CA_DRAW:
      dirty |= D_EDIT | D_RULE;
      if (k == CK_PGUP || k == CK_PGDN) sb_dirty();
      break;
    case CA_SEND:
      send_line();
      break;
    case CA_GEAR:
      p = mm_put(t, "chat gear ");             /* (the status line shows the gear: no note, so
                                                 shifting never pushes the chat off the screen) */
      p = mm_int(p, C.gear + 1);
      *p++ = ' ';
      mm_int(p, chat_gears[C.gear].baud);
      CH_API->say(t);
      dirty |= D_STATUS;
      break;
    case CA_NONE:
      if (k == CK_UP && C.gear == CHAT_GEAR_TOP) status_flash("top gear");
      if (k == CK_DOWN && C.gear == CHAT_GEAR_BOTTOM) status_flash("bottom gear");
      break;
    default:
      break;
  }
  return a == CA_QUIT;
}

static uint32_t key_was = MM_KEY_NONE, key_t0;
static int key_long;

#ifndef CHAT_KEY_MS
#define CHAT_KEY_MS 20u                 /* the radio's keys read this often: a read is the image's
                                           matrix scan (five settle waits), and with the Bluetooth
                                           layer every pass hands the controller one message */
#endif
static uint32_t key_t_read;

static int radio_keys(uint32_t now) {
  uint32_t k, code;
  int ev[4], n = 0, quit = 0;
  if (now - key_t_read < CHAT_KEY_MS) return 0;
  key_t_read = now;
  k = CH_API->keys();
  code = k & 0xFFu;
  if ((k & MM_PTT_A) && !(key_was & MM_PTT_A)) quit |= handle(CK_ENTER);
  if (code != (key_was & 0xFFu)) {
    if (code != MM_KEY_NONE && code != MM_KEY_MANY) n = chat_pad(&C, (int)code, 0, now, ev, 4);
    key_t0 = now;
    key_long = 0;
  } else if (code != MM_KEY_NONE && code != MM_KEY_MANY && !key_long && now - key_t0 >= CHAT_LONG_MS) {
    key_long = 1;
    n = chat_pad(&C, (int)code, 1, now, ev, 4);
  }
  key_was = k;
  for (int i = 0; i < n; i++) quit |= handle(ev[i]);
  return quit;
}

#ifdef CHAT_BT
#ifndef CHAT_HUSH
#define CHAT_HUSH 0                     /* 1: while the keyboard connects and pairs (up to its
                                           passkey) and nothing is on the air, the chat does no
                                           radio key reads, RF reads or drawing. Off: the stalls
                                           that suggested it were the stand-in's kernel dropping
                                           our first pairing packet (docs/uv5rmini-chat.md) */
#endif
static uint8_t kb_state;
static int keyboard(void) {
  bt_key_t k;
  int quit = 0;
  static uint8_t last_state = 0xFF;
  bt_kbd_status_t s;
  while (bt_kbd_poll(&k))               /* (the layer runs the keyboard itself every pass) */
    if (k.down) {                       /* printable as the layer typed it (Caps Lock its way) */
      int e = k.ch >= ' ' && k.ch < 127 ? k.ch : chat_hid_key(k.usage, k.mods);
      if (e != CK_NONE) quit |= handle(e);
    }
  bt_kbd_status(&s);
  kb_state = s.state;
  if (s.state != last_state) {
    char t[40], *p = t;
    last_state = s.state;
    dirty |= D_STATUS;
    if (s.state == BT_KBD_PASSKEY) {
      uint32_t v = s.passkey;
      p = mm_put(p, "type ");
      for (int i = 5; i >= 0; i--, v /= 10u) p[i] = (char)('0' + v % 10u);     /* no divide routine */
      p = mm_put(p + 6, " Enter");
      *p = 0;
      note(t);
    } else if (s.state == BT_KBD_READY) {
      note(s.name[0] ? s.name : "keyboard ready");
    } else if (s.state == BT_KBD_LOST) {
      p = mm_put(p, "keyboard lost ");
      mm_hex(p, s.why, 2);              /* (bt_kbd.h: an SMP reason, or 0x80 + a link one) */
      note(t);
    }
  }
  return quit;
}
#endif

#ifdef CHAT_SELF
static int self_keys(uint32_t now) {
  static const char script[] = CHAT_SELF;
  static unsigned at;
  static uint32_t next = CHAT_SELF_AT;
  int c;
  if (at >= sizeof script - 1 || now - chat_t0 < next) return 0;
  next += CHAT_SELF_MS;
  c = (unsigned char)script[at++];
  if (c == '\n') return handle(CK_ENTER);
  if (c == 1) return handle(CK_UP);
  if (c == 2) return handle(CK_DOWN);
  return handle(c);
}
#endif

/* The module as three steps, so the shared Bluetooth layer can own the loop with -D CHAT_BT
   (its controller runs as a task that never returns; it calls bt_app_start, then bt_app_poll
   every pass, then bt_app_end, and does api->poll itself between passes). Without CHAT_BT
   mm_main runs the same steps. */
static char t_line[96];
static uint32_t last_bat;
static int quit;

static void chat_start(const mm_api_t *api) {
  char *p, *t = t_line;
  CH_API = api;
  chat_t0 = api->ms();
  chat_init(&C);
  ht_init(&HT);
  /* the first item's number: rising from one run to the next with the build's time, so a
     listener that keeps (call, seq) does not take a new run's lines for old ones */
  item_seq = CHAT_TIME0 ? ((CHAT_TIME0 >> 3) & 0x7FFFFFu) : 0u;
  api->fill(0, 0, 128, 128, C_BG);
  note("CHAT " CHAT_CALL);
  dirty = D_STATUS | D_SB | D_RULE | D_EDIT;
  if (!(CHAT_DIAG & 1)) link_arm(api, &CH_LINK);
#ifdef CHAT_BT
  bt_kbd_open((CHAT_DIAG & 8) ? 0 : 120);
#endif
  p = mm_put(t, "chat start call=" CHAT_CALL " gear=");
  p = mm_int(p, chat_gears[C.gear].baud);
  p = mm_put(p, " pa=");
  p = mm_hex(p, pa_now(), 2);
  p = mm_put(p, " time0=");
  p = mm_int(p, (int32_t)CHAT_TIME0);
  p = mm_put(p, " seq0=");
  p = mm_int(p, (int32_t)item_seq);
  p = mm_put(p, " bat=");
  last_bat = bat_raw = api->batt();
  p = mm_int(p, (int32_t)last_bat);
  api->say(t);
  last_bat = api->ms();
}

/* one pass of the loop; nonzero = the module ends */
static int chat_pass(uint32_t now) {
  char *p, *t = t_line;
  if (CHAT_SECONDS && now - chat_t0 >= CHAT_SECONDS * 1000u && CH_TX.st == LT_IDLE && chat_txq_head == chat_txq_tail) return 1;
  int diag = CHAT_DIAG;
#ifdef CHAT_BT
  quit |= keyboard();
  if (CHAT_HUSH && (kb_state == BT_KBD_CONNECT || kb_state == BT_KBD_PAIR) && CH_TX.st == LT_IDLE)
    diag |= 1 | 2 | 4;                  /* (see CHAT_HUSH) */
#endif
  if (!(diag & 4)) quit |= radio_keys(now);
#ifdef CHAT_SELF
  quit |= self_keys(now);
#endif
  if (!(diag & 1)) {
    chat_link_listen(now);
    gear_follow(now);
    chat_link_run();
  }
  if (flash_text && now - flash_t >= CHAT_FLASH_MS) {
    flash_text = 0;
    dirty |= D_STATUS;
  }
  if (now - last_bat >= CHAT_BAT_MS) {
    uint32_t b = bat_raw = CH_API->batt();
    last_bat = now;
    p = mm_put(t, "chat bat ");
    p = mm_int(p, (int32_t)b);
    *p++ = ' ';
    mm_int(p, (int32_t)MM_BATT_MV(b));
    CH_API->say(t);
    dirty |= D_STATUS;
  }
  if (!(diag & 2) && channel_quiet(now)) draw_some();   /* nothing slow while an over comes in (see link_listen) */
  return quit;
}

static int chat_finish(void) {
  char *p, *t = t_line;
  if (CH_TX.st != LT_IDLE) link_tx_end(CH_API, &CH_LINK, &CH_TX, -4);
  link_off(CH_API, &CH_LINK);
#ifdef CHAT_BT
  bt_kbd_close();
#endif
  p = mm_put(t, "chat end tx=");
  p = mm_int(p, (int32_t)n_lines_tx);
  p = mm_put(p, " rx=");
  p = mm_int(p, (int32_t)n_lines_rx);
  p = mm_put(p, " overs=");
  p = mm_int(p, (int32_t)n_overs);
  p = mm_put(p, " pkts=");
  p = mm_int(p, (int32_t)CH_LINK.n_rx);
  p = mm_put(p, " bad=");
  p = mm_int(p, (int32_t)CH_LINK.n_bad);
  p = mm_put(p, " frames=");
  p = mm_int(p, (int32_t)R.n_frames);
  p = mm_put(p, " drop=");
  p = mm_int(p, (int32_t)R.n_dropped);
  CH_API->say(t);
  return (int)(n_lines_tx << 16 | (n_lines_rx & 0xFFFFu));
}

#ifndef CHAT_BT
int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  (void)ram;
  (void)ram_len;
  chat_start(api);
  for (;;) {
    if (api->poll()) break;
    if (chat_pass(api->ms())) break;
    api->delay_us(1000);
  }
  return chat_finish();
}
#endif

#ifdef CHAT_BT
/* the shared Bluetooth layer's hooks (mod/bt/bt.h): it owns the loop and calls api->poll */
int bt_app_start(const mm_api_t *api) {
  chat_start(api);
  return 0;
}

int bt_app_poll(uint32_t now_ms) {
  (void)now_ms;                         /* the layer's own clock; the chat keeps the image's */
  if (!chat_pass(CH_API->ms())) return 0;
  return 1 + (int)(n_lines_tx << 16 | (n_lines_rx & 0xFFFFu));   /* the module's code + 1 */
}

void bt_app_end(void) {
  (void)chat_finish();
}
#endif
