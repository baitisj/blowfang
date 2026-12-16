/* pigrx: the K6 listens for PigAlarm alerts on the 70 cm data link and, when one comes, strobes
   its flashlight and wheeks like a guinea pig out of the speaker.

   The chain (docs/RADIO_RELAY.md in pigalarm): the ESP32-P4 PigAlarm writes an alert line over
   BLE NUS to the UV-5R Mini (mini/pignus.c), the Mini sends it as a data packet on 440.850 MHz at
   its lowest power (blowfang's c/k6/mod/minilink.h packet: 64 bytes through the chips' own FSK
   modems, PHY D, plain FSK, here at 1200 baud: PIG_BAUD, Jeff 2026-12-15), each over ending in
   AG7EW in Morse), and this module
   hears it. The packet's data is pigmsg.h's: "PIG ALERT TEMP=1.20 THRESH=2.00" and so on.

   Receive only (level 2): this module never keys the transmitter, so it needs no ID of its own.
   The bench's armed build (-D PIG_ARM=1, level 4) is the one exception: its go cue is AG7EW in
   Morse at the K6's low power, before it listens.
   It listens on PIG_HZ, the pager's 440.850 by default. Built with another -D PIG_HZ (a 2 m
   output of a cross-band repeater later, Jeff 2026-12-15) it tunes there for as long as it runs,
   and the radio goes back to the pager's frequency when it returns.

   What it does (Jeff, 2026-12-15: "The K6 should always wheek and blink (with the display
   backlight also blinking) until someone presses and holds the * key for three seconds, followed
   by the # key for three seconds"). An alarm (ALERT, FAULT, LOST, and TEST unless built with
   -D PIG_LATCH_TEST=0) rings until it is silenced: its calls over and over (the rings are strings
   of calls: W a wheek, L a long wheek, C a soft chirp, _ a 100 ms pause, | a 500 ms pause; 500 ms
   between rounds), the flashlight strobing at about 8 Hz, the display's backlight blinking (PF7,
   384 ms on, 128 ms off) and the green LED lit. Holding * for PIG_QUIET_MS (3 s), then # for
   3 s, silences it; # must follow within PIG_STEP_MS (10 s) of letting * go, else it starts over.
   It keeps listening while it rings: a newer alarm takes over the ring, and anything heard shows
   on the screen.
     ALERT  PIG_RING_ALERT  "WW_L|WW_L|WW_L"   screen: TOO COLD, the temperature
     FAULT  PIG_RING_FAULT  "W_W_W|W_W_W"      SENSOR / FAULT
     LOST   PIG_RING_LOST   "L_L_L"            BT LINK / LOST! (the Mini heard no P4 for 2 min)
     TEST   PIG_RING_TEST   "W_L"              TEST, the temperature
     CLEAR  PIG_RING_CLEAR  "C_C"              TEMP OK, the temperature: rings once, no latch
     LINK   PIG_RING_CLEAR  "C_C"              BT LINK / OK: rings once, no latch
   The screen (level 6 images): the title, a small line (the limit, the last temperature, what is
   ringing), the two big lines above in a 5x7 font drawn twice its size (10 characters a line, in
   lcd_wf's bitmap where lines 2-4 were), and the directions at the bottom: "HOLD * 3S, THEN # 3S",
   then "NOW HOLD # FOR 3S". Temperatures come in degrees C and show in the unit the P4 shows
   (U=F or U=C; C when there is none), to a tenth. Each over carries its packet twice; the
   second copy (same sequence number, inside PIG_DUP_MS) is not rung again.

   The * and # keys are read straight from the keypad matrix (morse.c's scan: rows PB10 and PB0
   driven low a few us each, the column on PF6), as the core's key_poll says only "a key".

   The audio path is midi.c's (spksweep's): PA11 = TIM1_CH4, a 48 kHz PWM carrier, an update every
   3 carrier periods (16 kHz samples), the module writing CCR4 at each update; PB2 the speaker
   amplifier, the FD6818's AF output (REG_47) muted while it plays. The flashlight is PB7 (Aura's
   board/leds.rs: push-pull output, set up at boot). All of it is put back as found.

   Lines (the cable's "K6 MOD say"; numbers in hex, two digits, as minilink.c):
     pig start hz=440850000 baud=1200
     pig rx ALERT q=01 r=-52 w=1           a PigAlarm packet: its kind, sequence, level, ml_open's way
     pig t ALERT TEMP=1.20 THRESH=2.00     its text, after "PIG "
     pig alarm ALERT                       an alarm starts ringing
     pig quiet *                           * held 3 s (then "pig quiet #" ... or "pig quiet reset")
     pig quiet ALERT ms=12000              silenced, after ringing that long
     pig ring CLEAR                        a CLEAR or LINK OK rang once
     pig dup q=01                          the over's second copy
     pig other D q=02 n=0c                 a link packet that is not an alert
     pig end rx=03 rings=02 bad=00
   Returns the alerts rung, -4 (TIM1 already running: something else is playing), -8 (scratch
   too small). Ends after PIG_SECONDS (10 minutes; 0: never) or when a key is held for a second,
   but never while an alarm rings: it ends once the alarm is silenced and the keys let go.
   Built -D PIG_STAY=1 it is resident instead (the drive build, Jeff 2026-12-15): it runs until
   MENU is pressed outside an alarm ("pig menu"), whatever else is pressed and however long, and
   says "MENU TWICE: MODULES" at the bottom: that MENU ends it, the next one opens the module list.
   Kept in a library slot (--install N), it is the PIGALARM row of that list.

   The heartbeat watch (Jeff, 2026-12-15; on with PIG_STAY, or -D PIG_WATCH=1): the Mini sends
   "PIG BEAT TEMP=.. U=F" every 5 minutes, and any packet of ours counts as a heartbeat. With none
   for PIG_BEAT_PING_MS (6 minutes) a radar icon shows beside NO BEAT and the minutes since the last,
   and a sonar ping plays every PIG_PING_EVERY_MS (15 s) with one flash of the flashlight. With none
   for PIG_BEAT_ALARM_MS (12 minutes) it alarms "HEARTBEAT?" (PIG_RING_NOBEAT: pings and wheeks),
   silenced as any alarm (* then #); the clock then starts again from the silencing. The first
   heartbeat after that clears the icon, shows HEARTBEAT / OK and purrs once (PIG_RING_BEAT).
     pig beat lost ms=360000                nothing heard that long: the pings begin
     pig alarm NOBEAT                       the HEARTBEAT? alarm
     pig beat ok                            heard again

   Build (inside blowfang, with this file, pigmsg.h and wheek.h copied to c/k6/mod/):
     python -m modem.k6 mod pigrx.wav c/k6/mod/pigrx.c --api-level 2 --key-file KEY
   SPDX-License-Identifier: MIT */
