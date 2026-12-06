/* surf2: band surfing on the RT-950 Pro, the UV-21's way. Receive only.

   The screen and the keys are the UV-21's SURF (radios/uv21/surf/uv21_surf.c; Jeff, 2026-11-29:
   "most like the UV-21 port because of the screen orientation and the fact that it can perform
   continuous band scan"), on the RT-950's tall 240 x 320 colour screen: frequency runs down the
   screen with the highest at the top, 63 bins of 4 rows each on the K6's log "lens" scale, the
   listening frequency always the middle bin. Each bin's bar grows to the right from an axis,
   with the log-paper ticks and the edges' labels left of it, coloured by its level over the
   floor (the UV-21's heat colours); right of the bars, past a divider, the history strip carries
   those colours across, one column a pass, the newest at the left; a caret right of a bar marks
   a peak heard lately and falls back toward the axis with time. The SURF is the radio's main
   screen: the image boots into it (port/surf2-image.patch).

   Each of the RT-950's two BK4829s owns its bands, with its own receive path: chip 0 (PE8) the
   VHF chip, 64-300 MHz (path PB0), chip 1 (PE15) the UHF chip, 300 MHz up (path PE12), and HF
   below 64 MHz through the band relay, which SURF leaves alone. (FerriteFW's board description,
   as facts, and stock's relay switch; on the radio, 2026-11-30, a chip 1 sweeping the airband
   read a flat -144 dBm while chip 0 heard.) So in every SURF band one chip does it all, the
   UV-21's way, with the UV-21's one-receiver state machine (listen first, sweep while the
   middle's channel is quiet, park and play on a signal, hush on every retune; port 20's * modes
   SQL-W, SQL+W, MON-W, MON+W; fast passes and the history strip):

   - The receiving chip is the middle's owner (rc_set). When the middle crosses 300 MHz (a band,
     CUSTOM, TUNE) the old chip goes back to standby with its audio path as the firmware had it,
     and the new one takes the demodulator, the squelch and chip 0's AF output level.
   - A read on the other side of the split (a CUSTOM bin across it, or the CW wake on 440.850
     from 2 m) goes to the other chip, which doesn't disturb the receiving one: the wake looks
     from VHF are free, and go on in hold and while a station plays.
   - The gain keys set both chips. PTT (keys 'P' and 'p' from the glue) mutes and stops
     everything until release; SURF itself never transmits.

   Keys (the UV-21's where the RT-950 has the same key; the glue maps them, port/jm_glue.c):
     UP / DOWN        the listening frequency one channel up / down (held: repeats)
     top side key     jump to the next caret above (a higher frequency)
     bottom side key  jump to the next caret below
     V/M              next band: 2m, 1.25m, 70cm, GMRS, MAR/WX, AIR, CUSTOM (the UV-21's middle
                      side key; the RT-950 has two); held: CUSTOM centred on the middle's
                      frequency, as wide as the band was (16 MHz at most)
     ABC              how fast the carets fall (the UV-21's A/B)
     #                next channel step; held: TUNE, type one frequency ('*' the point, # or OK
                      ends it: 446# is 446.000), CUSTOM centred on it
     1 / 3            zoom in / out; 4 the demodulator (FM, DSB, AM, CW: DSB 700 Hz under the
                      middle with the squelch open; off FM a parked listen uses AM FIX, the gain
                      from the level, and DSB and CW the narrow filter); 5 the band's centre
     #                (off FM the steps include 50, 100 and 500 Hz)
     7 / 9 / 8        fixed gain down / up, the receivers' own AGC (both chips)
     *                monitor: chip 0's squelch held open (the sweep goes on: "SQL" / "MON")
     0                hold: the sweep stops, the carets and the strip stay put; chip 0 listens
                      with the squelch as usual, the side keys still jump
     OK               say the bar's frequency and level on the serial line; held: the CW wake
                      listens on the middle's frequency
     Back             leaves TUNE; outside it, leaves SURF for the base firmware

   Everything else (the scale, the caret rules Jeff signed off on 2026-11-12, the jumps, TUNE and
   CUSTOM) is the K6's and the UV-21's own code, shared through c/common/surf_core.inc (MIT).

   Not known until the radio is on the bench (each is a constant here, see radios/rt950/README.md):
   how long a BK4829 RSSI read takes to settle after a tune (SETTLE_US, set over the cable for
   now; CHECK_US) and REG_67's dBm offset (the glue's, RT_RSSI_OFS).

   Lines (api->say): "surf2 70cm 440.850 25k", "sel 441.2000 -71 -127" (OK: the middle, its dBm,
   the floor), "user 438.000 454.000" (TUNE entered), "mode MON-W", "wake 440.8500 -61 -114",
   "end sw=N", and on a timer "bat 7.4 V" (every 10 s, "V LOW" once the firmware counts the pack
   low; the voltage is on the title too, red when low) and "diag 162.4750 -98 chip 0 -131 -60
   412" (every 2 s: the middle, the receiving chip's level and number, the lowest and highest
   reads since the last line and how many), "scope ..." + "sc NN ..." every 5 s (every bar's
   level, see scope()); "reg ..." (both chips' registers) at the start. Keys can come over the
   cable too (the glue's "k<c>" lines), and two are only there: 'R' dumps the registers again,
   'S' the band scope now.
   SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include "rt_api.h"
#include "surf2.h"

#ifndef SURF2_WAKE_HZ
#define SURF2_WAKE_HZ 440850000u   /* the CW wake's frequency (the UV-21's and the K6's) */
#endif
#define SPLIT_HZ 300000000u     /* chip 0 below, chip 1 from here up (each owns its bands) */
#define FLUSH_MS 200            /* a frame this often */
#define IDLE_US 2000            /* a loop with nothing to read (PTT) waits this long */
#define CHK_MS 70               /* the UV-21's: the middle is checked this often between bins */
#define PARK_US 20000
/* a sweep read after its tune, us: surf_core's 3 ms (the BK4819's) until the radio says
   otherwise. At 3 ms the bars sat 17-22 dB under the settled middle at the same frequency on
   both chips (2026-11-30); stock's own scope waits one 10 ms tick between tune and RSSI
   (FerriteFW's notes on V0.27, as a fact), but 10 ms makes every sweep 3x longer, and a parked
   listen's refresh sweep hushes the speaker ~1 s instead of ~0.3 s. So the bench measures first
   (the glue's "t<chip>" poke) and tries values over the cable ("s<ms>", 1..12) */
