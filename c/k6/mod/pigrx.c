/* pigrx: the K6 listens for PigAlarm alerts on the 70 cm data link and, when one comes, strobes
   its flashlight and wheeks like a guinea pig out of the speaker.

   The chain (docs/RADIO_RELAY.md in pigalarm): the ESP32-P4 PigAlarm writes an alert line over
   BLE NUS to the UV-5R Mini (mini/pignus.c), the Mini sends it as a data packet on 440.850 MHz at
   its lowest power (blowfang's c/k6/mod/minilink.h packet: 64 bytes through the chips' own FSK
   modems, PHY D, plain FSK, here at 1200 baud: PIG_BAUD, Jeff 2026-12-15), each over ending in
   AG7EW in Morse), and this module
   hears it. The packet's data is pigmsg.h's: "PIG ALERT TEMP=1.20 THRESH=2.00" and so on.

   Receive only (level 2): this module never keys the transmitter, so it needs no ID of its own.
   It listens on PIG_HZ, the pager's 440.850 by default. Built with another -D PIG_HZ (a 2 m
   output of a cross-band repeater later, Jeff 2026-12-15) it tunes there for as long as it runs,
   and the radio goes back to the pager's frequency when it returns.

   What it does with each kind (the rings are strings of calls: W a wheek, L a long wheek, C a
   soft chirp, _ a 100 ms pause, | a 500 ms pause; the flashlight strobes at about 8 Hz for the
   whole ring and the green LED stays lit):
     ALERT  PIG_RING_ALERT  "WW_L|WW_L|WW_L"
     FAULT  PIG_RING_FAULT  "W_W_W|W_W_W"
     TEST   PIG_RING_TEST   "W_L"
     CLEAR  PIG_RING_CLEAR  "C_C"
   A key pressed during a ring silences it. Each over carries its packet twice; the second copy
   (same sequence number, inside PIG_DUP_MS) is not rung again.

   The audio path is midi.c's (spksweep's): PA11 = TIM1_CH4, a 48 kHz PWM carrier, an update every
   3 carrier periods (16 kHz samples), the module writing CCR4 at each update; PB2 the speaker
   amplifier, the FD6818's AF output (REG_47) muted while it plays. The flashlight is PB7 (Aura's
   board/leds.rs: push-pull output, set up at boot). All of it is put back as found.

   Lines (the cable's "K6 MOD say"; numbers in hex, two digits, as minilink.c):
     pig start hz=440850000 baud=1200
     pig rx ALERT q=01 r=-52 w=1           a PigAlarm packet: its kind, sequence, level, ml_open's way
     pig t ALERT TEMP=1.20 THRESH=2.00     its text, after "PIG "
     pig ring ALERT k=0                    k=1: a key cut it short
     pig dup q=01                          the over's second copy
     pig other D q=02 n=0c                 a link packet that is not an alert
     pig end rx=03 rings=02 bad=00
   Returns the alerts rung, -4 (TIM1 already running: something else is playing).
   Ends after PIG_SECONDS (0: never), or when a key is held for a second outside a ring.

   Build (inside blowfang, with this file, pigmsg.h and wheek.h copied to c/k6/mod/):
     python -m modem.k6 mod pigrx.wav c/k6/mod/pigrx.c --api-level 2 --key-file KEY
   SPDX-License-Identifier: MIT */
#ifndef PIG_ARM
#define PIG_ARM 0               /* 1: the bench's armed cable-out test (blowfang docs/armed-tests.md):
                                   PIGALARM / ARMED / PULL CABLE / THEN ANY KEY, then AG7EW in Morse
                                   at the K6's low power (the cue the job's `pluto cue` step hears
                                   before it sends the alert), then it listens. Needs level 4 */
#endif
#ifndef PIG_ARM_DTMF
#define PIG_ARM_DTMF 1          /* the DTMF digit that is a go too; -1: only a key (a cable-out test, where
                                   the go must come after the cable is pulled) */
#endif
#ifndef PIG_ARM_WAIT_S
#define PIG_ARM_WAIT_S 1800     /* the longest wait for the go */
#endif
#if PIG_ARM
#define K6_MODULE_LEVEL 4
#else
#define K6_MODULE_LEVEL 2
#endif
#include "../k6_mod.h"
#if PIG_ARM
#include "arm_k6.h"
#endif
#include "minilink.h"
#include "pigmsg.h"
#include "wheek.h"
K6_MODULE_NAME("PIGALARM");

