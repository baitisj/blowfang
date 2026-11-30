/* surf2: band surfing with two receivers, on the RT-950 Pro. Receive only.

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

   What the RT-950 has that the UV-21 hasn't is a second BK4829, so the scan never stops (Jeff,
   2026-11-16; docs/rt950-plan.md, "Dual-chip SURF"):

   - Chip 1 (PE15) sweeps, all the time, and never makes audio. It reads every bin of the lens
     scale with the same quick and confirm reads as the K6, and feeds the bars, the carets and
     the history strip. It stays in FM at the normal IF whatever the listener does, so the bars
     keep one scale when key 4 puts the listener in DSB or AM. Between full sweeps it makes the
     UV-21's fast passes (port 19): the peaks, the carets' bins and the bins round the middle,
     again and again until FULL_MS after the full sweep began, then the next full sweep.
   - Chip 0 (PE8) listens: it sits on the middle frequency with the audio path and the squelch,
     polled between sweep reads. The side keys, UP / DOWN, 5 and BAND retune only chip 0. So the
     UV-21's "+W" (the waterfall going on while the squelch is open) is how the RT-950 always is,
     and the audio is never chopped for it.
   - The sweep skips a guard band round chip 0 (GUARD_HZ, +-25 kHz to start, set by measuring
     how a sweeping chip desenses the listener on the radio). Bins inside the listener's own
     filter (+-LHALF_HZ) take chip 0's level, put on chip 1's quick-read scale; the rest of the
     guard is held (flag SURF2_HELD, drawn grey) and falls slowly, with no carets from it.
   - A side-key jump to a caret that only a coarse outer bin heard needs the lens read there
     before the listener goes (the K6's refine). Chip 1 reads it while chip 0 is still on the
     old frequency, so the guard doesn't get in the way, and chip 0 then goes straight to the
     station.
   - The squelch is chip 0's settled level SQ_DB over its own floor: chip 1's settled floor plus
     a per-chip offset, measured at the start, at BAND and after a gain or mode change by
     reading the same 8 bins on both chips (chip 1 off while chip 0 reads, so its LO isn't in
     the way), and lowered by any quieter read. That is the plan's "free per-chip RSSI check".
   - The CW wake (the UV-21's, Jeff 2026-11-24: "detect CW wake signal at a configurable
     frequency but at this point on 440.850"): chip 1 takes one settled look at wake_hz every
     WAKE_MS between sweep reads, so listening never stops for it; a wake is 2 hits in the last 4
     looks (a read WAKE_DB over a floor that rises 1 dB a quiet look, or over WAKE_ABS). Where
     chip 0 listens on the wake frequency its reads are the looks. It says "wake 440.8500 -61
     -114", shows WAKE HEARD on the bottom line and rests WAKE_REST_MS. A long OK moves it to the
     middle's frequency. Chip 1 hears through chip 0's front end, so there are no looks while
     chip 0 is on the other side of its 300 MHz relay split (440.850 from 2 m).
   - PTT (keys 'P' and 'p' from the glue): the sweep stops and chip 1's front end goes off
     until release, the rule for any two-chip app around a transmission. SURF itself never
     transmits.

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
     1 / 3            zoom in / out; 4 the demodulator (FM, DSB, AM); 5 the band's centre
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
   how long a BK4829 RSSI read takes to settle after a tune (SETTLE_US, CHECK_US, QUICK_PCT),
   REG_67's dBm offset (the glue's, RT_RSSI_OFS), the guard (GUARD_HZ), and whether both chips can
   hear at once through the shared front end (the band relay and LNA follow chip 0, so chip 1
   only sweeps chip 0's side of 300 MHz; SURF's bands are each on one side, and the CW wake
   looks only from chip 0's side of it).

   Lines (api->say): "surf2 70cm 440.850 25k", "sel 441.2000 -71 -127" (OK: the middle, chip 0's
   dBm, its floor), "loff 3" (the chips' measured offset, dB), "user 438.000 454.000" (TUNE
   entered), "mode MON", "wake 440.8500 -61 -114", "end sw=N", and on a timer "bat 7.4 V" (every
   10 s, "V LOW" once the firmware counts the pack low; the voltage is on the title too, red when
   low) and "diag 162.4750 -98 c1 -131 -60 412 loff 3" (every 2 s: chip 0's frequency and level,
   chip 1's lowest and highest read since the last one and how many, the chips' offset), and
   "scope ..." + "sc NN ..." every 5 s (every bar's level, see scope()); "reg ..." (both chips'
   registers) at the start. Keys can come over the cable too (the glue's "k<c>" lines), and two
   are only there: 'R' dumps the registers again, 'S' the band scope now.
   SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include "rt_api.h"
#include "surf2.h"

#ifndef GUARD_HZ
#define GUARD_HZ 25000u         /* chip 1 never tunes closer than this to chip 0 */
#endif
#ifndef LHALF_HZ
#define LHALF_HZ 12500u         /* chip 0's wide filter: bins this close take its level */
#endif
#ifndef QUICK_PCT
#define QUICK_PCT 59            /* a quick read gets this % of the way (in dB) from -173 dBm to the
                                   settled level (the K6's FD6818, Phase 0); the BK4829's: to measure */
#endif
#ifndef SURF2_WAKE_HZ
#define SURF2_WAKE_HZ 440850000u   /* the CW wake's frequency (the UV-21's and the K6's) */
#endif
#define SPLIT_HZ 300000000u     /* the front end's VHF / UHF relay split (jm's rx_path.c) */
#define FLUSH_MS 200            /* a frame this often */
#define IDLE_US 2000            /* a loop with no sweep (hold, PTT) waits this long */
#define FULL_MS 5000            /* fast passes: a full sweep starts at least this often (the UV-21's) */
#ifndef FAST_FROM_MS
#define FAST_FROM_MS 1000       /* ... only after a full sweep that took this long (the wide spans) */
#endif
#ifndef FAST_PCT
#define FAST_PCT 100            /* ... and then for this % of the time that sweep took */
#endif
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
#define DIAG_MS 2000            /* a "diag" line this often: both chips' levels (bench checks) */
#define SCOPE_MS 5000           /* the band scope on serial this often ("scope" + "sc" lines) */
#define ROWS 1                  /* (sf_t's K6 bitmap: not used here) */
#define NK 1                    /* (sf_t's repeater table: not used here yet) */
#define SF_API rt_api_t
/* a bin chip 1 must not read: inside the guard round where chip 0 is tuned */
#define SF_SKIP(s, i) ((s)->lhz && (bin_hz(s, i) > (s)->lhz ? bin_hz(s, i) - (s)->lhz : (s)->lhz - bin_hz(s, i)) < GUARD_HZ)
#ifndef SURF_USER_LO
#define SURF_USER_LO 470000000u /* CUSTOM until TUNE sets one: the UHF TV band, as the K6's */
#endif
#ifndef SURF_USER_HI
#define SURF_USER_HI 608000000u
#endif
#define USER_MIN 18000000u      /* the BK4829's receive range, as the K6's FD6818 */
#define USER_MAX 630000000u
#define ED_LEN 7
#define SF_EXTRA                                                                          \
  uint32_t lhz;                 /* where chip 0 is tuned (0: not yet) */                  \
  uint32_t t_ltune;             /* when, ms */                                            \
  uint32_t swhz;                /* where chip 1 is tuned */                               \
  int loff;                     /* chip 0's settled floor minus chip 1's, dB */           \
  int ldbm;                     /* chip 0's last read */                                  \
  uint32_t r13b, r7eb;          /* chip 1's gain registers as the firmware had them */    \
  uint8_t lok;                  /* chip 0 has settled since its tune */                   \
  uint8_t gq;                   /* the last sweep read was inside the guard: not a read */ \
  uint8_t ptt;                                                                          \
  band_t ub;                    /* CUSTOM */                                              \
  uint8_t ed, en[2];            /* TUNE (3) while typing; the typed lengths */            \
  char eb[2][ED_LEN + 1];       /* the typing */                                          \
  char tb[ED_LEN + 2];          /* it with the cursor, for the view */                   \
  /* the CW wake */                                                                       \
  uint32_t wake_hz, t_wake, t_rest;                                                       \
  int wfl;                      /* the wake frequency's floor, chip 1's scale (999 none) */ \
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
  uint32_t hcen, t_col;                                                                   \
  int hsw, ncols;                                                                         \
  /* the screen as drawn */                                                               \
  uint8_t sl[63], scx[63], scol[63];                                                      \
  uint32_t scen, dcen, t_dq;                                                              \
  uint8_t ssi, sdirty, saud, dpend;                                                       \
  int sdbm;                                                                               \
  char st0[32], st1[12], st2[32], st3[16];                                                \
  /* the battery and the bench's diag line */                                             \
  int bmv, c1lo, c1hi, c1n;                                                               \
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

static uint32_t adist(uint32_t a, uint32_t b) { return a > b ? a - b : b - a; }

/* ---- chip 1: the sweep ---- */

/* chip 1's level at hz, us after its tune; a key pressed meanwhile is kept (s->qk), so a long
   sweep doesn't lose it. Inside the guard it doesn't tune at all: the bins there are chip 0's */
static int read_hz(sf_t *s, uint32_t hz, uint32_t us) {
  const rt_api_t *api = s->api;
  int k;
  if (s->lhz && adist(hz, s->lhz) < GUARD_HZ) {
    s->gq = 1;
    return s->qfl ? s->qfl - 174 : s->sfl;
  }
  s->gq = 0;
  api->rf_tune(RT_CHIP_SWEEP, hz);
  s->swhz = hz;
  api->delay_us(us);
  if (!s->qk && (k = api->key()) != 0) s->qk = (uint8_t)k;
  k = api->rf_dbm(RT_CHIP_SWEEP);
  if (!s->c1n || k < s->c1lo) s->c1lo = k;
  if (!s->c1n || k > s->c1hi) s->c1hi = k;
  s->c1n++;
  return k;
}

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

/* the bench's line: chip 0's frequency and level, chip 1's lowest and highest read since the
   last line and how many, and the chips' offset ("diag 162.4750 -98 c1 -131 -60 412 loff 3") */
static void diag(sf_t *s) {
  char *p;
  s->t_diag = s->now;
  p = mhz(put(s->ln, "diag "), s->lhz, 4);
  p = sint(put(p, " "), s->ldbm);
  if (s->c1n) p = sint(put(sint(put(sint(put(p, " c1 "), s->c1lo), " "), s->c1hi), " "), s->c1n);
  else p = put(p, " c1 none");
  say_end(s, sint(put(p, " loff "), s->loff));
  s->c1n = 0;
}

static int dbm(sf_t *s) { return s->gq ? (s->qfl ? s->qfl - 174 : s->sfl) : s->api->rf_dbm(RT_CHIP_SWEEP); }

/* ---- chip 0: the listener ---- */

static void lis_audio(sf_t *s, int on) {
  if (on == s->audio) return;
  s->audio = (uint8_t)on;
  s->api->rf_write(RT_CHIP_LISTEN, 0x47, (uint16_t)(on ? s->af : AF_MUTE));
  s->api->speaker(on);
}

/* chip 0 onto the middle; the audio shuts while it retunes and its level settles */
static void lis_tune(sf_t *s) {
  lis_audio(s, 0);
  s->api->rf_tune(RT_CHIP_LISTEN, s->cen);
  s->lhz = s->cen;
  s->t_ltune = s->api->ms();
  s->lok = 0;
}

/* the middle moved (a key, a jump, a band). A jump to a caret only a coarse bin heard: chip 1
   reads the lens there first, while chip 0 is still away, and the refine may move the middle
   once more (refine_lens calls this again, with refine cleared) */
static void moved(sf_t *s) {
  int i;
  if (s->refine && !s->ptt) {
    for (i = C - KI; i <= C + KI && !s->qk; i++)
      if (bin_hz(s, i) && !SF_SKIP(s, i)) sweep_bin(s, i);
    if (!s->qk && refine_lens(s)) return;
  }
  s->refine = 0;
  lis_tune(s);
}

/* the demodulator, on chip 0 only (AM: AF 7 and the AFC off; DSB: AF 5 at the zero IF, REG_3D 0;
   FM: REG_73 as the firmware had it), as the K6's demod */
static void demod(sf_t *s) {
  const rt_api_t *api = s->api;
  int md = s->md;
  s->af = (uint16_t)(md == MD_AM ? AF_AM : md == MD_DSB ? AF_DSB : AF_FM);
  if (md == MD_DSB || s->zif) {
    s->zif = 1;
    api->rf_write(RT_CHIP_LISTEN, 0x3D, (uint16_t)(md == MD_DSB ? 0 : s->r3d));
  }
  api->rf_write(RT_CHIP_LISTEN, 0x73, (uint16_t)((s->r73 & ~0x10u) | (md != MD_FM ? 0x10u : 0)));
  if (s->audio) api->rf_write(RT_CHIP_LISTEN, 0x47, s->af);
}

/* monitor: chip 0's own squelch open all the way, or put back */
static void squelch(sf_t *s, int on) {
  const rt_api_t *api = s->api;
  int k;
  if (on)
    for (k = 0; k < 4; k++) s->sq[k] = api->rf_read(RT_CHIP_LISTEN, SQ_REGS[k]);
  api->rf_write(RT_CHIP_LISTEN, 0x4D, on ? (uint16_t)((s->sq[0] & 0xFF00u) | 0xFFu) : s->sq[0]);
  api->rf_write(RT_CHIP_LISTEN, 0x4E, on ? (uint16_t)((s->sq[1] & 0xFF00u) | 0xFFu) : s->sq[1]);
  api->rf_write(RT_CHIP_LISTEN, 0x4F, on ? 0x7F7Fu : s->sq[2]);
  api->rf_write(RT_CHIP_LISTEN, 0x78, on ? 0x0000u : s->sq[3]);
}

/* the gain on both chips: the AGC as the firmware had it (gx 0), or fixed at GAINS[gx - 1] */
static void gain(sf_t *s) {
  const rt_api_t *api = s->api;
  char *p = put(s->msg, "gain ");
  int c;
  for (c = 0; c < 2; c++) {
    uint32_t r13 = c ? s->r13b : s->r13, r7e = c ? s->r7eb : s->r7e;
    api->rf_write(c, 0x13, (uint16_t)(s->gx ? GAINS[s->gx - 1] : r13));
    api->rf_write(c, 0x7E, (uint16_t)(s->gx ? (r7e & 0x0FFFu) | 0xB000u : r7e));
  }
  if (s->gx) p = put(sint(p, GAIN_DB[s->gx - 1]), " dB");
  else p = put(p, "auto");
  *p = 0;
  s->t_msg = s->now + MSG_MS;
}

/* chip 0's floor against chip 1's: the second lowest of the same 8 bins' settled reads that
   measure_sfl takes on chip 1, with chip 1 off meanwhile; then chip 0 back on the middle */
static void measure_loff(sf_t *s) {
  const rt_api_t *api = s->api;
  int j, d, a = 999, b = 999;
  char *p;
  lis_audio(s, 0);
  api->rf_off(RT_CHIP_SWEEP);
  for (j = 3; j < NV; j += 8) {
    if (!bin_hz(s, j)) continue;
    api->rf_tune(RT_CHIP_LISTEN, bin_hz(s, j));
    s->lhz = bin_hz(s, j);
    api->delay_us(CHECK_US);
    d = api->rf_dbm(RT_CHIP_LISTEN);
    if (d < a) b = a, a = d;
    else if (d < b) b = d;
  }
  if (a < 999) s->loff = (b < 999 ? b : a) - s->sfl;
  p = put(s->ln, "loff ");
  say_end(s, sint(p, s->loff));
  lis_tune(s);
}

/* chip 0's level, between sweep reads: the squelch (SQ_DB over its floor opens, HANG_MS after
   it drops below the hysteresis closes) and a caret for what plays */
static void lis_poll(sf_t *s) {
  int d, fl;
  if (!s->lhz || s->ptt) return;
  if (!s->lok) {
    if (s->now - s->t_ltune < CHECK_US / 1000u) return;
    s->lok = 1;
  }
  d = s->ldbm = s->sel_dbm = s->api->rf_dbm(RT_CHIP_LISTEN);
  fl = s->sfl + s->loff;
  if (d < fl) s->loff = d - s->sfl, fl = d;   /* a quieter read lowers the floor */
  if (d >= fl + SQ_DB) {
    pm_heard(s);
    s->t_open = s->now;
    lis_audio(s, 1);
  } else if (d >= fl + SQ_DB - HYST_DB) {
    s->t_open = s->now;
  }
  if (s->mon) lis_audio(s, 1);
  else if (s->audio && s->now - s->t_open > HANG_MS) lis_audio(s, 0);
}

/* after a pass: the guard's bins. Inside chip 0's filter they take its level, put on chip 1's
   quick scale (and the per-chip offset taken off); the rest fall DECAY_DB a sweep towards the
   floor (fall 0: a fast pass, which only refreshes the listener's). None of them counts as
   heard, so no caret comes from them (chip 0's own come from pm_heard) */
static void guard_fill(sf_t *s, int fall) {
  int i, q = 0;
  if (s->lok) {
    q = s->ldbm - s->loff + 173;
    q = q > 0 ? q * QUICK_PCT / 100 + 1 : 1;   /* (dBm + 174) */
    if (q > 255) q = 255;
  }
  for (i = 0; i < NV; i++) {
    uint32_t d;
    if (!bin_hz(s, i) || !SF_SKIP(s, i)) continue;
    s->heard[i >> 5] &= ~(1u << (i & 31));
    s->cf[i] = 0;
    d = adist(bin_hz(s, i), s->lhz);
    if (d <= LHALF_HZ && q) {
      s->lvl[i] = (uint8_t)q;
      s->pk[i] = bin_hz(s, i);
    } else if (!s->lvl[i]) {
      s->lvl[i] = s->qfl;               /* (never read: at the floor, not blank) */
    } else if (fall && s->lvl[i] > s->qfl) {
      s->lvl[i] = (uint8_t)(s->lvl[i] - s->qfl > DECAY_DB ? s->lvl[i] - DECAY_DB : s->qfl);
    }
  }
}

/* fast passes (the UV-21's port 19): after a full sweep, the bins worth watching (its peaks, the
   carets' bins and the lens's edges round the middle that chip 1 may read, WMAX at most, loudest
   first) are swept again and again, each pass a column of the history strip, until FULL_MS
   after that sweep began (and FAST_MIN_MS after it ended), then the next full sweep. The carets,
   the floor and the peaks' memory still come from full sweeps only. A move ends them. On the
   UV-21 a full sweep takes seconds; chip 1 here makes one in about half a second at the narrow
   spans, faster than the strip takes columns (COL_MS), so fast passes come only after a full
   sweep that took FAST_FROM_MS or more (the wide spans' many reads a bin), and stop after
   FAST_PCT of that sweep's own time or at FULL_MS: half of chip 1's time stays with the full
   sweeps, which find new stations (fewer of them cost a 1 s pulser its caret in the sim) */
static void watch(sf_t *s) {
  uint8_t m[NV];
  int i, k, n = 0;
  if (s->now - s->t_fs < FAST_FROM_MS) {   /* (a quick full sweep: none) */
    s->fast = 0;
    return;
  }
  for (i = 0; i < NV; i++) m[i] = (uint8_t)(bin_hz(s, i) && !SF_SKIP(s, i) && is_peak(s, i));
  for (k = 0; k < s->npm; k++) {
    pm_t *e = &s->pm[k];
    if (e->h && !e->bad && (i = bin_of(s, e->f)) >= 0 && !SF_SKIP(s, i)) m[i] = 1;
  }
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
  if (bin_hz(s, i) && !SF_SKIP(s, i)) {
    sweep_bin(s, i);
    s->nbins++;
  }
  if (++s->wk >= s->wn) {
    s->wk = 0;
    s->fpass++;
    guard_fill(s, 0);
    if (s->now - s->t_fs >= FULL_MS || s->now - s->t_fe >= (s->t_fe - s->t_fs) * FAST_PCT / 100u)
      s->fast = 0, s->next = 0;
  }
  return 1;
}

static void sweep_step(sf_t *s) {
  int i;
  if (fast_step(s)) return;
  if (!s->next) s->t_fs = s->now;          /* (a full sweep begins) */
  i = s->next;
  if (bin_hz(s, i) && !SF_SKIP(s, i)) {
    sweep_bin(s, i);
    s->nbins++;
  }
  if (++s->next >= NV) {
    s->next = 0;
    guard_fill(s, 1);
    sweep_done(s);
    if (s->now - s->t_sfl >= SFL_MS) measure_sfl(s);
    watch(s);
  }
}

/* the CW wake: one settled look at wake_hz on chip 1, or chip 0's own reads when it listens there
   (see the top) */
static void wake_look(sf_t *s) {
  uint32_t hz = s->wake_hz;
  int d, hit;
  s->t_wake = s->now;
  if (!hz || s->ptt || (int32_t)(s->now - s->t_rest) < 0) return;
  /* chip 1 hears through chip 0's front end (the band relay is chip 0's: PE12 VHF, PE13 UHF,
     split at 300 MHz in the base firmware's rx_path.c): a wake frequency on the other side gets
     no look while chip 0 is there, rather than a read of the wrong filter's floor */
  if ((hz >= SPLIT_HZ) != (s->lhz >= SPLIT_HZ)) return;
  if (s->lhz && adist(hz, s->lhz) < GUARD_HZ) {
    if (adist(hz, s->lhz) > LHALF_HZ || !s->lok) return;   /* (chip 0 near, not on it: no look) */
    d = s->ldbm - s->loff;                  /* (chip 1's scale) */
  } else {
    d = read_hz(s, hz, CHECK_US);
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

static void ptt(sf_t *s, int on) {
  if (on == s->ptt) return;
  s->ptt = (uint8_t)on;
  if (on) {
    lis_audio(s, 0);
    s->api->rf_off(RT_CHIP_SWEEP);
  } else {
    lis_tune(s);                        /* (chip 1 comes back on at its next tune) */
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
    if (!s->ed) measure_loff(s);        /* (CUSTOM may be a new band) */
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
    measure_loff(s);
    break;
  case 'N' | RT_LONG:                   /* V/M held: CUSTOM centred here (the UV-21's middle side key) */
    if (centre_custom(s, s->cen)) measure_loff(s);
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
  case '#':
    s->st = (uint8_t)(s->st + 1 == NSTEPS ? 0 : s->st + 1);
    s->ch = STEPS[s->st];
    note(s, "step");
    stepn(s->msg + 5, s->ch)[0] = 0;
    s->msg[4] = ' ';
    break;
  case '7':
  case '9':
    if (!s->gx) s->gx = k == '7' ? 2 : 1;
    else if (k == '7' ? s->gx < NGAINS : s->gx > 1) s->gx = (uint8_t)(s->gx + (k == '7' ? 1 : -1));
    /* fall through */
  case '8':
    if (k == '8') s->gx = 0;
    gain(s);
    measure_sfl(s);
    measure_loff(s);
    s->stale = 1;
    break;
  case '1':
  case '3':
    if (k == '1' ? s->si == 0 : s->si == NSPANS - 1) break;
    s->si = (uint8_t)(s->si + (k == '1' ? -1 : 1));
    lens(s);
    recentre(s, s->cen);
    break;
  case '*':
    s->mon ^= 1;
    squelch(s, s->mon);
    note(s, s->mon ? "MON" : "SQL");
    put(put(s->ln, "mode "), s->msg)[0] = 0;
    s->api->say(s->ln);
    break;
  case '0':
    s->hold ^= 1;
    s->parked = s->hold;                /* (pm_fall: the carets stop while the sweep does) */
    break;
  case '4':
    s->md = (uint8_t)(s->md + 1 == NMD ? 0 : s->md + 1);
    demod(s);
    note(s, MD_NAME[s->md]);
    measure_loff(s);                    /* (chip 0's floor at the zero IF is another) */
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
   (hring), so the strip is redrawn whole from them, in one window, after each column. When the
   middle moves the stored columns move with it, each old bin to the new bin its frequency falls
   in, so a trail stays on its frequency; rows tuned into view show as none yet. A new span or
   band starts the strip over. Hold stops the sweeps, and so the strip. */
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

/* the stored columns onto the scale on screen now */
static void hist_sync(sf_t *s) {
  int8_t map[NV];
  uint8_t a[NV], t[NV];
  int i, j, k;
  if (s->hbd == (const void *)s->bd && s->hsi == s->si && s->hcen == s->cen) return;
  if (s->hbd != (const void *)s->bd || s->hsi != s->si) {
    for (k = 0; k < (int)sizeof(s->hring); k++) s->hring[k] = 0xFF;   /* (a new scale: none yet) */
  } else {
    for (j = 0; j < NV; j++) {            /* old bin j's frequency, and the bin it's in now */
      uint32_t o = L_HZ * s->off[dist(j)], f = j < C ? s->hcen - o : s->hcen + o;
      int ok = j < C ? s->hcen >= o : f >= s->hcen;
      map[j] = (int8_t)(ok && f >= s->bd->lo && f <= s->bd->hi ? bin_of(s, f) : -1);
    }
    for (k = 0; k < HN; k++) {
      for (i = 0; i < NV; i++) a[i] = (uint8_t)hget(s, k * NV + i), t[i] = HUNK;
      for (j = 0; j < NV; j++) {
        i = map[j];
        if (a[j] != HUNK && i >= 0 && (t[i] == HUNK || a[j] > t[i])) t[i] = a[j];
      }
      for (i = 0; i < NV; i++) hset(s, k * NV + i, t[i]);
    }
  }
  s->hbd = (const void *)s->bd;
  s->hsi = s->si;
  s->hcen = s->cen;
  s->hdirty = 1;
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
#define HELD RGB(72, 72, 72)
#define MID RGB(255, 200, 0)
#define LIVE RGB(255, 120, 40)
#define RED RGB(255, 40, 40)
#define CYAN RGB(110, 220, 255)
#define DIV RGB(40, 40, 40)

/* the strip, whole, in one window; the divider with it after a full redraw */
static void hist_draw(sf_t *s) {
  const rt_api_t *api = s->api;
  uint16_t row[HN];
  int i, c, r;
  hist_sync(s);
  if (s->sdirty) api->fill(BEND, BY, 1, RH * NV, DIV);
  if (!s->hdirty && !s->sdirty) return;
  s->hdirty = 0;
  api->px_begin(HX, BY, HN, RH * NV);
  for (i = NV - 1; i >= 0; i--) {
    for (c = 0; c < HN; c++) {
      int k = s->hhead - c;
      if (k < 0) k += HN;
      row[c] = HEAT[hget(s, k * NV + i)];
    }
    for (r = 0; r < RH; r++) api->px_put(row, HN);
  }
  api->px_end();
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
    int y = BINY(i), len = bin_hz(s, i) ? bar_len(s, i) : 0, cx = 0, held = bin_hz(s, i) && SF_SKIP(s, i) &&
        adist(bin_hz(s, i), s->lhz) > LHALF_HZ;
    uint8_t col = (uint8_t)(held ? 17 : heat_q(s, i) + 1);   /* (the heat colour + 1; HUNK + 1 none; 17 held) */
    if (col == HUNK + 1) len = 0;                 /* (not read on this scale yet: no bar) */
    if (top[i]) {
      cx = 1 + (int)((uint32_t)top[i] * (BW - CW - 2) / HMAX);
      if (cx < len + 2) cx = len + 2;         /* (it rides on its bar, never inside it) */
      if (cx > BW - CW) cx = BW - CW;
    }
    if (!s->sdirty && s->sl[i] == len && s->scx[i] == cx && s->scol[i] == col) continue;
    {
      int ol = s->sl[i], ocx = s->scx[i];
      uint16_t c = col == 17 ? HELD : HEAT[(col - 1) & 15];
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
  v->floor_dbm = s->sfl + s->loff;
  v->gain_db = s->gx ? GAIN_DB[s->gx - 1] : 1;
  v->audio = s->audio;
  v->mon = s->mon;
  v->hold = s->hold;
  v->ptt = s->ptt;
  v->floor_q = s->qfl;
  for (i = 0; i < NV; i++) {
    uint32_t d = adist(bin_hz(s, i), s->lhz);
    v->hz[i] = bin_hz(s, i);
    v->lvl[i] = s->lvl[i];
    v->caret[i] = 0;
    v->flags[i] = (uint8_t)(!bin_hz(s, i) || !SF_SKIP(s, i) ? 0 : d <= LHALF_HZ ? SURF2_LISTEN : SURF2_HELD);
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
  s->r47 = api->rf_read(RT_CHIP_LISTEN, 0x47);
  s->r13 = api->rf_read(RT_CHIP_LISTEN, 0x13);
  s->r73 = api->rf_read(RT_CHIP_LISTEN, 0x73);
  s->r7e = api->rf_read(RT_CHIP_LISTEN, 0x7E);
  s->r3d = api->rf_read(RT_CHIP_LISTEN, 0x3D);
  s->r13b = api->rf_read(RT_CHIP_SWEEP, 0x13);
  s->r7eb = api->rf_read(RT_CHIP_SWEEP, 0x7E);
  s->af = AF_FM;
  s->audio = 1;
  lis_audio(s, 0);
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
  lis_tune(s);                          /* (chip 0 first: the guard holds from the first read) */
  demod(s);
  window(s, hz);
  measure_loff(s);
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
      lis_poll(s);                      /* (monitor's audio before the frame's drawing) */
      frame(s, v);
    }
    if (s->hold || s->ptt) api->delay_us(IDLE_US);
    else sweep_step(s);
    /* (not while the levels are the old scale's, lent until the first sweep after a move) */
    if (s->nbins != s->hsw && s->now - s->t_col >= COL_MS && !s->stale) hist_push(s);
    s->now = api->ms();
    lis_poll(s);
    if (s->now - s->t_wake >= WAKE_MS) wake_look(s);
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
  /* put back both chips and the audio; chip 0 back on where it started, chip 1 off */
  api->rf_write(RT_CHIP_LISTEN, 0x47, (uint16_t)s->r47);
  api->rf_write(RT_CHIP_LISTEN, 0x13, (uint16_t)s->r13);
  api->rf_write(RT_CHIP_LISTEN, 0x73, (uint16_t)s->r73);
  api->rf_write(RT_CHIP_LISTEN, 0x7E, (uint16_t)s->r7e);
  if (s->zif) api->rf_write(RT_CHIP_LISTEN, 0x3D, (uint16_t)s->r3d);
  if (s->mon) squelch(s, 0);
  api->rf_write(RT_CHIP_SWEEP, 0x13, (uint16_t)s->r13b);
  api->rf_write(RT_CHIP_SWEEP, 0x7E, (uint16_t)s->r7eb);
  api->rf_off(RT_CHIP_SWEEP);
  api->speaker(0);
  api->rf_tune(RT_CHIP_LISTEN, hz);
  p = put(s->ln, "end sw=");
  say_end(s, fix(p, (uint32_t)s->sweeps, 0));
  return s->sweeps;
}