#ifndef PIG_ARM
#define PIG_ARM 0               /* 1: the bench's armed cable-out test (blowfang docs/armed-tests.md):
                                   PIGALARM / ARMED / PULL CABLE / THEN ANY KEY, then AG7EW in Morse
                                   at the K6's low power (the cue the job's `pluto cue` step hears
                                   before it sends the alert), then it listens PIG_SECONDS from the
                                   go. Needs level 4 (the cue keys the K6 at its low power) */
#endif
#ifndef PIG_ARM_DTMF
#define PIG_ARM_DTMF 10         /* the DTMF digit (0-9) that is a go too; 10: none, only a key. Keep it
                                   off for a cable-out test: a DTMF 1 started run b1 with the cable
                                   still in (2026-12-14). The bench runner takes no negative -D */
#endif
#ifndef PIG_ARM_WAIT_S
#define PIG_ARM_WAIT_S 1800     /* the longest wait for the go */
#endif
#ifndef K6_MODULE_OPT
#define K6_MODULE_OPT z         /* -Oz: 3.9 KB, against 8.8 KB at -Os (the big font and the screen's
                                   text inlined over and over); the wheek has 6000 cycles a sample */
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
/* -D PIG_AFSK=1: the cross-band repeater's output (Jeff's, 2026-12-15: 440.850 + 100 Hz CTCSS
   in, 145.750 out), where the Mini's overs come as Bell 202 AFSK AX.25 frames (pignus.c
   PIG_AFSK, afsk_tx.h): the link's chip FSK does not survive the repeater's audio (job pig2m-3).
   Received by afskrx.h (aprsclk.c's plain FSK receiver as a sampler) with the receiver's gain
   frozen at PIG_GAIN (the AGC read 2 to 14 of 40 through the repeater, frozen at the maximum
   19 of 24: jobs pig2m-7, pig2m-8). A frame "AG7EW>PIG-q:PIG ALERT ..." is taken as the link's
   packet of sequence q (the destination's SSID, the Mini's sequence number's low 4 bits). While
   an alarm rings the receiver is served in its pauses only (a call's wheek can't stop for it). */
#ifndef PIG_AFSK
#define PIG_AFSK 0
#endif
#if PIG_AFSK
#include "afskrx.h"
#ifndef PIG_GAIN
#define PIG_GAIN 0x03FF         /* REG_13 frozen: the maximum */
#endif
#endif
K6_MODULE_NAME("PIGALARM");