#ifndef PIG_HZ
#define PIG_HZ ML_HZ            /* 440.850 MHz; a 2 m frequency for the cross-band repeater later */
#endif
#ifndef PIG_WIDE
#define PIG_WIDE 1              /* tune's bandwidth when PIG_HZ is not the pager's own frequency */
#endif
#ifndef PIG_BAUD
#define PIG_BAUD 1200           /* the link's rate (Jeff, 2026-12-15: 1200, for margin); 2400 is minilink's */
#endif
#if PIG_BAUD == 1200
#define PIG_REG58 0x00E1        /* REG_58: direct FSK, the 1.2K receive bandwidth (the pager's D/1200 recipe) */
#define PIG_REG72 0x3065        /* REG_72: 1200 baud (x 10.32444), as the Mini's link.h gear */
#elif PIG_BAUD == 2400
#define PIG_REG58 ML_REG58
#define PIG_REG72 ML_REG72
#else
#error "PIG_BAUD: 1200 or 2400"
#endif
/* a FIFO word (16 bits) takes WORD_MS; the by-time read counts words since the sync as
   ms * WORDS_Q10 >> 10 (no divide); a packet is 32 words */
#define WORD_MS (16000 / PIG_BAUD)
#define WORDS_Q10 ((PIG_BAUD * 1024 + 8000) / 16000)
#ifndef PIG_SECONDS
#define PIG_SECONDS 0           /* how long it listens (0: until a held key) */
#endif
#ifndef PIG_DUP_MS
#define PIG_DUP_MS 30000        /* a packet with the last one's sequence number this soon: a copy */
#endif
#ifndef PIG_RING_ALERT
#define PIG_RING_ALERT "WW_L|WW_L|WW_L"
#endif
#ifndef PIG_RING_FAULT
#define PIG_RING_FAULT "W_W_W|W_W_W"
#endif
#ifndef PIG_RING_TEST
#define PIG_RING_TEST "W_L"
#endif
#ifndef PIG_RING_CLEAR
#define PIG_RING_CLEAR "C_C"
#endif
#ifndef PIG_STROBE_MS
#define PIG_STROBE_MS 64        /* the flashlight's half period while ringing */
#endif
#ifndef PIG_HOLD_MS
#define PIG_HOLD_MS 1000        /* a key held this long outside a ring ends the module */
#endif

/* FD6818 registers (BK4819 numbering) and values, as minilink.c */
#define R_IRQ 0x02
#define R_STATUS 0x0C
#define R_IRQ_EN 0x3F
#define R_FSK_CFG 0x58
#define R_FSK_CTRL 0x59
#define R_FIFO 0x5F
#define R_AF 0x47
#define IRQ_RX_DONE 0x2000
#define IRQ_RX_FULL 0x1000
#define IRQ_RX_SYNC 0x0002
#define CTRL_BASE 0x00F8        /* 16 preamble bytes, 4-byte sync, no scrambler */
#define CTRL_CLR_RX 0x4000
#define CTRL_RX_EN 0x1000

/* MCU: the speaker's PWM (midi.c), the amplifier, the flashlight */
#define RCC_APB2ENR 0x40021018u     /* TIM1EN bit 11 */
#define GPIOA_MODER 0x48000000u
#define GPIOA_OSPEEDR 0x48000008u
#define GPIOA_AFRH 0x48000024u
#define GPIOB_ODR 0x48000414u
#define GPIOB_BSRR 0x48000418u
#define GPIOB_BRR 0x48000428u
#define SPK (1u << 2)               /* PB2: the speaker amplifier */
#define LIGHT (1u << 7)             /* PB7: the flashlight */
#define TIM1 0x40012C00u
#define TIM_CR1 (TIM1 + 0x00)
#define TIM_DIER (TIM1 + 0x0C)
#define TIM_SR (TIM1 + 0x10)
#define TIM_EGR (TIM1 + 0x14)
#define TIM_CCMR2 (TIM1 + 0x1C)
#define TIM_CCER (TIM1 + 0x20)
#define TIM_PSC (TIM1 + 0x28)
#define TIM_ARR (TIM1 + 0x2C)
#define TIM_RCR (TIM1 + 0x30)
#define TIM_CCR4 (TIM1 + 0x40)
#define TIM_BDTR (TIM1 + 0x44)
#define TOP 2000u                   /* 96 MHz / 2000 = the 48 kHz carrier */
#define MID (TOP / 2)

