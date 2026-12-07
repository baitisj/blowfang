/* uv21_surf.c: band surfing on the UV-21 Pro, its main screen (Jeff, 2026-11-24). Receive only.

   The K6's SURF (c/k6/mod/surf.c, Jeff's idea of 2026-11-08) turned on its side for the UV-21's
   tall 128x160 colour screen (Jeff, 2026-11-24: "SURF should be rotated with the higher
   frequencies at the top of the display"). Frequency runs down the screen, the highest at the
   top: 63 bins of 2 rows each, the listening frequency always the middle one (bin C), on the
   same logarithmic "lens" scale as the K6 (the 8th bin each side +-20 kHz, the 31st the span).
   Each bin's bar grows to the right from an axis line, with the log-paper ticks and the span's
   labels to its left, coloured by its level over the floor (the heat colours, port 18); right of
   the bars, past a divider, the history strip carries those colours across, one column a sweep
   (see "the history strip" below); a caret (a white dash) right of the bar marks a peak heard lately, further
   right the more often it was heard, and falls back toward the axis with time.

   Keys (Jeff, 2026-11-24, with more to come; the rest as on the K6):
     UP / DOWN       the listening frequency one channel up / down (held: repeats)
     top side key    jump to the next caret above (a higher frequency)
     bottom side key jump to the next caret below
     middle side key next band: 2m, 1.25m, 70cm, GMRS, MAR/WX, AIR, CUSTOM; held: CUSTOM centred
                     on the middle's frequency, as wide as the band was (16 MHz at most)
     A/B             how fast the carets fall: 1 min, 5 min, 20 min, 15 s (a held A/B could
                     hand a playing signal to VFO B, as flux_radio's K6 SURF does: not yet)
     VFO/MR          type a custom range (CUSTOM): low MHz, #, high MHz, MENU (16 MHz at most)
     #               next channel step; held: TUNE, type one frequency (* the point, # or MENU
                     ends it: 446# is 446.000), and CUSTOM is centred on it, as wide as the band
                     was: the VFO, in SURF
     1 / 3           zoom in / out (+-100 kHz to +-25 MHz)
     4               the demodulator: FM, DSB, AM, CW (CW: DSB tuned 700 Hz under the middle, so a
                     carrier there plays as a 700 Hz tone, with the squelch open: MON). Off FM a
                     parked listen uses AM FIX (the gain from the level, not the AGC) and DSB and
                     CW the narrow filter; # then offers 50, 100 and 500 Hz steps too
     5               the band's centre
     7 / 9 / 8       fixed gain down / up, the receiver's own AGC
     *               the squelch and the waterfall, in turn (port 20, Jeff, 2026-11-24):
                     SQL-W the squelch as usual, the waterfall waits while it's open (a refresh
                     sweep every 5 s, as before); SQL+W the waterfall keeps going while it's
                     open, short listens on the middle between bins, the speaker muted while
                     it skips; MON-W the squelch held open (the chip's too), the waterfall
                     waiting; MON+W held open, the waterfall going. HOLD stops the waterfall
                     in every one
     0               hold: no retunes at all, the carets stay put; the middle listens with the
                     squelch as usual, the side keys still jump. Independent of monitor (Jeff,
                     2026-11-24: "Scanning should stop when hold is active")
     MENU            say the bar's frequency and level on the serial line; held: the CW wake
                     listens on the middle's frequency
     EXIT            leaves a typed range (SURF is the only screen since port 14: no VFO)

   The scale, the sweep of a bin, the floor, the carets and the jumps are the K6's own code,
   shared through c/common/surf_core.inc; the one-receiver state machine (listen first, sweep
   while the bar's channel is quiet, park and play on a signal, hush on every retune) is the
   K6 module's, copied from c/k6/mod/surf.c. What is the UV-21's: the screen, the keys (the
   firmware's keypad driver hands them over) and the CW wake below.

   CW wake (Jeff, 2026-11-24: "Still should detect CW wake signal at a configurable frequency
   but at this point on 440.850"): the K6's explorer wakes on a CW ID there (xs_wake: a read 20 dB
   over a floor that rises 1 dB a quiet read, or over -60 dBm). The UV-21 has one receiver, so
   SURF goes to api->wake_hz for one settled read every WAKE_MS (WAKE_PARK_MS while a signal
   plays, which mutes it for ~15 ms), and a wake is 2 hits in the last 4 looks: a CW ID of a few
   seconds can't slip through its gaps. No looks while hold keeps the receiver on the middle
   (port 16), unless the middle is the wake frequency: those reads are the looks. It says "wake 440.8500 -61 -114" and calls api->wake,
   shows WAKE HEARD on the bottom line, then rests WAKE_REST_MS. Nothing shows until then (Jeff,
   2026-11-24: the standing "WAKE 440.850" was confusing; "WAKE HEARD" is fine). A long press of MENU moves it to the middle's frequency
   (it was #, until long # became frequency entry).

   Lines (api->say): "surf 70cm 440.850 25k", "sel 441.2000 -71 -127" (MENU), "wake ...",
   "fe rx path hi" (6, the front end's switch), "end sw=N". Never transmits; the firmware filters every register write as well.
   SPDX-License-Identifier: MIT */
#include <stdint.h>
#include "uv21_surf.h"

#define SF_API uv_api_t
#ifndef UV21_HIST
#define UV21_HIST 1             /* the history strip right of the bars (port 18); 0 drops it */
#endif
#define HN 52                   /* the strip: this many sweeps, one a pixel column */
#ifndef UV21_FAST
#define UV21_FAST 1             /* fast passes over the peaks between full sweeps (port 19) */
#endif
#define WMAX 16                 /* the fast passes' bins at most */
#if UV21_FAST
#define FAST_EXTRA                                                                        \
  uint8_t wl[WMAX], wn, wk, fast, wsi; /* the watched bins, how many, the next; fast passes on; \
                                          the scale they're on (with wbd, wcen) */        \
  const void *wbd;                                                                        \
  uint32_t wcen, t_fs, t_fe;    /* the last full sweep's start and end */                 \
  int fpass;                    /* fast passes done */
#else
#define FAST_EXTRA
#endif
#if UV21_HIST
#define HIST_EXTRA                                                                        \
  uint8_t hring[(HN * NV + 1) / 2];  /* the levels, a nibble each: column k, bin i at k*NV+i;   \
                                    0-14 the bin's level over the floor in 3 dB steps, 15 none */ \
  uint8_t hhead, hdirty, hsi;   /* the newest column; the strip to draw; the span it's on */ \
  const void *hbd;              /* ... its band */                                        \
  uint32_t hcen;                /* the middle the strip was last drawn for */             \
  uint32_t hc[HN];              /* each column's own middle: its bins are where they were read */ \
  int hsw;                      /* nbins when the newest column went in */    \
  uint32_t t_col;               /* ... and when */
