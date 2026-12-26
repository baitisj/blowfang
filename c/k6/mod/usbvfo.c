/* usbvfo: a simple, traditional VFO for upper sideband on the K6 (Jeff, 2026-12-25: "a K6 USB TRX
   module ... a simple traditional VFO which comes up at 144.2 by default"). Built as it is, the
   receive half (level 6: any image). Built as c/k6/mod/usbtrx.c (UV_TX, level 21) it transmits
   too: c/k6/mod/usbtx.h, polar SSB from the mic through the base's SSB player, at the radio's low
   power, inside the transmit gate (144-148, 222-225 and 430-450 MHz: Jeff's choice, 2026-12-25;
   6 m is receive only until an outboard low-pass filter is fitted).

   It starts on 144.200 MHz in USB, whatever the radio was on. The receiver is the chip's own
   "USB" (AF 5 at the zero IF, REG_3D 0, the AFC off, the narrowest IF filter: c/common/bk_rx.inc,
   as SURF's DSB): the local oscillator sits on the dial, so an upper-sideband voice 300-3000 Hz
   over the dial comes out as 300-3000 Hz audio. Both sides of the dial fold into the audio (it
   is really DSB: docs/k6-afsweep.md), so a station just under the dial is heard too; on a quiet
   band that is what the open firmwares' "USB" has always been. The squelch is open all the time
   and the speaker on, as a sideband receiver's is.

   The screen: the title has the mode, the band and the battery; lines 1-2 the dial frequency in
   the big font ("144.200.00", MHz.kHz.10 Hz; plain text on images before level 18); line 3 the
   step and the gain; line 4 an S-meter (S1 -141 dBm to S9 -93, then dB over, 6 dB an S-unit, as
   the IARU's VHF meter) with a bar; line 5 the keys, or what is being typed.

   Keys (k6ui.h's own scan of the keypad, so level 6 images work too):
     UP / DOWN       the dial one step up / down (held: repeats)
     SIDE1 / SIDE2   the dial 10 Hz up / down, whatever the step (a clarifier)
     #               next step: 10, 50, 100, 500 Hz, 1, 5, 10, 100 kHz (starts at 100 Hz)
     BAND            the next band's calling frequency: 6 m 50.125, 2 m 144.200, 1.25 m 222.100,
                     70 cm 432.100 (each in USB)
     0-9 (then *)    type a frequency in MHz, * the point ("432*1" is 432.100); # or MENU tunes
                     there, DOWN deletes a digit, EXIT drops the typing. 18-630 MHz (what the K6
                     receives: docs/k6-rxmap.md)
     A/B             the mode: USB, CW (the receiver UV_CW_HZ under the dial, so a carrier on
                     the dial is a UV_CW_HZ note), AM, FM
     * (not typing)  the receiver gain: AGC, then fixed 0, -7, -12, -17, -22, -27, -33, -45 dB
                     (bk_rx.inc's GAINS), then the AGC again
     MENU            (not typing) say the dial, the mode and the level on the serial port
     PTT             (PA10 low for 50 ms; the cable's own bytes are shorter) usbtrx: an over in
                     USB at the dial until PTT is let go, AG7EW in CW at its end; usbvfo: line 5
                     says "RECEIVE ONLY"
     V/M             usbtrx: the talk gate's settings, on the last words sent (gateui.h)
     EXIT            leave (after the key's release, so the pager doesn't see it)
   The keypad's auto-lock (SETTINGS AUTO LOCK, level 18) works here as everywhere: line 5 then
   says LOCKED: HOLD * 3S (level 19's key_locked), and holding * for 3 s unlocks it.

   Lines (K6 MOD say ...): "usbvfo 144.20000 USB" at the start and after MENU (with the level:
   "usbvfo 144.20000 USB -121"), "end".
   Writes REG_47, REG_3D, REG_73, REG_43, REG_13, REG_7E, the squelch words (REG_4D-4F, 78) and
   GPIOB bit 2 (the speaker amp) and the keypad rows; all put back when it leaves (usbtrx: also
   the FSK modem's registers, REG_58-5D, 70-72, after each over). No flash writes. Returns 0, or
   -3 on an image below level 6.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 6
#define K6_MODULE_OPT z
#endif
#include "../k6_mod.h"
#ifndef K6_NAME
#define K6_NAME "USB VFO"
#endif
K6_MODULE_NAME(K6_NAME);
#include "k6ui.h"
#define BK_H const k6_api_t *
#define BK_RD(h, c, reg) (h)->fd_read(reg)
#define BK_WR(h, c, reg, v) (void)(h)->fd_write(reg, v)
#include "../../common/bk_rx.inc"

#ifndef UV_HOME_HZ
#define UV_HOME_HZ 144200000u
#endif
#ifndef UV_CW_HZ
#define UV_CW_HZ 700u
#endif
#ifndef UV_RUN_MS
#define UV_RUN_MS 0u            /* 0: until EXIT; a bench build ends by itself */
#endif
/* UV_LOG_MS (a bench build): every UV_LOG_MS a line "lv T D A": ms, the level in dBm and the
   AF amplitude (REG_6F[5:0], dB), so a run can show the audio a carrier makes */