uint32_t surf2_settle_us = 3000;
#define SETTLE_US surf2_settle_us
#define REFRESH_MS 5000
#define WAKE_PARK_MS 1500
#define WF_LISTEN_MS 40         /* +W: a listen on the middle this long between two bins of the scan */
#define FULL_MS 5000            /* fast passes: a full sweep starts this often (the UV-21's) */
#define FAST_MIN_MS 1000        /* ... but fast passes for this long after one, however long it took */
#define FAST_WF_MS 3000         /* ... this long with +W and the squelch open */
#define HNF_NONE 0x7FFF         /* hold: the middle's floor not measured yet */
#define WMAX 16                 /* the fast passes' bins at most */
#define COL_MS 250              /* the history strip: a column this often at most */
#define HN 104                  /* the strip's columns (~26 s at COL_MS) */
#define WAKE_MS 500
#define WAKE_REST_MS 60000
#define WAKE_DB 20
#define WAKE_ABS (-60)
#define WAKE_FLOOR_MIN (-135)   /* (a read under it is a glitch, not a floor) */
#define DBM_SETTLE_MS 100       /* the level is shown this long after the squelch or the middle moves */
#define BAT_MS 10000            /* the battery: read this often, on the title and on serial */
#define DIAG_MS 2000            /* a "diag" line this often: the levels read (bench checks) */
#define SCOPE_MS 5000           /* the band scope on serial this often ("scope" + "sc" lines) */
#define ROWS 1                  /* (sf_t's K6 bitmap: not used here) */
#define NK 1                    /* (sf_t's repeater table: not used here yet) */
#define SF_API rt_api_t
#ifndef SURF_USER_LO
#define SURF_USER_LO 470000000u /* CUSTOM until TUNE sets one: the UHF TV band, as the K6's */
#endif
#ifndef SURF_USER_HI
#define SURF_USER_HI 608000000u
#endif
#define USER_MIN 64000000u      /* below 64 MHz is chip 1's HF path through the band relay: not used */
#define USER_MAX 630000000u
#define ED_LEN 7
#define SF_EXTRA                                                                          \
  uint32_t swhz;                /* the last frequency read */                             \
  uint8_t rc;                   /* the receiving chip: the middle's owner (2 before the first) */ \
  uint8_t nb;                   /* its filter narrowed (a parked DSB / CW listen): rf_tune keeps it */ \
  uint16_t cr[2][7];            /* each chip's CR_REGS as the firmware had them */          \
  int16_t hr[4];                /* hold: the last 4 reads on the middle */                  \
  uint8_t hi;                   /* ... the next one goes here */                            \
  uint8_t wf;                   /* +W: the waterfall goes on while the squelch is open */   \
  uint32_t t_lis;               /* +W: this listen on the middle began */                   \
  int hnf;                      /* ... hold: the middle's own noise floor, 1/16 dB (HNF_NONE) */ \
  uint8_t ptt;                                                                          \
  band_t ub;                    /* CUSTOM */                                              \
  uint8_t ed, en[2];            /* TUNE (3) while typing; the typed lengths */            \
  char eb[2][ED_LEN + 1];       /* the typing */                                          \
  char tb[ED_LEN + 2];          /* it with the cursor, for the view */                   \
  /* the CW wake */                                                                       \
  uint32_t wake_hz, t_wake, t_rest;                                                       \
  int wfl;                      /* the wake frequency's floor (999 none) */                \
  uint8_t whist, wseen;         /* the last looks (1 a hit, newest bit 0); a wake heard */ \
  /* the fast passes (the UV-21's port 19) */                                             \
  uint8_t wl[WMAX], wn, wk, fast, wsi;                                                    \
  const void *wbd;                                                                        \
  uint32_t wcen, t_fs, t_fe;                                                              \
  int fpass, nbins;             /* fast passes done; bins read, all told */               \
  /* the history strip (the UV-21's port 18): HN columns of NV nibbles */                 \
  uint8_t hring[(HN * 63 + 1) / 2];                                                       \
  uint8_t hhead, hdirty, hsi;                                                             \
  const void *hbd;                                                                        \
  uint32_t hcen, t_col;         /* the middle last drawn for; the newest column's time */  \
  uint32_t hc[HN];              /* each column's own middle (as the UV-21's, 2026-12-04) */ \
  int hsw, ncols;                                                                         \
  /* the screen as drawn */                                                               \
  uint8_t sl[63], scx[63], scol[63];                                                      \
  uint32_t scen, dcen, t_dq;                                                              \
  uint8_t ssi, sdirty, saud, dpend;                                                       \
  int sdbm;                                                                               \
  char st0[32], st1[12], st2[32], st3[16];                                                \
  /* the battery and the bench's diag line */                                             \
  int bmv, clo, chi, cn;                                                                  \
  uint8_t blow;                                                                           \
  uint32_t t_bat, t_diag, t_scope;
#define SF_CUSTOM               /* the core's TUNE and CUSTOM (the UV-21's rules, Jeff 2026-11-24) */
#define SF_ED_CHANGED(s) if (!(s)->ed) (s)->sdirty = 1   /* (TUNE drew over the screen: all again) */
#include "../../../c/common/surf_core.inc"
/* (the core's span name: the view carries it for the sim; the labels on screen are absolute) */

/* the bands: the K6's, which each sit on one side of the front end's 300 MHz split */
static const band_t BANDS[] = {
    {144000000u, 148000000u, 146000000u, ST_10K, 2, 0, "2m"},
    {222000000u, 225000000u, 223500000u, ST_10K, 2, 0, "1.25m"},
    {430000000u, 450000000u, 440000000u, ST_25K, 3, 0, "70cm"},
    {462550000u, 467725000u, 465137500u, ST_12K5, 4, 0, "GMRS"},
    {156000000u, 162550000u, 162475000u, ST_25K, 3, 0, "MAR/WX"},
    {118000000u, 137000000u, 127500000u, ST_25K, 3, 1, "AIR"}};
#define NBANDS 6

/* the battery (rt_api_t level 4): on the title, in red when the firmware counts it low, and on
   serial ("bat 7.4 V" or "bat 6.9 V LOW") */