#else
#define HIST_EXTRA
#endif
#define ROWS 1                  /* (the core's K6 bitmap: not used here) */
#define NK 1                    /* (the explorer's repeater table: not on the UV-21 yet) */
#define SURF_USER_LO 470000000u
#define SURF_USER_HI 608000000u
#define USER_MIN 18000000u      /* the BK4829's receive range, as the K6's FD6818 */
#define USER_MAX 630000000u
#define ED_LEN 7
#define SF_EXTRA                                                                          \
  band_t ub;                    /* CUSTOM */                                                \
  uint8_t ed, en[2];            /* VFO/MR: the field being typed (1 low, 2 high), lengths */ \
  char eb[2][ED_LEN + 1];                                                                  \
  uint32_t t_wake, t_rest;      /* the last wake look; no looks before t_rest */          \
  int wfl;                      /* the wake frequency's floor (999 none yet) */           \
  uint8_t whist;                /* the last looks, 1 a hit, newest in bit 0 */            \
  uint8_t wseen;                /* a wake was heard: WAKE HEARD on the bottom line */     \
  uint16_t srow[NV];            /* the screen: each bin as drawn, bar length | caret x - BX  \
                                   (0 none) << 6 | colour << 12 (7 / 14 with no history) */ \
  uint32_t scen;                /* the axis drawn for this middle and span */             \
  uint8_t ssi, sdirty;                                                                    \
  uint8_t saud, dpend;          /* the squelch as last seen; a level to show once settled */ \
  int16_t hr[4];                /* hold: the last 4 reads on the middle */                \
  uint8_t hi;                   /* ... the next one goes here */                          \
  uint8_t wf;                   /* +W: the waterfall goes on while the squelch is open */ \
  int nbins;                    /* bins swept, all told (a history column when it moves) */ \
  uint32_t t_lis;               /* +W: this listen on the middle began */                 \
  int hnf;                      /* ... and the middle's own noise floor, 1/16 dB (HNF_NONE) */ \
  uint32_t dcen, t_dq;          /* the middle as last seen; when the squelch or it moved */ \
  int sdbm;                     /* the level shown */                                     \
  char st0[34], st1[12], st2[34], st3[14];   /* the text lines as drawn */                \
  HIST_EXTRA                                                                              \
  FAST_EXTRA
#define SF_CUSTOM               /* the core's TUNE and CUSTOM */
#define SF_RANGE                /* and its typed range (VFO/MR) */
#define SF_ED_CHANGED(s) if (!(s)->ed) (s)->sdirty = 1   /* (TUNE drew over the top: all again) */
#include "../../../c/common/surf_core.inc"
/* (the core's span name: the K6 labels with it; the UV-21's labels are absolute) */
static char *(*const keep_spanx)(char *, uint32_t) __attribute__((unused)) = spanx;

#ifndef CHK_MS                  /* (a radio whose tune is slow sets these two itself) */
#define CHK_MS 70
#endif
#define PARK_US 20000
#define REFRESH_MS 5000
#define FLUSH_MS 200
#ifndef WAKE_MS
#define WAKE_MS 500
#endif
#define WAKE_PARK_MS 1500
#define WF_LISTEN_MS 40        /* +W: a listen on the middle this long between two bins of the scan */
#define FULL_MS 5000           /* fast passes: a full sweep starts this often (Jeff, 2026-11-24) */
#define FAST_MIN_MS 1000       /* ... but fast passes for this long after one, however long it took */
#define FAST_WF_MS 3000        /* ... this long with +W and the squelch open (its full sweeps are slow) */
#define COL_MS 250             /* the history strip: a column this often at most (52: ~13 s) */
#define HNF_NONE 0x7FFF        /* hold: the middle's floor not measured yet */
#define WAKE_REST_MS 60000
#define WAKE_DB 20
#define WAKE_ABS (-60)
#define WAKE_FLOOR_MIN (-135)  /* the wake floor never below: a read under it is a glitch (a retune not
                                   settled), and a floor pinned there makes the next noise a hit */
#define DBM_SETTLE_MS 100      /* the level is shown this long after the squelch or the middle moves */

/* ---- the screen: 128 x 160 ----
   Another radio's glass (the UV-5R Mini's 128 x 128: radios/uv5rmini/mod/surf.c) sets
   SURF_LAYOUT and defines these itself before it includes this file: SCR_H, BH (a bin's rows),
   TITLE_H, TITLE_CH and TITLE_PRE (the title's characters and its first word), FREQ_Y, FREQ_H
   and FREQ_FONT (the frequency's line), DBX, LVL_OFF and LVL_ON (what follows the level's
   number with the squelch shut and open), LBL_FONT and LBL_UP (the axis's labels and how
   many rows above its bin a label starts), BY, MSG_Y, MSG_H, TUNE_HINT. It may also define
   BINY(i) (bin i's first row) and BINS_H (the rows all the bins take) when its bins are not
   BH whole rows each, and then SURF_OWN_ROWS: the bars and the history strip are its own to
   draw (rows_draw and hist_draw, defined after this file is included; the UV-5R Mini puts
   two colour stripes of its panel to a bin). */
#ifndef SURF_LAYOUT
#define SCR_H 160
#define BH 2                    /* a bin: this many rows */
#define TITLE_H 9               /* the title bar: one line of 5x5 */
#define TITLE_CH 31             /* ... of this many characters */
#define TITLE_PRE "SURF "
#define FREQ_Y 11               /* the listening frequency and its level, 6x10 */
#define FREQ_H 11
#define FREQ_FONT 1
#define LBL_FONT 0
#define LBL_UP 2
#define BY 24                   /* the top bin's first row: bin NV-1 (the highest) */
#define MSG_Y 152               /* the bottom line, 5x5 */
#define MSG_H 8
#define DBX 60                  /* the level, right of the frequency on its line */
#define TUNE_HINT "*-POINT #-ENTER DN-DEL EXIT-QUIT"
#endif
#ifndef BINY
#define BINY(i) (BY + BH * (NV - 1 - (i)))
#define BINS_H (BH * NV)
#endif
#define LX 0                    /* the span's labels, 5x5, 5 characters */
#define TX0 20                  /* the ticks: x 20-23 (major), 22-23 (minor) */
#define AXX 24                  /* the axis line */
#define BX 25                   /* the bars start here */
#if UV21_HIST
#define BW 48                   /* and reach BX + BW at most */
#define BEND 74                 /* the bars' area ends before this column: the divider */
#define HX 76                   /* the history strip: HN columns from here, newest at the left */
#else
#define BW 100
#define BEND 128
#endif
#define CW 3                    /* a caret: 3 x BH */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define BG RGB(0, 0, 0)
#define TBG RGB(16, 48, 96)
#define FG RGB(255, 255, 255)
#define DIM RGB(104, 104, 104)
#define HAIR RGB(48, 48, 48)
#define BAR RGB(0, 200, 90)
#define MID RGB(255, 200, 0)
#define LIVE RGB(255, 120, 40)
#define RED RGB(255, 40, 40)
#define ALERT RGB(255, 64, 32)
#define CYAN RGB(110, 220, 255)

