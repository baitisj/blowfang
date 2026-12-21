/* link.h: the UV-5R Mini's end of the data link with a K6 (c/k6/mod/minilink.h, the K6's end
 * c/k6/mod/minilink.c): 64-byte packets through the BK4829's own FSK modem on 440.850, PHY D
 * (plain FSK at 2400 baud). For mod/linkrx.c (the link on the cable) and mod/ble.c built with
 * -D BLE_LINK (the link on the Bluetooth serial pipe).
 *
 * Receiving is the UV-21's receiver for the same chip (radios/uv21/mod/sottorx_core.h,
 * included as it is, with that radio's settings for D/2400): any image from 4 on runs it. Not
 * the FFSK tones a K6's pager and gw.c use by default: the BK4829 never finds a sync in that
 * mode (the K6 sent 76 packets at -53 dBm on 2026-12-07; the UV-21 found the same in November).
 *
 * Sending needs the image's guarded transmitter (level 3, image 6: tx_on, tx_off) and is
 * compiled only into a module built --level 3. An over is the K6's: the channel clear for half
 * a second, tx_on, a lead, the packet twice (each behind 64 bytes of preamble: minilink.h),
 * AG7EW in Morse on the tone generator, tx_off. The image keeps the frequency, the power and
 * the time limit; the module writes only the modem and the tone generator.
 *
 * An over can carry more than one packet (link_tx_many, link_tx_add: mod/ble.c's, for a
 * program that hands it a message in several frames): each twice as before, one behind the
 * other on the one carrier, and the call sign once at the end. Up to LINK_MANY_PKTS, which with
 * the lead and the call sign is 9.3 s of the 10 the image allows a key-up.
 *
 * The fast link (the headset's sotto, Jeff 2026-12-08: "speeding up the over the air data
 * transfers"): -D LINK_COPIES=1 sends each packet once (a K6 and the default send it twice);
 * -D LINK_PRE_NEXT=N puts N preamble bytes (0..ML_PRE, even) in the FIFO before every copy after
 * the over's first, instead of ML_PRE: the carrier is up and the far end's receiver has its clock,
 * so the chip's own 20 bytes are enough there; with either, link_many_now counts what fits in the
 * image's time, up to -D LINK_MANY_PKTS (default 5). At 4800 baud with both, ~20 packets an over.
 * -D LINK_WIDE=1: the sender's packets are minilink.h's ML_WIDE (data in bytes 4..61, no call
 * sign in the packet: the Morse at the over's end IDs), so hssotto puts nine superframes in one.
 * Default builds are byte-identical.
 * SPDX-License-Identifier: MIT */
#ifndef MINI_LINK_H
#define MINI_LINK_H
#include "mini_mod.h"
#include "batt.h"
#include "../../../c/k6/mod/minilink.h"

/* For the bench's rate trials (docs/uv5rmini-characteristics.md, "Faster than 2400"): -D
 * LINK_BAUD=4800 runs both directions at another rate (REG_72 is the rate x 10.32444 in 16
 * bits, so 6347 baud is the register's end; -D LINK_REG72 gives the word itself), -D LINK_REG58
 * another receiver setting than the link's and -D LINK_2B_OR other receive audio filter bits
 * (0x0400 the 300 Hz high-pass off, 0x0200 the 3 kHz low-pass off, 0x0100 the de-emphasis off).
 * mod/linkrx.c -D LINK_TRY_RX steps through those two while it listens.
 *
 * -D LINK_GEARS=1 makes the rate a thing a module changes while it runs (link_gear below, the
 * four of LINK_GEAR): measured on this radio against the Pluto, 2026-12-08, the chip sends and
 * receives at 4800 baud with the settings it has for 2400 and only REG_72 changed, and sends
 * at 6347. Without it the rate is the build's, and the code what it was. */
