/* pigalarm: PigAlarm's alarm on the K6, run by the 16-FSK receiver's hand-off (pig16hook.h,
   pig16alrx.c) on each good packet, inside the receiver's own RAM (Sotto's hook, PR 569; the
   PigAlarm and Sotto notes of 2026-12-17). Kept UNPACKED in library slot 25 under the name
   PIGALARM; pig16alrx.c listens on 145.750 MHz and calls it.

   The chain: the ESP32-P4 PigAlarm writes an alarm line over BLE NUS to the UV-5R Mini
   (radios/uv5rmini/mod/pignus.c -D PIG_16FSK=1), which sends its 30-byte short form (pigmsg.h
   pig_short: "ALERT T=1.20 H=2.00 U=F") as quick 16-FSK into the cross-band repeater (440.850 in,
   PL 100 Hz; 145.750 out). The receiver decodes it and hands it here; pig_long puts the long
   keys back ("PIG ALERT TEMP=1.20 THRESH=2.00 U=F") and the line is acted on as PigAlarm's K6
   always has (Jeff, 2026-12-15):
     ALERT, FAULT, LOST, TEST, BATT LOW   latched: its calls over and over (wheek.h's guinea pig),
                                          the flashlight strobing, the backlight blinking, the
                                          green LED, until * is held 3 s and then # 3 s,
                                          or "PIG QUIET" comes in on the cable (below)
     CLEAR, LINK OK, BATT OK              its calls once
     BEAT                                 counted, the repeater battery's B= on the small line
   The screen: the counts, a small line, two big lines (a 5x7 font drawn twice its size), the
   directions. Returns 0: the receiver listens again (PA11 is its input and the speaker's PWM,
   so nothing is heard while this rings; the over's second copy usually lands then).
   Run on its own (from the library or the cable) it shows a TEST alarm's screen, rings once
   and returns 0.

   Not here yet (needs the receiver's help; asked of Sotto 2026-12-17): the heartbeat watch (6
   minutes without a packet: pings; 12: HEARTBEAT?) and dropping the over's second copy when it
   is heard (each call starts clean: no statics, nothing kept between calls).
   Lines ("K6 MOD say"): pig rx ALERT q=00 r=-97 w=1 / pig t ALERT TEMP=... / pig alarm ALERT /
   pig quiet * / pig quiet ALERT ms=12000 [serial | bench] / pig ring CLEAR.
   From the cable (Jeff, 2026-12-18: "a serial message"): while an alarm rings it turns off the
   core's USART1 receive interrupt and reads the cable's bytes itself; the text PIG QUIET
   (PIG_QUIET_WORD) silences it as * then # do ("pig quiet ALERT ms=N serial"), and the
   interrupt is back on before it returns. `tools/k6_install.py run --quiet-on REGEX` sends it
   once a report line matches, a byte every 50 ms (USART1 holds one byte; this reads it once a
   1 ms block). The PTT key is the same wire (PA10), but holding it or bouncing
   it makes a low line and stray bytes, never that text: PTT never silences the alarm (Jeff:
   in a backpack it is easily held). A 10-byte line is under 1 ms, and the core counts PTT only
   after about 50 ms low, so the message can't key the radio, as the installer's handshake can't.
   Build: -D PIG_BENCH_QUIET_S=n (an alarm stops itself after n s, for unattended bench runs).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 5
#define K6_MODULE_OPT z
#include "../k6_mod.h"
#include "minilink.h"
#include "pig16hook.h"
#include "../../common/pigmsg.h"
#include "wheek.h"
K6_MODULE_NAME(PIG_ALARM_NAME);

#ifndef PIG_HZ
#define PIG_HZ 145750000u       /* the cross-band repeater's output, where the receiver listens */
#endif
#define PIG_STAY 0
#define PIG_WATCH 0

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
#ifndef PIG_RING_LOST
#define PIG_RING_LOST "L_L_L"
#endif
#ifndef PIG_LATCH_TEST
#define PIG_LATCH_TEST 1        /* 1: a TEST rings until silenced, as an alarm (tests the silencing too) */
#endif
#ifndef PIG_QUIET_MS
#define PIG_QUIET_MS 3000       /* how long * and then # are held to silence an alarm */
#endif
#ifndef PIG_STEP_MS
#define PIG_STEP_MS 10000       /* the most time from letting * go to holding # */
#endif
#ifndef PIG_QUIET_WORD
#define PIG_QUIET_WORD "PIG QUIET"  /* this text on the cable silences an alarm too (below) */
#endif
#ifndef PIG_BENCH_QUIET_S
#define PIG_BENCH_QUIET_S 0     /* bench only, for runs with nobody at the radio: an alarm stops by
                                   itself after this many seconds ("pig quiet ... bench"). 0, the
                                   default: never, only * then # stops it */
