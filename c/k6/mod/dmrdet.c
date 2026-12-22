/* dmrdet: listen on one frequency and mute DMR (docs/k6-dmr.md). Receive only.

   The FD6818's receive IF comes in on PB1 (GP0 code 13, the 1-bit stream gp0dma reads by DMA,
   PR #69), and c/k6/dmrsync.h looks for DMR's 48-bit sync words in its FM-demodulated
   frequency. The speaker plays the receive audio (REG_47 AF 1, the amplifier on PB2) while a
   carrier is up (RSSI 10 dB over the floor measured at the start) and no DMR is heard:
     - the audio opens HOLD_MS after the carrier comes up, so a DMR transmission's first syncs
       (its LC headers, or a repeater's idle slot: every 60 ms) can keep it shut;
     - two syncs of one family a whole number of 30 ms slots apart (confirmed) mute it, until
       720 ms after the last sync of that family, so a voice call (a sync every 360 ms a slot)
       stays muted.
   Lines (each `say` costs ~5 ms of samples, so they come only on a change and every 10 s):
     dmr start f=440925000 floor=-121
     D on bs v r2=243 +112                  (DMR: family bs/ms/t1/t2, v voice or d data sync,
                                             rho^2 x 256, ms since the carrier came up)
     D off 2340                             (DMR gone after ms)
     c -95 2400 h=41                        (a carrier came and went: its dBm, ms, and the
                                             syncs heard during it)
     s 40 h=58 lost=0 idle=64 ks=5490       (every 40 s: s, syncs, ring overruns, CPU idle %,
                                             kS/s)
   and the firmware's `K6 MOD ret=` gives the DMR detections.
   Any key stops it. (No screen yet.) The DMA ring and the state sit on the module call's
   stack (~1 KB of its 3.5-6 KB), so the 4 KB store holds only the code.
   The receiver's gain is frozen at GAIN13 (REG_7E bit 15, index 3; REG_13 in BK4819 layout)
   while it listens: the pager's AGC turns a -85 dBm DMR carrier's IF down until it is only
   4-5 dB over GP0's own noise in band, and REG_13 0x03FF gives ~10 dB (dmrcap, 2026-11-08).
   GAIN13 0 leaves the AGC alone.
   Writes REG_33 bit 8, REG_34[3:0] (GP0 code 13), REG_47, REG_7E and REG_13, GPIOB bit 2, the
   MCU's TIM17 and DMA channel 1 (as gp0dma: Jeff OK'd them, 2026-11-06), all put back. No TX.
   Returns the DMR detections, or -3 (old image), -4 (PB1 not an input), -5 (REG_33 refused),
   -6 (dmrrx: the scratch can't hold the decoder's filter ring, its state and the DMA ring, ~2.1
   KB; it says how much it has and needs, and never puts them on the stack). dmrrx's lines end in
   " @" and the time since it started in tenths of a second.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 2
#define K6_MODULE_OPT z
#endif
#include "../k6_mod.h"
#ifdef DMR_DECODE
#define DS_FRING 512u           /* 53 ms of matched-filtered grid: a burst and more */
#include "../dmrburst.h"
#elif defined(YSF_DECODE)
#define DS_FRING 256u           /* 27 ms: ysfdec.inc slices each symbol as its points come in */
#define DS_NOSYNC 1             /* no DMR sync search: the room and the time go to YSF's */
#define DS_ERASE 1              /* the grid's points in a pause: 0, not old values */
#include "../ysfdec.h"
#endif
#if defined(DMR_DECODE) || defined(YSF_DECODE)
#define DS_KEEP 1               /* the grid's index stays on time across pauses (bursts and
                                   frames are predicted by it) */
#endif
#include "../dmrsync.h"