#ifndef LINK_GEARS
#define LINK_GEARS 0
#endif
#ifndef LINK_BAUD
#define LINK_BAUD ML_BAUD
#endif
#ifndef LINK_REG72
#define LINK_REG72 (LINK_BAUD == ML_BAUD ? ML_REG72 : (LINK_BAUD * 258111ul + 12500ul) / 25000ul)
#endif
#ifndef LINK_REG58
#define LINK_REG58 ML_REG58
#endif
#ifndef LINK_2B_OR
#define LINK_2B_OR 0x0400u              /* the receive audio's 300 Hz high-pass off, as for every plain FSK */
#endif
#define SR_LEN ML_LEN
#define SR_58 LINK_REG58
#if LINK_GEARS
static uint32_t link_baud = LINK_BAUD;                  /* (the receiver's timing follows it) */
static uint16_t link_reg72 = (uint16_t)(LINK_REG72);
#define SR_72 link_reg72
#define SR_BAUD link_baud
#else
#define SR_72 ((uint16_t)(LINK_REG72))
#define SR_BAUD LINK_BAUD
#endif
#define SR_2B_OR LINK_2B_OR
#define SRX_API_GIVEN
#define um_api_t mm_api_t
#include "../../uv21/mod/sottorx_core.h"

typedef struct {
  srx_t rx;
  uint8_t pkt[ML_LEN];                  /* the last packet, plain: type [1], seq [2], n [3], data [4..] */
  uint32_t n_rx, n_bad, n_tx;
  int peak2;                            /* the strongest level since the last packet, dBm x 2 */
  uint16_t r2b, armed;                  /* REG_2B as the link found it, for link_off */
  uint16_t bat_idle, bat_tx;            /* link_send's last over: the battery before it and keyed (mod/batt.h) */
} link_t;

/* tunes to the link's frequency and listens */
static inline void link_arm(const mm_api_t *api, link_t *l) {
  if (!l->armed) l->r2b = api->fd_read(0x2B), l->armed = 1;
  srx_arm(api, &l->rx, ML_HZ);
  l->peak2 = -400;
}

/* one look at the chip, every 0.5 to 5 ms: 0, or 1 or 2 (ml_open's) with a packet in l->pkt */
static inline int link_poll(const mm_api_t *api, link_t *l) {
  int way = 0, lv;
  if (l->rx.in_pkt && (lv = mm_rssi2(api)) > l->peak2) l->peak2 = lv;
  if (!srx_poll(api, &l->rx)) return 0;
  if (l->rx.got >= ML_LEN) way = ml_open(l->rx.raw, l->pkt);
  if (way) l->n_rx++;
  else l->n_bad++;
  return way;
}

static inline void link_off(const mm_api_t *api, link_t *l) {
  srx_off(api);
  if (l->armed) api->fd_write(0x2B, l->r2b);
}

#if MM_NEED_LEVEL >= 3
#define LINK_CLEAR_DBM2 (-90 * 2)
#define LINK_CLEAR_MS 500u
#define LINK_CLEAR_WAIT_MS 15000u
#define LINK_OVER_MS 8000u              /* asked of tx_on: lead, 2 packets, the ID (about 4.6 s) */
#define LINK_MANY_MS 9900u              /* asked of it for an over of several packets (each adds 1.22 s) */
#ifndef LINK_MANY_PKTS
#define LINK_MANY_PKTS 5
#endif
#ifndef LINK_COPIES                     /* each packet this many times on the air: 2 (a K6's), 1 for speed */
#define LINK_COPIES 2
#endif
#ifndef LINK_WIDE                       /* 1: a module's packets as ML_WIDE (58 data bytes, no call sign in */
#define LINK_WIDE 0                     /* them; the over's Morse IDs): mod/hssotto.c nine superframes a packet */
#endif
#ifndef LINK_PRE_NEXT                   /* FIFO preamble bytes ahead of a packet after the over's first */
#define LINK_PRE_NEXT ML_PRE            /* copy (the carrier is up, the far end's receiver has its clock) */
#endif
_Static_assert(LINK_COPIES >= 1 && LINK_COPIES <= 2, "a packet once or twice");
_Static_assert(LINK_PRE_NEXT >= 0 && LINK_PRE_NEXT <= ML_PRE && LINK_PRE_NEXT % 2 == 0,
               "the next packets' preamble: whole FIFO words, no more than the first's");