static void battery(sf_t *s) {
  const rt_api_t *api = s->api;
  int low = 0;
  char *p;
  s->t_bat = s->now;
  if (api->level < 4 || !api->batt_mv) return;
  s->bmv = api->batt_mv(&low);
  if (s->blow != (low != 0)) s->st0[0] = 0;   /* (the title again, in its new colour) */
  s->blow = (uint8_t)(low != 0);
  p = fix(put(s->ln, "bat "), (uint32_t)(s->bmv > 0 ? s->bmv : 0) / 100u, 1);
  say_end(s, put(p, s->blow ? " V LOW" : " V"));
}

static const char HEX[] = "0123456789abcdef";
static char *hex(char *p, uint32_t v, int n) {
  while (n--) *p++ = HEX[(v >> (4 * n)) & 15];
  return p;
}

/* the band scope as data, for the bench (a screenshot's worth of numbers): "scope <bin 0 MHz>
   <bin 62 MHz> <sweeps>", then "sc NN" lines of 12 bins each, bin NN first (bin 0 the lowest
   frequency), each two hex digits of the bar's level, dBm + 174 (00 unknown) */
static void scope(sf_t *s) {
  char *p;
  int i, j;
  s->t_scope = s->now;
  p = mhz(put(s->ln, "scope "), bin_hz(s, 0), 4);
  p = mhz(put(p, " "), bin_hz(s, NV - 1), 4);
  say_end(s, sint(put(p, " "), s->sweeps));
  for (i = 0; i < NV; i += 12) {
    p = hex(put(s->ln, "sc "), (uint32_t)i, 2);
    *p++ = ' ';
    for (j = i; j < i + 12 && j < NV; j++) p = hex(p, s->lvl[j], 2);
    say_end(s, p);
  }
}

/* both chips' gain, front end and state registers: "reg C RR=VVVV RR=VVVV RR=VVVV" */
static const uint8_t DUMP_REGS[] = {0x30, 0x37, 0x3E, 0x3F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x7E,
                                    0x49, 0x48, 0x47, 0x43, 0x67};
static void regs(sf_t *s) {
  const rt_api_t *api = s->api;
  char *p = s->ln;
  unsigned c, i;
  for (c = 0; c < 2; c++)
    for (i = 0; i < sizeof DUMP_REGS; i++) {
      if (i % 3 == 0) p = hex(put(s->ln, "reg "), c, 1);
      p = hex(put(hex(put(p, " "), DUMP_REGS[i], 2), "="), api->rf_read((int)c, DUMP_REGS[i]), 4);
      if (i % 3 == 2 || i + 1 == sizeof DUMP_REGS) say_end(s, p);
    }
}

/* the bench's line: the middle, the receiving chip's level there, and the lowest and highest
   reads since the last line on whichever chip read them, and how many ("diag 162.4750 -98 chip 0
   -131 -60 412") */
static void diag(sf_t *s) {
  char *p;
  s->t_diag = s->now;
  p = mhz(put(s->ln, "diag "), s->cen, 4);
  p = sint(put(p, " "), s->sel_dbm);
  p = sint(put(p, " chip "), s->rc);
  if (s->cn) p = sint(put(sint(put(sint(put(p, " "), s->clo), " "), s->chi), " "), s->cn);
  else p = put(p, " none");
  say_end(s, p);
  s->cn = 0;
}

/* ---- the chips: each owns its bands ---- */

/* the chip that hears hz: chip 0 below SPLIT_HZ (its VHF path, PB0), chip 1 from it up (its UHF
   path, PE12); the glue switches the chip's own path on as it tunes it */
static int owner(uint32_t hz) { return hz >= SPLIT_HZ; }

/* the receiving chip's registers as the firmware had them, to put back */
#define CR47 0
#define CR48 1
#define CR73 2
#define CR3D 3
#define CR13 4
#define CR7E 5
#define CR43 6
#define NCR 7
static const uint8_t CR_REGS[NCR] = {0x47, 0x48, 0x73, 0x3D, 0x13, 0x7E, 0x43};

static void kp_peek(sf_t *s) {
  if (!s->qk) {
    int k = s->api->key();
    if (k) s->qk = (uint8_t)k;
  }
}

/* the receiving chip's speaker path shut while it reads elsewhere (the UV-21's hush) */
static void hush(sf_t *s, int on) {
  if (!s->audio || on == s->hush) return;
  s->hush = (uint8_t)on;
  s->api->rf_write(s->rc, 0x47, on ? AF_MUTE : s->af);
  s->api->speaker(!on);
}

/* the level at hz, us after its tune, on the chip that owns hz; a key pressed meanwhile is kept
   (s->qk), so a long sweep doesn't lose it. On the receiving chip that hushes the speaker first;
   on the other chip (a bin or a wake look across the split) it is a free look and the receiving
   chip stays where it is; the other chip goes back to standby (REG_30 0, its receive path off)
   right after, so only one chip ever receives, as the stock firmware's relay switch has it
   (one path select at a time): left on at 440.850 after a wake look, chip 1 ran beside chip 0
   and chip 0's settled level sat at -72 dBm on 2 m and the airband (2026-11-30, image 3aab14c9),
   where chip 1 alone on 70 cm read a -119 floor */
static void am_gain(sf_t *s, int g);

/* the receiving chip's filter wide again, as the firmware had it (rf_tune leaves REG_43 alone) */
static void wide(sf_t *s) {
  if (s->nb) s->api->rf_write(s->rc, 0x43, s->cr[0][CR43]);
  s->nb = 0;
}

static int read_hz(sf_t *s, uint32_t hz, uint32_t us) {
  const rt_api_t *api = s->api;
  int c = owner(hz), d;
  if (c == s->rc) {
    hush(s, 1);
    wide(s);                            /* (the sweep reads wide, with the AGC) */
    if (s->ax) am_gain(s, 0);
    hz = LO_HZ(s, hz);                  /* (CW: CW_HZ under) */
  }
  api->rf_tune(c, hz);
  s->swhz = hz;
  api->delay_us(us);
  kp_peek(s);
  d = api->rf_dbm(c);
  if (c != s->rc) api->rf_off(c);
  if (!s->cn || d < s->clo) s->clo = d;
  if (!s->cn || d > s->chi) s->chi = d;
  s->cn++;
  return d;
}

static int dbm(sf_t *s) { return s->api->rf_dbm(s->rc); }

static void audio(sf_t *s, int on) {
  if (on == s->audio && !s->hush) return;
  s->audio = (uint8_t)on;
  s->hush = 0;
  s->api->rf_write(s->rc, 0x47, on ? s->af : AF_MUTE);
  s->api->speaker(on);
}