#ifndef FREQ_HZ
#define FREQ_HZ 440925000u
#endif
#ifndef WIDE
#define WIDE 1
#endif
#ifndef RUN_S
#define RUN_S 600u
#endif
#ifndef HOLD_MS
#define HOLD_MS 150u            /* the audio stays shut this long after a carrier comes up */
#endif
#ifndef SQ_DB
#define SQ_DB 10                /* a carrier: RSSI this far over the floor */
#endif
#ifndef S_MS
#define S_MS 40000u             /* the summary line's period: under 44.7 s, where the idle and
                                   window sums (96 MHz cycles) would wrap a u32 */
#endif
#ifndef GAIN13
#define GAIN13 0x03FFu          /* REG_13 while listening: LNA short, LNA, mixer, PGA all max */
#endif
#define CONF_G 6912u            /* 720 ms of grid points */
#define HK_COUNTS 4096u         /* housekeeping every ~48 ms */

#define GPIOB 0x48000400u
#define GPIOB_ODR (GPIOB + 0x14)
#define GPIOB_BSRR (GPIOB + 0x18)
#define GPIOB_BRR (GPIOB + 0x28)
#define SPK (1u << 2)
#define RCC_AHBENR 0x40021014u
#define RCC_APB2ENR 0x40021018u
#define TIM14_CNT 0x40002024u
#define TIM17 0x40014800u
#define TIM17_CNT (TIM17 + 0x24)
#define DMA 0x40020000u
#define DMA_CCR1 (DMA + 0x08)
#define DMA_CNDTR1 (DMA + 0x0C)
#define DMA_CMAR1 (DMA + 0x14)
#define TIM17EN (1u << 18)
#ifndef RSZ
#define RSZ 512u                /* the DMA ring: 93 us at 5.5 MS/s, so housekeeping drains it
                                   between its calls (on the stack) */
#endif
#define AF_FM 0x6140u           /* Aura's AF_OUT_BASE | RX audio */
#define AF_MUTE 0x6040u
#define NOINLINE __attribute__((noinline))
#if defined(DS_KEEP) && defined(__clang__)
#define COLD __attribute__((noinline, minsize)) /* dmrrx: set-up and housekeeping, size over speed */
#define MAIN_COLD __attribute__((minsize))
#else
#define COLD NOINLINE
#define MAIN_COLD
#endif

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

/* register writes in order: TIM17 free-running at 96 MHz with its DMA request on (the channel
   runs flat out anyway, gp0dma run 7), then DMA channel 1 from GPIOB IDR, circular, 8-bit; the
   ring's address goes in CMAR between the two halves */
static const uint32_t SETUP[][2] = {
    {TIM17 + 0x00, 0}, {TIM17 + 0x28, 0}, {TIM17 + 0x2C, 0xFFFF}, {TIM17 + 0x14, 1},
    {TIM17 + 0x10, 0}, {TIM17 + 0x0C, 1u << 8}, {TIM17 + 0x00, 1}, {DMA_CCR1, 0},
    {DMA + 0x04, 0xF}, {DMA + 0x10, GPIOB + 0x10}, {DMA_CNDTR1, RSZ}};
static const uint32_t TEARDOWN[][2] = {
    {TIM17 + 0x00, 0}, {TIM17 + 0x0C, 0}, {DMA_CCR1, 0}, {DMA + 0x04, 0xF}};

static void wr_list(const uint32_t (*l)[2], int n) {
  int i;
  for (i = 0; i < n; i++) wr(l[i][0], l[i][1]);
}

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

static char *dec(char *p, uint32_t v) {
  char t[10];
  int n = 0;
  do {
    uint32_t q = ds_udiv(v, 10);
    t[n++] = (char)('0' + v - 10 * q);
    v = q;
  } while (v);
  while (n) *p++ = t[--n];
  return p;
}

static char *kv(char *p, const char *k, int v) {
  p = put(p, k);
  if (v < 0) *p++ = '-', v = -v;
  return dec(p, (uint32_t)v);
}

static int rssi(const k6_api_t *api) { return KM_RSSI_DBM(api->fd_read(0x67)); }

#ifdef DMR_DECODE
#include "dmrdec.inc"
#elif defined(YSF_DECODE)
#include "ysfdec.inc"
#endif