#endif
#ifndef PIG_STROBE_MS
#define PIG_STROBE_MS 64        /* the flashlight's half period while ringing */
#endif
#ifndef PIG_BEAT_PING_MS
#define PIG_BEAT_PING_MS 360000u   /* no heartbeat this long: the radar icon and the pings */
#endif
#ifndef PIG_BEAT_ALARM_MS
#define PIG_BEAT_ALARM_MS 720000u  /* no heartbeat this long: the HEARTBEAT? alarm */
#endif
#ifndef PIG_PING_EVERY_MS
#define PIG_PING_EVERY_MS 15000u   /* a sonar ping this often while it waits */
#endif
#ifndef PIG_RING_NOBEAT
#define PIG_RING_NOBEAT "P|W_W"
#endif
#ifndef PIG_RING_BEAT
#define PIG_RING_BEAT "R"          /* a purr: HEARTBEAT OK */
#endif
#ifndef PIG_RING_BATT
#define PIG_RING_BATT "L_W_W"      /* BATT LOW: the repeater's battery at or under the P4's MIN */
#endif
#ifndef PIG_VOLTS
#define PIG_VOLTS 1                /* BATT by VMIN=: the volts on screen (the armed AFSK build has no room) */
#endif
#define PIG_NOBEAT PIG_KINDS       /* the K6's own alarm: no heartbeat (not a packet's kind) */
#define PIG_BATTOK (PIG_KINDS + 1) /* BATT OK (BATT is BATT LOW): rings once */
#define R_AF 0x47

/* MCU: the speaker's PWM (midi.c), the amplifier, the flashlight */
#define RCC_APB2ENR 0x40021018u     /* TIM1EN bit 11 */
#define GPIOA_MODER 0x48000000u
#define GPIOA_OSPEEDR 0x48000008u
#define GPIOA_AFRH 0x48000024u
/* USART1, the cable (115200 8N1): the core's interrupt takes what comes in (RXNEIE); while an
   alarm rings this module turns that off and reads the bytes itself */
#define U1_CR1 0x40013800u
#define U1_ISR 0x4001381Cu
#define U1_ICR 0x40013820u
#define U1_RDR 0x40013824u
#define U1_RXNE (1u << 5)           /* ISR's received byte, and CR1's RXNEIE (the same bit) */
#define U1_ORE (1u << 3)
#define GPIOB_IDR 0x48000410u
#define GPIOB_ODR 0x48000414u
#define GPIOB_BSRR 0x48000418u
#define GPIOB_BRR 0x48000428u
#define GPIOC_IDR 0x48000810u
#define GPIOF_IDR 0x48001410u
#define GPIOF_BSRR 0x48001418u
#define GPIOF_BRR 0x48001428u
#define SPK (1u << 2)               /* PB2: the speaker amplifier */
#define LIGHT (1u << 7)             /* PB7: the flashlight */
#define BACKLIGHT (1u << 7)         /* PF7: the display's backlight (Aura's board/lcd.rs), high = on */
#define ROW_STAR (1u << 10)         /* PB10: the keypad row of 1 2 * 3 */
#define ROW_HASH (1u << 0)          /* PB0: the keypad row of 7 8 # 9 */
#define ROW_MENU (1u << 11)         /* PB11: the keypad row of MENU UP EXIT DOWN, MENU on PC13 */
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

#define BIG_COLS 10                 /* big characters a line: 12 px each (10 + a 2 px gap) */
#define BM_BYTES (KM_WF_ROWS * 16)

