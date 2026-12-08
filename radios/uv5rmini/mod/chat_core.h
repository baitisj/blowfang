/* chat_core.h: the radio-free part of the Mini's keyboard chat module (mod/chat.c): the line
 * being typed, the scrollback, the gears, the keys of a BLE keyboard's boot reports and of the
 * radio's keypad, and the cutting of a frame into pieces and their putting back together.
 *
 * Nothing here calls the image: it is plain C with no libc and no divide, so the same file
 * builds into the module (pi32v2) and into the PC's test (mod/host/chat_host.c).
 *
 * Pieces are the plain-KISS pieces a Ragtime sends and reads behind a modem "without
 * extensions": a frame of up to 255 bytes cut into pieces, each a
 * 2-byte header (the frame's number; index << 4 | count, count 1..15) and a run of the frame's
 * bytes. One piece rides in one link packet (c/k6/mod/minilink.h, 40 data bytes), so a piece
 * carries up to CHAT_PIECE_DATA = 38 bytes of frame. What goes inside a frame (the Hello and
 * chat records) is Ragtime's layout and lives in its own header, written from the facts file.
 * SPDX-License-Identifier: MIT */
#ifndef CHAT_CORE_H
#define CHAT_CORE_H
#include <stdint.h>

#ifndef CHAT_MAX
#define CHAT_MAX 120                    /* characters in a line being typed */
#endif
#ifndef CHAT_SB
#define CHAT_SB 24                      /* lines kept in the scrollback */
#endif
#define CHAT_SB_TEXT 136                /* a scrollback line: a call sign, ": " and a whole line */
#define CHAT_FRAME_MAX 255
#define CHAT_PIECE_MAX 40               /* a link packet's data (ML_MAX) */
#define CHAT_PIECE_DATA (CHAT_PIECE_MAX - 2)
#define CHAT_PIECES_MAX 15

/* ---- key events: from the keyboard (chat_hid) and the radio's keys (chat_pad) ---- */
enum {
  CK_NONE = 0,
  /* 0x20..0x7E: a character */
  CK_ENTER = 0x100,
  CK_BS,
  CK_DEL,
  CK_LEFT,
  CK_RIGHT,
  CK_HOME,
  CK_END,
  CK_UP,                                /* gear up */
  CK_DOWN,                              /* gear down */
  CK_PGUP,                              /* scroll back */
  CK_PGDN,
  CK_ESC,                               /* clear the line */
  CK_QUIT,                              /* end the module */
};

/* what chat_key asks of the module */
enum {
  CA_NONE = 0,
  CA_DRAW,                              /* the line, the scrollback or the gear changed */
  CA_SEND,                              /* Enter on a line with text: chat_take gives it */
  CA_GEAR,                              /* the gear changed (and redraw) */
  CA_QUIT,
};

/* ---- the gears ---- */
typedef struct {
  uint16_t baud;
  uint16_t reg72;                       /* the rate: baud x 10.32444 */
  uint16_t txgain;                      /* REG_70 while sending: the deviation */
  uint8_t pkts;                         /* packets one over carries inside the image's 10 s */
  uint8_t heard;                        /* 1: the Mini's receiver is known to work at this rate */
} chat_gear_t;

/* Rows as the rate trials stand on 2026-12-08 (docs/uv5rmini-characteristics.md): 2400, 4800
 * and 6347 proven both ways against the Pluto, 1200 on trial. Gear 1 is the default. txgain is
 * REG_70 for the data: 0x00C0 (gain 0x40) is 3 kHz at 2400, where the link's old 0x00E0 was
 * 5.7 kHz; at 6347 the Pluto read nothing under gain 0x30, so that gear sits at 0x50. pkts:
 * what one over carries inside the image's 10 s with the lead and the call sign (link.h's
 * link_many_now: a packet pair is 2.1 s at 1200, 1.22 s at 2400; five at most). The module
 * takes these rows from mod/link.h's LINK_GEAR when it is built with LINK_GEARS. */
#ifndef CHAT_GEARS
#define CHAT_GEARS 4
#endif
static const chat_gear_t chat_gears[CHAT_GEARS] = {
    {1200, 0x3065, 0x00C0, 3, 0},
    {2400, 0x60CB, 0x00C0, 5, 1},
    {4800, 0xC195, 0x00C0, 5, 1},
    {6347, 0xFFFF, 0x00D0, 5, 1},
};
#ifndef CHAT_GEAR_DEFAULT
#define CHAT_GEAR_DEFAULT 1
#endif
#ifndef CHAT_GEAR_TOP
#define CHAT_GEAR_TOP (CHAT_GEARS - 1)  /* the fastest gear Up may reach */
#endif
#ifndef CHAT_GEAR_BOTTOM
#define CHAT_GEAR_BOTTOM 0              /* the slowest Down may reach */
#endif