typedef struct {
  ds_t d;
  /* clock: 96 MHz cycles, unwrapped from TIM17 and Aura's 100 us TIM14 */
  uint32_t t, c17, c14;
  /* the ring */
  uint8_t *ring;
  uint32_t laps, lastw, consumed, p0, t0, cps8, lost, hkd, nrate, idle, tp, tpoll, rhalf;
#ifdef YSF_DECODE
  uint32_t rt0, rp0;                  /* the DMA's rate window's start: cycles, sample */
#endif
  uint32_t thk, rem, ms, win, next_s; /* housekeeping's clock: ms since the start */
  /* the listener */
  int floor, db, cdb, car, af, dmr, pend, nd;
  int32_t fam, sign;
  uint32_t car_j, on_j, until, hits, chits, r2;
  uint32_t ahb, apb2, odr, r33, r34, r47, r7e, r13;
#ifdef DMR_DECODE
  dx_t *x; /* in scratch */
#elif defined(YSF_DECODE)
  yx_t *y; /* in scratch */
  /* where the time goes, a YX_BENCH build's (run 2 lost ~1 ring a frame on the radio, none emulated):
     the last call's kind (yx_kind), each kind's overruns and longest call this period (cycles),
     the "Y l" / "Y m" lines still to say after the "s" line */
#ifdef YX_BENCH
  uint32_t yk, ydiag, ym[8];
  uint16_t yl[8];
#endif
#endif
} st_t;

static uint32_t now(st_t *s) {
  uint32_t c17 = rd(TIM17_CNT) & 0xFFFF, c14 = rd(TIM14_CNT) & 0xFFFF;
  uint32_t coarse = ((c14 - s->c14) & 0xFFFF) * 9600u, fine = (c17 - s->c17) & 0xFFFF;
  int32_t d = (int32_t)(int16_t)(uint16_t)(fine - coarse);
  s->c17 = c17, s->c14 = c14;
  s->t += coarse + (uint32_t)d;
  return s->t;
}

static uint32_t poll(st_t *s) {
  uint32_t w = RSZ - (rd(DMA_CNDTR1) & 0xFFFF);
#ifdef DS_KEEP
  /* a burst's decoding can outlast the ring: the laps from the clock when it was long */
  uint32_t t = now(s), dt = t - s->tpoll;
  s->tpoll = t;
  if (dt > s->rhalf && s->cps8) {
    uint32_t est = ds_udiv(dt << 6, s->cps8 >> 2), frac = (w - s->lastw) & (RSZ - 1);
    if (est < (1u << 24) && est + RSZ / 2 >= frac) s->laps += ds_udiv(est - frac + RSZ / 2, RSZ);
  }
#endif
  if (w < s->lastw) s->laps++;
  s->lastw = w;
  return s->laps * RSZ + w;
}

/* count again from where the DMA is now (after a pause or an overrun) */
NOINLINE static void resync(st_t *s) {
  uint32_t w = RSZ - (rd(DMA_CNDTR1) & 0xFFFF);
#ifdef DS_KEEP
  {
    /* the decoder predicts bursts by grid index, so the grid must count the time it missed:
       the transfers since the last poll from the clock and the DMA's rate, the whole rings
       among them from the clock (good to far under a ring), the rest from the DMA */
    uint32_t t = now(s), est = ds_udiv((t - s->tpoll) << 6, s->cps8 >> 2);
    uint32_t frac = (w - s->lastw) & (RSZ - 1), laps = ds_udiv(est - frac + RSZ / 2, RSZ);
    uint32_t P = s->laps * RSZ + s->lastw + laps * RSZ + frac;
    s->tpoll = t;
    if (s->cps8 && est < (1u << 24) && est + RSZ / 2 >= frac) {
      ds_skip(&s->d, ((P & ~63u) - s->consumed) >> 6);
    }
  }
#endif
  s->laps = 0, s->lastw = w;
  s->consumed = s->p0 = w & ~63u;
  s->t0 = s->tp = now(s);
  ds_gap(&s->d);
}