/* the module's state, in the work space the receiver hands over (its stack is about 700 B) */
typedef struct {
  const k6_api_t *api;
  uint8_t in[ML_LEN];
  uint8_t show, alarm, step, k_last, redraw, way, lost, back, release, has_last, last_seq;
  uint32_t t_last, n_rx, n_rings, t_hold, t_step, t_beat, t_heard;
  uint8_t heard_word;               /* the cable's text so far that matches PIG_QUIET_WORD */
  uint8_t serial;                   /* 1: the last alarm was silenced from the cable */
  char batt[4];                     /* the repeater battery's last B= or SOC= (percent), "" before any */
  int peak;
  char big[2][BIG_COLS + 1];        /* the screen's two big lines */
  char small[22];                   /* its small line 1 */
  char ln[64];
  uint8_t bm[BM_BYTES];             /* lcd_wf's bitmap: the big lines */
} pig_t;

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


static void fd(pig_t *c, int reg, int v) { c->api->fd_write((uint8_t)reg, (uint16_t)v); }

/* ---- the keys: * and #, straight from the keypad (morse.c's scan) ---- */
enum { K_STAR = 1, K_HASH = 2 };

/* keypad columns low, bit 0-3 = PC13 PC14 PF6 PB14 (Aura's board/keypad.rs) */
static unsigned cols(void) {
  unsigned c = 0, ci = rd(GPIOC_IDR);
  if (!(ci & (1u << 13))) c |= 1;
  if (!(ci & (1u << 14))) c |= 2;
  if (!(rd(GPIOF_IDR) & (1u << 6))) c |= 4;
  if (!(rd(GPIOB_IDR) & (1u << 14))) c |= 8;
  return c;
}

/* one keypad row (a GPIOB pin) driven low: its columns */
static unsigned row(const k6_api_t *api, uint32_t pin) {
  unsigned c;
  wr(GPIOB_BRR, pin);
  api->delay_us(3);
  c = cols();
  wr(GPIOB_BSRR, pin);
  return c;
}

/* * (row PB10: 1 2 * 3) and # (row PB0: 7 8 # 9), both on the column PF6; 0 while a side key
   is down (they share the columns) */
static unsigned keys(const k6_api_t *api) {
  unsigned k = 0;
  if (cols()) return 0;
  if (row(api, ROW_STAR) & 4) k |= K_STAR;
  if (row(api, ROW_HASH) & 4) k |= K_HASH;
  return k;
}


/* the cable's bytes while an alarm rings: 1 once PIG_QUIET_WORD has come in. Only that text
   counts: a held or bouncing PTT (the same wire, PA10) makes a low line, breaks and stray bytes.
   USART1 holds one byte, and this is read once a 1 ms block (more apart while the screen is
   drawn), so the PC sends the word a byte at a time, 50 ms apart (k6_install.py's Quiet): bytes
   back to back overrun (ORE) and are lost, as the first bench try showed (pigquiet-2) */
static int cable_word(pig_t *c) {
  static const char w[] = PIG_QUIET_WORD;
  uint32_t isr;
  while ((isr = rd(U1_ISR)) & (U1_RXNE | U1_ORE)) {
    if (isr & U1_ORE) wr(U1_ICR, U1_ORE);
    if (!(isr & U1_RXNE)) continue;
    char b = (char)rd(U1_RDR);
    if (b == w[c->heard_word]) c->heard_word++;
    else c->heard_word = b == w[0];
    if (c->heard_word == sizeof w - 1u) return c->serial = 1;
  }
  return 0;
}

/* the silencing: * held PIG_QUIET_MS, then # held PIG_QUIET_MS. 1 once it is done (the cable's
   PIG_QUIET_WORD is checked in ring_block) */
static int quiet(pig_t *c, uint32_t now) {
  unsigned k = keys(c->api), want = c->step ? K_HASH : K_STAR;
  char *p;
  if (k != c->k_last) c->k_last = (uint8_t)k, c->t_hold = now;   /* the keys changed: the hold starts again */
  if (c->step && k == K_STAR) c->t_step = now;                    /* still on *: # may come later */
  if (k == want && now - c->t_hold >= PIG_QUIET_MS) {
    if (c->step) return 1;
    c->step = 1, c->t_step = now, c->redraw = 1;
    p = put(c->ln, "pig quiet *");
    say(c, p);
  } else if (c->step && k != K_HASH && k != K_STAR && now - c->t_step >= PIG_STEP_MS) {
    c->step = 0, c->redraw = 1;
    p = put(c->ln, "pig quiet reset");
    say(c, p);
  }
  return 0;
}