#ifndef PIG_HZ
#if PIG_AFSK
#define PIG_HZ 145750000u       /* the cross-band repeater's output */
#else
#define PIG_HZ ML_HZ            /* 440.850 MHz */
#endif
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
#define PIG_SECONDS 600         /* how long it listens: 10 minutes (Jeff, 2026-12-14), long enough to
                                   walk from the radio to the sender; 0: until a held key */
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
#ifndef PIG_BENCH_QUIET_S
#define PIG_BENCH_QUIET_S 0     /* bench only, for runs with nobody at the radio: an alarm stops by
                                   itself after this many seconds ("pig quiet ... bench"). 0, the
                                   default: never, only * then # stops it */
#endif
#ifndef PIG_STROBE_MS
#define PIG_STROBE_MS 64        /* the flashlight's half period while ringing */
#endif
#ifndef PIG_HOLD_MS
#define PIG_HOLD_MS 1000        /* a key held this long outside an alarm ends the module */
#endif
#ifndef PIG_STAY
#define PIG_STAY 0              /* 1: resident (Jeff, 2026-12-15: "make that module stay running until
                                   we use the Menu to select a different Module"): no PIG_SECONDS, and
                                   other keys never end it; only MENU does (not while an alarm rings),
                                   so the next MENU opens the module list */
#endif
#ifndef PIG_MENU_MS
#define PIG_MENU_MS 100         /* PIG_STAY: how long MENU is held to end it */
#endif
#ifndef PIG_WATCH
#define PIG_WATCH PIG_STAY      /* the heartbeat watch: on in the resident build */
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
#define PIG_VOLTS !PIG_ARM         /* BATT by VMIN=: the volts on screen (the armed AFSK build has no room) */
#endif
#define PIG_NOBEAT PIG_KINDS       /* the K6's own alarm: no heartbeat (not a packet's kind) */
#define PIG_BATTOK (PIG_KINDS + 1) /* BATT OK (BATT is BATT LOW): rings once */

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

/* the module's state, in the scratch (its stack is about 700 B) */
typedef struct {
  const k6_api_t *api;
  uint8_t rx[ML_LEN], in[ML_LEN];
  uint8_t rxn, rx_on, last_seq, has_last;
  uint8_t show, alarm, step, k_last, quieted, redraw, way, release;
  uint32_t t_sync, t_rd, t_last, n_rx, n_bad, n_rings, t_hold, t_step;
  uint32_t t_beat, t_heard, t_ping;  /* the heartbeat's clock, the last packet of ours, the last ping */
  uint8_t lost, back;               /* no heartbeat for 6 minutes (the icon); heard again since */
  char batt[4];                     /* the repeater battery's last B= or SOC= (percent), "" before any */
  int r2b, peak;
  char big[2][BIG_COLS + 1];        /* the screen's two big lines */
  char small[22];                   /* its small line 1 */
  char ln[64];
  uint8_t bm[BM_BYTES];             /* lcd_wf's bitmap: the big lines */
#if PIG_AFSK
  uint16_t r7e, r13;
  afr_t afr;
#endif
} pig_t;

#if !PIG_AFSK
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
#endif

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

#if !PIG_AFSK
static void fd_list(pig_t *c, const uint16_t *t, int n) {
  while (n > 0) {
    fd(c, t[0], t[1]);
    t += 2;
    n -= 2;
  }
}
#endif

#if PIG_AFSK
/* the AFSK receiver started again (after a ring left it for seconds) */
static void rf_arm(pig_t *c) {
  afr_seek(c->api, &c->afr);
  c->rx_on = 0;
}

/* afskrx.h's frame as the link's packet in c->in: 1 when it is ours ("AG7EW" to "PIG", UI, no
   path), else 0 (said as "pig other"). wait: 1 ms when nothing came (the idle loop) */
static int rf_poll(pig_t *c, int wait) {
  afr_t *a = &c->afr;
  const uint8_t *f = a->fr;
  static const uint8_t to[6] = {'P' << 1, 'I' << 1, 'G' << 1, ' ' << 1, ' ' << 1, ' ' << 1};
  static const uint8_t from[6] = {'A' << 1, 'G' << 1, '7' << 1, 'E' << 1, 'W' << 1, ' ' << 1};
  int i, n, ok = 1;
  if (!afr_poll(c->api, a)) {
    c->rx_on = (uint8_t)a->left;
    if (wait) c->api->delay_us(1000);
    return 0;
  }
  c->rx_on = 0;
  n = a->len - 18;                  /* 14 address bytes, control, PID, the info, the FCS */
  for (i = 0; i < 6; i++) ok &= f[i] == to[i] && f[7 + i] == from[i];
  ok &= (f[13] & 1) && f[14] == 0x03 && f[15] == 0xF0 && n > 0 && n <= ML_MAX;
  if (ok) {
    c->in[1] = ML_DATA;
    c->in[2] = (uint8_t)((f[6] >> 1) & 15);
    c->in[3] = (uint8_t)n;
    for (i = 0; i < n; i++) c->in[4 + i] = f[16 + i];
  } else {
    char *p = dec(put(c->ln, "pig other n="), (uint32_t)a->len);
    say(c, p);
  }
  a->ready = 0;
  return ok;
}
#else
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