/* the ones on PB1 (bit 1 of each byte) in 64 samples */
static int ones64(const uint8_t *q) {
  const uint32_t *p = (const uint32_t *)q, m = 0x02020202u;
  uint32_t a = 0, i;
  for (i = 0; i < 16; i += 4) a += (p[i] & m) + (p[i + 1] & m) + (p[i + 2] & m) + (p[i + 3] & m);
  a >>= 1;
  a = (a & 0x00FF00FFu) + ((a >> 8) & 0x00FF00FFu);
  return (int)((a & 0xFFFF) + (a >> 16));
}

#ifndef DS_NOSYNC
static const char FAM[DS_NFAM][3] = {"bs", "ms", "t1", "t2"};
#endif

static void say(const k6_api_t *api, char *line, char *p) {
  *p = 0;
  api->say(line);
}

/* grid points (9600 a second) -> ms */
NOINLINE static int g2ms(uint32_t g) { return (int)ds_udiv(g * 5u, 48u); }

#ifndef DS_NOSYNC
/* a sync came out of the detector: a confirmed one, or any of DMR's family while it lasts,
   keeps the audio shut 720 ms more */
static void hit(st_t *s, int r) {
  ds_t *d = &s->d;
  s->hits++, s->chits++;
#ifdef DMR_DECODE
  dx_hit(s->x, d);
#endif
  if (s->dmr ? d->hfam != s->fam : r != DS_CONF) return;
  s->until = d->hj + CONF_G;
  if (!s->dmr)
    s->dmr = s->pend = 1, s->fam = d->hfam, s->sign = d->hsign, s->r2 = d->hr2, s->on_j = d->hj;
}
#endif

/* ~every 48 ms, when the CPU has a moment: the clock, keys, the DMA's rate, the carrier, the
   audio, and at most one line; 1 to stop */