#define LINK_LEAD_MS 500u
#ifndef LINK_LOAD_WORDS                 /* FIFO words a step: a packet's 56 in steps, so what runs */
#define LINK_LOAD_WORDS 8               /* beside the link (eSCO voice every 7.5 ms) is not starved */
#endif
#ifndef LINK_MCW_UNIT_MS
#define LINK_MCW_UNIT_MS 48u            /* 25 wpm */
#endif
#define LINK_MCW_WORD 8260u             /* 800 Hz on tone 1 (x 10.32444) */
#define LINK_MCW_ON 0xBC00u             /* register 0x70: tone 1 on, gain 60 */

/* An over, in steps that never wait: what runs Bluetooth beside the link (mod/ble.c) cannot
 * stand still for the four seconds an over takes. link_tx_begin, then link_tx_step every
 * millisecond or so until it gives 0. */
enum { LT_IDLE, LT_CLEAR, LT_LEAD, LT_LOAD, LT_FILL, LT_SENT, LT_GAP, LT_ID_LEAD, LT_ID };

typedef struct {
  uint8_t air[ML_LEN];
  uint8_t next[ML_LEN];                 /* link_tx_add's: the packet behind the one going out */
  uint32_t t0, t, clear, pa, dur;       /* begun; this step begun; the channel last busy; ms of this element */
  uint32_t over_ms;                     /* asked of tx_on */
  int st, copy, letter, left, on;       /* LT_*; the packet's copy; the ID's letter, its elements left, tone on */
  int many, pkts, has_next;             /* packets this over may carry; taken so far; next[] is waiting */
#ifdef LINK_ID_RULES                    /* a sender that IDs only some overs (mod/hssotto.c): */
  int no_id;                            /* 1: this over ends without the call sign (its sender IDs a later one) */
  int id_only;                          /* 1: the call sign alone (link_tx_id) */
#endif
  int ld;                               /* bytes of air[] in the modem's FIFO so far (LT_LOAD) */
#if LINK_PRE_NEXT != ML_PRE
  int sent;                             /* copies sent this over (the first gets the whole preamble) */
#endif
  int r;                                /* how it ended: 0 sent, -2 the channel stayed busy, -3 the image refused */
  uint16_t bat_idle, bat_tx;            /* the battery's 10 bits (mod/batt.h) before the over and keyed; 0: not read */
} link_tx_t;

/* " bat=731/729" behind an over's line: the battery before it and keyed */
static inline char *link_tx_bat(char *p, uint32_t idle, uint32_t keyed) {
  p = mm_int(mm_put(p, " bat="), (int32_t)idle);
  *p++ = '/';
  return mm_int(p, (int32_t)keyed);
}

static inline void link_quiet(const mm_api_t *api) {
  api->fd_write(0x59, SRX_CTRL_BASE);
  api->fd_write(0x3F, 0);
  api->fd_write(0x58, 0);
  api->fd_write(0x70, 0);
  api->fd_write(0x71, 0);
}

/* REG_70 for an over's data: bit 7 and the gain that sets the deviation. The link's own
 * (ML_TXGAIN, as the K6 sends) reads 5.9 kHz from this radio on the Pluto (job
 * mini-tnc2-trial-510e3dc-a, 2026-12-07), wide for a 12.5 kHz channel; a module may set another
 * before an over (mod/linkrx.c -D LINK_DEV_SWEEP), and -D LINK_TXGAIN builds one in. */
#ifndef LINK_TXGAIN
#define LINK_TXGAIN ML_TXGAIN
#endif
static uint16_t link_txgain = LINK_TXGAIN;

static inline void link_tx_begin(const mm_api_t *api, link_tx_t *x, int type, int seq, const uint8_t *data, int n,
                                 uint32_t pa) {
  ml_frame(x->air, type, seq, data, n);
  x->t0 = x->t = x->clear = api->ms();
  x->pa = pa;
  x->st = LT_CLEAR;
  x->copy = 0;
  x->r = 0;
  x->bat_idle = x->bat_tx = 0;
  x->over_ms = LINK_OVER_MS;
  x->many = x->pkts = 1;
  x->has_next = 0;
#ifdef LINK_ID_RULES
  x->no_id = 0;
  x->id_only = 0;
#endif
  x->ld = 0;
#if LINK_PRE_NEXT != ML_PRE
  x->sent = 0;
#endif
}