/* the bands, as the K6's (BANDS[2] 70 cm is where SURF starts unless start_hz is elsewhere) */
static const band_t BANDS[] = {
    {144000000u, 148000000u, 146000000u, ST_10K, 2, 0, "2m"},
    {222000000u, 225000000u, 223500000u, ST_10K, 2, 0, "1.25m"},
    {430000000u, 450000000u, 440000000u, ST_25K, 3, 0, "70cm"},
    {462550000u, 467725000u, 465137500u, ST_12K5, 4, 0, "GMRS"},
    {156000000u, 162550000u, 162475000u, ST_25K, 3, 0, "MAR/WX"},
    {118000000u, 137000000u, 127500000u, ST_25K, 3, 1, "AIR"}};
#define NBANDS 6

static int dbm(sf_t *s) { return ((int)((s->api->fd_read(0x67) & 0x1FF) >> 1)) - 174; }

static void hush(sf_t *s, int on) {
  if (!s->audio || on == s->hush) return;
  s->hush = (uint8_t)on;
  s->api->fd_write(0x47, on ? AF_MUTE : s->af);
  s->api->speaker(!on);
}

/* a key between reads: kept for the main loop (one at a time), so a long sweep doesn't lose it */
static void kp_peek(sf_t *s) {
  if (!s->qk) {
    int k = s->api->key();
    if (k) s->qk = (uint8_t)k;
  }
}

static void am_gain(sf_t *s, int g);

/* the level at hz, us after its tune (the wide filter, the AGC; CW tunes CW_HZ under) */
static int read_hz(sf_t *s, uint32_t hz, uint32_t us) {
  hush(s, 1);
  if (s->ax) am_gain(s, 0);
  s->api->tune(LO_HZ(s, hz), WIDE);
  s->api->delay_us(us);
  kp_peek(s);
  return dbm(s);
}

static void audio(sf_t *s, int on) {
  if (on == s->audio && !s->hush) return;
  s->audio = (uint8_t)on;
  s->hush = 0;
  s->api->fd_write(0x47, on ? s->af : AF_MUTE);
  s->api->speaker(on);
}

static void demod(sf_t *s) {
  int md = s->md;
  const uv_api_t *api = s->api;
  s->af = (uint16_t)(md == MD_AM ? AF_AM : MD_ZIF(md) ? AF_DSB : AF_FM);
  if (MD_ZIF(md) || s->zif) {
    s->zif = 1;
    api->fd_write(0x3D, (uint16_t)(MD_ZIF(md) ? 0 : s->r3d));
  }
  api->fd_write(0x73, (uint16_t)((s->r73 & ~0x10u) | (md != MD_FM ? 0x10u : 0)));
  if (s->audio && !s->hush) api->fd_write(0x47, s->af);
}

static void squelch(sf_t *s, int on) {
  const uv_api_t *api = s->api;
  int k;
  if (on)
    for (k = 0; k < 4; k++) s->sq[k] = api->fd_read(SQ_REGS[k]);
  api->fd_write(0x4D, on ? (uint16_t)((s->sq[0] & 0xFF00u) | 0xFFu) : s->sq[0]);
  api->fd_write(0x4E, on ? (uint16_t)((s->sq[1] & 0xFF00u) | 0xFFu) : s->sq[1]);
  api->fd_write(0x4F, on ? 0x7F7Fu : s->sq[2]);
  api->fd_write(0x78, on ? 0x0000u : s->sq[3]);
}

/* the receiver's gain g: the firmware's AGC (0), or fixed at GAINS[g - 1] (REG_7E bit 15,
   index 3 = REG_13): the keys' (gx) or AM FIX's (ax) */
static void am_gain(sf_t *s, int g) {
  const uv_api_t *api = s->api;
  s->ax = (uint8_t)g;
  api->fd_write(0x13, g ? GAINS[g - 1] : s->r13);
  api->fd_write(0x7E, (uint16_t)(g ? (s->r7e & 0x0FFFu) | 0xB000u : s->r7e));
}

static void gain(sf_t *s) {
  char *p = put(s->msg, "gain ");
  am_gain(s, s->gx);
  s->ax = 0;
  if (s->gx) p = put(sint(p, GAIN_DB[s->gx - 1]), " dB");
  else p = put(p, "auto");
  *p = 0;
  s->t_msg = s->now + MSG_MS;
}

/* ---- the custom range (CUSTOM; the K6's USER), as the K6's V ---- */

static void user_set(sf_t *s, uint32_t lo, uint32_t hi) {
  band_t *u = &s->ub;
  int i;
  u->lo = lo;
  u->hi = hi;
  u->home = lo + ((hi - lo) >> 1);
  u->st = ST_25K;
  for (i = 0; i < NSPANS - 1 && 2 * U_HZ * SPANS[i] < hi - lo; i++) {}
  u->si = (uint8_t)i;
  u->am = lo >= 108000000u && hi <= 137000000u;
  put(u->name, "CUSTOM")[0] = 0;   /* (the operator's name for it) */
}

static char *ed_line(sf_t *s, char *p) {
  p = put(p, "SET ");
  p = put(p, s->eb[0]);
  if (s->ed == 1) *p++ = '_';
  *p++ = '-';
  p = put(p, s->eb[1]);
  if (s->ed == 2) *p++ = '_';
  return p;
}

/* ---- listening and sweeping with one receiver (the K6 module's) ---- */

static void moved(sf_t *s) {
  s->tuned = 0;
  s->hnf = HNF_NONE;
  if (!s->mon) {
    audio(s, 0);
    s->parked = 0;
    s->check = 1;
  }
}

/* the CW wake: one settled look at wake_hz (see the top) */
static void wake_look(sf_t *s) {
  const uv_api_t *api = s->api;
  uint32_t hz = api->wake_hz;
  int d, hit;
  s->t_wake = s->now;
  if (!hz || (int32_t)(s->now - s->t_rest) < 0) return;
  if (hz == s->cen && (s->parked || s->hold) && s->tuned) {
    d = s->sel_dbm;                      /* (listening on it: those reads are the look) */
  } else if (s->hold) {
    return;                              /* hold: no retunes at all (port 16) */
  } else {
    d = read_hz(s, hz, CHECK_US);
    s->tuned = 0;                        /* (the next park or sweep read tunes back) */
  }
  if (s->wfl == 999) s->wfl = d < WAKE_FLOOR_MIN ? WAKE_FLOOR_MIN : d;
  hit = d >= s->wfl + WAKE_DB || d > WAKE_ABS;
  if (!hit) {
    if (d < s->wfl) s->wfl = d;
    else s->wfl++;
    if (s->wfl < WAKE_FLOOR_MIN) s->wfl = WAKE_FLOOR_MIN;
  }
  s->whist = (uint8_t)((s->whist << 1) | hit);
  if (((s->whist & 1) + (s->whist >> 1 & 1) + (s->whist >> 2 & 1) + (s->whist >> 3 & 1)) >= 2) {
    char *p = put(s->ln, "wake ");
    p = mhz(p, hz, 4);
    *p++ = ' ';
    p = sint(p, d);
    *p++ = ' ';
    say_end(s, sint(p, s->wfl));
    s->whist = 0;
    s->wseen = 1;
    s->t_rest = s->now + WAKE_REST_MS;
    api->wake(hz, d, s->wfl);
  }
}