COLD static int housekeeping(const k6_api_t *api, st_t *s) {
  char line[64], *p = line;
#ifdef DS_KEEP
  char *q8;
#endif
  uint32_t j = s->d.j, t = s->t, P = s->laps * RSZ + s->lastw, dt = t - s->thk, q;
  int car, af;
  s->thk = t, s->win += dt;
  q = ds_udiv(dt + s->rem, 96000u);
  s->rem = dt + s->rem - q * 96000u;
  s->ms += q;
#ifdef YSF_DECODE
  /* no key poll in a YSF call: on the radio housekeeping outlasted the DMA's ring, and in a
     continuous stream each of those gaps (~every 48 ms, the grid stepping over them unfed)
     left ~10 symbols of stale filter points in the frame (bench run 16's snapshot: the FICH
     right but for its last 10 symbols). A call ends within ~200 ms of its carrier */
#ifdef YX_PLAY
  /* a call over and given out: the core plays it once this returns (the store overlaps this
     module's code), then runs it again from its library slot (module API level 11) */
  if (s->y->play && api->level >= 11) {
    api->sotto_play(s->y->m.frames, s->y->m.n, KM_SOTTO_1200, KM_PLAY_RERUN, s->y->from);
    return 1;
  }
#endif
  if (s->y->on) {
    if (s->ms >= RUN_S * 1000u) return 1;
  } else
#endif
  if ((api->level >= 4 ? api->key_poll() : api->key_down()) || s->ms >= RUN_S * 1000u) return 1;
  /* the DMA's rate over the gap-free stretch since the last housekeeping (~45 ms: the
     resync after each one starts a new one) */
  if (t - s->t0 > (1u << 21)) {
    if (t - s->t0 < (1u << 24) && P != s->p0) {
      uint32_t m = ds_udiv((t - s->t0) << 8, P - s->p0);
      s->cps8 = s->nrate++ ? (3 * s->cps8 + m) >> 2 : m; /* the first one whole: the grid is on
                                                            time from ~50 ms (1% off cost most
                                                            embedded LCs while it settled) */
#ifdef DS_KEEP
      s->rhalf = (RSZ * (s->cps8 >> 2)) >> 7;               /* half the ring, in cycles */
#endif
#ifdef DMR_DECODE
      if (!dx_locked(s->x, &s->d)) /* while DMR's own slots time the grid, they set its step */
#endif
#ifndef YSF_DECODE                 /* (YSF: the step follows the rate window, in run) */
      ds_rate(&s->d, s->cps8);
#endif
    }
    s->t0 = t, s->p0 = P;
  }
#ifdef YSF_DECODE
  /* in a frame, no register reads and no lines (below): their pauses (a line ~5 ms on the
     radio) cost superframes on the emulated K6, even in a payload. The frames say there's a
     carrier */
  if (!s->y->on) s->db = rssi(api);
  /* the floor follows the quiet: on the bench the module starts while the upload's own carrier
     is still on (2026-11-19: floor -61, so the calls at -67 never counted). Down a quarter of
     the way to a lower reading, up 1 dB a reading, and not while there's a carrier: following
     the lowest reading put it under the radio's odd low readings and noise held the receiver
     (run 2: carriers at -133) */
  if (!s->car) s->floor += s->db < s->floor ? (s->db - s->floor) >> 2 : s->db > s->floor;
#else
  s->db = rssi(api);
#endif
  car = s->db >= s->floor + SQ_DB;
  if (car != s->car) {
    s->car = car;
    if (car) {
      s->car_j = j, s->chits = 0, s->cdb = s->db;
    } else {
      if (s->dmr) s->until = j;
#ifdef DMR_DECODE
      dx_end(s->x);
#elif defined(YSF_DECODE)
      if (s->y->on) yx_end(s->y);
#endif
      p = kv(kv(kv(line, "c ", s->cdb), " ", g2ms(j - s->car_j)), " h=", (int)s->chits);
    }
  }
  if (p != line) {
    /* the carrier went: that line */
#ifdef DMR_DECODE
  } else if ((q8 = dx_house(s->x, line)) != 0) {
    /* a decode before the other lines: the burst waiting holds back the next one (on 440.925
       a GPS packet's one data header came while the line was "D on", 2026-11-09) */
    p = q8;
#elif defined(YSF_DECODE)
  } else if (s->y->on) {
    /* (no line in a frame) */
  } else if ((q8 = yx_house(s->y, line)) != 0) {
    p = q8;
#ifdef YX_BENCH
  } else if (s->ydiag) {
    /* after the "s" line: each kind's overruns (and the VW decodes finished at once), then its
       longest call, us */
    int i;
    p = put(line, s->ydiag == 2 ? "Y l" : "Y m");
    for (i = 0; i < 8; i++)
      p = kv(p, " ", s->ydiag == 2 ? (int)s->yl[i] : (int)ds_udiv(s->ym[i], 96u)), s->ydiag == 2 ? (void)(s->yl[i] = 0) : (void)(s->ym[i] = 0);
    if (s->ydiag == 2) p = kv(p, " f=", (int)s->y->nfin), s->y->nfin = 0;
    s->ydiag--;
#endif
#endif
#ifndef DS_NOSYNC                  /* (no DMR syncs to report: YSF's build) */
  } else if (s->pend) {
    s->pend = 0, s->nd++;
    p = put(put(put(line, "D on "), FAM[s->fam]), s->sign > 0 ? " v" : " d");
    p = kv(kv(p, " r2=", (int)s->r2), " +",
           s->car && (int32_t)(s->on_j - s->car_j) > 0 ? g2ms(s->on_j - s->car_j) : 0);
  } else if (s->dmr && (int32_t)(j - s->until) > 0) {
    s->dmr = 0;
    p = kv(line, "D off ", g2ms(j - s->on_j));
#ifdef DMR_DECODE
    /* the decoder so far: data and LC bursts read, slot types passed, BPTC decodes tried, and
       dropped while one waited */
    {
      static const char K[4][4] = {" r=", " g=", " t=", " d="};
      const uint32_t *v = &s->x->nrd;
      int i;
      for (i = 0; i < 4; i++) p = kv(p, K[i], (int)v[i]);
    }
    dx_end(s->x);
#endif
#endif
  } else if (s->ms >= s->next_s) {
    s->next_s += S_MS;
    p = kv(kv(line, "s ", (int)ds_udiv(s->ms, 1000u)), " h=", (int)s->hits);
    p = kv(kv(p, " lost=", (int)s->lost), " idle=",
           (int)ds_udiv((s->idle >> 8) * 100u, (s->win >> 8) + 1u));
    p = kv(p, " ks=", (int)ds_udiv(96000u * 256u, s->cps8));
    s->idle = s->win = 0;
#if defined(YSF_DECODE) && defined(YX_BENCH)
    s->ydiag = 2;
#endif
  }
#ifdef YSF_DECODE
  af = 0; /* receive only, the speaker shut */
#else
  af = s->car && !s->dmr && j - s->car_j >= HOLD_MS * 96u / 10u;
#endif
  if (af != s->af) s->af = af, api->fd_write(0x47, af ? AF_FM : AF_MUTE);
#ifdef DMR_DECODE
  if (dx_lcd(api, s->x) && p == line) resync(s);
  if (p != line && p - line < 52) p = kv(p, " @", (int)ds_udiv(s->ms, 100u));  /* 0.1 s since start */
#endif
  if (p != line) {
    say(api, line, p);
    resync(s);
  }
  return 0;
}

