/* gateui.h: USB TRX's talk gate settings screen (Jeff's pick of three mock-ups, 2026-12-26: "Last
   words"). Included by usbvfo.c after uv_t; the values go into uv_tx (usbtx.h).

   During an over uv_slot4 notes the mic's level over the room floor every 4 ms, on the scale the
   gate itself decides by (uv_gate_note). After the over this screen draws the last second of talk
   from those levels, runs the gate over them with the values as they are being changed, and shows
   what it would have dropped:

     row 21-44  a column every 8 ms, 1 dB a pixel (24 at most): solid while the gate is open,
                dotted while it is shut. The dotted lines are +5 dB (shuts under it) and the
                level that opens it again (+8, or the chosen one while that is being changed)
     row 47-50  the bar: the transmitter is on
     line 1     the value the keys change; line 5 how much talk (over +5 dB) is dropped, in ms

   It can't be live: a flush takes 20-40 ms and the voice needs its next slots every 4 ms.
   Keys: UP / DOWN change the value, # the next one (mute, easy reopening, reopen level), * take
   10's settings 1, 2, 3 and 1 again (1 from anything else; let go within a second: held for 3 s it
   is the core's keypad lock, as everywhere), MENU saves, EXIT puts the old values back, PTT an
   over with the values on the screen (then its words).

   The saved values: 8-byte records in the 416 bytes at the end of the FuSotto outbox that no
   recording or sender's payload reaches (outbox.h: the payload's 101 groups end at 0x19FE60).
   A save only programs the next blank record, so no erase and nothing else is touched, and a cut
   power leaves the one before it valid. After 52 saves the sector is erased, but only when it holds
   nothing but our records there and no sender's payload in front of them. FUSOTX erases that sector
   itself for a recording over 74 s: the gate is then at its defaults again.
   No division, no writable statics. SPDX-License-Identifier: MIT */
#ifndef K6_GATEUI_H
#define K6_GATEUI_H

#define GATE_MUTE_MIN 8              /* 40 ms: take 8 clipped at 40 */
#define GATE_MUTE_MAX 30             /* 150 ms: 135 is the longest tried (take 9) */
#define GATE_WIN_MAX 80              /* 400 ms */
#define GATE_OPEN_MIN 5              /* the closing level: under it the gate would chatter */
#define GATE_OPEN_MAX 8              /* the full lock's own level */
#define GATE_AT 0x19FE60u
#define GATE_RECS 52u
#define GATE_MARK 0x5447u            /* "GT" */
#define GR 30                        /* the picture's rows (lcd_wf's most) */

static __attribute__((noinline)) void gate_copy(uv_gate_t *d, const uv_gate_t *f) {
  d->mute = f->mute;
  d->win = f->win;
  d->open = f->open;
}

static __attribute__((noinline)) int gate_same(const uv_gate_t *a, const uv_gate_t *b) {
  return a->mute == b->mute && a->win == b->win && a->open == b->open;
}

static int gate_ok(const uv_gate_t *g) {
  return g->mute >= GATE_MUTE_MIN && g->mute <= GATE_MUTE_MAX && g->win >= g->mute && g->win <= GATE_WIN_MAX
         && g->open >= GATE_OPEN_MIN && g->open <= GATE_OPEN_MAX;
}

/* the last valid record into g (left alone if there is none). Returns the first blank record after
   everything written, GATE_RECS when full, or -1: something there isn't ours */
static int gate_scan(const k6_api_t *api, uv_gate_t *g) {
  uint32_t r[2], i;
  int next = 0, alien = 0;
  for (i = 0; i < GATE_RECS; i++) {
    uv_gate_t v;
    if (api->fl_read(GATE_AT + 8u * i, r, 8)) return -1;
    if ((r[0] & r[1]) == 0xFFFFFFFFu) continue;
    next = (int)i + 1;
    v.mute = (uint8_t)(r[0] >> 16), v.win = (uint8_t)(r[0] >> 24), v.open = (uint8_t)r[1];
    if ((r[0] & 0xFFFFu) != GATE_MARK) alien = 1;
    else if ((r[1] >> 8) == ((~(r[0] >> 16) & 0xFFFFu) ^ (v.open << 16)) && gate_ok(&v)) gate_copy(g, &v);
  }
  return alien ? -1 : next;
}

