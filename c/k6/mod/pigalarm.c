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
   The screen: the counts, a small line, one big line (the core's lcd_big), the temperature, the
   directions and the K6's battery. Returns 0: the receiver listens again (PA11 is its input and the speaker's PWM,
   so nothing is heard while this rings), with PH_KEEP_SCREEN set so this screen stays up.
   Run on its own (from the library or the cable) it shows a TEST alarm's screen, rings once
   and returns 0.

   Hook version 2 (Sotto, blowfang PR 573, 2026-12-18) gives what this needed:
     - the over's two copies come as one call (ph_t copies): no second-copy filter here;
     - the keep area (pk_t, 32 bytes the receiver holds between calls): the counts, the
       repeater battery's last percent, the last kind shown and the heartbeat's clock;
     - ticks (PH_WHY_TICK, about once a minute with no packet): the heartbeat watch. With no
       packet of ours for PIG_BEAT_PING_MS (6 minutes) NO BEAT shows and each tick plays a
       sonar ping with one flash (once a minute: the tick's pace, not the AFSK build's 15 s);
       at PIG_BEAT_ALARM_MS (12 minutes) the latched HEARTBEAT? alarm (* then #, or PIG QUIET),
       after which the clock starts again. The next packet of ours shows
       HEARTBEAT / OK with a purr.
   Lines ("K6 MOD say"): pig rx ALERT c=2 r=-97 s=7 (copies, RSSI, Es/N0) / pig t ALERT TEMP=... / pig alarm ALERT /
   pig quiet * / pig quiet ALERT ms=12000 [serial | bench] / pig ring CLEAR / pig beat lost
   ms=360000 / pig beat ok.
   From the cable (Jeff, 2026-12-18: "a serial message"): while an alarm rings it reads the
   cable's bytes (level 18's cable_read, the core's receive ring); the text PIG QUIET
   (PIG_QUIET_WORD) silences it as * then # do ("pig quiet ALERT ms=N serial").
   `tools/k6_install.py run --quiet-on REGEX` sends it once a report line matches. The PTT key is the same wire (PA10), but holding it or bouncing
   it makes a low line and stray bytes, never that text: PTT never silences the alarm (Jeff:
   in a backpack it is easily held). A 10-byte line is under 1 ms, and the core counts PTT only
   after about 50 ms low, so the message can't key the radio, as the installer's handshake can't.
   Base level 18 (Sotto's PR 579, PigAlarm's asks; handoff doc 2026-12-18) carries what this
   used to do by hand: the sound player (spk), the flashlight and backlight (lamp), the K6's
   battery (battery_mv), the cable (cable_read), numbers (dec), and the power knob (every API
   call checks it, so a ringing alarm no longer blocks it). An image below level 18 refuses
   this module; the level 17 alarm is blowfang PR 578's.
   The silencing still reads * and # from the keypad's pins, not key_held: holding * 3 s
   toggles the core's keypad lock, and a locked keypad reads no keys, so the # that follows
   would be lost whenever the * hold has just locked it.
   Build: -D PIG_BENCH_QUIET_S=n (an alarm stops itself after n s, for unattended bench runs).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 18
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
#define PIG_BEAT_PING_MS 360000u   /* no heartbeat this long: NO BEAT and the pings */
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
#define GPIOB_IDR 0x48000410u
#define GPIOB_BSRR 0x48000418u
#define GPIOB_BRR 0x48000428u
#define GPIOC_IDR 0x48000810u
#define GPIOF_IDR 0x48001410u
#define ROW_STAR (1u << 10)         /* PB10: the keypad row of 1 2 * 3 */
#define ROW_HASH (1u << 0)          /* PB0: the keypad row of 7 8 # 9 */
#define ROW_MENU (1u << 11)         /* PB11: the keypad row of MENU UP EXIT DOWN, MENU on PC13 */
#define BIG_COLS 10                 /* the core's big characters a line (12 px each) */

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
  uint32_t t_hold, t_step;
  uint8_t heard_word;               /* the cable's text so far that matches PIG_QUIET_WORD */
  uint8_t serial;                   /* 1: the last alarm was silenced from the cable */
  uint8_t touring;                  /* 1: the sound tour (its own top line) */
  int peak;
  char big[2][BIG_COLS + 1];        /* the big line and the temperature's */
  char small[22];                   /* its small line 1 */
  union {
    char ln[64];                    /* the log and text lines' buffer, or */
    uint16_t gl[3 * KM_GLYPH_COLS]; /* the battery icon's glyphs, from bottom() to its lcd_flush */
  };
} pig_t;

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