NOINLINE static void run(const k6_api_t *api, st_t *s) {
  char line[64], *p;
  uint32_t i, hk = 0, P;
  /* the grid starts at gp0dma's measured 5.49 MS/s; housekeeping measures the real rate within
     ~90 ms (st_t came zeroed: ds_init's work but the rate and the empty candidate) */
  s->cps8 = 4476u;
  ds_rate(&s->d, s->cps8);
#ifdef YSF_DECODE
  s->y->wbase = s->d.w16;
#endif
#ifdef DS_KEEP
  s->rhalf = (RSZ * (s->cps8 >> 2)) >> 7;
#endif
  s->d.cfam = -1;
#ifdef YSF_DECODE
  p = kv(line, "ysf start f=", (int)FREQ_HZ);
#else
  p = kv(line, "dmr start f=", (int)FREQ_HZ);
#endif
  p = kv(p, " floor=", s->floor);
#ifdef YSF_DECODE
  p = kv(p, " msg=", (int)s->y->m.max);   /* the message buffer: superframes, 40 ms each */
#endif
  say(api, line, p);
  s->c17 = rd(TIM17_CNT) & 0xFFFF, s->c14 = rd(TIM14_CNT) & 0xFFFF;
  resync(s);
  s->thk = s->t, s->next_s = S_MS;
#ifdef YSF_DECODE
  s->rp0 = poll(s), s->rt0 = s->t;      /* (the rate window's start) */
#endif
  for (;;) {
    uint32_t t;
    P = poll(s), t = now(s);
#ifdef YSF_DECODE
    /* the grid's step from the DMA's rate over the last ~0.7 ms, and the syncs' ratio (yx_w) */
    if (t - s->rt0 >= (1u << 16)) {
      if (t - s->rt0 < (1u << 22) && P - s->rp0 >= 1024u) {   /* (not across a long pause) */
        uint32_t m = ds_udiv((t - s->rt0) << 8, P - s->rp0);
        if (m > 4096u && m < 4864u)          /* (4.9-5.9 MS/s: a stall's estimate otherwise) */
          s->y->wbase = ds_udiv(40000u * 65536u / 16u, m) << 4, yx_w(s->y, &s->d);
      }
      s->rt0 = t, s->rp0 = P;
    }
#endif
#if defined(YSF_DECODE) && defined(YX_BENCH)
    if (!s->hkd && t - s->tp > s->ym[s->yk]) s->ym[s->yk] = t - s->tp;
#endif
    if (P - s->consumed > RSZ - 64u) {
#if defined(YSF_DECODE) && defined(YX_BENCH)
      if (!s->hkd) s->yl[s->yk]++;
#endif
      s->lost += !s->hkd; /* housekeeping's calls can outlast the ring (the radio's do): not lost */
#if defined(YSF_DECODE) && defined(YX_TRACE)
      if (s->hkd && s->y->on) s->y->nho++;   /* (in a call: the trace's ho=) */
#endif
      s->hkd = 0;
      resync(s);
      continue;
    }
    s->hkd = 0;
    if (P - s->consumed < 64u) {
      s->idle += t - s->tp;
      s->tp = t;
#ifdef YSF_DECODE
#ifdef YX_BENCH
      s->yk = yx_kind(s->y);
#endif
      yx_work(s->y); /* a decoder step in the gap */
#endif
      if (hk < HK_COUNTS) continue;
#ifdef DMR_DECODE
      if (hk < 2 * HK_COUNTS && !dx_quiet(s->x, s->d.j)) continue; /* between the voice's bursts */
#endif
    } else {
      s->tp = t;
      for (i = 0; i < 4 && P - s->consumed >= 64u; i++) {
        int r = ds_count(&s->d, 2 * ones64(s->ring + (s->consumed & (RSZ - 1))) - 64);
        s->consumed += 64u;
#ifndef DS_NOSYNC
        if (r) hit(s, r);
#else
        (void)r;
#endif
      }
#ifdef DMR_DECODE
      if (s->x->nq) dx_poll(s->x, &s->d);
#elif defined(YSF_DECODE)
#ifdef YX_BENCH
      s->yk = (uint32_t)s->y->on;
#endif
      if (s->car || s->y->on) yx_poll(s->y, &s->d); /* (no search without a carrier: noise's
                                                        false syncs held the receiver) */
#endif
      hk += i;
      if (hk < 4 * HK_COUNTS) continue; /* never idle: housekeeping anyway */
    }
    hk = 0;
    if (housekeeping(api, s)) return;
    s->hkd = 1;
    s->tp = now(s);
  }
}