#define UV_MIN_HZ 18000000u
#define UV_MAX_HZ 630000000u
#define UV_HUSH_US 3000u        /* the speaker off across a retune: a retune with the amp on buzzes */
#define UV_METER_MS 150u
#define UV_FLUSH_MS 120u
#define UV_PTT_MS 50u
#define UV_SAY_MS 2500u         /* how long line 5 shows a note */
#define UV_ED_LEN 9             /* "144.20000" */
#ifdef UV_TX
#include "usbtx.h"
#endif
#ifdef UV_ARM
/* -D UV_ARM=S, a bench build for a voice test (docs/armed-tests.md, cable in): armed on the
   screen for up to S seconds, then any key is the go ("ARM go" on the cable: the job's Pluto
   starts recording), and line 5 says PULL CABLE, PTT TALK until the first over (the mic is dead
   with the cable in). The level-18 keypad locks itself under a module and a locked keypad reads
   as no key, so the screen says how to unlock it, and the auto-lock is off for the run.
   UV_ARM_AFTER_MS: STARTING on the screen that long first, so the job's cable logger is on before
   the ready line (mod.run reads a K6 module's lines for 600 s at most). */
#define ARM_KEY_TEXT "HOLD * 3S, KEY"
#ifndef UV_ARM_AFTER_MS
#define UV_ARM_AFTER_MS 0u
#endif
#ifndef UV_ARM_DTMF                      /* a hands-free rehearsal: DTMF "1" on the dial is a go too */
#define UV_ARM_DTMF (-1)
#endif
#include "arm_k6.h"
#endif

#define GPIOA_IDR 0x48000010u
#define PTT_PIN (1u << 10)
#define GPIOB 0x48000400u
#define ODR 0x14u
#define BSRR 0x18u
#define BRR 0x28u
#define SPK (1u << 2)

enum { MD_USB, MD_CW, MD_AM, MD_FM, MD_N };
static const char MD_NAME[MD_N][4] = {"USB", "CW", "AM", "FM"};
static const uint8_t GAIN_DB[8] = {
    0,
    7,
    12,
    17,
    22,
    27,
    33,
    45};
static const uint32_t STEP_HZ[] = {
    10u,
    50u,
    100u,
    500u,
    1000u,
    5000u,
    10000u,
    100000u};
#define NSTEP 8
#define STEP_HOME 2
typedef struct {
  uint32_t hz;
  char name[6];
} uv_band_t;
static const uv_band_t BANDS[] = {
    {50125000u, "6m"},
    {144200000u, "2m"},
    {222100000u, "1.25m"},
    {432100000u, "70cm"}};
#define NBAND 4