typedef struct {
  const k6_api_t *api;
  uint8_t rx[ML_LEN], in[ML_LEN];
  uint8_t rxn, rx_on, last_seq, has_last;
  uint32_t t_sync, t_rd, t_last, n_rx, n_bad, n_rings;
  int r2b;
  char ln[64];
} pig_t;

/* PHY D (plain FSK, 2400 baud), listening for 64-byte packets: minilink.c's */
static const uint16_t PHY_D[] = {
    R_IRQ_EN,   0,
    R_FSK_CTRL, CTRL_BASE,
    R_FSK_CFG,  PIG_REG58,
    0x72,       PIG_REG72,
    0x5A,       0x076B,
    0x5B,       0x3E36,
    0x5C,       0x5625,
    0x5D,       0x3F00,
    0x5E,       0x0203,
};
static const uint16_t ARM[] = {
    R_FSK_CTRL, CTRL_BASE | CTRL_CLR_RX,
    R_FSK_CTRL, CTRL_BASE | CTRL_RX_EN,
    R_IRQ,      0,
    R_IRQ_EN,   IRQ_RX_DONE | IRQ_RX_FULL | IRQ_RX_SYNC,
};
static const uint16_t QUIET[] = {
    R_FSK_CTRL, CTRL_BASE,
    R_IRQ_EN,   0,
    R_FSK_CFG,  0,
};

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

static char *hex2(char *p, uint32_t v) {
  *p++ = "0123456789abcdef"[(v >> 4) & 15];
  *p++ = "0123456789abcdef"[v & 15];
  return p;
}

/* v in decimal, by subtraction (no divide on the M0) */
static char *dec(char *p, uint32_t v) {
  static const uint32_t pw[10] = {1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
                                  10000u, 1000u, 100u, 10u, 1u};
  int started = 0;
  for (int i = 0; i < 10; i++) {
    char d = '0';
    while (v >= pw[i]) v -= pw[i], d++;
    if (d != '0' || started || i == 9) *p++ = d, started = 1;
  }
  return p;
}

static void say(pig_t *c, char *p) {
  *p = 0;
  c->api->say(c->ln);
}

static int rssi(pig_t *c) { return KM_RSSI_DBM(c->api->fd_read(0x67)); }

static void fd(pig_t *c, int reg, int v) { c->api->fd_write((uint8_t)reg, (uint16_t)v); }

static void fd_list(pig_t *c, const uint16_t *t, int n) {
  while (n > 0) {
    fd(c, t[0], t[1]);
    t += 2;
    n -= 2;
  }
}

static void rf_rearm(pig_t *c) {
  fd_list(c, ARM, sizeof ARM / 2);
  c->rx_on = 0;
  c->rxn = 0;
}

static void rf_arm(pig_t *c) {
  fd(c, 0x2B, (c->r2b & ~0x4000) | 0x0400);
  fd_list(c, PHY_D, sizeof PHY_D / 2);
  rf_rearm(c);
}

static void rf_take(pig_t *c, int n) {
  if (n > 32 - c->rxn) n = 32 - c->rxn;
  while (n-- > 0) {
    uint32_t w = c->api->fd_read(R_FIFO);
    c->rx[2 * c->rxn] = (uint8_t)w;
    c->rx[2 * c->rxn + 1] = (uint8_t)(w >> 8);
    c->rxn++;
  }
  c->t_rd = c->api->ms();
}