static void zero(void *p, uint32_t n) {
  while (n) ((volatile uint8_t *)p)[--n] = 0;
}

COLD static int go(const k6_api_t *api, st_t *s);

MAIN_COLD int k6_main(const k6_api_t *api) {
  st_t st, *s = &st;
  if (api->level < 2) return -3;
  zero(s, sizeof *s);
#ifdef DMR_DECODE
  {
    /* scratch: the matched filter's ring, the decoder, the DMA ring, all of them or nothing
       runs. Never the stack: the module call gets ~3 KB of it, and an overrun there wrecks the
       core's own RAM (2026-11-08: the report after it keyed the transmitter and hung) */
    uint32_t n = 0;
    uint8_t *sc = (uint8_t *)api->scratch(&n);
    if (n < DS_FRING + sizeof(dx_t) + RSZ) return -6; /* (no line: the release's library room
                                                          is a few bytes over what it needs) */
    s->d.f = (int8_t *)sc;
    s->x = (dx_t *)(sc + DS_FRING);
    zero(s->x, sizeof(dx_t));
    s->x->lcd_dirty = 1; /* the screen at once: "LISTENING" until a call's LC */
    s->ring = sc + DS_FRING + sizeof(dx_t);
    return go(api, s);
  }
#elif defined(YSF_DECODE)
  {
    /* scratch, as dmrrx: the filter's ring, the YSF decoder, the DMA ring, then the message. On
       an image with module API level 11 the DMA ring and the message go in the core's message
       buffer instead, outside the block (3,840 B: the ring and 18 s), and the block keeps the
       code, the filter's ring and the decoder */
    uint32_t n = 0, mn = 0;
    uint8_t *sc = (uint8_t *)api->scratch(&n), *mb = 0;
#ifdef YX_PLAY
    if (api->level >= 11) mb = (uint8_t *)api->msg_mem(&mn);
#ifdef YX_RAM0
    else mb = (uint8_t *)0x20000100u, mn = 0xF00u;   /* (the bench, before level 11: its place) */
#endif
#endif
    if (n < DS_FRING + sizeof(yx_t) + (mb ? 0 : RSZ) || (mb && mn < RSZ)) return -6;
    s->d.f = (int8_t *)sc;
    s->y = (yx_t *)(sc + DS_FRING);
    zero(s->y, sizeof(yx_t));
    if (mb) {
      s->ring = mb + ((mn - RSZ) & ~3u), mn = (mn - RSZ) & ~3u;
    } else {
      s->ring = sc + DS_FRING + sizeof(yx_t);
      mb = s->ring + RSZ, mn = n - (DS_FRING + sizeof(yx_t) + RSZ);
    }
    /* the message: at least YX_MSG_MIN superframes */
    if (!yx_mem(s->y, mb, mn, YX_MSG_MIN)) return -6;
    return go(api, s);
  }
#else
  {
    uint32_t ring[RSZ / 4];
    s->ring = (uint8_t *)ring;
    return go(api, s);
  }
#endif
}