typedef struct {
  const k6_api_t *api;
  ui_t u;
  uint32_t hz;                  /* the dial */
  uint32_t t_meter, t_ptt, t_note;
  int dbm;
  uint8_t md, st, gain, zif, ptt, note, big, ned;
  uint16_t r47, r13, r73, r7e, r3d, r43, odr, af;
  uint16_t sq[4];
  char ed[UV_ED_LEN + 1];       /* the typed frequency */
#ifdef UV_LOG_MS
  uint32_t t_log;
#endif
  uint32_t t_mic;              /* USB TRX: the last over's mic levels said again every 10 s for 15 min
                                  (the cable is out while talking; the logger hears them after) */
  uint8_t mic_n;
  uint8_t rung;                /* UV_LADDER: the next over's rung (UV_RUNGS) */
#ifdef UV_TX
  uv_gate_t gate;              /* the talk gate (gateui.h) */
#endif
  int lock;                    /* UV_ARM: the keypad's auto-lock as found, put back at the end */
#if defined(UV_TX) && defined(UV_TX_TEST)
  uint8_t tested;              /* the bench build's over went (once, even if it was cut short) */
#endif
} uv_t;

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

static void speaker(uv_t *s, int on) {
  s->api->fd_write(0x47, on ? s->af : AF_MUTE);
  wr(GPIOB + (on ? BSRR : BRR), SPK);
}

/* where the receiver tunes for the dial: CW listens UV_CW_HZ under it */
static uint32_t lo_hz(const uv_t *s) { return s->hz - (s->md == MD_CW ? UV_CW_HZ : 0u); }

static int zero_if(const uv_t *s) { return s->md == MD_USB || s->md == MD_CW; }

/* tune the receiver to the dial, with the speaker off across it; the zero-IF modes take the
   narrowest filter again after it (the core's tune writes the wide or narrow one) */
static void retune(uv_t *s) {
  const k6_api_t *api = s->api;
  speaker(s, 0);
  api->tune(lo_hz(s), s->md == MD_FM);
  if (zero_if(s)) api->fd_write(0x43, BW_NARROWER);
  api->delay_us(UV_HUSH_US);
  speaker(s, 1);
}

static void demod(uv_t *s) {
  s->af = bk_rx_demod(s->api, 0, s->md == MD_AM, zero_if(s), &s->zif, s->r3d, s->r73);
  retune(s);
}

static char *put(char *p, const char *t) { return ui_put(p, t); }

/* the dial as "144.200.00" (MHz, kHz, tens of Hz) */
static char *dial(char *p, uint32_t hz) {
  uint32_t mhz = ui_udiv(hz, 1000000u), r = hz - mhz * 1000000u, khz = ui_udiv(r, 1000u);
  p = ui_dec(p, mhz, 1);
  *p++ = '.';
  p = ui_dec(p, khz, 3);
  *p++ = '.';
  return ui_dec(p, ui_udiv(r - khz * 1000u, 10u), 2);
}

/* the dial for a say line, "144.20000" */
static char *dial_say(char *p, uint32_t hz) {
  uint32_t mhz = ui_udiv(hz, 1000000u);
  p = ui_dec(p, mhz, 1);
  *p++ = '.';
  return ui_dec(p, ui_udiv(hz - mhz * 1000000u, 10u), 5);
}

static char *step_name(char *p, uint32_t hz) {
  if (hz >= 1000u) return put(ui_dec(p, ui_udiv(hz, 1000u), 1), "k");
  return put(ui_dec(p, hz, 1), "Hz");
}

static const char *band_of(uint32_t hz) {
  if (hz >= 50000000u && hz <= 54000000u) return "6m";
  if (hz >= 144000000u && hz <= 148000000u) return "2m";
  if (hz >= 222000000u && hz <= 225000000u) return "1.25m";
  if (hz >= 420000000u && hz <= 450000000u) return "70cm";
  return "";
}

static void say(uv_t *s, int level) {
  char l[40], *p = put(l, "usbvfo ");
  p = dial_say(p, s->hz);
  *p++ = ' ';
  p = put(p, MD_NAME[s->md]);
  if (level) *p++ = ' ', p = ui_sdec(p, s->dbm);
  s->api->say(l);
}