/* the demodulator, on the receiving chip (AM: AF 7 and the AFC off; DSB: AF 5 at the zero IF,
   REG_3D 0; FM: REG_73 as the firmware had it), as the K6's demod */
static void demod(sf_t *s) {
  const rt_api_t *api = s->api;
  int md = s->md, c = s->rc;
  s->af = (uint16_t)(md == MD_AM ? AF_AM : MD_ZIF(md) ? AF_DSB : AF_FM);
  if (MD_ZIF(md) || s->zif) {
    s->zif = 1;
    api->rf_write(c, 0x3D, (uint16_t)(MD_ZIF(md) ? 0 : s->cr[c][CR3D]));
  }
  api->rf_write(c, 0x73, (uint16_t)((s->cr[c][CR73] & ~0x10u) | (md != MD_FM ? 0x10u : 0)));
  if (s->audio && !s->hush) api->rf_write(c, 0x47, s->af);
}

/* monitor: the receiving chip's own squelch open all the way, or put back */
static void squelch(sf_t *s, int on) {
  const rt_api_t *api = s->api;
  int k, c = s->rc;
  if (on)
    for (k = 0; k < 4; k++) s->sq[k] = api->rf_read(c, SQ_REGS[k]);
  api->rf_write(c, 0x4D, on ? (uint16_t)((s->sq[0] & 0xFF00u) | 0xFFu) : s->sq[0]);
  api->rf_write(c, 0x4E, on ? (uint16_t)((s->sq[1] & 0xFF00u) | 0xFFu) : s->sq[1]);
  api->rf_write(c, 0x4F, on ? 0x7F7Fu : s->sq[2]);
  api->rf_write(c, 0x78, on ? 0x0000u : s->sq[3]);
}

/* the gain on both chips (a bin across the split reads on the other): the AGC as the firmware
   had it (gx 0), or fixed at GAINS[gx - 1] */
static void gain(sf_t *s) {
  const rt_api_t *api = s->api;
  char *p = put(s->msg, "gain ");
  int c;
  s->ax = 0;                            /* (AM FIX's gain is overwritten here) */
  for (c = 0; c < 2; c++) {
    uint32_t r13 = s->cr[c][CR13], r7e = s->cr[c][CR7E];
    api->rf_write(c, 0x13, (uint16_t)(s->gx ? GAINS[s->gx - 1] : r13));
    api->rf_write(c, 0x7E, (uint16_t)(s->gx ? (r7e & 0x0FFFu) | 0xB000u : r7e));
  }
  if (s->gx) p = put(sint(p, GAIN_DB[s->gx - 1]), " dB");
  else p = put(p, "auto");
  *p = 0;
  s->t_msg = s->now + MSG_MS;
}

/* AM FIX's gain g on the receiving chip: fixed at GAINS[g - 1], or its AGC as the firmware had
   it (0) */
static void am_gain(sf_t *s, int g) {
  const rt_api_t *api = s->api;
  int c = s->rc;
  s->ax = (uint8_t)g;
  api->rf_write(c, 0x13, (uint16_t)(g ? GAINS[g - 1] : s->cr[c][CR13]));
  api->rf_write(c, 0x7E, (uint16_t)(g ? (s->cr[c][CR7E] & 0x0FFFu) | 0xB000u : s->cr[c][CR7E]));
}

/* the receiving chip for the middle: when the middle crosses the split, the old chip's audio
   path goes back as the firmware had it (chip 1's is off the shared audio bus, REG_47 / 48 0)
   and it goes to standby; the new one takes chip 0's AF output level (REG_48), the demodulator
   and monitor's squelch. Only the receiving chip ever opens the speaker */
static void rc_set(sf_t *s) {
  const rt_api_t *api = s->api;
  int c = owner(s->cen), o = s->rc;
  if (c == o) return;
  if (o <= 1) {
    audio(s, 0);
    wide(s);                            /* (the old chip's filter and gain back first) */
    if (s->ax) am_gain(s, 0);
    if (s->mon) squelch(s, 0);
    api->rf_write(o, 0x47, o ? s->cr[1][CR47] : AF_MUTE);   /* (chip 0 put back at EXIT) */
    if (o) api->rf_write(1, 0x48, s->cr[1][CR48]);
    if (s->zif) api->rf_write(o, 0x3D, s->cr[o][CR3D]);
    api->rf_write(o, 0x73, s->cr[o][CR73]);
    api->rf_off(o);
  }
  else {                                /* (the start: the other chip off the speaker, as above) */
    api->rf_write(!c, 0x47, c ? AF_MUTE : s->cr[1][CR47]);
    if (!c) api->rf_write(1, 0x48, s->cr[1][CR48]);
  }
  s->rc = (uint8_t)c;
  s->audio = 1;
  s->hush = 0;
  audio(s, 0);
  api->rf_write(c, 0x48, s->cr[0][CR48]);
  demod(s);
  if (s->mon) squelch(s, 1);
}

/* ---- listening and sweeping with one receiver (the UV-21's, the K6 module's) ---- */

static void moved(sf_t *s) {
  rc_set(s);
  s->tuned = 0;
  s->hnf = HNF_NONE;
  if (!s->mon) {
    audio(s, 0);
    s->parked = 0;
    s->check = 1;
  }
}

/* the CW wake: one settled look at wake_hz (see the top). Across the split it's the other
   chip's look, which doesn't touch the receiving chip, so it goes on in hold and while a
   station plays too */