/* 0 saved, or -1 */
static int gate_save(const k6_api_t *api, const uv_gate_t *g) {
  uint32_t r[2], back[2], i;
  uv_gate_t was = {0, 0, 0};
  int n = gate_scan(api, &was);
  if (n < 0) return -1;
  if (gate_same(&was, g)) return 0;
  if (n >= (int)GATE_RECS) {
    for (i = GATE_AT & ~4095u; i < GATE_AT; i += 4) {
      if (api->fl_read(i, r, 4) || r[0] != 0xFFFFFFFFu) return -1;   /* a sender's payload */
    }
    if (api->fl_erase(GATE_AT & ~4095u)) return -1;
    n = 0;
  }
  r[0] = GATE_MARK | (uint32_t)g->mute << 16 | (uint32_t)g->win << 24;
  r[1] = g->open | ((~(r[0] >> 16) & 0xFFFFu) ^ ((uint32_t)g->open << 16)) << 8;
  i = GATE_AT + 8u * (uint32_t)n;
  if (api->fl_prog(i, r, 8) || api->fl_read(i, back, 8)) return -1;
  return back[0] == r[0] && back[1] == r[1] ? 0 : -1;
}

/* "usbvfo gate 80 250 +5" on the serial port (win 0: no easy window) */
static void gate_say(const k6_api_t *api, const uv_gate_t *g, const char *how) {
  char l[48], *p = ui_dec(ui_put(l, "usbvfo gate "), 5u * g->mute, 1);
  *p++ = ' ';
  p = ui_dec(p, g->win == g->mute ? 0u : 5u * g->win, 1);
  ui_put(ui_dec(ui_put(p, " +"), g->open, 1), how);
  api->say(l);
}

static void gate_move(uv_gate_t *g, int sel, int d) {
  int v;
  if (sel == 0) {
    v = g->mute + d;
    if (v < GATE_MUTE_MIN || v > GATE_MUTE_MAX) return;
    if (g->win == g->mute || g->win < v) g->win = (uint8_t)v;   /* no window stays none */
    g->mute = (uint8_t)v;
  } else if (sel == 1) {                 /* none, then the 25 ms steps over the mute */
    if (d > 0) {
      for (v = 0; v <= g->win; v += 5) __asm__ volatile("" : "+r"(v));   /* (else a divide) */
      if (v <= GATE_WIN_MAX) g->win = (uint8_t)v;
    } else {
      for (v = GATE_WIN_MAX; v >= g->win; v -= 5) __asm__ volatile("" : "+r"(v));
      g->win = (uint8_t)(v <= g->mute ? g->mute : v);
    }
  } else {
    v = g->open + d;
    if (v >= GATE_OPEN_MIN && v <= GATE_OPEN_MAX) g->open = (uint8_t)v;
  }
}

/* n pixels from x, y, step apart, down or to the right */
static __attribute__((noinline)) void gate_line(uint8_t *b, int x, int y, int n, int down, int step) {
  for (; n > 0; n -= step) {
    if (x < 128 && y >= 0) b[16 * y + (x >> 3)] |= (uint8_t)(0x80 >> (x & 7));
    if (down) y += step;
    else x += step;
  }
}

/* the picture into b from the noted levels; returns the talk dropped, in ms, or -1: no talk noted */
static int gate_draw(uint8_t *b, const uv_gate_log_t *h, const uv_gate_t *g, int sel) {
  uint32_t i, end, k;
  int n = 20 * GATE_WIN_MAX, st = 1, cut = 0;     /* shut and locked, as an over starts */
  for (i = 0; i < 16u * GR; i++) b[i] = 0;
  gate_line(b, 0, 24 - 5, 128, 0, 4);
  gate_line(b, 2, 24 - (sel == 2 ? g->open : 8), 126, 0, 4);
  /* the window ends 200 ms after the last loud level */
  for (end = h->n; end && h->lv[(end - 1u) & (UV_GATE_LV - 1u)] < 8u; end--) {
    if (h->n - end >= UV_GATE_LV - 1u) return -1;
  }
  if (!end) return -1;
  end = end + 50u < h->n ? end + 50u : h->n;
  k = end > 256u ? end - 256u : 0;
  if (h->n - k > UV_GATE_LV) k = h->n - UV_GATE_LV;
  for (i = 0; k < end; k++, i++) {
    int v = h->lv[k & (UV_GATE_LV - 1u)], x = (int)(i >> 1);
    /* uv_slot4's gate, 16 slots (4 ms) at a time */
    if (!st) {
      if (v >= 8) n = n > 64 ? n - 64 : 0;
      else if (v >= 5) n = n > 16 ? n - 16 : 0;
      else if ((n += 16) >= 20 * g->mute) st = 1;
    } else if (v >= (n < 20 * g->win ? g->open : 8)) {
      st = n = 0;
    } else if (n < 20 * GATE_WIN_MAX) {
      n += 16;
    }
    if (st) {
      if (v >= 5) cut += 4;
      gate_line(b, x, 24 - v, v, 1, 3);
    } else {
      gate_line(b, x, 24 - v, v, 1, 1);
      gate_line(b, x, 26, 4, 1, 1);
    }
  }
  return cut;
}