static void on_key(sf_t *s, int k) {
  if (s->ed) {
    ed_key(s, k);
    return;
  }
  switch (k) {
  case 'V': ed_start(s, 1); break;     /* type a range */
  case 'U': go_to(s, s->cen + s->ch); break;
  case 'D': go_to(s, s->cen - s->ch); break;
  case '5': go_to(s, s->bd->home); break;
  case 'A': jump(s, 1); break;            /* the top side key: the next peak up */
  case 'B': jump(s, -1); break;           /* the bottom one: the next peak down */
  case 'W':
    s->fall = (uint8_t)(s->fall + 1 == NFALL ? 0 : s->fall + 1);
    put(put(s->msg, "fall "), FALL[s->fall])[0] = 0;
    s->t_msg = s->now + MSG_MS;
    break;
  case 'N':                               /* the middle side key: the next band */
    band(s, s->bd == &s->ub ? BANDS : s->bd + 1 == BANDS + NBANDS ? &s->ub : s->bd + 1);
    break;
  case '#': step_key(s); break;          /* the next step (under 1 kHz off FM only) */
  case '#' | UV_LONG: ed_start(s, 3); break;   /* TUNE: CUSTOM centred on what's typed */
  case 'N' | UV_LONG:                     /* the middle side key, long: CUSTOM centred here */
    centre_custom(s, s->cen);
    break;
  case 'M' | UV_LONG:                     /* the wake listens here now */
    ((uv_api_t *)s->api)->wake_hz = s->cen;   /* (the caller's: it outlasts a run) */
    s->wfl = 999;
    s->whist = 0;
    s->t_rest = s->now;
    mhz(put(s->msg, "wake "), s->cen, cdec(s))[0] = 0;
    s->t_msg = s->now + MSG_MS;
    break;
  case '7':
  case '9':
    if (!s->gx) s->gx = k == '7' ? 2 : 1;
    else if (k == '7' ? s->gx < NGAINS : s->gx > 1) s->gx = (uint8_t)(s->gx + (k == '7' ? 1 : -1));
    gain(s);
    measure_sfl(s);
    s->stale = 1;
    moved(s);
    break;
  case '8':
    s->gx = 0;
    gain(s);
    measure_sfl(s);
    s->stale = 1;
    moved(s);
    break;
  case '1':
  case '3':
    if (k == '1' ? s->si == 0 : s->si == NSPANS - 1) break;
    s->si = (uint8_t)(s->si + (k == '1' ? -1 : 1));
    lens(s);
    recentre(s, s->cen);
    break;
  case '*': {                             /* SQL-W, SQL+W, MON-W, MON+W, in turn */
    static const char *const MODE[] = {"SQL-W", "SQL+W", "MON-W", "MON+W"};
    int m = (s->mon * 2 + s->wf + 1) & 3;
    s->wf = (uint8_t)(m & 1);
    if ((m >> 1) != s->mon) {
      s->mon = (uint8_t)(m >> 1);
      squelch(s, s->mon);
      s->tuned = 0;
      s->parked = s->mon;
      if (!s->mon) moved(s);
    }
    note(s, MODE[m]);
    put(put(s->ln, "mode "), MODE[m])[0] = 0;
    s->api->say(s->ln);
    break;
  }
  case '0':
    s->hold ^= 1;
    s->hnf = HNF_NONE;
    if (!s->audio) s->t_open = s->now - HANG_MS - 1;   /* (an old open doesn't reopen it) */
    if (!s->hold) moved(s);           /* (sweeping again: check the middle first) */
    break;
  case '4':                               /* FM, DSB, AM, CW (CW opens the squelch) */
    md_set(s, s->md + 1 == NMD ? 0 : s->md + 1);
    note(s, MD_NAME[s->md]);
    measure_sfl(s);
    s->stale = 1;
    moved(s);
    break;
  case 'M': say_sel(s); break;
  case '6': {                             /* the front end's next way to switch (see the .h) */
    static const char *const FE[] = {"rx path swd", "rx path hi", "rx path lo", "rx path hi+56"};
    note(s, FE[s->api->front_end(1) & 3]);
    put(put(s->ln, "fe "), s->msg)[0] = 0;
    s->api->say(s->ln);
    measure_sfl(s);
    s->stale = 1;
    moved(s);
    break;
  }
  }
}

static void check_bar(sf_t *s) {
  int d, i;
  s->check = 0;
  s->t_chk = s->api->ms();
  d = s->sel_dbm = read_at(s, C, CHECK_US);
  s->tuned = 1;
  if (d < s->sfl) s->sfl = d;
  if (s->stale && (d >= s->sfl + SQ_DB || s->refine)) {
    for (i = C - KI; i <= C + KI && !s->qk; i++)
      if (bin_hz(s, i)) sweep_bin(s, i);
    if (s->qk) return;
    if (s->refine && refine_lens(s)) return;
    s->tuned = 0;
  }
  if (d >= s->sfl + SQ_DB) {
    s->stale = 0;
    s->parked = 1;
    s->t_open = s->t_full = s->api->ms();
    if (!s->full) s->t_full -= REFRESH_MS;
    audio(s, 1);
    pm_heard(s);
  }
}

#if UV21_FAST
/* fast passes (port 19; Jeff, 2026-11-24: "scanning only certain frequencies intelligently
   within the range and then doing a more comprehensive scan of the entire band every five
   seconds"): after a full sweep, the bins worth watching (the peaks it found, the carets' bins
   and the middle, WMAX at most, loudest first) are swept again and again, each pass a column of
   the history strip, until FULL_MS after that sweep began (and FAST_MIN_MS after it ended), then
   the next full sweep. The carets, the floor and the peaks' memory still come from full sweeps
   only. A move (the middle, the span, the band) ends them: a full sweep first. */