/* ---- the state ---- */
typedef struct {
  uint8_t kind;                         /* CL_* */
  char text[CHAT_SB_TEXT];
} chat_sbline_t;
enum {
  CL_RX = 1,                            /* another station's line */
  CL_TX,                                /* our own, sent */
  CL_NOTE,                              /* the module's own note */
};

typedef struct {
  char line[CHAT_MAX + 1];
  int len, cur;
  chat_sbline_t sb[CHAT_SB];
  int sb_head, sb_n;                    /* the next slot; lines kept */
  int scroll;                           /* lines scrolled back from the newest */
  int gear;
  /* the radio keypad's multi-tap */
  int tap_key, tap_n, tap_shift;
  uint32_t tap_ms;
  /* the keyboard's last boot report */
  uint8_t hid_last[8];
} chat_t;

static inline void chat_copy(char *d, const char *s, int max) {
  int i = 0;
  while (s[i] && i < max - 1) d[i] = s[i], i++;
  d[i] = 0;
}

static inline void chat_init(chat_t *c) {
  uint8_t *p = (uint8_t *)c;
  for (unsigned i = 0; i < sizeof *c; i++) p[i] = 0;
  c->gear = CHAT_GEAR_DEFAULT;
  c->tap_key = -1;
}

/* a line into the scrollback: call (or 0) ": " text */
static inline void chat_sb_add(chat_t *c, int kind, const char *call, const char *text) {
  chat_sbline_t *l = &c->sb[c->sb_head];
  int n = 0;
  l->kind = (uint8_t)kind;
  if (call) {
    while (*call && n < CHAT_SB_TEXT - 3) l->text[n++] = *call++;
    l->text[n++] = ':', l->text[n++] = ' ';
  } else if (kind == CL_TX) {
    l->text[n++] = '>', l->text[n++] = ' ';   /* our own lines: no call in front */
  }
  while (*text && n < CHAT_SB_TEXT - 1) l->text[n++] = *text++;
  l->text[n] = 0;
  c->sb_head = c->sb_head + 1 == CHAT_SB ? 0 : c->sb_head + 1;
  if (c->sb_n < CHAT_SB) c->sb_n++;
  c->scroll = 0;
}

/* Word wrap for a screen `cols` wide: the row that starts at text + at, as its length (0 at
 * the end) and, in *next, where the row after it starts. A row breaks at its last space when
 * the next word would not fit, and the space itself is not drawn; a word longer than the row
 * is cut. */
static inline int chat_wrap(const char *text, int len, int at, int cols, int *next) {
  int n = len - at, brk = -1;
  if (n <= 0) {
    *next = len;
    return 0;
  }
  if (n <= cols) {
    *next = len;
    return n;
  }
  for (int i = cols; i > 0; i--)
    if (text[at + i] == ' ') {
      brk = i;
      break;
    }
  if (brk < 0) {
    *next = at + cols;
    return cols;
  }
  *next = at + brk + 1;
  return brk;
}

/* the rows a scrollback line takes, wrapped as chat_wrap does (at least 1) */
static inline int chat_wrap_rows(const char *text, int len, int cols) {
  int at = 0, rows = 0, next;
  while (chat_wrap(text, len, at, cols, &next)) rows++, at = next;
  return rows ? rows : 1;
}

/* the k-th newest scrollback line (0 the newest), or 0 */
static inline const chat_sbline_t *chat_sb_get(const chat_t *c, int k) {
  int i;
  if (k < 0 || k >= c->sb_n) return 0;
  i = c->sb_head - 1 - k;
  if (i < 0) i += CHAT_SB;
  return &c->sb[i];
}

/* the line typed so far, taken for sending: copied out (NUL ended), the line cleared */
static inline int chat_take(chat_t *c, char *out) {
  int n = c->len;
  for (int i = 0; i < n; i++) out[i] = c->line[i];
  out[n] = 0;
  c->len = c->cur = 0;
  c->line[0] = 0;
  return n;
}

