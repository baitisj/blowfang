/* pig16_tx.h: PigAlarm's over as quick 16-FSK (blowfang docs/pigfsk.md, modem/pigfsk.py), the
 * on-air mode Jeff chose as the final cut on 2026-12-17, sent by the UV-5R Mini's relay
 * (mini/pignus.c -D PIG_16FSK=1) into the cross-band repeater (440.850 MHz in with PL 100 Hz,
 * 145.750 out), where a K6 decodes it (blowfang c/k6/mod/pig16rx.c, or k6/pig16alarm.c here).
 *
 * The over is blowfang's radios/uv5rmini/mod/pig16tx.c's, on one clock (the image's 100 us
 * ticks), but in steps that never wait long, because Bluetooth runs beside it (nusimg.c: the
 * P4's link must be served while a 12 to 17 s over goes out):
 *   the channel clear for half a second (link.h's rule), key up, PL 100 Hz alone for
 *   P16_LEAD_MS, AG7EW in Morse (800 Hz, 25 wpm), 300 ms of PL, the packet P16 copies times
 *   (P16_GAP_MS of PL between), 300 ms, AG7EW again, P16_TAIL_MS of PL, key down.
 * A packet: the line's 30 bytes (pigmsg.h pig_short: padded with spaces), CRC-16, the K=7 rate 1/3
 * code, interleaved, 240 symbols of 20 ms (n = 160), each a tone 600 + k x 50 Hz from the BK4829's
 * tone generator (REG_71 a word a symbol, pft_bk_word; REG_70 its level), phase continuous,
 * back to back. The PL comes from the sub-audio generator (REG_51, REG_07), written again after
 * every key-up: the image clears REG_51 there. The image keys for at most 10 s, so the over keys
 * down and up again every P16_KEY_MS without stopping its clock: the element in flight loses a
 * few ms, which the code absorbs, and the repeater never drops (pig16tx.c's bench, 12-17).
 *
 * Timing: each element (a symbol, a Morse unit, 100 ms of PL) begins at an absolute tick
 * (t_next); p16_tx_step writes its registers once it is due, and when the next one is due
 * within P16_SPIN_TK it waits for it, so an edge is late by one tick (100 us) at most however
 * often the caller comes back. The caller: p16_tx_begin, then p16_tx_step every ms or so until
 * it gives 0, how it ended in x->r (link.h's: 0 sent, -2 the channel stayed busy 15 s, -3 the
 * image refused to key).
 * Needs link.h (link_t, link_arm, link_quiet, srx_off, the clear rule) and a level 3 image.
 * SPDX-License-Identifier: MIT */
#ifndef PIG16_TX_H
#define PIG16_TX_H
#include "link.h"
#ifdef NUS_HOST
#include "pigfsk_tx.h"                  /* the host tests: -I BLOWFANG/c/common */
#else
#include "../../../c/common/pigfsk_tx.h"
#endif

#ifndef P16_N
#define P16_N 160u                      /* quick: 20 ms a symbol, 4.8 s a packet (the final cut) */
#endif
#ifndef P16_TGAIN
#define P16_TGAIN 0x2Au                 /* REG_70's tone level: ~2.6 kHz direct, 3.5-4.5 after the repeater */
#endif
#ifndef P16_PL_DHZ
#define P16_PL_DHZ 1000u                /* the PL, tenths of a Hz: Jeff's repeater's 100.0 Hz */
#endif
#ifndef P16_PLGAIN
#define P16_PLGAIN 0x4Au                /* REG_51's PL level (~650 Hz deviation) */
#endif
#ifndef P16_LEAD_MS
#define P16_LEAD_MS 1000u               /* PL alone: the repeater opens */
#endif
#ifndef P16_GAP_MS
#define P16_GAP_MS 500u
#endif
#ifndef P16_TAIL_MS
#define P16_TAIL_MS 300u
#endif
#ifndef P16_KEY_MS
#define P16_KEY_MS 9500u                /* key down and up again inside the image's 10 s */
#endif
#ifndef P16_SPIN_TK
#define P16_SPIN_TK 20u                 /* ticks (2 ms): an element due this soon is waited for here */
#endif
#if P16_N != 160 && P16_N != 320 && P16_N != 640 && P16_N != 1280
#error "P16_N: 160, 320, 640 or 1280"
#endif
#define P16_SYM_TK (P16_N * 5u / 4u)    /* a symbol in 100 us ticks: n / 8000 s */
#define P16_TONE_ON (0x8000u | (P16_TGAIN << 8))
#define P16_REG07 ((P16_PL_DHZ * 206489u / 100000u) & 0x1FFFu)
#ifndef P16_CW                          /* the ID's table; a module may give its own and its length */
#ifndef P16_CW_N                        /* (pignus.c -D PIG_16FSK=1: the owner's call, c/common/pigcfg.h) */
#define P16_CW_N 52                     /* AG7EW in Morse units, the first in bit 0, 1 = tone */
#define P16_CW_WORDS {0x5771771Du, 0x0001DD11u}
#endif
static const uint32_t P16_CW[] = P16_CW_WORDS;
_Static_assert(sizeof(P16_CW) * 8 >= P16_CW_N, "Morse ID too short");
#endif
#define P16_CW_TK (LINK_MCW_UNIT_MS * 10u)