/* v in decimal: the core's (level 18) */
static char *dec(pig_t *c, char *p, uint32_t v) { return c->api->dec(p, v, 0); }

static void say(pig_t *c, char *p) {
  *p = 0;
  c->api->say(c->ln);
}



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


/* the cable's bytes while an alarm rings (cable_read: the core's receive ring): 1 once
   PIG_QUIET_WORD has come in. Only that text counts: a held or bouncing PTT (the same wire,
   PA10) makes a low line, breaks and stray bytes */
static int cable_word(pig_t *c) {
  static const char w[] = PIG_QUIET_WORD;
  uint8_t b[8];
  int n = c->api->cable_read(b, sizeof b), i;
  for (i = 0; i < n; i++) {
    if (b[i] == (uint8_t)w[c->heard_word]) c->heard_word++;
    else c->heard_word = b[i] == (uint8_t)w[0];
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

/* ---- the screen: the counts, the small line, one big line (level 18's lcd_big: the core's
   5x7 font twice its size, over lines 2 and 3), the temperature, the directions ---- */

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
  uint32_t mv = (uint32_t)c->api->battery_mv(), i;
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
  if (c->touring) {
    p = put(c->ln, "PIG ALARM SOUNDS");
  } else {
    p = dec(c, put(c->ln, "PIG RX "), c->k.n_rx);
    p = dec(c, put(p, "  RINGS "), c->k.n_rings);
  }
  *p = 0;
  c->api->lcd_text(0, c->ln);
  c->api->lcd_text(1, c->small);
  bottom(c);
}

/* an ordinary heartbeat: the counts, the small line and the battery again; the big line and
   the temperature the last packet left stay as the core keeps them */
static void status(pig_t *c) {
  lines(c);
  c->api->lcd_flush();
}

/* the whole screen (Jeff, 2026-12-18: one big line plus the small line). The core keeps it all
   after this returns (PH_KEEP_SCREEN), the big line too, until the receiver draws its own */
static void screen(pig_t *c) {
  const k6_api_t *api = c->api;
  char b[BIG_COLS + 1], *p = b;
  int n = 0;
  while (c->big[0][n]) n++;
  for (n = (BIG_COLS - n) >> 1; n > 0; n--) *p++ = ' ';   /* centred: 12 pixels a character */
  *put(p, c->big[0]) = 0;
  lines(c);
  api->lcd_text(2, b);
  api->lcd_big(2, 1);
  api->lcd_text(4, c->big[1]);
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
  else if (has_t) p = pig_temp_text(p, t, u, ' ');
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
  pig_t *c;
  uint32_t blk;                     /* blocks (ms) since the ring began */
  int lit, bl, alarm, cut, stale, one;   /* one: a single 100 ms flash, not the strobe (a ping) */
  int tour;                         /* the sound tour: no lamps, EXIT stops it */
} ring_t;

/* once a block: the strobe; in an alarm also the backlight, the receiver (every 4th block, with
   no wait) and the keys (every 8th). 1 once the alarm is silenced */
static int ring_block(ring_t *r) {
  pig_t *c = r->c;
  uint32_t b = r->blk++;
  int lit = r->one ? (int)(b < 100u) : (int)((b & (2u * PIG_STROBE_MS - 1u)) < PIG_STROBE_MS), bl;
  if (r->tour) return (b & 7u) == 1 && c->api->key_held(0) == 'X' ? r->cut = 1 : r->cut;
  if (lit != r->lit) c->api->lamp(KM_LAMP_FLASH, r->lit = lit);
  if (!r->alarm) return 0;
  if (cable_word(c)) return r->cut = 1;   /* every block: the PC paces the word a byte per 50 ms */
  bl = (int)((b & 511u) < 384u);
  if (bl != r->bl) c->api->lamp(KM_LAMP_LIGHT, r->bl = bl);
  if ((b & 7u) == 1 && quiet(c, c->api->ms())) r->cut = 1;
  return r->cut;
}

/* a block (1 ms) of samples to the core's player (spk: each call is the watchdog's check-in) */
static void play(ring_t *r, const int16_t *s) {
  r->c->api->spk(KM_SPK_PLAY, s, WK_BLK);
  ring_block(r);
}

static void ring_call(ring_t *r, int call) {
  wk_t w;
  int16_t s[WK_BLK];
  w.noise = 0;
  wk_begin(&w, call);
  while (!wk_done(&w) && !r->cut) {
    for (int k = 0; k < WK_BLK; k++) s[k] = (int16_t)wk_sample(&w);
    play(r, s);
  }
}

/* a pause; in an alarm, where the screen is drawn (lcd_flush stops the samples for 20-40 ms,
   which a pause doesn't mind) */
static void ring_pause(ring_t *r, uint32_t ms) {
  static const int16_t s[WK_BLK];
  pig_t *c = r->c;
  while (ms-- && !r->cut) {
    play(r, s);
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
  r->tour = 0;
}

/* a CLEAR, LINK OK or HEARTBEAT OK: its calls once; a ping (kind PIG_NONE): one sonar ping and
   one flash */
static void ring_once(pig_t *c, int kind) {
  ring_t r;
  char *p;
  ring_init(&r, c, 0);
  r.one = !kind;
  c->api->led(1);
  c->api->spk(KM_SPK_OPEN, 0, 0);
  ring_calls(&r, kind ? calls(kind) : "P");
  c->api->spk(KM_SPK_CLOSE, 0, 0);
  c->api->lamp(KM_LAMP_FLASH, 0);
  c->api->led(0);
  p = put(put(c->ln, "pig ring "), kind ? kword(kind) : "PING");
  say(c, p);
}

/* the sound tour, on its own from the menu: name, what it means, its calls; one string (no
   pointer table: the code stays position independent) */
static const char tour_list[] =
  "WHEEK\0GUINEA PIG CALL\0W\0"
  "LONG WHEEK\0GUINEA PIG CALL\0L\0"
  "CHUT\0ALL CLEAR CHIRP\0C\0"
  "PING\0NO HEARTBEAT YET\0P\0"
  "PURR\0HEARTBEAT OK\0R\0"
  "TOO COLD\0ALERT RING\0" PIG_RING_ALERT "\0"
  "SENSOR\0FAULT RING\0" PIG_RING_FAULT "\0"
  "TEST\0TEST RING\0" PIG_RING_TEST "\0"
  "TEMP OK\0CLEAR, LINK OK RING\0" PIG_RING_CLEAR "\0"
  "BT LINK\0LOST RING\0" PIG_RING_LOST "\0"
  "NO BEAT\0HEARTBEAT? RING\0" PIG_RING_NOBEAT "\0"
  "BATTERY\0BATT LOW RING\0" PIG_RING_BATT "\0";

static const char *field(char *d, const char *s) {
  while ((*d++ = *s++) != 0) {}
  return s;
}

static void tour(pig_t *c) {
  const k6_api_t *api = c->api;
  const char *e;
  char ring[24], *p;
  uint32_t i, n = 0;
  ring_t r;
  for (e = tour_list; e < tour_list + sizeof tour_list - 1u; e++) n += !*e;
  n = api->udiv(n, 3u);             /* three fields a sound */
  ring_init(&r, c, 0);
  r.tour = c->touring = 1;
  say(c, put(c->ln, "pig tour"));
  api->spk(KM_SPK_OPEN, 0, 0);
  while (!r.cut) {
    for (e = tour_list, i = 1; i <= n && !r.cut; i++) {
      e = field(c->big[0], e);
      e = field(c->small, e);
      e = field(ring, e);
      p = dec(c, c->big[1], i);
      *dec(c, put(p, " OF "), n) = 0;
      screen(c);
      ring_calls(&r, ring);
      ring_pause(&r, 1500);
    }
  }
  api->spk(KM_SPK_CLOSE, 0, 0);
  say(c, put(c->ln, "pig tour end"));
}

/* an alarm: its calls over and over, the strobe and the backlight blinking, until * then # */
static void alarm(pig_t *c, int kind) {
  const k6_api_t *api = c->api;
  ring_t r;
  uint32_t t0 = api->ms();
  int light;
  char *p;
  c->alarm = (uint8_t)kind, c->step = 0, c->k_last = 0xFF;
  p = put(put(c->ln, "pig alarm "), kword(kind));
  say(c, p);
  screen(c);
  api->led(1);
  light = api->setting(KM_SET_LIGHT, -1, 0);
  if (light >= 0) api->setting(KM_SET_LIGHT, 0, 0);   /* the core's timeout off while it blinks */
  ring_init(&r, c, 1);
  api->spk(KM_SPK_OPEN, 0, 0);
  c->heard_word = 0, c->serial = 0;
  while (!r.cut) {
    ring_calls(&r, calls(c->alarm));
    ring_pause(&r, 500);
    if (PIG_BENCH_QUIET_S && api->ms() - t0 >= PIG_BENCH_QUIET_S * 1000u) break;
  }
  api->spk(KM_SPK_CLOSE, 0, 0);
  api->lamp(KM_LAMP_FLASH, 0);
  api->lamp(KM_LAMP_LIGHT, 1);
  if (light >= 0) api->setting(KM_SET_LIGHT, light, 0);
  api->led(0);
  p = put(put(c->ln, "pig quiet "), kword(c->alarm));
  p = dec(c, put(p, " ms="), api->ms() - t0);
  if (!r.cut) p = put(p, " bench");
  else if (c->serial) p = put(p, " serial");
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
    p = dec(c, put(c->ln, "pig other n="), (uint32_t)n);
    say(c, p);
    return PIG_NONE;
  }
  c->k.n_rx++;
  p = put(put(c->ln, "pig rx "), pig_word(kind));
  p = dec(c, put(p, " c="), c->copies);  /* the over's copies the receiver heard */
  p = put(p, " r=");
  if (dbm < 0) *p++ = '-', dbm = -dbm;
  p = dec(c, p, (uint32_t)dbm);
  p = dec(c, put(p, " s="), c->snr);    /* Es/N0, dB */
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
  *put(dec(c, c->big[1], min), " MIN") = 0;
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
    p = dec(c, put(c->ln, "pig beat lost ms="), el);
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
  uint8_t *work, *z;
  uint32_t room = 0, i;
  ph_t *h = ph_get(api, &work, &room);
  pig_t *c = (pig_t *)(((uint32_t)work + 3u) & ~3u);
  int kind;
  if (room < sizeof *c + 4u) {
    api->say("pig: no room");
    return 0;
  }
  if (api->level < 18) {
    api->say("pig: needs K6 level 18");
    return 0;
  }
  z = (uint8_t *)c;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  if (!h) {                         /* on its own (the menu): the sound tour till EXIT */
    tour(c);
    return 0;
  }
  copy((uint8_t *)&c->k, ph_keep(h), sizeof c->k);
  if (!c->k.on) c->k.on = 1, c->k.t_beat = c->k.t_heard = api->ms();   /* the clock starts */
  if (h->why == PH_WHY_TICK) {
    beat_watch(c);
  } else {
    take(c, h->pay, h->rssi_dbm, h->snr, h->copies);
    kind = heard(c);
    if (latched(kind)) {
      alarm(c, kind);
    } else if (kind) {
      c->k.n_rings++;               /* (counted first: this screen stays up after) */
      screen(c);
      ring_once(c, kind);
    } else if (c->redraw) {
      status(c);                    /* an ordinary heartbeat: the big line kept */
    }
  }
  if (c->k.drawn) h->flags |= PH_KEEP_SCREEN;   /* the screen stays up till the next packet */
  copy(ph_keep(h), (const uint8_t *)&c->k, sizeof c->k);
  return 0;
}
