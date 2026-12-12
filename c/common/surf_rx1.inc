/* surf_rx1.inc: one receiver's SURF, the state machine, shared by every radio whose SURF listens
   and sweeps with the same chip: the UV-21 Pro (radios/uv21/surf/uv21_surf.c, where it was
   written, ports 15-20), the UV-5R Mini (which includes that file) and the RT-950 Pro (which
   gives each band to one of its two chips: radios/rt950/src/surf2.c). The shared core's "S1C"
   (docs/bk-core.md). SPDX-License-Identifier: MIT

   What is here: listen first, sweep while the middle's channel is quiet, park and play on a
   signal, hush on every retune (check_bar, sweep_step, park_step), the fast passes over the peaks
   between full sweeps (watch, fast_step; port 19), hold (hold_step; port 16), the CW wake
   (wake_look) and the history strip's ring of levels (hget .. hist_col; port 18). What is not:
   the screen, the keys and the chip calls, which differ by radio.

   The file that includes this one has included surf_core.inc and defined, before this point,
   its chip glue (read_at, read_hz, dbm, audio, hush, amfix and the rest surf_core.inc expects),
   its pacing (CHECK_US, PARK_US, CHK_MS, REFRESH_MS, SQ_DB, HYST_DB, HANG_MS, SFL_MS, WAKE_DB,
   WAKE_ABS, WAKE_FLOOR_MIN, WAKE_REST_MS, FULL_MS, FAST_MIN_MS, FAST_WF_MS, WMAX, HN) and the
   fields its sf_t carries (SF_EXTRA). It may define, else they do nothing:
     SR_FAST, SR_HIST       1 for the fast passes, the history strip (default 1)
     SR_MOVED(s)            first thing when the middle moves (the RT-950: the receiving chip)
     SR_WAKE_HZ(s)          the wake channel (default s->api->wake_hz; 0 none)
     SR_NO_WAKE(s)          1 while no wake look may run (the RT-950: PTT held)
     SR_OTHER(s, hz)        1 when another chip than the receiving one hears hz
     SR_WOKE(s, hz, d)      the wake heard, d dBm (the UV-21: s->api->wake)
     SR_NARROW(s)           the narrowest filter for a parked DSB or CW listen
     SR_SQ(s), SR_SQ16(s, h) where the squelch opens: dBm (default SQ_DB over the settled floor),
                            and in hold h dB under it, 1/16 dB (default SQ_DB over the middle's own floor)
     SR_COL_PUSHED(s)       after a column joins the history strip
   Moved here as it was (2026-12-08): the UV-21's register streams and pixels, and the RT-950's
   tests, are unchanged. */
#ifndef SR_FAST
#define SR_FAST 1
#endif
#ifndef SR_HIST
#define SR_HIST 1
#endif
#ifndef SR_MOVED
#define SR_MOVED(s)
#endif
#ifndef SR_WAKE_HZ
#define SR_WAKE_HZ(s) ((s)->api->wake_hz)
#endif
#ifndef SR_NO_WAKE
#define SR_NO_WAKE(s) 0
#endif
#ifndef SR_SQ
#define SR_SQ(s) ((s)->sfl + SQ_DB)              /* the squelch opens at this dBm */
#endif
#ifndef SR_SQ16
#define SR_SQ16(s, h) ((s)->hnf + (SQ_DB - (h)) * 16)   /* ... in hold, h dB under (1/16 dB, over the middle's floor) */
#endif
#ifndef SR_OTHER
#define SR_OTHER(s, hz) 0
#endif
#ifndef SR_WOKE
#define SR_WOKE(s, hz, d)
#endif
#ifndef SR_COL_PUSHED
#define SR_COL_PUSHED(s)
#endif
#ifndef SR_NARROW
#error "define SR_NARROW(s): the narrowest filter, for a parked DSB or CW listen"
#endif

static void moved(sf_t *s) {
  SR_MOVED(s);
  s->tuned = 0;
  s->hnf = HNF_NONE;
  if (!s->mon) {
    audio(s, 0);
    s->parked = 0;
    s->check = 1;
  }
}

/* the CW wake: one settled look at the wake channel (the UV-21's surf/uv21_surf.c says how it
   works). On a radio whose other chip owns the wake channel (SR_OTHER: the RT-950 across its
   split) the look doesn't touch the receiving chip, so it goes on in hold and while a station
   plays too */
static void wake_look(sf_t *s) {
  uint32_t hz = SR_WAKE_HZ(s);
  int d, hit, other = SR_OTHER(s, hz);
  s->t_wake = s->now;
  if (!hz || SR_NO_WAKE(s) || (int32_t)(s->now - s->t_rest) < 0) return;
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
    SR_WOKE(s, hz, d);
  }
}

static void check_bar(sf_t *s) {
  int d, i;
  s->check = 0;
  s->t_chk = s->api->ms();
  d = s->sel_dbm = read_at(s, C, CHECK_US);
  s->tuned = 1;
  if (d < s->sfl) s->sfl = d;
  if (s->stale && (d >= SR_SQ(s) || s->refine)) {
    for (i = C - KI; i <= C + KI && !s->qk; i++)
      if (bin_hz(s, i)) sweep_bin(s, i);
    if (s->qk) return;
    if (s->refine && refine_lens(s)) return;
    s->tuned = 0;
  }
  if (d >= SR_SQ(s)) {
    s->stale = 0;
    s->parked = 1;
    s->t_open = s->t_full = s->api->ms();
    if (!s->full) s->t_full -= REFRESH_MS;
    audio(s, 1);
    pm_heard(s);
  }
}

#if SR_FAST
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
#if SR_FAST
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
#if SR_FAST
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
    if (MD_ZIF(s->md)) SR_NARROW(s);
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
  if (d >= SR_SQ(s)) pm_heard(s);
  if (d >= SR_SQ(s) - HYST_DB) s->t_open = s->now;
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
  if (a >= SR_SQ16(s, (s->audio ? HYST_DB : 0))) s->t_open = s->now;
  else if (!s->audio) s->hnf += (d * 16 - s->hnf) / 16;
  s->parked = s->mon || s->now - s->t_open <= HANG_MS;
  if (s->parked != s->audio) audio(s, s->parked);
}

#if SR_HIST
#define HUNK 15                 /* a history level: none yet (not read on this scale) */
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
  SR_COL_PUSHED(s);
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
#endif