static void watch(sf_t *s) {
  uint8_t m[NV];
  int i, k, n = 0;
  for (i = 0; i < NV; i++) m[i] = (uint8_t)(bin_hz(s, i) && is_peak(s, i));
  for (k = 0; k < s->npm; k++) {
    pm_t *e = &s->pm[k];
    if (e->h && !e->bad && (i = bin_of(s, e->f)) >= 0) m[i] = 1;
  }
  m[C] = (uint8_t)(bin_hz(s, C) != 0);
  while (n < WMAX) {                       /* the loudest first */
    int b = -1;
    for (i = 0; i < NV; i++)
      if (m[i] && (b < 0 || s->lvl[i] > s->lvl[b])) b = i;
    if (b < 0) break;
    m[b] = 0;
    s->wl[n++] = (uint8_t)b;
  }
  s->wn = (uint8_t)n;
  s->wk = 0;
  s->fast = n > 0;
  s->wbd = (const void *)s->bd;
  s->wsi = s->si;
  s->wcen = s->cen;
  s->t_fe = s->now;
}

/* one bin of a fast pass; 0 when they're over (the caller sweeps instead) */
static int fast_step(sf_t *s) {
  int i;
  if (!s->fast) return 0;
  if (s->stale || s->wcen != s->cen || s->wsi != s->si || s->wbd != (const void *)s->bd) {
    s->fast = 0;
    s->next = 0;
    return 0;
  }
  i = s->wl[s->wk];
  if (bin_hz(s, i)) {
    sweep_bin(s, i);
    s->tuned = 0;
    s->nbins++;
  }
  if (++s->wk >= s->wn) {
    s->wk = 0;
    s->fpass++;
    if (s->now - s->t_fs >= FULL_MS && s->now - s->t_fe >= (s->wf && s->parked ? FAST_WF_MS : FAST_MIN_MS))
      s->fast = 0, s->next = 0;
  }
  if (s->api->ms() - s->t_chk >= CHK_MS) s->check = 1;
  return 1;
}
#endif

static void sweep_step(sf_t *s) {
#if UV21_FAST
  if (fast_step(s)) return;
  if (!s->next) s->t_fs = s->now;          /* (a full sweep begins) */
#endif
  if (bin_hz(s, s->next)) {
    sweep_bin(s, s->next);
    s->tuned = 0;
    s->nbins++;
  }
  if (++s->next >= NV) {
    s->next = 0;
    sweep_done(s);
    if (s->now - s->t_sfl >= SFL_MS) measure_sfl(s);
#if UV21_FAST
    watch(s);
#endif
  }
  if (s->api->ms() - s->t_chk >= CHK_MS) s->check = 1;
}

/* a listen on the middle: tuned there (DSB and CW: then the narrow filter), or the next read;
   off FM its level through AM FIX */
static int listen(sf_t *s) {
  int d;
  if (!s->tuned) {
    d = read_at(s, C, CHECK_US);
    s->tuned = 1;
    hush(s, 0);
    if (MD_ZIF(s->md)) s->api->fd_write(0x43, BW_NARROWER);
  } else {
    s->api->delay_us(PARK_US);
    d = dbm(s);
  }
  return amfix(s, d);
}

static void park_step(sf_t *s) {
  int d = listen(s);
  if (s->mon && !s->audio) audio(s, 1);
  s->sel_dbm = d;
  if (d >= s->sfl + SQ_DB) pm_heard(s);
  if (d >= s->sfl + SQ_DB - HYST_DB) s->t_open = s->now;
  if (!s->mon && s->now - s->t_open > HANG_MS) {
    audio(s, 0);
    s->parked = 0;
    return;
  }
  if (!s->hold && !s->wf && (s->stale || s->now - s->t_full >= REFRESH_MS)) {   /* (-W, monitor too) */
    int i;
    for (i = 0; i < NV && !s->qk; i++)
      if (bin_hz(s, i)) sweep_bin(s, i);
    if (!s->qk) sweep_done(s);
    s->tuned = 0;
    s->t_full = s->api->ms();
  }
}

/* hold (Jeff, 2026-11-24): no sweeps and no wake looks, the carets stay where they are; SURF
   listens on the middle with the squelch, or open with monitor too. The side keys still jump
   between the carets. The squelch here is the middle's own: the mean of the last 4 reads (~90 ms)
   against the middle's noise floor (the reads while shut, averaged), opening SQ_DB over it and
   shutting HANG_MS after it falls HYST_DB under that. Port 15 opened on any one read SQ_DB over
   the band's settled floor (its second lowest bin): with a read every ~20 ms, the noise crossed
   that often enough to open the speaker (Jeff: "Hold turns on the speaker") and keep it open. */
static void hold_step(sf_t *s) {
  int d, a, k;
  if (s->hnf == HNF_NONE) s->hnf = (s->sfl + 3) * 16;   /* (about the noise's middle; then measured) */
  if (!s->tuned)
    for (k = 0; k < 4; k++) s->hr[k] = (int16_t)(s->hnf >> 4);
  d = listen(s);
  s->check = 0;
  s->sel_dbm = d;
  s->hr[s->hi++ & 3] = (int16_t)d;
  a = (s->hr[0] + s->hr[1] + s->hr[2] + s->hr[3]) * 4;   /* (the mean, 1/16 dB) */
  if (a >= s->hnf + (SQ_DB - (s->audio ? HYST_DB : 0)) * 16) s->t_open = s->now;
  else if (!s->audio) s->hnf += (d * 16 - s->hnf) / 16;
  s->parked = s->mon || s->now - s->t_open <= HANG_MS;
  if (s->parked != s->audio) audio(s, s->parked);
}

#if UV21_HIST
/* ---- the history strip (port 18; Jeff, 2026-11-24: "Let's go with history in RAM") ----
   Right of the bars, past a divider: one pixel column a finished sweep, the newest at the left
   edge and older ones pushed right, HN of them; each bin's 2 rows coloured by its level over the
   floor (HEAT: dark, blue, the bars' green, yellow, orange, white). The levels live in RAM, a
   nibble each (hring, 1,638 B), each column as it was read, with the middle it was read on (hc);
   the strip is redrawn from them, a column at a time, after each sweep. Each row shows the
   loudest of the column's bins whose range overlaps the row's range on the scale on screen now,
   so a trail stays on its frequency; rows tuned into view show as none yet. A new span or band
   starts the strip over. Hold stops the sweeps, and so the strip.
   The columns are never moved in RAM: until 2026-12-04 each move remapped them onto the new
   scale, each old bin to the new bin nearest its middle, and those roundings added up on the
   lens's uneven bins (Jeff, 2026-12-04: "push up-down-up-down ... and notice that the bars
   drift"; a wide outer bin never moved for a 25 kHz step, so only the lens scrolled). Mapped
   from the column's own middle at each draw, an error is at most the one mapping's, and a
   return to a middle shows the strip exactly as it was. */
#define HUNK 15
static const uint16_t HEAT[16] = {     /* the floor's navy, blue, green, yellow, orange, white */
  0x0065, 0x00E9, 0x016D, 0x0231, 0x036F, 0x04AD, 0x05EB, 0x3E48,
  0x8645, 0xCE42, 0xFDE0, 0xFCE2, 0xFBE4, 0xFDB1, 0xFFFF,
  0x0841,                                 /* (none yet: near black) */
};
#define DIV RGB(40, 40, 40)