enum { P16_IDLE, P16_CLEAR, P16_LEAD, P16_ID1, P16_PRE, P16_PKT, P16_GAP, P16_POST, P16_ID2, P16_TAIL, P16_END };

typedef struct {
  uint8_t sym[PFT_NSYM];                /* the packet's tones */
  uint16_t word[16];                    /* REG_71 for each tone */
  uint32_t t0, t, clear, pa;            /* ms: begun, the last look at the channel, last busy; the power step */
  uint32_t t_next, t_key, t_start;      /* ticks: the next element, the last key-up, the first */
  uint16_t on70, on71, r51, r07;        /* the tone registers as written; REG_51/07 put back at the end */
  uint16_t i, late;                     /* the element in its part; the latest a symbol began (ticks) */
  uint8_t st, copy, copies, keys;
  int r;
} p16_tx_t;

/* 30 bytes (shorter: padded with spaces) into the packet's tones */
static inline void p16_tx_begin(const mm_api_t *api, p16_tx_t *x, const uint8_t *d, int n, uint32_t pa, int copies) {
  uint8_t pay[PFT_PAYLOAD];
  uint32_t k;
  for (k = 0; k < PFT_PAYLOAD; k++) pay[k] = (int)k < n ? d[k] : (uint8_t)' ';
  pft_symbols(pay, x->sym);
  for (k = 0; k < 16u; k++) x->word[k] = pft_bk_word(k, P16_N);
  x->t0 = x->t = x->clear = api->ms();
  x->pa = pa;
  x->copies = (uint8_t)(copies < 1 ? 1 : copies);
  x->st = P16_CLEAR;
  x->copy = x->keys = 0;
  x->i = x->late = 0;
  x->r = 0;
}

/* the PL on (after each key-up: the image clears REG_51 there) */
static inline void p16_pl_on(const mm_api_t *api) {
  if (!P16_PL_DHZ) return;
  api->fd_write(0x51, (uint16_t)(0x9000u | P16_PLGAIN));
  api->fd_write(0x07, (uint16_t)P16_REG07);
}

static inline void p16_tx_end(const mm_api_t *api, link_t *l, p16_tx_t *x, int r) {
  if (x->st > P16_CLEAR) {
    api->fd_write(0x70, 0);
    api->tx_off();
    api->fd_write(0x71, 0);
    api->fd_write(0x51, x->r51);
    api->fd_write(0x07, x->r07);
    l->n_tx++;
    link_arm(api, l);
  }
  x->st = P16_IDLE;
  x->r = r;
}