/* minilink.c's rf_poll: 1..4 (ml_open's) when c->in holds a packet of ours */
static int rf_poll(pig_t *c) {
  const k6_api_t *api = c->api;
  uint32_t f = 0, now = api->ms();
  int ok = 0;
  if (api->fd_read(R_STATUS) & 1) {
    fd(c, R_IRQ, 0);
    f = api->fd_read(R_IRQ);
  } else {
    api->delay_us(1000);
  }
  if (f & IRQ_RX_SYNC) {
    c->rx_on = 1;
    c->rxn = 0;
    c->t_sync = c->t_rd = now;
  }
  if (!c->rx_on) {
    if (f & IRQ_RX_DONE) rf_rearm(c);
    return 0;
  }
  if ((f & IRQ_RX_FULL) && (!c->rxn || now - c->t_rd >= 10)) rf_take(c, 3);
  else if (now - c->t_rd > 4 * WORD_MS && (((now - c->t_sync) * WORDS_Q10) >> 10) > (uint32_t)c->rxn + 1)
    rf_take(c, 1);
  if (f & IRQ_RX_DONE) rf_take(c, 8);
  if (c->rxn < 32 && !(f & IRQ_RX_DONE) && now - c->t_sync < 75 * WORD_MS) return 0;
  if (c->rxn >= 32) {
    ok = ml_open(c->rx, c->in);
    if (!ok) c->n_bad++;
  }
  rf_rearm(c);
  return ok;
}

/* ---- the ring: wheeks on the speaker, the flashlight strobing ---- */

typedef struct {
  uint32_t apb2, moder, ospeed, afrh, ccmr2, ccer, bdtr, spk, light;
  int r47;
} audio_saved_t;

/* wait for the next update event, then queue v for the one after it */
static void out(uint32_t v) {
  while (!(rd(TIM_SR) & 1)) {
  }
  wr(TIM_SR, 0xFFFEu);              /* rc_w0: clears UIF only */
  wr(TIM_CCR4, v);
}

static void audio_on(pig_t *c, audio_saved_t *s) {
  int i;
  s->apb2 = rd(RCC_APB2ENR), s->moder = rd(GPIOA_MODER), s->ospeed = rd(GPIOA_OSPEEDR);
  s->afrh = rd(GPIOA_AFRH), s->spk = rd(GPIOB_ODR) & SPK, s->light = rd(GPIOB_ODR) & LIGHT;
  s->r47 = c->api->fd_read(R_AF);
  fd(c, R_AF, s->r47 & ~0x0F00);    /* AF 0: the chip's audio muted */
  wr(RCC_APB2ENR, s->apb2 | (1u << 11));
  s->ccmr2 = rd(TIM_CCMR2), s->ccer = rd(TIM_CCER), s->bdtr = rd(TIM_BDTR);
  wr(TIM_CR1, 0);
  wr(TIM_DIER, 0);
  wr(TIM_PSC, 0);
  wr(TIM_ARR, TOP);
  wr(TIM_RCR, 2);                    /* an update every 3 carrier periods: 16 kHz */
  wr(TIM_CCR4, MID);
  wr(TIM_CCMR2, (s->ccmr2 & ~0xFF00u) | (6u << 12) | (1u << 11));   /* PWM mode 1, preload */
  wr(TIM_CCER, 1u << 12);            /* CC4E */
  wr(TIM_EGR, 1);
  wr(TIM_SR, 0);
  wr(GPIOA_AFRH, (s->afrh & ~(0xFu << 12)) | (2u << 12));         /* PA11 AF2 = TIM1_CH4 */
  wr(GPIOA_OSPEEDR, s->ospeed | (3u << 22));
  wr(GPIOA_MODER, (s->moder & ~(3u << 22)) | (2u << 22));
  wr(TIM_CR1, (1u << 7) | 1);        /* ARPE, CEN */
  wr(TIM_BDTR, s->bdtr | (1u << 15));   /* MOE */
  for (i = 0; i < 480; i++) out(MID);   /* 30 ms: the RC filter settles first */
  wr(GPIOB_BSRR, SPK);
}

static void audio_off(pig_t *c, audio_saved_t *s) {
  int i;
  out(MID);
  if (!s->spk) wr(GPIOB_BRR, SPK);
  for (i = 0; i < 320; i++) out(MID);   /* 20 ms before the pin lets go */
  wr(GPIOB_BRR, LIGHT);
  if (s->light) wr(GPIOB_BSRR, LIGHT);
  wr(TIM_BDTR, s->bdtr & ~(1u << 15));
  wr(TIM_CR1, 0);
  wr(TIM_DIER, 0);
  wr(TIM_CCER, s->ccer);
  wr(TIM_CCMR2, s->ccmr2);
  wr(GPIOA_MODER, s->moder);
  wr(GPIOA_OSPEEDR, s->ospeed);
  wr(GPIOA_AFRH, s->afrh);
  wr(RCC_APB2ENR, s->apb2);
  fd(c, R_AF, s->r47);
}