#ifdef LINK_ID_RULES
/* an over of the call sign alone: for a sender that left earlier overs without it (no_id) and
 * then had none to end with it (refused, a busy channel, stopped) */
static inline void link_tx_id(const mm_api_t *api, link_tx_t *x, uint32_t pa) {
  static const uint8_t none[1] = {0};
  link_tx_begin(api, x, ML_DATA, 0, none, 1, pa);
  x->id_only = 1;
}
#endif

/* the packets an over of several may carry at the rate now: what fits in LINK_MANY_MS with the
 * lead and the call sign (2.9 s), and LINK_MANY_PKTS at most. A packet twice is 2 x (132
 * bytes on the air + 170 ms of loading and gap): 1.22 s at 2400 baud, 2.1 s at 1200, where
 * three fit */
static inline int link_many_now(void) {
#if LINK_COPIES != 2 || LINK_PRE_NEXT != ML_PRE
  /* the first copy's 132 bytes (20 the chip's own), then LINK_COPIES copies a packet behind
     LINK_PRE_NEXT: what fits in the time the image allows, the lead and the call sign taken off */
  uint32_t first = 132u * 8000u / SR_BAUD + 170u;
  uint32_t pair = LINK_COPIES * ((uint32_t)(20 + LINK_PRE_NEXT + 4 + ML_LEN) * 8000u / SR_BAUD + 170u);
  uint32_t n = (LINK_MANY_MS - LINK_LEAD_MS - 2900u - first - (pair - pair / LINK_COPIES)) / pair + 1u;
  return n > LINK_MANY_PKTS ? LINK_MANY_PKTS : (int)n;
#elif LINK_GEARS
  uint32_t pair = 2u * (132u * 8000u / link_baud + 170u);
  uint32_t n = (LINK_MANY_MS - LINK_LEAD_MS - 2900u) / pair;
  return n < 1u ? 1 : n > LINK_MANY_PKTS ? LINK_MANY_PKTS : (int)n;
#else
  return LINK_MANY_PKTS;
#endif
}

/* behind link_tx_begin: this over may carry up to link_many_now() packets (link_tx_add) */
static inline void link_tx_many(link_tx_t *x) {
  x->over_ms = LINK_MANY_MS;
  x->many = link_many_now();
}

/* One more packet for the over under way: 1 taken (it goes out behind the one before it), 0 not
 * now (none is under way, the one before still waits, the over is full or at its call sign). */
static inline int link_tx_add(link_tx_t *x, int type, int seq, const uint8_t *data, int n) {
  if (x->st == LT_IDLE || x->st >= LT_ID_LEAD || x->has_next || x->pkts >= x->many) return 0;
  ml_frame(x->next, type, seq, data, n);
  x->has_next = 1;
  x->pkts++;
  return 1;
}

/* while this is so the receiver still listens (the over waits for a clear channel): keep
 * calling link_poll */
static inline int link_tx_listening(const link_tx_t *x) { return x->st <= LT_CLEAR; }

static inline int link_id_code(int letter) {
#ifndef LINK_ID_CODES
#define LINK_ID_CODES {5, 14, 56, 2, 11}    /* A G 7 E W: a leading 1, then 1 = dash */
#endif
  static const uint8_t id[5] = LINK_ID_CODES;
  return id[letter];
}

/* one element of the ID begins: the tone on for a dot or a dash */
static inline void link_id_element(const mm_api_t *api, link_tx_t *x) {
  x->left--;
  api->fd_write(0x70, LINK_MCW_ON);
  x->on = 1;
  x->dur = ((link_id_code(x->letter) >> x->left) & 1 ? 3u : 1u) * LINK_MCW_UNIT_MS;
}

static inline int link_id_elements(int letter) {
  int b = 7;
  while (!(link_id_code(letter) >> b)) b--;
  return b;
}

/* ends an over wherever it is: keyed down, the receiver listening again */
static inline void link_tx_end(const mm_api_t *api, link_t *l, link_tx_t *x, int r) {
  if (x->st > LT_CLEAR) {
    link_quiet(api);
    api->tx_off();
    l->n_tx++;
    link_arm(api, l);
  }
  x->st = LT_IDLE;
  x->r = r;
}