static int latched(int kind) {
  return kind == PIG_ALERT || kind == PIG_FAULT || kind == PIG_LOST || kind == PIG_NOBEAT ||
         kind == PIG_BATT || (PIG_LATCH_TEST && kind == PIG_TEST);
}

/* a kind's word for the cable's lines */
static const char *kword(int kind) {
  return kind == PIG_NOBEAT ? "NOBEAT" : kind == PIG_BATTOK ? "BATTOK" : pig_word(kind);
}

/* ---- the screen (level 6 on): a 5x7 font drawn twice its size ---- */

/* the big font's characters ('`' is the degree sign) and their columns, bit 0 the top row */
static const char BIG_CH[] = " !-.0123456789:?ABCDEFGHIJKLMNOPQRSTUVWXYZ`%";
static const uint8_t BIG[][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, {0x00, 0x00, 0x5F, 0x00, 0x00}, {0x08, 0x08, 0x08, 0x08, 0x08},
    {0x00, 0x60, 0x60, 0x00, 0x00}, {0x3E, 0x51, 0x49, 0x45, 0x3E}, {0x00, 0x42, 0x7F, 0x40, 0x00},
    {0x42, 0x61, 0x51, 0x49, 0x46}, {0x21, 0x41, 0x45, 0x4B, 0x31}, {0x18, 0x14, 0x12, 0x7F, 0x10},
    {0x27, 0x45, 0x45, 0x45, 0x39}, {0x3C, 0x4A, 0x49, 0x49, 0x30}, {0x01, 0x71, 0x09, 0x05, 0x03},
    {0x36, 0x49, 0x49, 0x49, 0x36}, {0x06, 0x49, 0x49, 0x29, 0x1E}, {0x00, 0x36, 0x36, 0x00, 0x00},
    {0x02, 0x01, 0x51, 0x09, 0x06}, {0x7E, 0x11, 0x11, 0x11, 0x7E}, {0x7F, 0x49, 0x49, 0x49, 0x36},
    {0x3E, 0x41, 0x41, 0x41, 0x22}, {0x7F, 0x41, 0x41, 0x22, 0x1C}, {0x7F, 0x49, 0x49, 0x49, 0x41},
    {0x7F, 0x09, 0x09, 0x09, 0x01}, {0x3E, 0x41, 0x49, 0x49, 0x7A}, {0x7F, 0x08, 0x08, 0x08, 0x7F},
    {0x00, 0x41, 0x7F, 0x41, 0x00}, {0x20, 0x40, 0x41, 0x3F, 0x01}, {0x7F, 0x08, 0x14, 0x22, 0x41},
    {0x7F, 0x40, 0x40, 0x40, 0x40}, {0x7F, 0x02, 0x0C, 0x02, 0x7F}, {0x7F, 0x04, 0x08, 0x10, 0x7F},
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, {0x7F, 0x09, 0x09, 0x09, 0x06}, {0x3E, 0x41, 0x51, 0x21, 0x5E},
    {0x7F, 0x09, 0x19, 0x29, 0x46}, {0x46, 0x49, 0x49, 0x49, 0x31}, {0x01, 0x01, 0x7F, 0x01, 0x01},
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, {0x1F, 0x20, 0x40, 0x20, 0x1F}, {0x3F, 0x40, 0x38, 0x40, 0x3F},
    {0x63, 0x14, 0x08, 0x14, 0x63}, {0x07, 0x08, 0x70, 0x08, 0x07}, {0x61, 0x51, 0x49, 0x45, 0x43},
    {0x00, 0x06, 0x09, 0x09, 0x06}, {0x23, 0x13, 0x08, 0x64, 0x62}};

static const uint8_t *big_glyph(char ch) {
  int i;
  for (i = 0; BIG_CH[i]; i++)
    if (BIG_CH[i] == ch) return BIG[i];
  return BIG[15];                   /* '?' */
}

/* one big line, centred, from bitmap row y0 (14 rows) */
static void big_line(uint8_t *bm, int y0, const char *s) {
  int n = 0, x, i, col, r;
  while (s[n] && n < BIG_COLS) n++;
  x = ((128 - (n * 12 - 2)) >> 1) & ~1;  /* even: a doubled pixel never splits a byte */
  for (i = 0; i < n; i++, x += 12) {
    const uint8_t *g = big_glyph(s[i]);
    for (col = 0; col < 5; col++)
      for (r = 0; r < 7; r++)
        if (g[col] >> r & 1) {
          int px = x + 2 * col, y = y0 + 2 * r;
          uint8_t *b = bm + y * 16 + (px >> 3), m = (uint8_t)(0xC0u >> (px & 7));
          b[0] |= m, b[16] |= m;    /* (px is even: both pixels in one byte) */
        }
  }
}