COLD static int go(const k6_api_t *api, st_t *s) {
  if (rd(GPIOB) & (3u << 2)) return -4;
  s->apb2 = rd(RCC_APB2ENR);
  s->ahb = rd(RCC_AHBENR);
  wr(RCC_AHBENR, s->ahb | 1u); /* the DMA's registers read junk with its clock off */
  s->r33 = api->fd_read(0x33);
  s->r34 = api->fd_read(0x34);
  s->r47 = api->fd_read(0x47);
  s->r7e = api->fd_read(0x7E);
  s->r13 = api->fd_read(0x13);
  if ((s->r33 & 0x0100) && api->fd_write(0x33, (uint16_t)(s->r33 & ~0x0100)) != 0) {
    wr(RCC_AHBENR, rcc_back(rd(RCC_AHBENR), s->ahb, 1u));
    return -5;
  }
  api->fd_write(0x47, AF_MUTE);
  api->tune(FREQ_HZ, WIDE); /* away from the upload's frequency: no need to wait for it */
  api->fd_write(0x34, (uint16_t)((s->r34 & 0xFFF0) | 13));
  if (GAIN13) {
    api->fd_write(0x7E, (uint16_t)((s->r7e & 0x0FFF) | 0xB000)); /* AGC fixed at index 3 */
    api->fd_write(0x13, GAIN13);
  }
  api->delay_us(100000);
  s->floor = rssi(api); /* the floor: start on a clear channel */
  s->odr = rd(GPIOB_ODR) & SPK;
  wr(GPIOB_BSRR, SPK);
  wr(RCC_APB2ENR, s->apb2 | TIM17EN);
  wr_list(SETUP, sizeof SETUP / sizeof SETUP[0]);
  wr(DMA_CMAR1, (uint32_t)s->ring);
  wr(DMA_CCR1, (3u << 12) | (1u << 7) | (1u << 5) | 1u); /* PL very high, MINC, CIRC, EN */
  run(api, s);
  /* put it all back */
  wr_list(TEARDOWN, sizeof TEARDOWN / sizeof TEARDOWN[0]);
  wr(RCC_APB2ENR, rcc_back(rd(RCC_APB2ENR), s->apb2, TIM17EN));
  wr(RCC_AHBENR, rcc_back(rd(RCC_AHBENR), s->ahb, 1u));
  wr(s->odr ? GPIOB_BSRR : GPIOB_BRR, SPK);
  api->fd_write(0x47, (uint16_t)s->r47);
  api->fd_write(0x13, (uint16_t)s->r13);
  api->fd_write(0x7E, (uint16_t)s->r7e);
  api->fd_write(0x34, (uint16_t)s->r34);
  api->fd_write(0x33, (uint16_t)s->r33);
#ifdef YSF_DECODE
  return (int)s->y->nfr;
#else
  return s->nd;
#endif
}