/* 1 while the over goes on; 0 when it is over, with how in x->r */
static inline int link_tx_step(const mm_api_t *api, link_t *l, link_tx_t *x) {
  uint32_t now = api->ms();
  switch (x->st) {
    case LT_CLEAR:                                    /* half a second of a quiet channel first */
      if (now - x->t < 10u) return 1;
      x->t = now;
      if (mm_rssi2(api) >= LINK_CLEAR_DBM2) x->clear = now;
      if (now - x->t0 > LINK_CLEAR_WAIT_MS) {
        link_tx_end(api, l, x, -2);
        return 0;
      }
      if (now - x->clear < LINK_CLEAR_MS) return 1;
      x->bat_idle = (uint16_t)batt_now(api);          /* the battery before the over, */
      srx_off(api);
      if (api->tx_on(x->over_ms, x->pa) != 0) {
        link_arm(api, l);
        link_tx_end(api, l, x, -3);
        return 0;
      }
      x->st = LT_LEAD;
      return 1;
    case LT_LEAD:                                     /* carrier alone, then the modem's settings */
      if (now - x->t < LINK_LEAD_MS) return 1;
      x->bat_tx = (uint16_t)batt_now(api);            /* and half a second into its carrier */
#ifdef LINK_ID_RULES
      if (x->id_only) {
        link_quiet(api);
        api->fd_write(0x71, LINK_MCW_WORD);
        x->t = now;
        x->st = LT_ID_LEAD;
        return 1;
      }
#endif
      api->fd_write(0x58, ML_REG58);
      api->fd_write(0x72, SR_72);
      api->fd_write(0x5A, 0x5555);                    /* the chip's own sync word: more preamble */
      api->fd_write(0x5B, 0x5555);
      api->fd_write(0x5C, SRX_CRC_OFF);
      api->fd_write(0x5D, (uint16_t)((ML_AIR - 1) << 8));
      api->fd_write(0x70, link_txgain);
      x->st = LT_LOAD;
      return 1;
    case LT_LOAD:                                     /* the packet into the modem, in steps */
      if (!x->ld) {
#if LINK_PRE_NEXT != ML_PRE
        int pre = x->sent ? LINK_PRE_NEXT : ML_PRE;   /* (the FIFO from byte ML_PRE - pre of ml_air) */
        api->fd_write(0x5D, (uint16_t)((pre + 4 + ML_LEN - 1) << 8));
        x->ld = ML_PRE - pre;
#endif
        api->fd_write(0x3F, 0x8000);                  /* "sent" shows in the status register */
        api->fd_write(0x59, SRX_CTRL_BASE | 0xC000u); /* both FIFOs cleared */
        api->fd_write(0x59, SRX_CTRL_BASE);
      }
      for (int w = 0; w < LINK_LOAD_WORDS && x->ld < ML_AIR; w++, x->ld += 2)   /* the low byte first */
        api->fd_write(0x5F, (uint16_t)(ml_air(x->air, x->ld) | ml_air(x->air, x->ld + 1) << 8));
      if (x->ld < ML_AIR) return 1;
      x->ld = 0;
      x->t = api->ms();
      x->st = LT_FILL;
      return 1;
    case LT_FILL:
      if (now - x->t < 20u) return 1;
      api->fd_write(0x59, SRX_CTRL_BASE | 0x0800u);   /* send */
      x->t = now;
      x->st = LT_SENT;
      return 1;
    case LT_SENT:                                     /* until the modem says it is out (a second at most) */
      if (!(api->fd_read(0x0C) & 1u) && now - x->t < 1000u) return 1;
      api->fd_write(0x02, 0);
      api->fd_write(0x59, SRX_CTRL_BASE);
#if LINK_PRE_NEXT != ML_PRE
      x->sent++;
#endif
      x->t = now;
      x->st = LT_GAP;
      return 1;
    case LT_GAP:
      if (now - x->t < 60u) return 1;
      if (++x->copy < LINK_COPIES) {
        x->st = LT_LOAD;
        return 1;
      }
      if (x->has_next) {                              /* the next packet on the same carrier */
        for (int i = 0; i < ML_LEN; i++) x->air[i] = x->next[i];
        x->has_next = 0;
        x->copy = 0;
        x->st = LT_LOAD;
        return 1;
      }
#ifdef LINK_ID_RULES
      if (x->no_id) {                                 /* the sender IDs at its end or every 9 minutes */
        link_tx_end(api, l, x, 0);
        return 0;
      }
#endif
      link_quiet(api);
      api->fd_write(0x71, LINK_MCW_WORD);
      x->t = now;
      x->st = LT_ID_LEAD;
      return 1;
    case LT_ID_LEAD:                                  /* station ID in Morse */
      if (now - x->t < 200u) return 1;
      x->t = now;
      x->letter = 0;
      x->left = link_id_elements(0);
      link_id_element(api, x);
      x->st = LT_ID;
      return 1;
    case LT_ID:
      if (now - x->t < x->dur) return 1;
      x->t = now;
      if (x->on) {                                    /* the tone off: a gap of one unit, three behind a letter */
        api->fd_write(0x70, 0);
        x->on = 0;
        x->dur = (x->left ? 1u : 3u) * LINK_MCW_UNIT_MS;
        return 1;
      }
      if (!x->left) {
        if (++x->letter == 5) {
          link_tx_end(api, l, x, 0);
          return 0;
        }
        x->left = link_id_elements(x->letter);
      }
      link_id_element(api, x);
      return 1;
    default:
      return 0;
  }
}