static void note(uv_t *s, const char *t) {
  ui_text(&s->u, 5, t);
  s->note = 1;
  s->t_note = s->api->ms();
}

static void draw(uv_t *s) {
  char l[32], *p;
  const char *b = band_of(s->hz);
  int sx, dbm = s->dbm;
  /* the title: "USB 2m        7.9V" */
  p = put(l, MD_NAME[s->md]);
  if (*b) *p++ = ' ', p = put(p, b);
  {
    char v[8];
    int n = (int)(ui_batt(v, s->api) - v);
    while (p - l < UI_COLS - n) *p++ = ' ';
    put(p, v);
  }
  ui_text(&s->u, 0, l);
  /* the dial, or what is being typed */
  if (s->ned) {
    p = put(l, s->ed);
    put(p, "_");
  } else {
    dial(l, s->hz);
  }
  if (!s->big) put(l + (s->ned ? s->ned + 1 : 10), " MHz");
  ui_text(&s->u, 1, l);
  if (!s->big) ui_text(&s->u, 2, "");
  /* the step and the gain */
  p = step_name(put(l, "STEP "), STEP_HZ[s->st]);
  while (p - l < 12) *p++ = ' ';
  if (s->gain) p = ui_sdec(put(p, "G"), -(int)GAIN_DB[s->gain - 1]);
  else p = put(p, "AGC");
  ui_text(&s->u, 3, l);
  /* the S-meter: S1 at -141 dBm, 6 dB a unit, S9 at -93 */
  sx = dbm < -141 ? 0 : dbm >= -93 ? 9 : (int)ui_udiv((uint32_t)(dbm + 147), 6u);
  p = put(l, "S");
  p = ui_dec(p, (uint32_t)sx, 1);
  if (dbm > -93) p = ui_dec(put(p, "+"), (uint32_t)(dbm + 93), 1);
  *p++ = ' ';
  p = put(ui_sdec(p, dbm), "dBm");
  ui_text(&s->u, 4, l);
  if (s->u.on) s->api->lcd_bar(4, dbm < -141 ? 0u : dbm > -63 ? 78u : (uint32_t)(dbm + 141), 78u);
  if (s->api->level >= 19 && s->api->key_locked()) ui_text(&s->u, 5, "LOCKED: HOLD * 3S");
  else if (s->ned) ui_text(&s->u, 5, "#/MENU:GO EXIT:DROP");
  else if (!s->note) ui_text(&s->u, 5, "#STEP A/B:MODE *GAIN");
}

static void set_hz(uv_t *s, uint32_t hz) {
  if (hz < UV_MIN_HZ) hz = UV_MIN_HZ;
  if (hz > UV_MAX_HZ) hz = UV_MAX_HZ;
  if (hz == s->hz) return;
  s->hz = hz;
  retune(s);
}

/* the typed text as Hz (MHz with a point); 0 if it isn't a frequency the K6 receives */
static uint32_t typed_hz(const uv_t *s) {
  uint32_t mhz = 0, frac = 0, scale = 100000u;   /* tens of Hz after the point */
  int i, pt = 0;
  for (i = 0; i < s->ned; i++) {
    char c = s->ed[i];
    if (c == '.') {
      if (pt) return 0;
      pt = 1;
    } else if (!pt) {
      mhz = 10u * mhz + (uint32_t)(c - '0');
      if (mhz > 9999u) return 0;
    } else if (scale) {
      scale = ui_udiv(scale, 10u);
      frac += scale * (uint32_t)(c - '0');
    }
  }
  if (mhz < 18u || mhz > 630u) return 0;
  return mhz * 1000000u + 10u * frac;
}

#if defined(UV_TX) && UV_GATE_UI
#include "gateui.h"
#endif