typedef struct {
  pig_t *c;
  uint32_t blk;                     /* blocks (ms) since the ring began */
  int lit, cut;
} ring_t;

static int key(const k6_api_t *api) { return api->level >= 4 ? api->key_poll() : api->key_down(); }

/* once a block: the strobe and the key. 1 when a key cuts the ring short */
static int ring_block(ring_t *r) {
  int lit = (int)((r->blk & (2u * PIG_STROBE_MS - 1u)) < PIG_STROBE_MS);
  if (lit != r->lit) {
    wr(lit ? GPIOB_BSRR : GPIOB_BRR, LIGHT);
    r->lit = lit;
  }
  if ((r->blk & 7u) == 0 && r->blk > 200 && key(r->c->api)) r->cut = 1;
  r->blk++;
  return r->cut;
}

static void ring_call(ring_t *r, int call) {
  wk_t w;
  w.noise = 0;
  wk_begin(&w, call);
  while (!wk_done(&w) && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out((uint32_t)((int32_t)MID + wk_sample(&w)));
    ring_block(r);
  }
}

static void ring_pause(ring_t *r, uint32_t ms) {
  while (ms-- && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out(MID);
    ring_block(r);
  }
}

static int ring(pig_t *c, int kind) {
  const char *s = kind == PIG_ALERT ? PIG_RING_ALERT : kind == PIG_FAULT ? PIG_RING_FAULT
                : kind == PIG_TEST ? PIG_RING_TEST : PIG_RING_CLEAR;
  audio_saved_t sv;
  ring_t r;
  r.c = c, r.blk = 0, r.lit = 0, r.cut = 0;
  if (c->api->level >= 7) c->api->led(1);
  audio_on(c, &sv);
  for (; *s && !r.cut; s++) {
    if (*s == 'W') ring_call(&r, WK_WHEEK);
    else if (*s == 'L') ring_call(&r, WK_LONG);
    else if (*s == 'C') ring_call(&r, WK_CHUT);
    else if (*s == '_') ring_pause(&r, 100);
    else if (*s == '|') ring_pause(&r, 500);
  }
  audio_off(c, &sv);
  if (c->api->level >= 7) c->api->led(0);
  return r.cut;
}

/* ---- screen (level 6 on) ---- */
static void screen(pig_t *c, int kind) {
  const k6_api_t *api = c->api;
  char *p;
  int i, n;
  if (api->level < 6) return;
  p = put(c->ln, "PIGALARM ");
  p = dec(p, PIG_HZ / 1000000u);
  *p++ = '.';
  *p++ = (char)('0' + PIG_HZ / 100000u % 10u);
  *p++ = (char)('0' + PIG_HZ / 10000u % 10u);
  *p++ = (char)('0' + PIG_HZ / 1000u % 10u);
  *p = 0;
  api->lcd_text(0, c->ln);
  p = put(c->ln, "RX ");
  p = hex2(p, c->n_rx);
  p = put(p, "  RINGS ");
  p = hex2(p, c->n_rings);
  *p = 0;
  api->lcd_text(1, c->ln);
  if (kind) {
    n = c->in[3] - PIG_TAG_LEN;
    if (n > 21) n = 21;
    for (i = 0; i < n; i++) c->ln[i] = (char)c->in[4 + PIG_TAG_LEN + i];
    c->ln[i] = 0;
    api->lcd_text(3, c->ln);
  }
  api->lcd_text(5, "HOLD A KEY: END");
  api->lcd_flush();
}