static int hget(sf_t *s, int n) { return n & 1 ? s->hring[n >> 1] >> 4 : s->hring[n >> 1] & 15; }
static void hset(sf_t *s, int n, int v) {
  uint8_t *b = &s->hring[n >> 1];
  *b = (uint8_t)(n & 1 ? (*b & 0x0F) | (v << 4) : (*b & 0xF0) | v);
}

/* a new band or span: the strip starts over (none yet) */
static void hist_sync(sf_t *s) {
  int k;
  if (s->hbd == (const void *)s->bd && s->hsi == s->si) return;
  for (k = 0; k < (int)sizeof(s->hring); k++) s->hring[k] = 0xFF;
  s->hbd = (const void *)s->bd;
  s->hsi = s->si;
  s->hdirty = 1;
}

/* bin i's level over the floor in 3 dB steps, 0-14 (HUNK none): its bar's colour and its
   history's (Jeff, 2026-11-24: "If we color the bar graph bars using heat map colors
   corresponding to signal strength then we can just copy that column across") */
static int heat_q(sf_t *s, int i) {
  int v = s->lvl[i], q;
  if (!bin_hz(s, i) || !v || !s->qfl) return HUNK;
  q = v > s->qfl ? (v - s->qfl) / 3 : 0;
  return q > 14 ? 14 : q;
}

/* the bars' colours become the newest column (port 20: once any bin was read since the last) */
static void hist_push(sf_t *s) {
  int i;
  s->hsw = s->nbins;
  s->t_col = s->now;
  hist_sync(s);
  s->hhead = (uint8_t)(s->hhead + 1 == HN ? 0 : s->hhead + 1);
  s->hc[s->hhead] = s->cen;
  for (i = 0; i < NV; i++) hset(s, s->hhead * NV + i, heat_q(s, i));
  s->hdirty = 1;
}

/* the scale's bin edge i, Hz from the middle: bin i stands for [hedge(i), hedge(i + 1)), halfway
   to its neighbours (cov's ranges; L_HZ is even, so they meet exactly). Worked out when wanted,
   not kept in a table: the strip draws inside SURF's draw, where the stack is shortest (a 256 B
   table and a 252 B column took the UV-21's spare stack from 2,420 B to 1,828 B, b1d3255) */
static int32_t hedge(sf_t *s, int i) {
  if (i <= C) return -hedge(s, NV - i);          /* (mirrored: NV - i is above the middle) */
  if (i == NV) return (int32_t)(L_HZ * s->off[C] + L_HZ / 2 * (s->off[C] - s->off[C - 1]));
  return (int32_t)(L_HZ / 2 * (s->off[i - C - 1] + s->off[i - C]));
}

/* column k onto the scale on screen now: v[i] for bin i, the loudest of the column's bins whose
   range overlaps bin i's (HUNK none). Both scales' edges rise with the bin: one pass walks both */
static void hist_col(sf_t *s, int k, uint8_t *v) {
  int32_t d = (int32_t)(s->hc[k] - s->cen);   /* (the column's middle from this one, Hz) */
  int i, j = 0, u, w;
  for (i = 0; i < NV; i++) {
    v[i] = HUNK;
    if (!bin_hz(s, i)) continue;
    if (!d) {                                      /* (the same scale: bin for bin) */
      v[i] = (uint8_t)hget(s, k * NV + i);
      continue;
    }
    while (j < NV && hedge(s, j + 1) + d <= hedge(s, i)) j++;   /* the first of the column's bins reaching it */
    for (u = j; u < NV && hedge(s, u) + d < hedge(s, i + 1); u++) {   /* and all that overlap it */
      w = hget(s, k * NV + u);
      if (w != HUNK && (v[i] == HUNK || w > v[i])) v[i] = (uint8_t)w;
    }
  }
}

#ifdef SURF_OWN_ROWS
static void hist_draw(sf_t *s);
#else
/* the strip, a column (one window, 2 x NV tall) at a time; the divider with it after a full redraw */
static void hist_draw(sf_t *s) {
  const uv_api_t *api = s->api;
  uint8_t v[NV];
  uint16_t px[BH];
  int c, k, i;
  hist_sync(s);
  if (s->sdirty) api->fill(BEND, BY, 1, BH * NV, DIV);
  if (s->hcen != s->cen) s->hcen = s->cen, s->hdirty = 1;
  if (!s->hdirty && !s->sdirty) return;
  s->hdirty = 0;
  for (c = 0; c < HN; c++) {
    k = s->hhead - c;
    if (k < 0) k += HN;
    hist_col(s, k, v);
    api->px_begin(HX + c, BY, 1, BH * NV);
    for (i = NV - 1; i >= 0; i--) {           /* (the top bin first: a bin's rows a put) */
      px[BH - 1] = HEAT[v[i]];
      px[0] = px[BH - 1];
      api->px_put(px, BH);
    }
    api->px_end();
  }
}
#endif
#endif

/* ---- the screen ---- */

/* bin i's bar length, 1..BW px: 5/4 px per quick dB over the window's floor */
static int bar_len(sf_t *s, int i) {
  int v = s->lvl[i], h = s->qfl && v > s->qfl ? ((v - s->qfl) * 5 * BW) / 400 : 0;   /* (100 px: 5/4 a dB) */
  if (h < 1) h = 1;
  if (h > BW) h = BW;
  return h;
}

static int streq(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return *a == *b;
}

/* a text line, drawn only when it changed: clear its strip, then the text */
static void line(sf_t *s, char *drawn, const char *t, int x, int y, int w, int h, uint16_t fg, uint16_t bg,
                 int font) {
  if (!s->sdirty && streq(drawn, t)) return;
  put(drawn, t)[0] = 0;
  s->api->fill(x - 2, y, w, h, bg);
  s->api->text(x, y + (font ? 0 : 1), t, fg, bg, font);
}

/* an edge label: hz in MHz, rounded, to 0.1 MHz on spans of +-2.5 MHz and up, else 0.01 (a
   trailing 0 dropped): 5 characters in the label column, 6 reaching into the tick column */
static void edge_mhz(char *t, uint32_t hz, uint32_t span) {
  uint32_t d = span >= 2500000u ? 100000u : 10000u;
  char *e = fix(t, udiv(hz + d / 2, d), d == 100000u ? 1 : 2);
  if (d == 10000u && e[-1] == '0') e--;       /* 440.50 -> 440.5 */
  *e = 0;
}