static inline int chat_gear_set(chat_t *c, int g) {
  if (g < CHAT_GEAR_BOTTOM) g = CHAT_GEAR_BOTTOM;
  if (g > CHAT_GEAR_TOP) g = CHAT_GEAR_TOP;
  if (g == c->gear) return 0;
  c->gear = g;
  return 1;
}

/* one key event into the chat: what the module should do about it */
static inline int chat_key(chat_t *c, int k) {
  int i;
  if (k >= 0x20 && k < 0x7F) {
    if (c->len >= CHAT_MAX) return CA_NONE;
    for (i = c->len; i > c->cur; i--) c->line[i] = c->line[i - 1];
    c->line[c->cur++] = (char)k;
    c->line[++c->len] = 0;
    return CA_DRAW;
  }
  switch (k) {
    case CK_ENTER:
      return c->len ? CA_SEND : CA_NONE;
    case CK_BS:                         /* the character left of the cursor */
    case CK_DEL:                        /* the one under it */
      if (k == CK_BS) {
        if (!c->cur) return CA_NONE;
        c->cur--;
      } else if (c->cur >= c->len) {
        return CA_NONE;
      }
      for (i = c->cur; i < c->len; i++) c->line[i] = c->line[i + 1];
      c->len--;
      return CA_DRAW;
    case CK_LEFT:
      if (!c->cur) return CA_NONE;
      c->cur--;
      return CA_DRAW;
    case CK_RIGHT:
      if (c->cur >= c->len) return CA_NONE;
      c->cur++;
      return CA_DRAW;
    case CK_HOME:
      c->cur = 0;
      return CA_DRAW;
    case CK_END:
      c->cur = c->len;
      return CA_DRAW;
    case CK_ESC:
      c->len = c->cur = 0;
      c->line[0] = 0;
      return CA_DRAW;
    case CK_UP:
      return chat_gear_set(c, c->gear + 1) ? CA_GEAR : CA_NONE;
    case CK_DOWN:
      return chat_gear_set(c, c->gear - 1) ? CA_GEAR : CA_NONE;
    case CK_PGUP:
      if (c->scroll + 1 >= c->sb_n) return CA_NONE;
      c->scroll++;
      return CA_DRAW;
    case CK_PGDN:
      if (!c->scroll) return CA_NONE;
      c->scroll--;
      return CA_DRAW;
    case CK_QUIT:
      return CA_QUIT;
    default:
      return CA_NONE;
  }
}

/* ---- a BLE (or USB) keyboard's boot report: 8 bytes, [0] the modifiers, [2..7] the keys
 * held (HID usage page 7). Keys newly down since the last report become events, up to max of
 * them; returns how many. US layout. ---- */