/* PIG_HZ as "145.750" */
static char *mhz(char *p) {
  p = dec(p, PIG_HZ / 1000000u);
  *p++ = '.';
  *p++ = (char)('0' + PIG_HZ / 100000u % 10u);
  *p++ = (char)('0' + PIG_HZ / 10000u % 10u);
  *p++ = (char)('0' + PIG_HZ / 1000u % 10u);
  return p;
}

static void screen(pig_t *c) {
  const k6_api_t *api = c->api;
  char *p;
  unsigned i;
  c->redraw = 0;
  if (api->level < 6) return;
  /* the top line: the counts in decimal, always in view (Jeff, 2026-12-15: a field test's tally
     must be readable off the screen afterwards) */
  p = dec(put(c->ln, "PIG RX "), c->n_rx);
  p = dec(put(p, "  RINGS "), c->n_rings);
  *p = 0;
  api->lcd_text(0, c->ln);
  api->lcd_text(1, c->small);
  for (i = 0; i < BM_BYTES; i++) c->bm[i] = 0;
  big_line(c->bm, 0, c->big[0]);
  big_line(c->bm, 15, c->big[1]);
#if PIG_WATCH
  if (c->lost) {                    /* the radar icon, 14 x 14 at the top right (x 112) */
    static const uint16_t RADAR[14] = {0x00C0, 0x0738, 0x0C0C, 0x1816, 0x1022, 0x1042, 0x20C1,
                                       0x20C1, 0x1302, 0x1302, 0x1806, 0x0C0C, 0x0738, 0x00C0};
    for (i = 0; i < 14; i++) {
      uint32_t v = (uint32_t)RADAR[i] << 2;
      c->bm[i * 16 + 14] |= (uint8_t)(v >> 8);
      c->bm[i * 16 + 15] |= (uint8_t)v;
    }
  }
#endif
  api->lcd_wf(c->bm, KM_WF_ROWS, 0);
  api->lcd_text(5, !c->alarm ? (PIG_STAY ? "MENU TWICE: MODULES" : "HOLD A KEY: END") : c->step ? "NOW HOLD # FOR 3S" : "HOLD * 3S, THEN # 3S");
  api->lcd_flush();
}