/* the axis, its ticks and the labels: when the middle or the span moved */
static void axis(sf_t *s) {
  const uv_api_t *api = s->api;
  char t[12];
  int i, j;
  if (!s->sdirty && s->scen == s->cen && s->ssi == s->si) return;
  s->scen = s->cen;
  s->ssi = s->si;
  api->fill(LX, BY - 3, AXX - LX, BINS_H + 5, BG);
  for (i = 0; i < NV; i++)               /* the axis line beside each bin in the band */
    api->fill(AXX, BINY(i), 1, BH, bin_hz(s, i) ? DIM : BG);
  for (i = 0; i < (int)(sizeof TICKS / 2); i++) {
    uint32_t o = 1000u * TICKS[i];
    int e2, big = TICKS[i] == 20 || TICKS[i] == 100 || TICKS[i] == 1000 || TICKS[i] == 10000;
    if (o > U_HZ * SPANS[s->si]) break;
    for (e2 = -1; e2 <= 1; e2 += 2) {
      j = bin_of(s, e2 < 0 ? s->cen - o : s->cen + o);
      if (j < 0) continue;
      api->fill(big ? TX0 : TX0 + 2, BINY(j) + (e2 > 0 ? 0 : BH - 1), big ? 4 : 2, 1, DIM);
    }
  }
  /* the middle: a pointer in the tick column */
  api->fill(TX0, BINY(C) - 1, 1, BH + 2, MID);
  api->fill(TX0 + 1, BINY(C), 2, BH, MID);
  /* labels: the top and bottom bins' frequencies in MHz (Jeff, 2026-11-24: "show e.g. 463.5
     and 461.0"), the lens's edges by their ticks */
  {
    uint32_t sp = U_HZ * SPANS[s->si];
    edge_mhz(t, s->cen + sp, sp);
    api->text(LX, BINY(NV - 1) - LBL_UP, t, DIM, BG, LBL_FONT);
    if (s->cen > sp) {
      edge_mhz(t, s->cen - sp, sp);
      api->text(LX, BINY(0) - LBL_UP, t, DIM, BG, LBL_FONT);
    }
  }
  api->text(LX, BINY(C + KI) - LBL_UP, "+20K", DIM, BG, LBL_FONT);
  api->text(LX, BINY(C - KI) - LBL_UP, "-20K", DIM, BG, LBL_FONT);
}

#ifdef SURF_OWN_ROWS
static void rows_draw(sf_t *s, const uint8_t *top);
#endif

static void draw(sf_t *s) {
  const uv_api_t *api = s->api;
  uint8_t *top = s->tmp;
  char *p, t[34];
  int i, k, r;
  s->t_flush = s->now;

  /* typing a frequency (long #): TUNE in red on the title, the digits large with the cursor
     (Jeff, 2026-11-24), the level left out until it's done */
  if (s->ed == 3) {
    line(s, s->st0, "TUNE", 2, 0, 128, TITLE_H, RED, TBG, 0);
    p = put(t, s->eb[0]);
    *p++ = '_';
    *p = 0;
    line(s, s->st1, t, 2, FREQ_Y, 128, 21, FG, BG, 2);   /* (10x20, over the top bins) */
    line(s, s->st2, TUNE_HINT, 0, MSG_Y, 128, MSG_H, DIM, BG, 0);
    s->sdirty = 0;                              /* (the rest waits: ed_key repaints it all after) */
    return;
  }
  if (s->sdirty) api->fill(0, FREQ_Y, 128, BY - FREQ_Y, BG);   /* (TUNE's digits reach row 30) */

  /* the title: the band, its step, MON / HLD, a fixed gain, and the demodulator at the right */
  p = put(t, TITLE_PRE);
  p = put(p, s->bd->name);
  *p++ = ' ';
  p = stepn(p, s->ch);
  if (s->mon || s->wf) p = put(p, s->mon ? (s->wf ? " MON+W" : " MON-W") : " SQL+W");
  if (s->hold) p = put(p, " HLD");
  if (s->gx) p = put(sint(put(p, " G"), GAIN_DB[s->gx - 1]), "");
  else if (s->ax) p = sint(put(p, " A"), GAIN_DB[s->ax - 1]);   /* (AM FIX's gain) */
  for (r = 0; MD_NAME[s->md][r]; r++) {}
  if (p > t + TITLE_CH - 1 - r) p = t + TITLE_CH - 1 - r;   /* (a long band name with every tag: the right end goes) */
  while (p < t + TITLE_CH - r) *p++ = ' ';
  p = put(p, MD_NAME[s->md]);
  *p = 0;
  line(s, s->st0, t, 2, 0, 128, TITLE_H, FG, TBG, 0);

  /* the listening frequency: redrawn only when it changes (Jeff, 2026-11-24) */
  p = mhz(t, s->cen, cdec(s));
  *p = 0;
  line(s, s->st1, t, 2, FREQ_Y, DBX - 2, FREQ_H, FG, BG, FREQ_FONT);

  /* its level: taken DBM_SETTLE_MS after the squelch opens or closes, or the middle moves, and
     left alone in between (Jeff, 2026-11-24: "draw this about 0.1 second after the squelch
     breaks, and again about 0.1 sec after it closes to allow settling") */
  if (s->dpend && s->now - s->t_dq >= DBM_SETTLE_MS) {
    s->dpend = 0;
    s->sdbm = s->sel_dbm;
  }
  p = sint(t, s->sdbm);
#ifdef LVL_ON                     /* (a narrow level column: one unit or the other) */
  p = put(p, s->saud ? LVL_ON : LVL_OFF);
#else
  p = put(p, "dBm");
  if (s->saud) p = put(p, " RX");
#endif
  *p = 0;
  line(s, s->st3, t, DBX, FREQ_Y, 128 - DBX + 2, FREQ_H, s->saud ? LIVE : FG, BG, 1);

  axis(s);

  /* the carets: each bin's highest remembered peak */
  for (i = 0; i < NV; i++) top[i] = 0;
  for (k = 0; k < s->npm; k++) {
    pm_t *e = &s->pm[k];
    int j;
    if (!e->h || e->bad || (j = bin_of(s, e->f)) < 0) continue;
    if (e->h > top[j]) top[j] = e->h;
  }
#ifdef SURF_OWN_ROWS
  rows_draw(s, top);
#else
  /* the bars, each redrawn only when its length, colour or caret changed, and then only the
     pixels that changed (port 17): the part a bar grew or shrank by, the old caret and the new */
  for (i = 0; i < NV; i++) {
    int y = BINY(i), len = bin_hz(s, i) ? bar_len(s, i) : 0, cx = 0;
#if UV21_HIST
    int col = heat_q(s, i);                       /* (the heat colour, 0-14; HUNK: none) */
    if (col == HUNK) len = 0;                     /* (not read on this scale yet: no bar) */
#else
    int col = !bin_hz(s, i) ? 0 : i == C ? (s->audio ? 3 : 2) : 1;
#endif
    if (top[i]) {
      cx = 1 + (int)((uint32_t)top[i] * (BW - CW - 2) / HMAX);
      if (cx < len + 2) cx = len + 2;         /* (it rides on its bar, never inside it) */
      if (cx > BW - CW) cx = BW - CW;
    }
    {
#if UV21_HIST   /* (len 0-48, cx 0-45: 6 bits each, the colour 4) */
      uint16_t row = (uint16_t)((unsigned)len | (unsigned)cx << 6 | (unsigned)col << 12);
      int ol = s->srow[i] & 63, ocx = s->srow[i] >> 6 & 63, ocol = s->srow[i] >> 12;
      int c = HEAT[col & 15];
#else           /* (len 0-100, cx 0-97: 7 bits each, the colour 2) */
      uint16_t row = (uint16_t)((unsigned)len | (unsigned)cx << 7 | (unsigned)col << 14);
      int ol = s->srow[i] & 127, ocx = s->srow[i] >> 7 & 127, ocol = s->srow[i] >> 14;
      int c = col == 3 ? LIVE : col == 2 ? MID : BAR;
#endif
      if (!s->sdirty && s->srow[i] == row) continue;
      if (s->sdirty) {                      /* all of it */
        if (len) api->fill(BX, y, len, BH, (uint16_t)c);
        api->fill(BX + len, y, BEND - BX - len, BH, BG);
      } else {
        if (col != ocol) api->fill(BX, y, len, BH, (uint16_t)c);   /* (0 wide: nothing) */
        else if (len > ol) api->fill(BX + ol, y, len - ol, BH, (uint16_t)c);
        if (len < ol) api->fill(BX + len, y, ol - len, BH, BG);
        if (ocx && ocx != cx) {             /* the old caret, where the bar doesn't cover it */
          int x0 = ocx > len ? ocx : len;
          api->fill(BX + x0, y, ocx + CW - x0, BH, BG);
        }
      }
      if (cx) api->fill(BX + cx, y, CW, BH, FG);   /* (a caret never sits on its bar: always drawn) */
      s->srow[i] = row;
    }
  }
#endif
#if UV21_HIST
  hist_draw(s);
#endif

  /* the bottom line: a message, the typing, WAKE HEARD once a wake was heard, else blank */
  p = t;
  if ((int32_t)(s->t_msg - s->now) > 0) p = put(t, s->msg);
  else if (s->ed) p = ed_line(s, t);
  else if (s->wseen) p = mhz(put(t, "WAKE HEARD  "), api->wake_hz, 3);
  *p = 0;
  for (p = t; *p; p++)
    if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
  line(s, s->st2, t, 2, MSG_Y, 128, MSG_H, s->wseen ? CYAN : DIM, BG, 0);
  s->sdirty = 0;
}