#define CHAT_MOD_CTRL 0x11u
#define CHAT_MOD_SHIFT 0x22u
/* the keys that are not characters (and Ctrl+Q); CK_NONE for the rest */
static inline int chat_hid_key(int u, int mods) {
  if ((mods & CHAT_MOD_CTRL) && u == 0x14) return CK_QUIT;        /* Ctrl+Q */
  switch (u) {
    case 0x28:                          /* Enter */
    case 0x58:                          /* keypad Enter */
      return CK_ENTER;
    case 0x29:
      return CK_ESC;
    case 0x2A:
      return CK_BS;
    case 0x4C:
      return CK_DEL;
    case 0x4A:
      return CK_HOME;
    case 0x4D:
      return CK_END;
    case 0x4B:
      return CK_PGUP;
    case 0x4E:
      return CK_PGDN;
    case 0x4F:
      return CK_RIGHT;
    case 0x50:
      return CK_LEFT;
    case 0x51:
      return CK_DOWN;
    case 0x52:
      return CK_UP;
    default:
      return CK_NONE;
  }
}
static inline int chat_hid_usage(int u, int mods) {
  static const char lower[] = "abcdefghijklmnopqrstuvwxyz1234567890";
  static const char upper[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()";
  static const char punct_lo[] = " -=[]\\#;'`,./";       /* usages 0x2C..0x38 */
  static const char punct_hi[] = " _+{}|~:\"~<>?";
  int sh = (mods & CHAT_MOD_SHIFT) != 0;
  if ((mods & CHAT_MOD_CTRL) && u == 0x14) return CK_QUIT;        /* Ctrl+Q */
  if (u >= 0x04 && u <= 0x27) return (sh ? upper : lower)[u - 0x04];
  if (u >= 0x2C && u <= 0x38) return (sh ? punct_hi : punct_lo)[u - 0x2C];
  return chat_hid_key(u, mods);
}

static inline int chat_hid(chat_t *c, const uint8_t *rep, int *ev, int max) {
  int n = 0;
  for (int i = 2; i < 8; i++) {
    int u = rep[i], was = 0, k;
    if (u < 0x04) continue;             /* none, or the keyboard's rollover error */
    for (int j = 2; j < 8; j++)
      if (c->hid_last[j] == u) was = 1;
    if (was || n >= max) continue;
    k = chat_hid_usage(u, rep[0]);
    if (k != CK_NONE) ev[n++] = k;
  }
  for (int i = 0; i < 8; i++) c->hid_last[i] = rep[i];
  return n;
}

/* ---- the radio's keypad: phone-style multi-tap. Key codes as mm_api_t.keys gives them
 * (mod/mini_mod.h; the map in docs/uv5rmini-characteristics.md). ---- */
#define CHAT_TAP_MS 900u
static inline int chat_pad_digit(int code) {
  switch (code) {
    case 0x33: return 1;
    case 0x32: return 2;
    case 0x31: return 3;
    case 0x23: return 4;
    case 0x22: return 5;
    case 0x21: return 6;
    case 0x13: return 7;
    case 0x12: return 8;
    case 0x11: return 9;
    case 0x20: return 0;
    default: return -1;
  }
}

static inline const char *chat_tap_set(int d) {
  static const char *const set[10] = {
      " 0",
      ".,?!-'/@1",
      "abc2",
      "def3",
      "ghi4",
      "jkl5",
      "mno6",
      "pqrs7",
      "tuv8",
      "wxyz9",
  };
  return set[d];
}

/* the character a tap run stands for */
static inline int chat_tap_char(const chat_t *c) {
  const char *s = chat_tap_set(c->tap_key);
  int n = 0, i = c->tap_n, ch;
  while (s[n]) n++;
  while (i >= n) i -= n;                /* no divide routine on the radio */
  ch = s[i];
  if (c->tap_shift && ch >= 'a' && ch <= 'z') ch -= 32;
  return ch;
}

/* A radio key went down (code; long: held past a second, given once more). Returns a key
 * event, or CK_NONE. A digit pressed again within CHAT_TAP_MS steps through its letters:
 * the character in the line is replaced in place (a CK_BS then the new one, through ev). */
static inline int chat_pad(chat_t *c, int code, int lng, uint32_t now, int *ev, int max) {
  int d = chat_pad_digit(code), n = 0;
  if (max < 2) return 0;
  if (d >= 0) {
    if (lng) return 0;
    if (d == c->tap_key && now - c->tap_ms < CHAT_TAP_MS) {
      c->tap_n++;
      ev[n++] = CK_BS;
    } else {
      c->tap_key = d;
      c->tap_n = 0;
    }
    c->tap_ms = now;
    ev[n++] = chat_tap_char(c);
    return n;
  }
  c->tap_key = -1;
  switch (code) {
    case 0x02: ev[n++] = CK_UP; break;            /* UP */
    case 0x01: ev[n++] = CK_DOWN; break;          /* DOWN */
    case 0x03: ev[n++] = CK_ENTER; break;         /* MENU */
    case 0x00: ev[n++] = lng ? CK_ESC : CK_BS; break;     /* EXIT */
    case 0x30: c->tap_shift ^= 1; break;          /* *: capitals on and off */
    case 0x10: if (!lng) ev[n++] = ' '; break;    /* #: a space */
    case 0xD0: ev[n++] = CK_PGUP; break;          /* the side key */
    case 0xD2: ev[n++] = CK_PGDN; break;          /* MINUS */
    default: break;
  }
  return n;
}

/* ---- pieces ---- */

/* Cuts a frame of n bytes (1..255) into pieces of at most `each` data bytes behind the 2-byte
 * header; piece i goes to out[i] (CHAT_PIECE_MAX bytes each), its length to len[i]. Returns the
 * count, or 0 when the frame needs more than 15 pieces. */
static inline int chat_pieces(const uint8_t *f, int n, int num, int each, uint8_t out[][CHAT_PIECE_MAX],
                              uint8_t *len) {
  int count = 0, i, k;
  if (each > CHAT_PIECE_DATA) each = CHAT_PIECE_DATA;
  if (n <= 0 || n > CHAT_FRAME_MAX || each <= 0) return 0;
  for (k = n; k > 0; k -= each) count++;
  if (count > CHAT_PIECES_MAX) return 0;
  for (i = 0; i < count; i++) {
    int at = i * each, m = n - at < each ? n - at : each;
    out[i][0] = (uint8_t)num;
    out[i][1] = (uint8_t)(i << 4 | count);
    for (k = 0; k < m; k++) out[i][2 + k] = f[at + k];
    len[i] = (uint8_t)(2 + m);
  }
  return count;
}

/* Reassembly: a few frames under way at once, keyed by their number. Pieces come in any
 * order and twice (every packet goes out twice); a frame is whole when all its pieces are in.
 * A frame whose pieces are not all in after CHAT_RX_MS is dropped. */
#ifndef CHAT_RX_SLOTS
#define CHAT_RX_SLOTS 3
#endif
#define CHAT_RX_MS 60000u
#define CHAT_COPY_MS 20000u              /* an over is 10 s at most: copies of a frame come inside it */
typedef struct {
  uint8_t used, num, count;
  uint16_t have;                        /* a bit per piece */
  uint8_t plen[CHAT_PIECES_MAX];        /* data bytes of each piece */
  uint8_t data[CHAT_PIECES_MAX][CHAT_PIECE_DATA];
  uint32_t t0;
} chat_rxslot_t;

typedef struct {
  chat_rxslot_t s[CHAT_RX_SLOTS];
  uint8_t done_num[4];                  /* frames given out lately, so their copies are not given twice */
  uint8_t done_n, done_at;              /* how many of them are set; the slot the next goes to */
  uint32_t done_t[4];                   /* when: a copy comes within seconds, a number reused later is a new frame */
  uint32_t n_pieces, n_frames, n_dropped, n_bad;
} chat_rx_t;

/* one piece in (p, n: header + data). Returns the frame's length into f when it is whole, else 0 */
static inline int chat_rx_piece(chat_rx_t *r, const uint8_t *p, int n, uint32_t now, uint8_t *f) {
  int num, idx, count, i, len, best = -1;
  chat_rxslot_t *s = 0;
  if (n < 3) {
    r->n_bad++;
    return 0;
  }
  num = p[0], idx = p[1] >> 4, count = p[1] & 15;
  if (!count || idx >= count || n - 2 > CHAT_PIECE_DATA) {
    r->n_bad++;
    return 0;
  }
  r->n_pieces++;
  for (i = 0; i < 4; i++)
    if (i < r->done_n && r->done_num[i] == num && now - r->done_t[i] < CHAT_COPY_MS) return 0;   /* a copy */
  for (i = 0; i < CHAT_RX_SLOTS; i++) {                             /* stale slots go */
    if (r->s[i].used && now - r->s[i].t0 > CHAT_RX_MS) r->s[i].used = 0, r->n_dropped++;
  }
  for (i = 0; i < CHAT_RX_SLOTS; i++)
    if (r->s[i].used && r->s[i].num == num && r->s[i].count == count) s = &r->s[i];
  if (!s) {
    for (i = 0; i < CHAT_RX_SLOTS; i++) {
      if (!r->s[i].used) {
        best = i;
        break;
      }
      if (best < 0 || (int32_t)(r->s[i].t0 - r->s[best].t0) < 0) best = i;   /* else the oldest goes */
    }
    s = &r->s[best];
    if (s->used) r->n_dropped++;
    s->used = 1, s->num = (uint8_t)num, s->count = (uint8_t)count, s->have = 0, s->t0 = now;
  }
  if (!(s->have & (1u << idx))) {
    s->have |= (uint16_t)(1u << idx);
    s->plen[idx] = (uint8_t)(n - 2);
    for (i = 0; i < n - 2; i++) s->data[idx][i] = p[2 + i];
  }
  if (s->have != (uint16_t)((1u << count) - 1)) return 0;
  for (len = 0, i = 0; i < count; i++)
    for (int k = 0; k < s->plen[i] && len < CHAT_FRAME_MAX; k++) f[len++] = s->data[i][k];
  s->used = 0;
  r->done_num[r->done_at] = (uint8_t)num;                          /* the last four, a ring */
  r->done_t[r->done_at] = now;
  r->done_at = (uint8_t)((r->done_at + 1) & 3);
  if (r->done_n < 4) r->done_n++;
  r->n_frames++;
  return len;
}

#endif