/* what a packet (c->in, its kind) puts on the screen */
static void show(pig_t *c, int kind) {
  const uint8_t *s = c->in + 4 + PIG_TAG_LEN;
  int n = c->in[3] - PIG_TAG_LEN, has_t, vmin;
  int32_t t = 0, th = 0;
  char v[8], w[8], u = 'C', *p;
  const char *b0, *b1 = "";
  if (pig_field(s, n, "U=", v, (int)sizeof v) == 1) u = v[0];
  has_t = pig_field(s, n, "TEMP=", v, (int)sizeof v) > 0 && pig_centi(v, &t);
  c->show = (uint8_t)kind;
  b0 = kind == PIG_ALERT ? "TOO COLD" : kind == PIG_TEST ? "TEST" : kind == PIG_FAULT ? "SENSOR"
     : kind == PIG_CLEAR ? "TEMP OK" : kind == PIG_BEAT ? "HEARTBEAT"
     : kind == PIG_BATT || kind == PIG_BATTOK ? "BATTERY" : "BT LINK";
  if (kind == PIG_FAULT) b1 = "FAULT";
  else if (kind == PIG_LOST) b1 = "LOST!";
  else if (kind == PIG_LINK || kind == PIG_BEAT) b1 = "OK";
  *put(c->big[0], b0) = 0;
  p = c->big[1];
  /* the repeater battery: tripped by the charge (MIN=) or by the volts (VMIN=: the BMS's charge
     can drift, so the P4 also watches the pack voltage) */
  vmin = PIG_VOLTS && (kind == PIG_BATT || kind == PIG_BATTOK) && pig_field(s, n, "VMIN=", w, (int)sizeof w) > 0 &&
         pig_field(s, n, "V=", v, (int)sizeof v) > 0;
  if (kind == PIG_BATT || kind == PIG_BATTOK) {   /* BATTERY / 9%, OK 16%; by volts 11.60V, OK 13.20V */
    if (kind == PIG_BATTOK) p = put(p, "OK ");
    if (vmin) p = put(put(p, v), "V");
    else p = c->batt[0] ? put(put(p, c->batt), "%") : put(p, "--");
  } else if (*b1) p = put(p, b1);
  else if (has_t) p = pig_temp_text(p, t, u, '`');
  else p = put(p, "--");
  *p = 0;
  /* the small line: the limit, the last temperature, or the counts */
  p = c->small;
  if (vmin) {                       /* VMIN 12.00V  95% */
    p = put(put(put(p, "VMIN "), w), "V");
    if (c->batt[0]) p = put(put(put(p, "  "), c->batt), "%");
  } else if (kind == PIG_BATT || kind == PIG_BATTOK) {   /* MIN 10%  12.85V */
    if (pig_field(s, n, "MIN=", v, 4) > 0) p = put(put(put(p, "MIN "), v), "%  ");
    if (pig_field(s, n, "V=", v, 7) > 0) p = put(put(p, v), "V");
  } else if (kind == PIG_BEAT && c->batt[0])
    p = put(put(put(p, "BATTERY "), c->batt), "%");
  else if (kind == PIG_ALERT && pig_field(s, n, "THRESH=", v, (int)sizeof v) > 0 && pig_centi(v, &th))
    p = pig_temp_text(put(p, "LIMIT "), th, u, ' ');
  else if (kind == PIG_LOST && has_t)
    p = pig_temp_text(put(p, "LAST "), t, u, ' ');
  else if (kind == PIG_LOST)
    p = put(p, "NO P4 FOR 2 MIN");
  else
    p = mhz(put(p, "ON "));
  *p = 0;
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
  int lit, bl, alarm, cut, stale, one;   /* one: a single 100 ms flash, not the strobe (a ping) */
} ring_t;

/* once a block: the strobe; in an alarm also the backlight, the receiver (every 4th block, with
   no wait) and the keys (every 8th). 1 once the alarm is silenced */
static int ring_block(ring_t *r) {
  pig_t *c = r->c;
  uint32_t b = r->blk++;
  int lit = r->one ? (int)(b < 100u) : (int)((b & (2u * PIG_STROBE_MS - 1u)) < PIG_STROBE_MS), bl;
  if (lit != r->lit) {
    wr(lit ? GPIOB_BSRR : GPIOB_BRR, LIGHT);
    r->lit = lit;
  }
  if ((b & 1023u) == 0) (void)c->api->key_poll();   /* the watchdog's check-in (its 13 s rule:
                                                        ms and delay_us don't count) */
  if (!r->alarm) return 0;
  if (cable_word(c)) return r->cut = 1;   /* every block: the PC paces the word a byte per 50 ms */
  bl = (int)((b & 511u) < 384u);
  if (bl != r->bl) {
    wr(bl ? GPIOF_BSRR : GPIOF_BRR, BACKLIGHT);
    r->bl = bl;
  }
  if ((b & 7u) == 1 && quiet(c, c->api->ms())) r->cut = 1;
  return r->cut;
}

static int heard(pig_t *c);

static void ring_call(ring_t *r, int call) {
  wk_t w;
  w.noise = 0;
  wk_begin(&w, call);
  while (!wk_done(&w) && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out((uint32_t)((int32_t)MID + wk_sample(&w)));
    ring_block(r);
  }
}

/* a pause; in an alarm, where a packet heard is taken and the screen drawn (lcd_flush stops the
   samples for 20-40 ms, which a pause doesn't mind) */
static void ring_pause(ring_t *r, uint32_t ms) {
  pig_t *c = r->c;
  while (ms-- && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out(MID);
    ring_block(r);
    if (r->alarm && c->way) {
      int kind = heard(c);
      if (latched(kind)) c->alarm = (uint8_t)kind;   /* the newest alarm rings */
      if (kind) c->redraw = 1;
    }
    if (r->alarm && c->redraw) screen(c);
  }
}

