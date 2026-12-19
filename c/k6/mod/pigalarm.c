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
   so nothing is heard while this rings), with PH_KEEP_SCREEN set so this screen stays up.
   Run on its own (from the library or the cable) it shows a TEST alarm's screen, rings once
   and returns 0.

   Hook version 2 (Sotto, blowfang PR 573, 2026-12-18) gives what this needed:
     - the over's two copies come as one call (ph_t copies): no second-copy filter here;
     - the keep area (pk_t, 32 bytes the receiver holds between calls): the counts, the
       repeater battery's last percent, the last kind shown and the heartbeat's clock;
     - ticks (PH_WHY_TICK, about once a minute with no packet): the heartbeat watch. With no
       packet of ours for PIG_BEAT_PING_MS (6 minutes) the radar icon shows and each tick plays a
       sonar ping with one flash (once a minute: the tick's pace, not the AFSK build's 15 s);
       at PIG_BEAT_ALARM_MS (12 minutes) the latched HEARTBEAT? alarm (* then #, or PIG QUIET),
       after which the clock starts again. The next packet of ours clears the icon and shows
       HEARTBEAT / OK with a purr.
   Lines ("K6 MOD say"): pig rx ALERT c=2 r=-97 s=7 (copies, RSSI, Es/N0) / pig t ALERT TEMP=... / pig alarm ALERT /
   pig quiet * / pig quiet ALERT ms=12000 [serial | bench] / pig ring CLEAR / pig beat lost
   ms=360000 / pig beat ok.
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

#ifndef PIG_MHZ
#define PIG_MHZ "145.750"       /* the cross-band repeater's output, where the receiver listens */
#endif
#define PIG_STAY 0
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
#ifndef PIG_BATT_EMPTY_MV
#define PIG_BATT_EMPTY_MV 6800u    /* the K6's own 2S pack: the bar's empty end (3.4 V a cell) */
#endif
#ifndef PIG_BATT_FULL_MV
#define PIG_BATT_FULL_MV 8300u     /* and its full end (4.15 V a cell) */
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
#define PIG_VOLTS 0                /* 1: BATT by VMIN= shows the volts and VMIN. Off: on 16-FSK the
                                      line is cut at 30 bytes ("BATT LOW S=95 V=11.60 VMIN=12." of 32),
                                      so VMIN never comes whole; the volts still show (V=) */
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
/* ADC1 (Aura's hal/adc.rs: calibrated and enabled at boot, one conversion at a time); the
   battery's divider on channel 1 (PA1, device/radio.rs BATT_ADC_CHANNEL) */
#define ADC_ISR 0x40012400u
#define ADC_CR 0x40012408u
#define ADC_CHSELR 0x40012428u
#define ADC_DR 0x40012440u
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

/* what the receiver keeps for this between calls (ph_keep: PH_KEEP bytes, all 0 at its start) */
typedef struct {
  uint8_t on;                       /* 1 once the heartbeat's clock runs */
  uint8_t lost;                     /* no packet of ours for PIG_BEAT_PING_MS: the icon, the pings */
  uint8_t show;                     /* the last kind shown */
  uint8_t drawn;                    /* 1 once this has drawn its screen */
  char batt[4];                     /* the repeater battery's last B= or SOC= (percent), "" before any */
  uint32_t n_rx, n_rings;           /* the counts on the top line */
  uint32_t t_beat;                  /* the heartbeat's clock (ms): the last packet of ours, or the
                                       HEARTBEAT? alarm's silencing */
  uint32_t t_heard;                 /* the last packet of ours (ms) */
} pk_t;

typedef char pk_size_check[sizeof(pk_t) <= PH_KEEP ? 1 : -1];

/* the module's state, in the work space the receiver hands over (its stack is about 700 B) */
typedef struct {
  const k6_api_t *api;
  pk_t k;                           /* the keep area's copy (back to the receiver at the end) */
  uint8_t in[ML_LEN];
  uint8_t alarm, step, k_last, redraw, copies, back, snr;
  uint8_t shown;                    /* 1: this call drew the screen (its big lines are in big[]) */
  uint32_t t_hold, t_step;
  uint8_t heard_word;               /* the cable's text so far that matches PIG_QUIET_WORD */
  uint8_t serial;                   /* 1: the last alarm was silenced from the cable */
  int peak;
  char big[2][BIG_COLS + 1];        /* the screen's two big lines */
  char small[22];                   /* its small line 1 */
  union {
    char ln[64];                    /* the log and text lines' buffer, or */
    uint16_t gl[3 * KM_GLYPH_COLS]; /* the battery icon's glyphs, from bottom() to its lcd_flush */
  };
  uint8_t bm[BM_BYTES];             /* lcd_wf's bitmap: the big lines */
} pig_t;

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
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

/* the K6's own battery in mV: one conversion of ADC channel 1 as Aura's poll_battery makes it,
   the core's channel choice put back after. Aura's default calibration: a raw 2,537 is 7.60 V
   (flash_map.rs battery_cal_raw), so mV = raw x 7600 / 2537 = raw x 49,082 / 16,384 */
static uint32_t batt_mv(void) {
  uint32_t ch = rd(ADC_CHSELR), raw, i;
  wr(ADC_CHSELR, 1u << 1);
  wr(ADC_CR, rd(ADC_CR) | (1u << 2));       /* ADSTART */
  for (i = 0; !(rd(ADC_ISR) & (1u << 2)) && i < 20000u; i++) {   /* EOC: about 20 us */
  }
  raw = rd(ADC_DR) & 0xFFFu;
  wr(ADC_CHSELR, ch);
  return (raw * 49082u) >> 14;
}

/* the bottom line, with the K6's battery as a little battery icon in the lower right (Jeff,
   2026-12-18: "a little battery icon bar graph", then "a positive battery terminal knob at the
   right side"). The core's lcd_bar box always runs to x 126 with no room for a knob, so the icon
   is three of the module's glyphs (level 9) in cells 18-20, x 108-125: an outline 16 pixels
   wide and 8 high (the bar's rows), 12 columns of fill inside it and a 2 x 4 knob. The glyphs
   live in this work space, which the receiver takes back once this returns; that is safe while
   the receiver draws nothing over a kept screen (PH_KEEP_SCREEN) and rewrites line 5 (no glyph
   bytes in its text) before its own next lcd_flush, and every lcd_flush here comes after
   bottom() has pointed the firmware at this call's glyphs. Before level 9: no icon */
static void bottom(pig_t *c) {
  const k6_api_t *api = c->api;
  uint32_t mv = batt_mv(), i;
  mv = mv < PIG_BATT_EMPTY_MV ? 0 : mv - PIG_BATT_EMPTY_MV;
  for (i = 0; i < 16u; i++) c->gl[i] = 0x102u;   /* bit r: row y - 8 + r; the outline rows 1 and 8 */
  c->gl[0] = c->gl[15] = 0x1FEu;                   /* its ends */
  c->gl[16] = c->gl[17] = 0x078u;                  /* the knob, rows 3-6 */
  for (i = 2; i < 14u && mv >= (i - 1u) * ((PIG_BATT_FULL_MV - PIG_BATT_EMPTY_MV) / 12u); i++)
    c->gl[i] = 0x17Au;                             /* the fill, rows 3-6, a twelfth a column */
  api->lcd_glyphs(c->gl, 3);
  api->lcd_text(5, !c->alarm ? "HOLD *, THEN EXIT \x80\x81\x82"
                   : c->step ? "NOW HOLD # FOR 3S \x80\x81\x82" : "HOLD *3S THEN #3S \x80\x81\x82");
}

/* the top line (the counts in decimal, always in view: Jeff, 2026-12-15, a field test's tally
   must be readable off the screen afterwards), the small line and the bottom line */
static void lines(pig_t *c) {
  char *p;
  c->redraw = 0;
  c->k.drawn = 1;
  p = dec(put(c->ln, "PIG RX "), c->k.n_rx);
  p = dec(put(p, "  RINGS "), c->k.n_rings);
  *p = 0;
  c->api->lcd_text(0, c->ln);
  c->api->lcd_text(1, c->small);
  bottom(c);
}

/* an ordinary heartbeat: the counts, the small line and the battery again; the big lines the
   last packet left (text lines 2-3, leave_screen) stay as they are */
static void status(pig_t *c) {
  if (c->api->level < 9) return;
  c->api->lcd_wf(0, 0, 0);
  lines(c);
  c->api->lcd_flush();
}

static void screen(pig_t *c) {
  const k6_api_t *api = c->api;
  unsigned i;
  if (api->level < 9) return;
  c->shown = 1;
  lines(c);
  for (i = 0; i < BM_BYTES; i++) c->bm[i] = 0;
  big_line(c->bm, 0, c->big[0]);
  big_line(c->bm, 15, c->big[1]);
  if (c->k.lost) {                    /* the radar icon, 14 x 14 at the top right (x 112) */
    static const uint16_t RADAR[14] = {0x00C0, 0x0738, 0x0C0C, 0x1816, 0x1022, 0x1042, 0x20C1,
                                       0x20C1, 0x1302, 0x1302, 0x1806, 0x0C0C, 0x0738, 0x00C0};
    for (i = 0; i < 14; i++) {
      uint32_t v = (uint32_t)RADAR[i] << 2;
      c->bm[i * 16 + 14] |= (uint8_t)(v >> 8);
      c->bm[i * 16 + 15] |= (uint8_t)v;
    }
  }
  api->lcd_wf(c->bm, KM_WF_ROWS, 0);
  api->lcd_flush();
}

/* the screen left up for the receiver (PH_KEEP_SCREEN): lcd_wf's rows live in this work space,
   which the receiver's buffers take back once this returns, and the firmware keeps drawing them
   from there (road test 2026-12-18: the big lines came out garbled), so the rows go and the big
   lines stay as text lines */
static void leave_screen(pig_t *c) {
  const k6_api_t *api = c->api;
  if (api->level < 9) return;
  api->lcd_text(2, c->big[0]);
  api->lcd_text(3, c->big[1]);
  api->lcd_text(4, "");
  status(c);                          /* no rows; the bottom line again (its glyphs share ln, which
                                         the log lines since took) */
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
  c->k.show = (uint8_t)kind;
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
    else p = c->k.batt[0] ? put(put(p, c->k.batt), "%") : put(p, "--");
  } else if (*b1) p = put(p, b1);
  else if (has_t) p = pig_temp_text(p, t, u, '`');
  else p = put(p, "--");
  *p = 0;
  /* the small line: the limit, the last temperature, or the counts */
  p = c->small;
  if (vmin) {                       /* VMIN 12.00V  95% */
    p = put(put(put(p, "VMIN "), w), "V");
    if (c->k.batt[0]) p = put(put(put(p, "  "), c->k.batt), "%");
  } else if (kind == PIG_BATT || kind == PIG_BATTOK) {   /* MIN 10%  12.85V */
    if (pig_field(s, n, "MIN=", v, 4) > 0) p = put(put(put(p, "MIN "), v), "%  ");
    if (pig_field(s, n, "V=", v, 7) > 0) p = put(put(p, v), "V");
  } else if (kind == PIG_BEAT && c->k.batt[0])
    p = put(put(put(p, "BATTERY "), c->k.batt), "%");
  else if (kind == PIG_ALERT && pig_field(s, n, "THRESH=", v, (int)sizeof v) > 0 && pig_centi(v, &th))
    p = pig_temp_text(put(p, "LIMIT "), th, u, ' ');
  else if (kind == PIG_LOST && has_t)
    p = pig_temp_text(put(p, "LAST "), t, u, ' ');
  else if (kind == PIG_LOST)
    p = put(p, "NO P4 FOR 2 MIN");
  else
    p = put(p, "ON " PIG_MHZ);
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
  if (km_power_switch_off()) return r->cut = 1;     /* the knob turned off: let the radio power
                                                        down (k6_mod.h; road test 2026-12-18) */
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

static void ring_call(ring_t *r, int call) {
  wk_t w;
  w.noise = 0;
  wk_begin(&w, call);
  while (!wk_done(&w) && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out((uint32_t)((int32_t)MID + wk_sample(&w)));
    ring_block(r);
  }
}

/* a pause; in an alarm, where the screen is drawn (lcd_flush stops the samples for 20-40 ms,
   which a pause doesn't mind) */
static void ring_pause(ring_t *r, uint32_t ms) {
  pig_t *c = r->c;
  while (ms-- && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) out(MID);
    ring_block(r);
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
  c->alarm = (uint8_t)kind, c->step = 0, c->k_last = 0xFF;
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
  else if (km_power_switch_off()) p = put(p, " power");
  say(c, p);
  c->alarm = 0, c->step = 0;
  c->k.n_rings++;
  *put(c->small, "SILENCED") = 0;
  screen(c);
}

/* ---- a packet heard (c->in, c->copies, c->peak): its kind, PIG_NONE when it is not one to show
   (another packet, an ordinary heartbeat) ---- */
static int heard(pig_t *c) {
  const k6_api_t *api = c->api;
  int n = c->in[3], kind = pig_parse(c->in + 4, n), i;
  int dbm = c->peak;
  uint32_t now = api->ms();
  char *p;
  if (kind) {                       /* any packet of ours: a heartbeat */
    c->k.t_beat = c->k.t_heard = now;
    if (c->k.lost) {
      c->k.lost = 0, c->back = 1, c->redraw = 1;
      say(c, put(c->ln, "pig beat ok"));
    }
  }
  if (!kind) {
    p = dec(put(c->ln, "pig other n="), (uint32_t)n);
    say(c, p);
    return PIG_NONE;
  }
  c->k.n_rx++;
  p = put(put(c->ln, "pig rx "), pig_word(kind));
  p = dec(put(p, " c="), c->copies);  /* the over's copies the receiver heard */
  p = put(p, " r=");
  if (dbm < 0) *p++ = '-', dbm = -dbm;
  p = dec(p, (uint32_t)dbm);
  p = dec(put(p, " s="), c->snr);    /* Es/N0, dB */
  say(c, p);
  p = put(c->ln, "pig t ");
  for (i = PIG_TAG_LEN; i < n && i < PIG_TAG_LEN + 50; i++) *p++ = (char)c->in[4 + i];
  say(c, p);
  if (kind == PIG_BEAT || kind == PIG_BATT) {   /* the repeater battery: BEAT's B=, BATT's SOC= */
    const uint8_t *s = c->in + 4 + PIG_TAG_LEN;
    char v[4];
    int m = n - PIG_TAG_LEN;
    if (pig_field(s, m, kind == PIG_BATT ? "SOC=" : "B=", v, (int)sizeof v) >= 0)
      *put(c->k.batt, v[0] >= '0' && v[0] <= '9' ? v : "") = 0;   /* NA: not known */
    if (kind == PIG_BATT && m > 6 && s[5] == 'O' && s[6] == 'K') kind = PIG_BATTOK;
  }
  if (kind == PIG_BEAT && !c->back) {   /* an ordinary heartbeat: counted, the screen kept */
    p = c->small;
    p = c->k.batt[0] ? put(put(put(p, "BATTERY "), c->k.batt), "%") : put(p, "HEARTBEAT OK");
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


/* the screen while no heartbeat comes: NO BEAT (or HEARTBEAT?) and the minutes since the last */
static void beat_show(pig_t *c, uint32_t now, int alarm_now) {
  uint32_t ms = now - c->k.t_heard, min = 0;
  char *p;
  while (ms >= 60000u) {
    ms -= 60000u, min++;
    __asm__("" : "+r"(ms));        /* keeps clang from making this a divide (no libgcc here) */
  }
  *put(c->big[0], alarm_now ? "HEARTBEAT?" : "NO BEAT") = 0;
  *put(dec(c->big[1], min), " MIN") = 0;
  p = put(c->small, "LAST ");
  p = put(p, c->k.show ? kword(c->k.show) : "NONE");
  if (c->k.batt[0]) p = put(put(put(p, " B="), c->k.batt), "%");   /* the repeater battery, as last heard */
  *p = 0;
}

/* a tick (no packet): the heartbeat's clock. From PIG_BEAT_PING_MS the icon and a ping each
   tick, at PIG_BEAT_ALARM_MS the HEARTBEAT? alarm (then the clock starts again) */
static void beat_watch(pig_t *c) {
  const k6_api_t *api = c->api;
  uint32_t now = api->ms(), el = now - c->k.t_beat;
  char *p;
  if (el < PIG_BEAT_PING_MS) return;
  if (!c->k.lost) {
    c->k.lost = 1;
    p = dec(put(c->ln, "pig beat lost ms="), el);
    say(c, p);
  }
  if (el >= PIG_BEAT_ALARM_MS) {
    beat_show(c, now, 1);
    alarm(c, PIG_NOBEAT);
    c->k.t_beat = api->ms();        /* silenced: the clock starts again */
    beat_show(c, c->k.t_beat, 0);
    screen(c);
    return;
  }
  beat_show(c, now, 0);
  screen(c);
  ring_once(c, PIG_NONE);
}

/* the receiver's packet (30 bytes, its short form) as the link packet heard() reads: c->in */
static void take(pig_t *c, const uint8_t *pay, int rssi_dbm, int snr, int copies) {
  int n = pig_long(pay, PH_PAYLOAD, c->in + 4);
  c->in[3] = (uint8_t)n;
  c->copies = (uint8_t)copies;
  c->snr = (uint8_t)(snr < 0 ? 0 : snr);
  c->peak = rssi_dbm;
}

static void copy(uint8_t *d, const uint8_t *s, uint32_t n) {
  while (n--) *d++ = *s++;
}

int k6_main(const k6_api_t *api) {
  static const uint8_t test[PH_PAYLOAD] = "TEST T=21.50 U=F";
  uint8_t *work, *z;
  uint32_t room = 0, i;
  ph_t *h = ph_get(api, &work, &room);
  pig_t *c = (pig_t *)(((uint32_t)work + 3u) & ~3u);
  int kind;
  if (room < sizeof *c + 4u) {
    api->say("pig: no room");
    return 0;
  }
  if (rd(TIM_CR1) & 1) {
    api->say("pig: TIM1");
    return 0;
  }
  if (km_power_switch_off()) return 0;   /* the knob is off: nothing to ring, the radio powers down */
  z = (uint8_t *)c;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  if (h) copy((uint8_t *)&c->k, ph_keep(h), sizeof c->k);
  if (!c->k.on) c->k.on = 1, c->k.t_beat = c->k.t_heard = api->ms();   /* the clock starts */
  if (h && h->why == PH_WHY_TICK) {
    beat_watch(c);
  } else {
    if (h) take(c, h->pay, h->rssi_dbm, h->snr, h->copies);
    else take(c, test, -160, 0, 1); /* on its own: a TEST, to see the screen and hear it */
    kind = heard(c);
    if (latched(kind) && h) {
      alarm(c, kind);
    } else if (kind) {
      c->k.n_rings++;               /* (counted first: this screen stays up after) */
      screen(c);
      ring_once(c, kind);
    } else if (c->redraw) {
      status(c);                    /* an ordinary heartbeat: the big lines kept */
    }
  }
  if (h) {
    if (c->shown) leave_screen(c);  /* drawn this call: its big lines as text, no rows */
    if (c->k.drawn) h->flags |= PH_KEEP_SCREEN;   /* the screen stays up till the next packet */
    copy(ph_keep(h), (const uint8_t *)&c->k, sizeof c->k);
  }
  return 0;
}