static void on_key(uv_t *s, int k) {
  if (s->ned) {                          /* typing */
    if ((k >= '0' && k <= '9') || k == '*') {
      if (s->ned < UV_ED_LEN) s->ed[s->ned++] = k == '*' ? '.' : (char)k, s->ed[s->ned] = 0;
    } else if (k == 'D') {
      s->ed[--s->ned] = 0;
    } else if (k == '#' || k == 'M') {
      uint32_t hz = typed_hz(s);
      s->ned = 0;
      if (hz) set_hz(s, hz);
      else note(s, "18-630 MHZ ONLY");
    } else if (k == 'X') {
      s->ned = 0;
    }
    return;
  }
  switch (k) {
  case 'U':
    set_hz(s, s->hz + STEP_HZ[s->st]);
    break;
  case 'D':
    set_hz(s, s->hz - STEP_HZ[s->st]);
    break;
  case 'A':
    set_hz(s, s->hz + 10u);
    break;
  case 'B':
    set_hz(s, s->hz - 10u);
    break;
  case '#':
    s->st = (uint8_t)(s->st + 1 == NSTEP ? 0 : s->st + 1);
    break;
  case 'N': {
    int i, n = 0;
    for (i = 0; i < NBAND; i++)          /* the next band up from the dial, round to 6 m */
      if (BANDS[i].hz > s->hz) {
        n = i;
        break;
      }
    if (s->md != MD_USB) s->md = MD_USB, s->af = bk_rx_demod(s->api, 0, 0, 1, &s->zif, s->r3d, s->r73);
    s->hz = 0;
    set_hz(s, BANDS[n].hz);
    break;
  }
  case 'W':
    s->md = (uint8_t)(s->md + 1 == MD_N ? 0 : s->md + 1);
    demod(s);
    break;
  case '*':
    s->gain = (uint8_t)(s->gain == 8 ? 0 : s->gain + 1);
    bk_rx_gain(s->api, 0, s->gain, s->r13, s->r7e);
    break;
#if defined(UV_TX) && UV_GATE_UI
  case 'V':
    gate_ui(s);
    break;
#endif
  case 'M':
    say(s, 1);
    note(s, "SAID ON SERIAL");
    break;
  default:
    if (k >= '0' && k <= '9') {
      s->ned = 1;
      s->ed[0] = (char)k;
      s->ed[1] = 0;
    }
  }
}

/* the receiver's registers as the core had them */
static void rx_back(uv_t *s) {
  const k6_api_t *api = s->api;
  api->fd_write(0x47, s->r47);
  bk_rx_gain(api, 0, 0, s->r13, s->r7e);
  api->fd_write(0x73, s->r73);
  api->fd_write(0x43, s->r43);
  if (s->zif) api->fd_write(0x3D, s->r3d);
  bk_rx_squelch(api, 0, 0, s->sq);
}

#ifdef UV_TX
/* while the over lasts: PTT not up for UV_PTT_MS, and no key */
typedef struct {
  const k6_api_t *api;
  uint32_t t_down;
#ifdef UV_TX_HOLD
  uv_t *s;
#endif
} uv_held_t;

static int uv_held(void *ctx) {
  uv_held_t *h = (uv_held_t *)ctx;
  uint32_t now = h->api->ms();
  if (h->api->key_poll()) return 0;
  if (!(rd(GPIOA_IDR) & PTT_PIN)) h->t_down = now;
  return now - h->t_down < UV_PTT_MS;
}

/* an over at the dial (USB only), then the receiver as it was; test: a bench build's test tone
   for that many ms instead of the mic and PTT */
#ifdef UV_TX_HOLD
/* the hold probe's steps: the receiver's settings back to the pager's, one more each step */
static void uv_hold_step(void *ctx, uint32_t k) {
  uv_t *s = ((uv_held_t *)ctx)->s;
  const k6_api_t *api = s->api;
  if (k == 1u) api->fd_write(0x47, s->r47);
  if (k == 2u && s->zif) api->fd_write(0x3D, s->r3d);
  if (k == 3u) api->fd_write(0x73, s->r73);
  if (k == 4u) bk_rx_gain(api, 0, 0, s->r13, s->r7e);
  if (k == 5u) bk_rx_squelch(api, 0, 0, s->sq);
  if (k == 6u) api->fd_write(0x71, 8260u);   /* fskhold's tone-1 word (its CW ID) */
  if (k == 7u) api->fd_write(0x72, 516u);    /* fskhold's bit clock, 50 baud */
}
#endif