static void wake_look(sf_t *s) {
  uint32_t hz = s->wake_hz;
  int d, hit, other = owner(hz) != s->rc;
  s->t_wake = s->now;
  if (!hz || s->ptt || (int32_t)(s->now - s->t_rest) < 0) return;
  if (hz == s->cen && (s->parked || s->hold) && s->tuned) {
    d = s->sel_dbm;                      /* (listening on it: those reads are the look) */
  } else if (s->hold && !other) {
    return;                              /* hold: no retunes at all (port 16) */
  } else {
    d = read_hz(s, hz, CHECK_US);
    if (!other) s->tuned = 0;            /* (the next park or sweep read tunes back) */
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

/* fast passes (the UV-21's port 19): after a full sweep, the bins worth watching (the peaks it
   found, the carets' bins and the middle, WMAX at most, loudest first) are swept again and
   again, each pass a column of the history strip, until FULL_MS after that sweep began (and
   FAST_MIN_MS after it ended), then the next full sweep. The carets, the floor and the peaks'
   memory still come from full sweeps only. A move (the middle, the span, the band) ends them */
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

static void sweep_step(sf_t *s) {
  if (fast_step(s)) return;
  if (!s->next) s->t_fs = s->now;          /* (a full sweep begins) */
  if (bin_hz(s, s->next)) {
    sweep_bin(s, s->next);
    s->tuned = 0;
    s->nbins++;
  }
  if (++s->next >= NV) {
    s->next = 0;
    sweep_done(s);
    if (s->now - s->t_sfl >= SFL_MS) measure_sfl(s);
    watch(s);
  }
  if (s->api->ms() - s->t_chk >= CHK_MS) s->check = 1;
}

/* a listen on the middle: tuned there (DSB and CW: then the narrow filter), or the next read;
   off FM its level through AM FIX (the UV-21's) */
static int listen(sf_t *s) {
  int d;
  if (!s->tuned) {
    d = read_at(s, C, CHECK_US);
    s->tuned = 1;
    hush(s, 0);
    if (MD_ZIF(s->md)) s->api->rf_write(s->rc, 0x43, BW_NARROWER), s->nb = 1;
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

/* hold (the UV-21's, Jeff 2026-11-24): no sweeps and no wake looks on the receiving chip, the
   carets stay where they are; SURF listens on the middle with its own squelch (the mean of the
   last 4 reads against the middle's noise floor), or open with monitor too */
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

/* PTT (the glue's 'P' / 'p'): the receiving chip's audio off and nothing tuned until release */
static void ptt(sf_t *s, int on) {
  if (on == s->ptt) return;
  s->ptt = (uint8_t)on;
  if (on) {
    audio(s, 0);
    s->api->rf_off(s->rc);
  } else {
    moved(s);
  }
}

/* CUSTOM on lo .. hi: the middle on its centre, the smallest span that shows it all, 25 kHz
   steps, AM if it is all airband (the K6's) */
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
  put(u->name, "CUSTOM")[0] = 0;
}

static void on_key(sf_t *s, int k) {
  if (s->ed) {                          /* TUNE: '*' the point, # enters, DOWN deletes, EXIT quits */
    ed_key(s, k);
    return;
  }
  switch (k) {
  case 'R': regs(s); break;              /* (only from the cable: the bench's dumps) */
  case 'S': scope(s); break;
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
  case 'N':                             /* the next band; CUSTOM after the last, then the first */
    band(s, s->bd == &s->ub ? BANDS : s->bd + 1 == BANDS + NBANDS ? &s->ub : s->bd + 1);
    break;
  case 'N' | RT_LONG:                   /* V/M held: CUSTOM centred here (the UV-21's middle side key) */
    centre_custom(s, s->cen);
    break;
  case 'M' | RT_LONG:                   /* OK held: the wake listens here now */
    s->wake_hz = s->cen;
    s->wfl = 999;
    s->whist = 0;
    s->wseen = 0;
    s->t_rest = s->now;
    mhz(put(s->msg, "wake "), s->cen, cdec(s))[0] = 0;
    s->t_msg = s->now + MSG_MS;
    break;
  case '#' | RT_LONG: ed_start(s, 3); break;   /* TUNE: CUSTOM centred on what's typed */
  case '#': step_key(s); break;          /* the next step (under 1 kHz off FM only) */
  case '7':
  case '9':
    if (!s->gx) s->gx = k == '7' ? 2 : 1;
    else if (k == '7' ? s->gx < NGAINS : s->gx > 1) s->gx = (uint8_t)(s->gx + (k == '7' ? 1 : -1));
    /* fall through */
  case '8':
    if (k == '8') s->gx = 0;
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
  case '*': {                           /* SQL-W, SQL+W, MON-W, MON+W, in turn (the UV-21's port 20) */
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
  case 'P': ptt(s, 1); break;
  case 'p': ptt(s, 0); break;
  }
}

/* ---- the history strip (the UV-21's port 18) ----
   Right of the bars, past a divider: one pixel column a pass (a full sweep or a fast one, at most
   one every COL_MS), the newest at the left edge and older ones pushed right, HN of them; each
   bin's rows coloured by its level over the floor (HEAT). The levels live in RAM, a nibble each
   (hring), each column as it was read with the middle it was read on (hc), and the strip is
   redrawn from them, a column at a time, after each column. Each row shows the loudest of the
   column's bins whose range overlaps the row's on the scale on screen now, so a trail stays on
   its frequency; rows tuned into view show as none yet. A new span or band starts the strip
   over. Hold stops the sweeps, and so the strip. (Until 2026-12-04 each move remapped the
   columns in RAM, and the roundings added up on the lens's uneven bins: the UV-21's drift, Jeff
   2026-12-04, radios/uv21/surf/uv21_surf.c.) */
#define HUNK 15
static const uint16_t HEAT[16] = {     /* the floor's navy, blue, green, yellow, orange, white */
  0x0065, 0x00E9, 0x016D, 0x0231, 0x036F, 0x04AD, 0x05EB, 0x3E48,
  0x8645, 0xCE42, 0xFDE0, 0xFCE2, 0xFBE4, 0xFDB1, 0xFFFF,
  0x0841,                                 /* (none yet: near black) */
};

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

/* bin i's level over the floor in 3 dB steps, 0-14 (HUNK none): its bar's colour and its
   history's (the UV-21's, Jeff 2026-11-24) */
static int heat_q(sf_t *s, int i) {
  int v = s->lvl[i], q;
  if (!bin_hz(s, i) || !v || !s->qfl) return HUNK;
  q = v > s->qfl ? (v - s->qfl) / 3 : 0;
  return q > 14 ? 14 : q;
}

/* the bars' colours become the newest column */
static void hist_push(sf_t *s) {
  int i;
  s->hsw = s->nbins;
  s->t_col = s->now;
  s->ncols++;
  hist_sync(s);
  s->hhead = (uint8_t)(s->hhead + 1 == HN ? 0 : s->hhead + 1);
  s->hc[s->hhead] = s->cen;
  for (i = 0; i < NV; i++) hset(s, s->hhead * NV + i, heat_q(s, i));
  s->hdirty = 1;
}

/* ---- the screen: 240 x 320, portrait ---- */
#define SW 240
#define SH 320
#define RH 4                    /* rows a bin */
#define BH 3                    /* a bar's and a caret's rows (one left blank between bins) */
#define TITLE_H 12              /* the title bar: one line of the 8x8 font */
#define FREQ_Y 15               /* the listening frequency, 16 x 16, and its level */
#define BY 36                   /* the top bin's first row: bin NV-1 (the highest) */
#define BINY(i) (BY + RH * (NV - 1 - (i)))
#define LX 0                    /* the edges' labels, 8x8, 6 characters */
#define TX0 50                  /* the ticks: x 50-55 (major), 53-55 (minor) */
#define AXX 56                  /* the axis line */
#define BX 57                   /* the bars start here */
#define BW 76                   /* and reach BX + BW at most */
#define BEND 134                /* the bars' area ends before this column: the divider */
#define HX 136                  /* the history strip: HN columns from here, newest at the left */
#define CW 4                    /* a caret: 4 x BH */
#define HINT_Y 292              /* TUNE's second hint line */
#define MSG_Y 304               /* the bottom line */
#define DBX 156                 /* the level, right of the frequency on its line */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define BG RGB(0, 0, 0)
#define TBG RGB(16, 48, 96)
#define FG RGB(255, 255, 255)
#define DIM RGB(104, 104, 104)
#define MID RGB(255, 200, 0)
#define LIVE RGB(255, 120, 40)
#define RED RGB(255, 40, 40)
#define CYAN RGB(110, 220, 255)
#define DIV RGB(40, 40, 40)

/* the strip, a column (one window, RH x NV tall) at a time; the divider with it after a full redraw */
static void hist_draw(sf_t *s) {
  const rt_api_t *api = s->api;
  uint8_t v[NV];
  uint16_t px[RH];
  int i, c, k, r;
  hist_sync(s);
  if (s->sdirty) api->fill(BEND, BY, 1, RH * NV, DIV);
  if (s->hcen != s->cen) s->hcen = s->cen, s->hdirty = 1;
  if (!s->hdirty && !s->sdirty) return;
  s->hdirty = 0;
  for (c = 0; c < HN; c++) {
    k = s->hhead - c;
    if (k < 0) k += HN;
    hist_col(s, k, v);
    api->px_begin(HX + c, BY, 1, RH * NV);
    for (i = NV - 1; i >= 0; i--) {
      for (r = 0; r < RH; r++) px[r] = HEAT[v[i]];
      api->px_put(px, RH);
    }
    api->px_end();
  }
}

/* bin i's bar length, 1..BW px: BW / 80 px per quick dB over the window's floor */
static int bar_len(sf_t *s, int i) {
  int v = s->lvl[i], h = s->qfl && v > s->qfl ? ((v - s->qfl) * BW) / 80 : 0;
  if (h < 1) h = 1;
  if (h > BW) h = BW;
  return h;
}

static int streq(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return *a == *b;
}

/* a text line, drawn only when it changed: clear its strip (x - 2 to x - 2 + w), then the text,
   centred in it */
static void line(sf_t *s, char *drawn, const char *t, int x, int y, int w, int h, uint16_t fg, uint16_t bg,
                 int font) {
  if (!s->sdirty && streq(drawn, t)) return;
  put(drawn, t)[0] = 0;
  s->api->fill(x - 2, y, w, h, bg);
  s->api->text(x, y + (h - 8 * (font + 1)) / 2, t, fg, bg, font);
}

/* an edge label: hz in MHz, rounded, to 0.1 MHz on spans of +-2.5 MHz and up, else 0.01 (a
   trailing 0 dropped) */
static void edge_mhz(char *t, uint32_t hz, uint32_t span) {
  uint32_t d = span >= 2500000u ? 100000u : 10000u;
  char *e = fix(t, udiv(hz + d / 2, d), d == 100000u ? 1 : 2);
  if (d == 10000u && e[-1] == '0') e--;       /* 440.50 -> 440.5 */
  *e = 0;
}

/* the axis, its ticks and the labels: when the middle or the span moved */
static void axis(sf_t *s) {
  const rt_api_t *api = s->api;
  char t[12];
  int i, j;
  if (!s->sdirty && s->scen == s->cen && s->ssi == s->si) return;
  s->scen = s->cen;
  s->ssi = s->si;
  api->fill(LX, BY - 4, AXX - LX, RH * NV + 8, BG);
  for (i = 0; i < NV; i++)               /* the axis line beside each bin in the band */
    api->fill(AXX, BINY(i), 1, RH, bin_hz(s, i) ? DIM : BG);
  for (i = 0; i < (int)(sizeof TICKS / 2); i++) {
    uint32_t o = 1000u * TICKS[i];
    int e2, big = TICKS[i] == 20 || TICKS[i] == 100 || TICKS[i] == 1000 || TICKS[i] == 10000;
    if (o > U_HZ * SPANS[s->si]) break;
    for (e2 = -1; e2 <= 1; e2 += 2) {
      j = bin_of(s, e2 < 0 ? s->cen - o : s->cen + o);
      if (j < 0) continue;
      api->fill(big ? TX0 : TX0 + 3, BINY(j) + (e2 > 0 ? 0 : RH - 1), big ? 6 : 3, 1, DIM);
    }
  }
  /* the middle: a pointer in the tick column */
  api->fill(TX0, BINY(C) - 1, 2, RH + 2, MID);
  api->fill(TX0 + 2, BINY(C), 4, RH, MID);
  {
    uint32_t sp = U_HZ * SPANS[s->si];
    edge_mhz(t, s->cen + sp, sp);
    api->text(LX, BINY(NV - 1) - 2, t, DIM, BG, 0);
    if (s->cen > sp) {
      edge_mhz(t, s->cen - sp, sp);
      api->text(LX, BINY(0) - 2, t, DIM, BG, 0);
    }
  }
  api->text(LX, BINY(C + KI) - 2, "+20K", DIM, BG, 0);
  api->text(LX, BINY(C - KI) - 2, "-20K", DIM, BG, 0);
}

static void draw(sf_t *s) {
  const rt_api_t *api = s->api;
  uint8_t *top = s->tmp;
  char *p, t[34];
  int i, k, r;

  /* typing a frequency (long #): TUNE in red on the title, the digits large with the cursor,
     the keys' hint at the bottom (the UV-21's, in two lines: 32 characters are 256 px here) */
  if (s->ed == 3) {
    if (s->sdirty) api->fill(0, 0, SW, SH, BG);
    line(s, s->st0, "TUNE", 4, 0, SW - 2, TITLE_H, RED, TBG, 0);
    p = put(t, s->eb[0]);
    *p++ = '_';
    *p = 0;
    line(s, s->st1, t, 4, FREQ_Y, SW - 2, 18, FG, BG, 1);
    line(s, s->st3, "*-POINT #-ENTER", 4, HINT_Y, SW - 2, 10, DIM, BG, 0);
    line(s, s->st2, (int32_t)(s->t_msg - s->now) > 0 ? s->msg : "DN-DEL EXIT-QUIT", 4, MSG_Y, SW - 2, 10, DIM, BG, 0);
    s->sdirty = 0;                       /* (the rest waits: ed_key repaints it all after) */
    return;
  }
  if (s->sdirty) api->fill(0, TITLE_H, SW, SH - TITLE_H, BG);

  /* the title: the band, its step, MON / HLD, a fixed gain, and the demodulator at the right */
  p = put(t, "SURF ");
  p = put(p, s->bd->name);
  *p++ = ' ';
  p = stepn(p, s->ch);
  if (s->mon) p = put(p, " MON");
  if (s->hold) p = put(p, " HLD");
  if (s->ptt) p = put(p, " TX");
  if (s->gx) p = put(sint(put(p, " G"), GAIN_DB[s->gx - 1]), "");
  else if (s->ax) p = sint(put(p, " A"), GAIN_DB[s->ax - 1]);   /* (AM FIX's gain) */
  if (s->bmv > 0) p = put(fix(put(p, " "), (uint32_t)s->bmv / 100u, 1), "V");
  for (r = 0; MD_NAME[s->md][r]; r++) {}
  if (p > t + 28 - r) p = t + 28 - r;    /* (29 characters across: the right end goes first) */
  while (p < t + 29 - r) *p++ = ' ';
  p = put(p, MD_NAME[s->md]);
  *p = 0;
  line(s, s->st0, t, 4, 0, SW - 2, TITLE_H, s->blow ? RED : FG, TBG, 0);

  /* the listening frequency: redrawn only when it changes */
  p = mhz(t, s->cen, cdec(s));
  *p = 0;
  line(s, s->st1, t, 4, FREQ_Y, DBX - 4, 18, FG, BG, 1);

  /* its level: taken DBM_SETTLE_MS after the squelch opens or closes, or the middle moves, and
     left alone in between (the UV-21's, Jeff 2026-11-24) */
  if (s->dpend && s->now - s->t_dq >= DBM_SETTLE_MS) {
    s->dpend = 0;
    s->sdbm = s->sel_dbm;
  }
  p = sint(t, s->sdbm);
  p = put(p, "dBm");
  if (s->saud) p = put(p, " RX");
  *p = 0;
  line(s, s->st3, t, DBX, FREQ_Y, SW - DBX + 2, 18, s->saud ? LIVE : FG, BG, 0);

  axis(s);

  /* the carets: each bin's highest remembered peak */
  for (i = 0; i < NV; i++) top[i] = 0;
  for (k = 0; k < s->npm; k++) {
    pm_t *e = &s->pm[k];
    int j;
    if (!e->h || e->bad || (j = bin_of(s, e->f)) < 0) continue;
    if (e->h > top[j]) top[j] = e->h;
  }
  /* the bars, each redrawn only when its length, colour or caret changed, and then only the
     pixels that changed (the UV-21's port 17) */
  for (i = 0; i < NV; i++) {
    int y = BINY(i), len = bin_hz(s, i) ? bar_len(s, i) : 0, cx = 0;
    uint8_t col = (uint8_t)(heat_q(s, i) + 1);   /* (the heat colour + 1; HUNK + 1 none) */
    if (col == HUNK + 1) len = 0;                 /* (not read on this scale yet: no bar) */
    if (top[i]) {
      cx = 1 + (int)((uint32_t)top[i] * (BW - CW - 2) / HMAX);
      if (cx < len + 2) cx = len + 2;         /* (it rides on its bar, never inside it) */
      if (cx > BW - CW) cx = BW - CW;
    }
    if (!s->sdirty && s->sl[i] == len && s->scx[i] == cx && s->scol[i] == col) continue;
    {
      int ol = s->sl[i], ocx = s->scx[i];
      uint16_t c = HEAT[(col - 1) & 15];
      if (s->sdirty) {                      /* all of it */
        if (len) api->fill(BX, y, len, BH, c);
        api->fill(BX + len, y, BEND - BX - len, BH, BG);
      } else {
        if (col != s->scol[i]) api->fill(BX, y, len, BH, c);   /* (0 wide: nothing) */
        else if (len > ol) api->fill(BX + ol, y, len - ol, BH, c);
        if (len < ol) api->fill(BX + len, y, ol - len, BH, BG);
        if (ocx && ocx != cx) {             /* the old caret, where the bar doesn't cover it */
          int x0 = ocx > len ? ocx : len;
          api->fill(BX + x0, y, ocx + CW - x0, BH, BG);
        }
      }
      if (cx) api->fill(BX + cx, y, CW, BH, FG);
    }
    s->sl[i] = (uint8_t)len;
    s->scx[i] = (uint8_t)cx;
    s->scol[i] = col;
  }
  hist_draw(s);

  /* the bottom line: a message, WAKE HEARD once a wake was heard, else blank */
  p = t;
  if ((int32_t)(s->t_msg - s->now) > 0) p = put(t, s->msg);
  else if (s->wseen) p = mhz(put(t, "WAKE HEARD  "), s->wake_hz, 3);
  *p = 0;
  for (p = t; *p; p++)
    if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
  line(s, s->st2, t, 4, MSG_Y, SW - 2, 10, s->wseen ? CYAN : DIM, BG, 0);
  s->sdirty = 0;
}

/* the frame for a simulator or a test (api->show; the radio draws above instead) */
static void show(sf_t *s, rt_view_t *v) {
  int i, k;
  v->band = s->bd->name;
  v->mode = MD_NAME[s->md];
  v->msg = (int32_t)(s->t_msg - s->now) > 0 ? s->msg : 0;
  v->tune = 0;
  if (s->ed) {
    put(put(s->tb, s->eb[0]), "_")[0] = 0;
    v->tune = s->tb;
  }
  v->step = s->ch;
  v->cen = s->cen;
  v->span = U_HZ * SPANS[s->si];
  spanx(v->span_txt, v->span)[0] = 0;
  v->sweep_hz = s->swhz;
  v->sweeps = (uint32_t)s->sweeps;
  v->fpass = (uint32_t)s->fpass;
  v->cols = (uint32_t)s->ncols;
  v->wake_hz = s->wake_hz;
  v->wseen = s->wseen;
  v->dbm = s->sel_dbm;
  v->floor_dbm = s->sfl;
  v->chip = s->rc;
  v->gain_db = s->gx ? GAIN_DB[s->gx - 1] : 1;
  v->audio = s->audio;
  v->mon = s->mon;
  v->hold = s->hold;
  v->ptt = s->ptt;
  v->floor_q = s->qfl;
  for (i = 0; i < NV; i++) {
    v->hz[i] = bin_hz(s, i);
    v->lvl[i] = s->lvl[i];
    v->caret[i] = 0;
    v->flags[i] = 0;
  }
  for (k = 0; k < s->npm; k++) {
    pm_t *e = &s->pm[k];
    if (!e->h || e->bad || (i = bin_of(s, e->f)) < 0) continue;
    if (e->h > v->caret[i]) v->caret[i] = e->h;
  }
  s->api->show(v);
}

static void frame(sf_t *s, rt_view_t *v) {
  s->t_flush = s->now;
  draw(s);
  if (s->api->show) show(s, v);
}

uint32_t surf2_ram(void) { return sizeof(sf_t) + sizeof(rt_view_t) + 8u * 16u; }

int surf2_run(const rt_api_t *api, void *ram, uint32_t room, uint32_t hz) {
  sf_t *s = (sf_t *)ram;
  rt_view_t *v;
  uint8_t *z = (uint8_t *)ram;
  uint32_t i;
  int k;
  char *p;
  if (room < surf2_ram()) return -4;
  for (i = 0; i < sizeof(sf_t) + sizeof(rt_view_t); i++) z[i] = 0;
  v = (rt_view_t *)(z + sizeof(sf_t));
  room -= (uint32_t)(sizeof(sf_t) + sizeof(rt_view_t));
  s->api = api;
  s->bmp = s->bm;
  s->fall = 1;
  s->pm = (pm_t *)(z + sizeof(sf_t) + sizeof(rt_view_t));
  s->npm = room >> 3 < NPM ? (int)(room >> 3) : NPM;
  for (k = 0; k < s->npm; k++) s->pm[k].h = 0;
  for (k = 0; k < 2; k++)
    for (i = 0; i < NCR; i++) s->cr[k][i] = api->rf_read(k, CR_REGS[i]);
  api->rf_write(1, 0x43, s->cr[0][CR43]);   /* (chip 1 on chip 0's filter: the firmware sets only chip 0's) */
  s->r47 = s->cr[0][CR47];              /* (the core's copies: chip 0's) */
  s->r13 = s->cr[0][CR13];
  s->r73 = s->cr[0][CR73];
  s->r7e = s->cr[0][CR7E];
  s->r3d = s->cr[0][CR3D];
  s->rc = 2;
  s->af = AF_FM;
  s->wake_hz = SURF2_WAKE_HZ;
  s->wfl = 999;
  s->sdirty = 1;
  user_set(s, SURF_USER_LO, SURF_USER_HI);
  s->bd = &BANDS[2];
  for (i = 0; i < NBANDS; i++)
    if (hz >= BANDS[i].lo && hz <= BANDS[i].hi) s->bd = &BANDS[i];
  s->st = s->bd->st;
  s->si = s->bd->si;
  s->md = s->bd->am ? MD_AM : MD_FM;
  s->now = api->ms();
  s->t_rest = s->now;
  s->cen = hz;
  rc_set(s);                            /* (the middle's chip; the other to standby) */
  api->rf_off(!s->rc);
  window(s, hz);
  p = put(s->ln, "surf2 ");
  p = put(p, s->bd->name);
  *p++ = ' ';
  p = mhz(p, hz, 3);
  *p++ = ' ';
  say_end(s, stepn(p, s->ch));
  battery(s);
  diag(s);
  regs(s);
  api->fill(0, 0, SW, SH, BG);
  s->t_flush = api->ms() - FLUSH_MS;
  for (;;) {
    s->now = api->ms();
    pm_fall(s);
    if (s->qk) k = s->qk, s->qk = 0;
    else k = api->key();
    if (k == 'X' && !s->ed) break;     /* (typing, EXIT drops the typing) */
    if (k) {
      on_key(s, k);
      s->now = api->ms();
      frame(s, v);
    }
    if (s->ptt) api->delay_us(IDLE_US);
    else if (s->hold) hold_step(s);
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
    } else {
      sweep_step(s);
    }
    /* (not while the levels are the old scale's, lent until the first sweep after a move) */
    if (s->nbins != s->hsw && s->now - s->t_col >= COL_MS && !s->stale) hist_push(s);
    s->now = api->ms();
    /* (the receiving chip's looks slower while it plays or holds; the other chip's cost nothing) */
    if (s->now - s->t_wake >= ((s->parked || s->hold) && owner(s->wake_hz) == s->rc ? WAKE_PARK_MS : WAKE_MS))
      wake_look(s);
    if (s->now - s->t_bat >= BAT_MS) battery(s);
    if (s->now - s->t_diag >= DIAG_MS) diag(s);
    if (s->now - s->t_scope >= SCOPE_MS) scope(s);
    if (s->audio != s->saud || s->cen != s->dcen) {   /* the level is due once it settles */
      s->saud = s->audio;
      s->dcen = s->cen;
      s->dpend = 1;
      s->t_dq = s->now;
    }
    if (s->now - s->t_flush >= FLUSH_MS || (s->dpend && s->now - s->t_dq >= DBM_SETTLE_MS)) frame(s, v);
  }
  /* put back both chips and the audio as the firmware had them; chip 0 back on where it
     started (the firmware's listener), chip 1 to standby */
  audio(s, 0);
  if (s->mon) squelch(s, 0);
  for (k = 1; k >= 0; k--)               /* (chip 1 off the audio bus before chip 0 is back on it) */
    for (i = 0; i < NCR; i++)
      if (CR_REGS[i] != 0x3D || s->zif) api->rf_write(k, CR_REGS[i], s->cr[k][i]);
  api->rf_off(1);
  api->speaker(0);
  api->rf_tune(0, hz);
  p = put(s->ln, "end sw=");
  say_end(s, fix(p, (uint32_t)s->sweeps, 0));
  return s->sweeps;
}