/* ---- a packet heard ---- */
static void heard(pig_t *c, int way, int dbm) {
  const k6_api_t *api = c->api;
  int n = c->in[3], kind = c->in[1] == ML_DATA ? pig_parse(c->in + 4, n) : PIG_NONE, i, cut;
  uint32_t now = api->ms();
  char *p;
  if (!kind) {
    p = put(c->ln, "pig other ");
    *p++ = c->in[1] == ML_ECHO ? 'E' : c->in[1] == ML_DATA ? 'D' : '?';
    p = hex2(put(p, " q="), c->in[2]);
    p = hex2(put(p, " n="), (uint32_t)n);
    say(c, p);
    return;
  }
  if (c->has_last && c->in[2] == c->last_seq && now - c->t_last < PIG_DUP_MS) {
    p = hex2(put(c->ln, "pig dup q="), c->in[2]);
    say(c, p);
    return;
  }
  c->has_last = 1, c->last_seq = c->in[2], c->t_last = now;
  c->n_rx++;
  p = put(put(c->ln, "pig rx "), pig_word(kind));
  p = hex2(put(p, " q="), c->in[2]);
  p = put(p, " r=");
  if (dbm < 0) *p++ = '-', dbm = -dbm;
  p = dec(p, (uint32_t)dbm);
  p = put(p, " w=");
  *p++ = (char)('0' + way);
  say(c, p);
  p = put(c->ln, "pig t ");
  for (i = PIG_TAG_LEN; i < n && i < PIG_TAG_LEN + 50; i++) *p++ = (char)c->in[4 + i];
  say(c, p);
  screen(c, kind);
  cut = ring(c, kind);
  c->n_rings++;
  p = put(put(c->ln, "pig ring "), pig_word(kind));
  p = put(p, cut ? " k=1" : " k=0");
  say(c, p);
  screen(c, kind);
  c->t_last = api->ms();            /* (the copies behind it count from the ring's end) */
}

__attribute__((noinline)) static int run(const k6_api_t *api, pig_t *c) {
  uint32_t t0, held_t = 0;
  uint8_t *z = (uint8_t *)c;
  unsigned i;
  int way, peak = -160, lv, held = 0;
  char *p;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  p = dec(put(c->ln, "pig start hz="), PIG_HZ);
  p = dec(put(p, " baud="), PIG_BAUD);
  say(c, p);
  if (PIG_HZ != api->rx_hz()) api->tune(PIG_HZ, PIG_WIDE);
  c->r2b = api->fd_read(0x2B);
  rf_arm(c);
  screen(c, 0);
  t0 = api->ms();
  while (!PIG_SECONDS || api->ms() - t0 < PIG_SECONDS * 1000u) {
    if (api->key_down()) {
      if (!held) held = 1, held_t = api->ms();
      else if (api->ms() - held_t >= PIG_HOLD_MS) break;
    } else {
      held = 0;
    }
    lv = rssi(c);
    if (c->rx_on && lv > peak) peak = lv;
    way = rf_poll(c);
    if (way) {
      heard(c, way, peak);
      peak = -160;
      rf_arm(c);                    /* (a ring left the receiver unread for seconds) */
    }
  }
  fd_list(c, QUIET, sizeof QUIET / 2);
  fd(c, 0x2B, c->r2b);
  p = hex2(put(c->ln, "pig end rx="), c->n_rx);
  p = hex2(put(p, " rings="), c->n_rings);
  p = hex2(put(p, " bad="), c->n_bad);
  say(c, p);
  return (int)c->n_rings;
}

#if PIG_ARM
/* the go before it listens: -> 0, or -7 (no go: nothing was sent) */
__attribute__((noinline)) static int pig_arm(const k6_api_t *api) {
  arm_t a;
  arm_cfg_t ac;
  ac.name = "PIGALARM";
  ac.wait_s = PIG_ARM_WAIT_S;
  ac.hz = 0;                        /* stays on the pager's 440.850: the cue goes out there */
  ac.dtmf = PIG_ARM_DTMF;
  ac.clear_dbm = 0;                 /* sent over the cable: arms at once */
  ac.cue = 1;
  ac.cable_out = 1;
  arm_init(&a, api);
  return arm_go(&a, &ac) == ARM_NO ? -7 : 0;
}
#endif

int k6_main(const k6_api_t *api) {
  pig_t st;
  if (rd(TIM_CR1) & 1) {
    api->say("pig: TIM1 busy");
    return -4;
  }
#if PIG_ARM
  if (pig_arm(api)) return -7;
#endif
  return run(api, &st);
}