/* One over with a packet of this type, waited out: 0 sent, -2 the channel stayed busy, -3 the
 * image refused to key, -4 the image said stop. pa: the image's power step (0: the amplifier
 * off, only the chip's leak). The receiver listens again afterwards. */
static inline int link_send(const mm_api_t *api, link_t *l, int type, int seq, const uint8_t *data, int n,
                            uint32_t pa) {
  link_tx_t x;
  link_tx_begin(api, &x, type, seq, data, n, pa);
  while (link_tx_step(api, l, &x)) {
    if (api->poll()) {
      link_tx_end(api, l, &x, -4);
      break;
    }
    api->delay_us(1000);
  }
  l->bat_idle = x.bat_idle;
  l->bat_tx = x.bat_tx;
  return x.r;
}
#endif

#if LINK_GEARS
/* The gears: a rate, REG_72 for it, and REG_70 for an over's data at it (bit 7 and the gain:
 * gain 0x40 is 3 kHz at 2400 baud, where the link's own 0x60 is 5.7 kHz; at 6347 baud the
 * Pluto read nothing under gain 0x30, so that gear sits two steps over it).
 * docs/uv5rmini-characteristics.md has what was measured of each. */
typedef struct {
  uint16_t baud, reg72, txgain;
} link_gear_t;
#ifndef LINK_TXGAIN                     /* (a build that only listens) */
#define LINK_TXGAIN ML_TXGAIN
#endif
#define LINK_GEAR_N 4
#define LINK_GEAR_HOME 1                /* 2400: what every far end starts at */
static const link_gear_t LINK_GEAR[LINK_GEAR_N] = {{1200, 0x3065, 0x00C0},
                                                   {2400, ML_REG72, 0x00C0},
                                                   {4800, 0xC195, 0x00C0},
                                                   {6347, 0xFFFF, 0x00D0}};

/* The link's rate, both ways, from here on, and its data's gain: between overs only (not while
 * link_tx_step runs), and link_arm behind it, which writes the rate to the chip. reg72 0: the
 * rate x 10.32444; txgain 0: as it is. The far end has to be told, or to try every rate
 * (tools/pluto_bench.py tnc --baud auto). */
static inline void link_gear(uint32_t baud, uint16_t reg72, uint16_t txgain) {
  link_baud = baud;
  link_reg72 = reg72 ? reg72 : (uint16_t)((baud * 258111ul + 12500ul) / 25000ul);
#if MM_NEED_LEVEL >= 3
  if (txgain) link_txgain = txgain;
#else
  (void)txgain;
#endif
}
#endif

#endif