static void transmit(uv_t *s, uint32_t test) {
  const k6_api_t *api = s->api;
  uv_held_t h;
  const char *why;
  char l[40], *p;
  if (s->md != MD_USB) {
    note(s, "TX: USB ONLY");
    return;
  }
  h.api = api;
  h.t_down = api->ms();
#ifdef UV_TX_HOLD
  h.s = s;
#endif
  ui_text(&s->u, 5, "TX");
  ui_now(&s->u);
  speaker(s, 0);
  p = put(dial_say(put(l, "usbvfo tx "), s->hz), test ? " test" : "");
#ifdef UV_LADDER
  *ui_dec(put(p, " rung="), s->rung, 1) = 0;
#endif
  api->say(l);
  rx_back(s);                           /* keyed with the pager's own settings */
  api->tune(s->hz, 1);                  /* and wide: the core keys in the bandwidth the last tune
                                           chose (enter_tx writes REG_43 from it), and narrow halves
                                           the transmitter's deviation, so every held-FSK offset
                                           (k6-ssbhold-a..d, docs/k6-usbvfo.md) */
  why = uv_tx(api, s->hz, uv_held, &h, test, s->rung, &s->gate);
#ifdef UV_LADDER
  s->rung = s->rung + 1u >= UV_RUNG_N ? 0u : (uint8_t)(s->rung + 1u);
#endif
  s->t_mic = api->ms();
  s->mic_n = 90;
  api->say(why ? why : "usbvfo tx end");
  (void)p;
  demod(s);                             /* the receiver's set-up and the dial again */
#ifdef UV_LADDER
  if (!why) {
    *ui_dec(put(l, "DONE, NEXT RUNG "), s->rung, 1) = 0;   /* the screen keeps its own copy */
    why = l;
  }
#endif
  note(s, why ? why : "TX DONE");
}
#endif

/* PTT: PA10 (the cable's receive line) low for UV_PTT_MS; the cable's bytes are far shorter */
static void ptt(uv_t *s, uint32_t now) {
  if (rd(GPIOA_IDR) & PTT_PIN) {
    s->t_ptt = now;
    s->ptt = 0;
  } else if (!s->ptt && now - s->t_ptt >= UV_PTT_MS) {
    s->ptt = 1;
#ifdef UV_TX
    transmit(s, 0);
    s->t_ptt = s->api->ms();
#else
    note(s, "RECEIVE ONLY");
    s->api->say("usbvfo ptt: receive only (USB TRX transmits)");
#endif
  }
}