static const char *calls(int kind) {
  return kind == PIG_ALERT ? PIG_RING_ALERT : kind == PIG_FAULT ? PIG_RING_FAULT
       : kind == PIG_TEST ? PIG_RING_TEST : kind == PIG_LOST ? PIG_RING_LOST
       : kind == PIG_NOBEAT ? PIG_RING_NOBEAT : kind == PIG_BEAT ? PIG_RING_BEAT
       : kind == PIG_BATT ? PIG_RING_BATT : PIG_RING_CLEAR;
}

static void ring_calls(ring_t *r, const char *s) {
  for (; *s && !r->cut; s++) {
    if (*s == 'W') ring_call(r, WK_WHEEK);
    else if (*s == 'L') ring_call(r, WK_LONG);
    else if (*s == 'C') ring_call(r, WK_CHUT);
    else if (*s == 'P') ring_call(r, WK_PING);
    else if (*s == 'R') ring_call(r, WK_PURR);
    else if (*s == '_') ring_pause(r, 100);
    else if (*s == '|') ring_pause(r, 500);
  }
}

static void ring_init(ring_t *r, pig_t *c, int alarm) {
  r->c = c, r->blk = 0, r->lit = 0, r->bl = 1, r->alarm = alarm, r->cut = 0, r->stale = 0, r->one = 0;
}

/* a CLEAR, LINK OK or HEARTBEAT OK: its calls once; a ping (kind PIG_NONE): one sonar ping and
   one flash */
static void ring_once(pig_t *c, int kind) {
  audio_saved_t sv;
  ring_t r;
  char *p;
  ring_init(&r, c, 0);
  r.one = !kind;
  if (c->api->level >= 7) c->api->led(1);
  audio_on(c, &sv);
  ring_calls(&r, kind ? calls(kind) : "P");
  audio_off(c, &sv);
  if (c->api->level >= 7) c->api->led(0);
  p = put(put(c->ln, "pig ring "), kind ? kword(kind) : "PING");
  say(c, p);
}

/* an alarm: its calls over and over, the strobe and the backlight blinking, until * then # */
static void alarm(pig_t *c, int kind) {
  const k6_api_t *api = c->api;
  audio_saved_t sv;
  ring_t r;
  uint32_t t0 = api->ms(), cr1;
  int light = -1;
  char *p;
  c->alarm = (uint8_t)kind, c->step = 0, c->k_last = 0xFF, c->way = 0, c->peak = -160;
  p = put(put(c->ln, "pig alarm "), kword(kind));
  say(c, p);
  screen(c);
  if (api->level >= 7) api->led(1);
  if (api->level >= 10) {
    light = api->setting(KM_SET_LIGHT, -1, 0);
    if (light >= 0) api->setting(KM_SET_LIGHT, 0, 0);   /* the core's timeout off while it blinks */
  }
  ring_init(&r, c, 1);
  audio_on(c, &sv);
  c->heard_word = 0, c->serial = 0;
  cr1 = rd(U1_CR1);
  wr(U1_CR1, cr1 & ~U1_RXNE);       /* the cable's bytes are ours while it rings */
  while (!r.cut) {
    ring_calls(&r, calls(c->alarm));
    ring_pause(&r, 500);
    if (PIG_BENCH_QUIET_S && api->ms() - t0 >= PIG_BENCH_QUIET_S * 1000u) break;
  }
  wr(U1_CR1, cr1);                  /* the core's again */
  audio_off(c, &sv);
  wr(GPIOF_BSRR, BACKLIGHT);
  if (light >= 0) api->setting(KM_SET_LIGHT, light, 0);
  if (api->level >= 7) api->led(0);
  p = put(put(c->ln, "pig quiet "), kword(c->alarm));
  p = dec(put(p, " ms="), api->ms() - t0);
  if (!r.cut) p = put(p, " bench");
  else if (c->serial) p = put(p, " serial");
  say(c, p);
  c->alarm = 0, c->step = 0, c->release = 1;
  c->n_rings++;
  *put(c->small, "SILENCED") = 0;
  screen(c);
}

/* ---- a packet heard (c->in, c->way, c->peak): its kind, PIG_NONE when it is not one to show
   (another packet, an over's second copy) ---- */