/* the next element: REG_70, REG_71 and how many ticks it lasts; 0 at the over's end */
static inline int p16_elem(p16_tx_t *x, uint16_t *r70, uint16_t *r71, uint32_t *tk) {
  for (;;) {
    uint32_t ms = 0;
    switch (x->st) {
      case P16_LEAD: ms = P16_LEAD_MS; break;
      case P16_PRE: case P16_POST: ms = 300u; break;
      case P16_GAP: ms = P16_GAP_MS; break;
      case P16_TAIL: ms = P16_TAIL_MS; break;
      case P16_ID1: case P16_ID2:
        if (x->i < P16_CW_N) {
          *r70 = (P16_CW[x->i >> 5] >> (x->i & 31u)) & 1u ? LINK_MCW_ON : 0;
          *r71 = LINK_MCW_WORD;
          *tk = P16_CW_TK;
          x->i++;
          return 1;
        }
        break;
      case P16_PKT:
        if (x->i < PFT_NSYM) {
          *r70 = P16_TONE_ON;
          *r71 = x->word[x->sym[x->i]];
          *tk = P16_SYM_TK;
          x->i++;
          return 1;
        }
        break;
      default:
        return 0;
    }
    if (ms && x->i * 100u < ms) {       /* PL alone, in 100 ms pieces (a key-up may come between) */
      uint32_t m = ms - x->i * 100u;
      *r70 = 0;
      *r71 = x->on71 == 0xFFFFu ? 0 : x->on71;
      *tk = (m > 100u ? 100u : m) * 10u;
      x->i++;
      return 1;
    }
    x->i = 0;                           /* this part is done: the next */
    if (x->st == P16_PKT) x->st = ++x->copy < x->copies ? P16_GAP : P16_POST;
    else if (x->st == P16_GAP) x->st = P16_PKT;
    else x->st++;
  }
}

/* 1 while the over goes on; 0 when it is over, with how in x->r */
static inline int p16_tx_step(const mm_api_t *api, link_t *l, p16_tx_t *x) {
  uint16_t r70 = 0, r71 = 0;
  uint32_t tk = 0, now;
  if (x->st == P16_IDLE) return 0;
  if (x->st == P16_CLEAR) {             /* half a second of a quiet channel first */
    uint32_t ms = api->ms();
    if (ms - x->t < 10u) return 1;
    x->t = ms;
    if (mm_rssi2(api) >= LINK_CLEAR_DBM2) x->clear = ms;
    if (ms - x->t0 > LINK_CLEAR_WAIT_MS) {
      p16_tx_end(api, l, x, -2);
      return 0;
    }
    if (ms - x->clear < LINK_CLEAR_MS) return 1;
    x->r51 = (uint16_t)api->fd_read(0x51);
    x->r07 = (uint16_t)api->fd_read(0x07);
    srx_off(api);
    if (api->tx_on(10000u, x->pa) != 0) {
      link_arm(api, l);
      x->st = P16_IDLE;
      x->r = -3;
      return 0;
    }
    link_quiet(api);                    /* no modem, no tone */
    p16_pl_on(api);
    x->on70 = 0, x->on71 = 0;
    x->keys = 1;
    x->t_start = x->t_key = x->t_next = api->ticks();
    x->st = P16_LEAD;
    x->i = 0;
    return 1;
  }
  now = api->ticks();
  if ((int32_t)(now - x->t_next) < 0) {
    if (x->t_next - now > P16_SPIN_TK) return 1;
    while ((int32_t)(api->ticks() - x->t_next) < 0) {
    }
    now = api->ticks();
  }
  if (!p16_elem(x, &r70, &r71, &tk)) {
    p16_tx_end(api, l, x, 0);
    return 0;
  }
  if (x->st == P16_PKT && now - x->t_next > x->late) x->late = (uint16_t)(now - x->t_next);
  if (now - x->t_key >= P16_KEY_MS * 10u) {   /* the image's 10 s: key down and up again */
    api->tx_off();
    if (api->tx_on(10000u, x->pa) != 0) {
      x->st = P16_END;
      p16_tx_end(api, l, x, -3);
      return 0;
    }
    p16_pl_on(api);
    x->t_key = api->ticks();
    x->keys++;
    x->on70 = x->on71 = 0xFFFFu;        /* the tone again after a keying */
  }
  if (r71 != x->on71) api->fd_write(0x71, x->on71 = r71);
  if (r70 != x->on70) api->fd_write(0x70, x->on70 = r70);
  x->t_next += tk;
  return 1;
}
#endif