int k6_main(const k6_api_t *api) {
  uv_t sv, *s = &sv;
  unsigned i;
  int k;
  uint32_t now;
  if (api->level < 6) return -3;
  for (i = 0; i < sizeof sv; i++) ((uint8_t *)s)[i] = 0;
  s->api = api;
  s->r47 = api->fd_read(0x47);
  s->r13 = api->fd_read(0x13);
  s->r73 = api->fd_read(0x73);
  s->r7e = api->fd_read(0x7E);
  s->r3d = api->fd_read(0x3D);
  s->r43 = api->fd_read(0x43);
#ifdef UV_ARM
  {
    arm_t arm;
    arm_cfg_t ac;
    ac.name = "USB VOICE";
    ac.wait_s = UV_ARM;
    ac.hz = UV_ARM_DTMF >= 0 ? UV_HOME_HZ : 0u;
    ac.dtmf = UV_ARM_DTMF;              /* none for Jeff's take: a false DTMF "1" once started a
                                           listening check */
    ac.clear_dbm = 0;
    ac.cue = 0;
    ac.cable_out = 0;
    if (api->level >= 18) {
      s->lock = api->setting(KM_SET_LOCK, -1, 0);
      if (s->lock > 0) api->setting(KM_SET_LOCK, 0, 0);
    }
    arm_init(&arm, api);
    for (now = api->ms(); api->ms() - now < UV_ARM_AFTER_MS;) {
      arm_screen(&arm, ac.name, "STARTING", "PLEASE WAIT", "");
      api->delay_us(500000u);
    }
    i = arm_go(&arm, &ac) == ARM_NO;
    arm_hw_light(&arm, -1);
    if (i) {
      if (s->lock > 0) api->setting(KM_SET_LOCK, s->lock, 0);
      return -7;
    }
  }
#endif
  s->odr = (uint16_t)(rd(GPIOB + ODR) & SPK);
#ifdef UV_TX
  {
    static const uv_gate_t home = UV_GATE_HOME;
    s->gate.mute = home.mute, s->gate.win = home.win, s->gate.open = home.open;
  }
#if UV_GATE_UI
  gate_scan(api, &s->gate);
#endif
#endif
  s->st = STEP_HOME;
  s->md = MD_USB;
  s->hz = UV_HOME_HZ;
  ui_begin(&s->u, api, "USB VFO", "");
  s->big = s->u.on && api->level >= 18;
  if (s->big) api->lcd_big(1, 1);
  bk_rx_squelch(api, 0, 1, s->sq);
  demod(s);
  s->t_ptt = api->ms();
  s->dbm = KM_RSSI_DBM(api->fd_read(0x67));
  say(s, 0);
#if defined(UV_TX) && UV_GATE_UI
  gate_say(api, &s->gate, "");
#endif
#ifdef UV_ARM
  ui_text(&s->u, 5, "PULL CABLE,PTT TALK");
  s->note = 2;                          /* until the first over */
#endif
  draw(s);
  ui_now(&s->u);
  while (!km_power_switch_off()) {
    now = api->ms();
    if (UV_RUN_MS && now >= UV_RUN_MS) break;
    k = ui_key(&s->u);
    if (k == 'X' && !s->ned) break;
    if (k) {
      on_key(s, k);
      draw(s);
      ui_now(&s->u);
    }
    ptt(s, now);
#if defined(UV_TX) && defined(UV_TX_TEST)
    if (!s->tested && !s->ptt && now >= UV_TX_TEST && now < UV_TX_TEST + 1000u) {
      s->ptt = s->tested = 1;           /* once: a bench build's over by itself */
      transmit(s, UV_TX_TEST);
      s->t_ptt = api->ms();
    }
#endif
    if (s->note == 1 && now - s->t_note >= UV_SAY_MS) s->note = 0, draw(s);
#ifdef UV_TX
    if (s->mic_n && now - s->t_mic >= 10000u) {
      s->t_mic = now;
      s->mic_n--;
      uv_mic_say(api);
    }
#endif
    if (now - s->t_meter >= UV_METER_MS) {
      s->t_meter = now;
      s->dbm = KM_RSSI_DBM(api->fd_read(0x67));
      draw(s);
    }
#ifdef UV_LOG_MS
    if (now - s->t_log >= UV_LOG_MS) {
      char l[32], *p = ui_put(l, "lv ");
      s->t_log = now;
      p = ui_dec(p, now, 1);
      *p++ = ' ';
      p = ui_sdec(p, KM_RSSI_DBM(api->fd_read(0x67)));
      *p++ = ' ';
      ui_dec(p, api->fd_read(0x6F) & 0x3Fu, 1);
      api->say(l);
    }
#endif
    ui_flush(&s->u, UV_FLUSH_MS);
    api->delay_us(5000);
  }
  /* put the receiver back as the core had it */
  speaker(s, 0);
  rx_back(s);
  wr(GPIOB + (s->odr ? BSRR : BRR), SPK);
  if (s->big) api->lcd_big(1, 0);
  ui_release(&s->u);
#ifdef UV_ARM
  if (s->lock > 0) api->setting(KM_SET_LOCK, s->lock, 0);
#endif
  api->say("end");
  return 0;
}