static int heard(pig_t *c) {
  const k6_api_t *api = c->api;
  int n = c->in[3], kind = c->in[1] == ML_DATA ? pig_parse(c->in + 4, n) : PIG_NONE, i, way = c->way;
  int dbm = c->peak;
  uint32_t now = api->ms();
  char *p;
  c->way = 0, c->peak = -160;
  if (kind) {                       /* any packet of ours: a heartbeat */
    c->t_beat = c->t_heard = now;
    if (c->lost) {
      c->lost = 0, c->back = 1, c->redraw = 1;
      say(c, put(c->ln, "pig beat ok"));
    }
  }
  if (!kind) {
    p = put(c->ln, "pig other ");
    *p++ = c->in[1] == ML_ECHO ? 'E' : c->in[1] == ML_DATA ? 'D' : '?';
    p = hex2(put(p, " q="), c->in[2]);
    p = hex2(put(p, " n="), (uint32_t)n);
    say(c, p);
    return PIG_NONE;
  }
  if (c->has_last && c->in[2] == c->last_seq && now - c->t_last < PIG_DUP_MS) {
    p = hex2(put(c->ln, "pig dup q="), c->in[2]);
    say(c, p);
    return PIG_NONE;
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
  if (kind == PIG_BEAT || kind == PIG_BATT) {   /* the repeater battery: BEAT's B=, BATT's SOC= */
    const uint8_t *s = c->in + 4 + PIG_TAG_LEN;
    char v[4];
    int m = n - PIG_TAG_LEN;
    if (pig_field(s, m, kind == PIG_BATT ? "SOC=" : "B=", v, (int)sizeof v) >= 0)
      *put(c->batt, v[0] >= '0' && v[0] <= '9' ? v : "") = 0;   /* NA: not known */
    if (kind == PIG_BATT && m > 6 && s[5] == 'O' && s[6] == 'K') kind = PIG_BATTOK;
  }
  if (kind == PIG_BEAT && !c->back) {   /* an ordinary heartbeat: counted, the screen kept */
    p = c->small;
    p = c->batt[0] ? put(put(put(p, "BATTERY "), c->batt), "%") : put(p, "HEARTBEAT OK");
    *p = 0;
    c->redraw = 1;
    return PIG_NONE;
  }
  c->back = 0;
  show(c, kind);
  if (c->alarm && kind != c->alarm && !latched(kind)) {
    p = put(c->small, "RINGING: ");
    p = put(p, c->alarm == PIG_ALERT ? "TOO COLD" : c->alarm == PIG_FAULT ? "SENSOR FAULT"
             : c->alarm == PIG_LOST ? "BT LINK LOST" : c->alarm == PIG_NOBEAT ? "HEARTBEAT?"
             : c->alarm == PIG_BATT ? "BATTERY LOW" : "TEST");
    *p = 0;
  }
  return kind;
}


/* the receiver's packet (30 bytes, its short form) as the link packet heard() reads: c->in */
static void take(pig_t *c, const ph_t *h) {
  int n = pig_long(h->pay, PH_PAYLOAD, c->in + 4);
  c->in[1] = ML_DATA;
  c->in[2] = 0;                     /* (16-FSK has no sequence number: each call starts clean) */
  c->in[3] = (uint8_t)n;
  c->way = 1;
  c->peak = h->rssi_dbm;
}

int k6_main(const k6_api_t *api) {
  uint8_t *work, *z;
  uint32_t room = 0, i;
  const ph_t *h = ph_get(api, &work, &room);
  pig_t *c = (pig_t *)(((uint32_t)work + 3u) & ~3u);
  int kind;
  char *p;
  if (room < sizeof *c + 4u) {
    api->say("pig: work space too small");
    return 0;
  }
  if (rd(TIM_CR1) & 1) {
    api->say("pig: TIM1 busy");
    return 0;
  }
  z = (uint8_t *)c;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  c->peak = -160;
  if (h) {
    take(c, h);
    p = dec(put(c->ln, "pig snr="), (uint32_t)(h->snr < 0 ? 0 : h->snr));
    say(c, p);
  } else {                          /* on its own: a TEST, to see the screen and hear it */
    static const uint8_t test[] = "TEST T=21.50 U=F";
    ph_t t;
    for (i = 0; i < PH_PAYLOAD; i++) t.pay[i] = i < sizeof test - 1u ? test[i] : ' ';
    t.rssi_dbm = -160;
    take(c, &t);
  }
  kind = heard(c);
  if (latched(kind) && h) {
    alarm(c, kind);
  } else if (kind) {
    screen(c);
    ring_once(c, kind);
    c->n_rings++;
  } else if (c->redraw) {
    screen(c);
  }
  return 0;
}