uint32_t uv21_surf_state_size(void) { return (uint32_t)sizeof(sf_t); }

uint32_t uv21_surf(uv_api_t *api, void *state, uint32_t room) {
  sf_t *s;
  uint8_t *z = (uint8_t *)state;
  uint32_t n, hz;
  unsigned i;
  int k;
  char *p;
  if (room < sizeof(sf_t) + 8 * 16) return 0;
  for (i = 0; i < sizeof(sf_t); i++) z[i] = 0;
  s = (sf_t *)z;
  room -= sizeof(sf_t);
  s->api = api;
  s->fall = 1;
  s->pm = (pm_t *)(z + sizeof(sf_t));
  s->npm = room >> 3 < NPM ? (int)(room >> 3) : NPM;
  for (n = 0; n < (uint32_t)s->npm; n++) s->pm[n].h = 0;
  s->r47 = api->fd_read(0x47);
  s->r13 = api->fd_read(0x13);
  s->r73 = api->fd_read(0x73);
  s->r7e = api->fd_read(0x7E);
  s->r3d = api->fd_read(0x3D);
  s->r43 = api->fd_read(0x43);
  s->af = AF_FM;
  s->audio = 1;
  audio(s, 0);
  s->wfl = 999;
  s->sdirty = 1;
  hz = api->start_hz;
  user_set(s, SURF_USER_LO, SURF_USER_HI);
  s->bd = hz >= s->ub.lo && hz <= s->ub.hi ? &s->ub : &BANDS[2];
  for (i = 0; i < NBANDS; i++)
    if (hz >= BANDS[i].lo && hz <= BANDS[i].hi) s->bd = &BANDS[i];
  if (hz < s->bd->lo || hz > s->bd->hi) hz = s->bd->home;
  s->st = s->bd->st;
  s->si = s->bd->si;
  s->md = s->bd->am ? MD_AM : MD_FM;
  s->now = api->ms();
  s->t_rest = s->now;
  demod(s);
  window(s, hz);
  p = put(s->ln, "surf ");
  p = put(p, s->bd->name);
  *p++ = ' ';
  p = mhz(p, hz, 3);
  *p++ = ' ';
  say_end(s, stepn(p, s->ch));
  api->fill(0, 0, 128, SCR_H, BG);
  s->t_flush = api->ms() - FLUSH_MS;
  for (;;) {
    s->now = api->ms();
    if (api->poll()) break;
    pm_fall(s);
    k = s->qk ? s->qk : api->key();
    s->qk = 0;
    if (k) {
      on_key(s, k);
      s->now = api->ms();
      draw(s);
    }
    if (s->hold) hold_step(s);
    else if (s->check) check_bar(s);
    else if (s->parked) {
      /* +W: the scan goes on, a bin at a time, between WF_LISTEN_MS listens on the middle;
         every bin's retune hushes the speaker (read_hz), the listen opens it again */
      if (s->wf && !s->tuned) s->t_lis = s->now;
      if (s->wf && s->tuned && s->now - s->t_lis >= WF_LISTEN_MS) {
        sweep_step(s);
        s->check = 0;                       /* (back to the middle next: park_step retunes it) */
      } else {
        park_step(s);
      }
    }
    else sweep_step(s);
#if UV21_HIST
    if (s->nbins != s->hsw && s->now - s->t_col >= COL_MS) hist_push(s);   /* (port 20: any bin read) */
#endif
    s->now = api->ms();
    if (s->audio != s->saud || s->cen != s->dcen) {   /* the level is due once it settles */
      s->saud = s->audio;
      s->dcen = s->cen;
      s->dpend = 1;
      s->t_dq = s->now;
    }
    if (s->now - s->t_wake >= (s->parked || s->hold ? WAKE_PARK_MS : WAKE_MS)) wake_look(s);
    if (s->now - s->t_flush >= FLUSH_MS || (s->dpend && s->now - s->t_dq >= DBM_SETTLE_MS)) draw(s);
  }
  api->fd_write(0x47, (uint16_t)s->r47);
  api->fd_write(0x13, (uint16_t)s->r13);
  api->fd_write(0x73, (uint16_t)s->r73);
  api->fd_write(0x7E, (uint16_t)s->r7e);
  api->fd_write(0x43, (uint16_t)s->r43);
  if (s->zif) api->fd_write(0x3D, (uint16_t)s->r3d);
  if (s->mon) squelch(s, 0);
  api->speaker(0);
  p = put(s->ln, "end sw=");
  say_end(s, fix(p, (uint32_t)s->sweeps, 0));
  return s->cen;
}