/* minilink.c's rf_poll: 1..4 (ml_open's) when c->in holds a packet of ours. wait: 1 ms when the
   chip has nothing (the idle loop); 0 for the ring's blocks, which can't stop for it */
static int rf_poll(pig_t *c, int wait) {
  const k6_api_t *api = c->api;
  uint32_t f = 0, now = api->ms();
  int ok = 0;
  if (api->fd_read(R_STATUS) & 1) {
    fd(c, R_IRQ, 0);
    f = api->fd_read(R_IRQ);
  } else if (wait) {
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
#endif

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

#if PIG_STAY
/* MENU (row PB11, column PC13), straight from the keypad; 0 while a side key is down */
static int menu_down(const k6_api_t *api) {
  if (cols()) return 0;
  return (int)(row(api, ROW_MENU) & 1);
}
#endif

/* the silencing: * held PIG_QUIET_MS, then # held PIG_QUIET_MS. 1 once it is done */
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
  if (!r->alarm) return 0;
  bl = (int)((b & 511u) < 384u);
  if (bl != r->bl) {
    wr(bl ? GPIOF_BSRR : GPIOF_BRR, BACKLIGHT);
    r->bl = bl;
  }
  if (!PIG_AFSK && (b & 3u) == 0 && !c->way) {
    if (c->rx_on) {
      int lv = rssi(c);
      if (lv > c->peak) c->peak = lv;
    }
    c->way = (uint8_t)rf_poll(c, 0);
  }
  if ((b & 7u) == 1 && quiet(c, c->api->ms())) r->cut = 1;
  return r->cut;
}

static int heard(pig_t *c);

static void ring_call(ring_t *r, int call) {
  wk_t w;
  r->stale = 1;                     /* (the AFSK receiver's FIFO runs over meanwhile) */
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
#if PIG_AFSK
    if (r->alarm && !c->way) {
      if (r->stale) rf_arm(c), r->stale = 0;
      c->way = (uint8_t)rf_poll(c, 0);
    }
#endif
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
  uint32_t t0 = api->ms();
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
  while (!r.cut) {
    ring_calls(&r, calls(c->alarm));
    ring_pause(&r, 500);
    if (PIG_BENCH_QUIET_S && api->ms() - t0 >= PIG_BENCH_QUIET_S * 1000u) break;
  }
  audio_off(c, &sv);
  wr(GPIOF_BSRR, BACKLIGHT);
  if (light >= 0) api->setting(KM_SET_LIGHT, light, 0);
  if (api->level >= 7) api->led(0);
  p = put(put(c->ln, "pig quiet "), kword(c->alarm));
  p = dec(put(p, " ms="), api->ms() - t0);
  if (!r.cut) p = put(p, " bench");
  say(c, p);
  c->alarm = 0, c->step = 0, c->release = 1;
  c->n_rings++;
  *put(c->small, "SILENCED") = 0;
  screen(c);
  rf_arm(c);                        /* (a packet waiting at the end, unread: start again) */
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

#if PIG_WATCH
/* the screen while no heartbeat comes: NO BEAT (or HEARTBEAT?) and the minutes since the last */
static void beat_show(pig_t *c, uint32_t now, int alarm_now) {
  uint32_t ms = now - c->t_heard, min = 0;
  char *p;
  while (ms >= 60000u) {
    ms -= 60000u, min++;
    __asm__("" : "+r"(ms));        /* keeps clang from making this a divide (no libgcc here) */
  }
  *put(c->big[0], alarm_now ? "HEARTBEAT?" : "NO BEAT") = 0;
  *put(dec(c->big[1], min), " MIN") = 0;
  p = put(c->small, "LAST ");
  p = put(p, c->show ? kword(c->show) : "NONE");
  if (c->batt[0]) p = put(put(put(p, " B="), c->batt), "%");   /* the repeater battery, as last heard */
  *p = 0;
}

/* the heartbeat's clock: the icon and a ping every 15 s from 6 minutes, the alarm at 12 */
static void beat_watch(pig_t *c) {
  const k6_api_t *api = c->api;
  uint32_t now = api->ms(), el = now - c->t_beat;
  char *p;
  if (el < PIG_BEAT_PING_MS) return;
  if (!c->lost) {
    c->lost = 1;
    c->t_ping = now - PIG_PING_EVERY_MS;
    p = dec(put(c->ln, "pig beat lost ms="), el);
    say(c, p);
  }
  if (el >= PIG_BEAT_ALARM_MS) {
    beat_show(c, now, 1);
    alarm(c, PIG_NOBEAT);
    c->t_beat = c->t_ping = api->ms();   /* silenced: the clock starts again */
    beat_show(c, c->t_beat, 0);
    screen(c);
    return;
  }
  if (now - c->t_ping >= PIG_PING_EVERY_MS) {
    c->t_ping = now;
    beat_show(c, now, 0);
    screen(c);
    ring_once(c, PIG_NONE);
    rf_arm(c);                      /* (the ping left the receiver unread for a second) */
  }
}
#endif

__attribute__((noinline)) static int run(const k6_api_t *api, pig_t *c) {
  uint32_t t0, held_t = 0;
  uint8_t *z = (uint8_t *)c;
  unsigned i;
  int held = 0, kind;
  char *p;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  c->peak = -160;
  p = dec(put(c->ln, "pig start hz="), PIG_HZ);
  p = dec(put(p, " baud="), PIG_BAUD);
#if PIG_AFSK
  p = put(p, " afsk");
#endif
  say(c, p);
  if (PIG_HZ != api->rx_hz()) api->tune(PIG_HZ, PIG_WIDE);
  c->r2b = api->fd_read(0x2B);
#if PIG_AFSK
  c->r7e = (uint16_t)api->fd_read(0x7E), c->r13 = (uint16_t)api->fd_read(0x13);
  fd(c, 0x7E, (c->r7e & 0x0FFF) | 0x8000 | (3 << 12));   /* the AGC off, the gain index fixed */
  fd(c, 0x13, PIG_GAIN);
  afr_start(api, &c->afr);
#else
  rf_arm(c);
#endif
  *put(c->big[0], "LISTENING") = 0;
  *mhz(put(c->small, "ON ")) = 0;
  screen(c);
  t0 = api->ms();
  c->t_beat = c->t_heard = t0;      /* the heartbeat's clock runs from the start */
  while (PIG_STAY || !PIG_SECONDS || api->ms() - t0 < PIG_SECONDS * 1000u) {
    if (api->key_down()) {          /* (also runs the backlight's idle time) */
      if (c->release) held = 0;     /* the keys that silenced an alarm: let go first */
#if PIG_STAY
      else if (!menu_down(api)) held = 0;   /* resident: only MENU ends it */
      else if (!held) held = 1, held_t = api->ms();
      else if (api->ms() - held_t >= PIG_MENU_MS) {
        say(c, put(c->ln, "pig menu"));
        break;
      }
#else
      else if (!held) held = 1, held_t = api->ms();
      else if (api->ms() - held_t >= PIG_HOLD_MS) break;
#endif
    } else {
      held = 0, c->release = 0;
    }
    if (c->rx_on) {
      int lv = rssi(c);
      if (lv > c->peak) c->peak = lv;
    }
    c->way = (uint8_t)rf_poll(c, 1);
#if PIG_WATCH
    if (!c->way) {
      beat_watch(c);
      continue;
    }
#else
    if (!c->way) continue;
#endif
    kind = heard(c);
    if (!kind && c->redraw) screen(c);   /* a heartbeat: its count on the small line */
    if (latched(kind)) {
      alarm(c, kind);
    } else if (kind) {
      screen(c);
      ring_once(c, kind);
      c->n_rings++;
      rf_arm(c);                    /* (a ring left the receiver unread for seconds) */
    }
  }
#if PIG_AFSK
  afr_stop(api, &c->afr);
  fd(c, 0x13, c->r13), fd(c, 0x7E, c->r7e);
  c->n_bad = c->afr.bad;
#else
  fd_list(c, QUIET, sizeof QUIET / 2);
#endif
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
  uint32_t room = 0;
  pig_t *c = (pig_t *)api->scratch(&room);
  if (room < sizeof *c) {
    api->say("pig: scratch too small");
    return -8;
  }
  if (rd(TIM_CR1) & 1) {
    api->say("pig: TIM1 busy");
    return -4;
  }
#if PIG_ARM
  if (pig_arm(api)) return -7;
#endif
  return run(api, c);
}