/* take 10's four settings: mute, window, reopen level */
static const uv_gate_t GATE_SET[4] = {{14, 40, 5}, {14, 40, 6}, {16, 50, 5}, {22, 22, 5}};

/* which of them these are, or -1 */
static __attribute__((noinline)) int gate_which(const uv_gate_t *g) {
  int i;
  for (i = 3; i >= 0; i--) {
    if (gate_same(g, &GATE_SET[i])) break;
  }
  return i;
}

static void transmit(uv_t *s, uint32_t test);

/* the screen, until MENU or EXIT (or the module's end) */
static void gate_ui(uv_t *s) {
  const k6_api_t *api = s->api;
  uint32_t room, t_ptt = api->ms();
  uv_gate_log_t *h = uv_gate_log(api, &room);
  uint8_t *b;
  uv_gate_t old;
  int k = 0, sel = 0, lock = -1, was, star = 0;
  uint32_t t_star = 0;
  char l[24], *p;
  if (!h) {
    note(s, "NO ROOM");
    return;
  }
  b = (uint8_t *)(h + 1);
  gate_copy(&old, &s->gate);
  if (s->big) api->lcd_big(1, 0);
  ui_text(&s->u, 2, "");
  api->lcd_bar(4, 0, 0);
  while (!km_power_switch_off() && !(UV_RUN_MS && api->ms() >= UV_RUN_MS)) {
    was = lock;
    lock = api->key_locked();
    if (was == 1 && !lock) s->u.key = '*';   /* the hold that unlocked it isn't a press */
    if (k || lock != was) {
      int cut = gate_draw(b, h, &s->gate, sel);
      was = gate_which(&s->gate);
      p = ui_put(l, "TALK GATE   ");
      if (was < 0) ui_put(p, "   CUSTOM");
      else ui_dec(ui_put(p, "SETTING "), (uint32_t)was, 1);
      ui_text(&s->u, 0, l);
      p = sel == 0 ? ui_dec(ui_put(l, "MUTE AFTER "), 5u * s->gate.mute, 1)
          : sel == 1 ? (s->gate.win == s->gate.mute ? ui_put(l, "NO EASY REOPENING")
                                                   : ui_dec(ui_put(l, "EASY UNTIL "), 5u * s->gate.win, 1))
                     : ui_dec(ui_put(l, "REOPEN AT +"), s->gate.open, 1);
      if (sel == 2) ui_put(p, " DB");
      else if (sel == 0 || s->gate.win != s->gate.mute) ui_put(p, " MS");
      ui_text(&s->u, 1, l);
      if (cut < 0) p = ui_put(l, "PTT: TALK");
      else {
        p = ui_dec(ui_put(l, "CUT "), (uint32_t)cut, 1);
        if (cut < 100) p = ui_put(p, "MS");
      }
      ui_put(p, " #NEXT M:SAVE");
      ui_text(&s->u, 5, lock ? "LOCKED: HOLD * 3S" : l);
      api->lcd_wf(b, GR, 0);
      ui_now(&s->u);
    }
    k = ui_key(&s->u);
    if (k == 'X') {
      gate_copy(&s->gate, &old);
      note(s, "NOT CHANGED");
      break;
    }
    if (k == 'M') {
      k = gate_save(api, &s->gate);
      gate_say(api, &s->gate, k ? " not saved" : " saved");
      note(s, k ? "NOT SAVED: THIS RUN" : "SAVED");
      break;
    }
    if (k == '#') sel = sel == 2 ? 0 : sel + 1;
    if (k == 'U' || k == 'D') gate_move(&s->gate, sel, k == 'U' ? 1 : -1);
    /* * counts when it is let go, so the 3 s hold that locks the keypad changes nothing */
    if (k == '*') {
      k = 0;
      t_star = api->ms();
      star = 1;
    } else if (star && s->u.key != '*') {
      star = 0;
      if (api->ms() - t_star < 1000u) {
        k = gate_which(&s->gate);
        k = k == 1 || k == 2 ? k + 1 : 1;
        gate_copy(&s->gate, &GATE_SET[k]);
      }
    }
    if (rd(GPIOA_IDR) & PTT_PIN) {
      t_ptt = api->ms();
    } else if (api->ms() - t_ptt >= UV_PTT_MS) {
      transmit(s, 0);
      t_ptt = api->ms();
      k = 1;                             /* its words, drawn next time round */
    }
    api->delay_us(5000);
  }
  api->lcd_wf(b, 0, 0);
  if (s->big) api->lcd_big(1, 1);
}
#endif
