/* sottogate.h: K6 Sotto TRX mic pre-emphasis, Take 10 two-stage adaptive-floor talk gate, and
   peak-riding AGC (adapted from USB TRX's c/k6/mod/usbtx.h and c/k6/mod/gateui.h for 5 ms
   8 kHz speech sub-blocks).

   Input: 80 samples @ 16 kHz (level 22 KM_MIC_OPEN_16K, decimated 2:1 in-place into 40 @ 8 kHz)
   or 40 @ 8 kHz (level 20 fallback). Two 5 ms calls fill one 80-sample 10 ms block for
   slim_encode10(), using only 120 int16 samples (240 B) of scratch.

   Internal dB scale is Q2 (4 units = 1 dB) so every threshold fits in a Thumb-1 8-bit immediate;
   floor and peak keep 4 extra fractional bits (Q6 = 1/16 Q2) for smooth 1/16 tracking.
   Uses the same (mute, win, open) triple USB TRX saves at 0x19FE60:
     - mute: 5 ms steps of quiet before muting (8..30; Take 10 Setting 2 home: 16 = 80 ms)
     - win:  5 ms steps before cold +3 dB hysteresis latches (mute..80; home: 50 = 250 ms)
     - open: dB over adaptive room floor to reopen inside win (5..8; home: 5 dB; cold: +8 dB)

   No writable statics, integer-only, zero divisions. SPDX-License-Identifier: MIT */
#ifndef K6_SOTTOGATE_H
#define K6_SOTTOGATE_H
#include <stdint.h>

#define SG_HALF 40u
#define SG_BLK 80u
#define SG_MARGIN 20         /* 5 dB in Q2 (4 = 1 dB) */
#define SG_HYST 12           /* 3 dB cold-lock hysteresis */
#define SG_REL 120           /* 30 dB below recent voice peak */
#define SG_GRACE 5u          /* 25 ms before hang taper starts */
#define SG_FLOOR_MIN (32 << 4)
#define SG_FLOOR_MAX (224 << 4)
#define SG_FLOOR_INIT (104 << 4)
#define SG_AGC_TOP 16000
#define SG_AGC_G0 1024
#define SG_AGC_MIN 64
#define SG_AGC_MAX 8192

/* Word aligned, so a copy is one load and store, not a call to __aeabi_uread4 (modules link no library). */
typedef struct __attribute__((aligned(4))) {
  uint8_t mute, win, open, off;
} sg_cfg_t;

typedef struct {
  sg_cfg_t cfg;
  uint8_t state, mic_16k, settled, _pad;
  int32_t lv, floor, peak, agc, dc, pre_prev;
  uint32_t quiet_n, env, ticks;
} sg_t;

static inline int16_t sg_sat16(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }

static int32_t sg_db4(uint32_t m) {
  int32_t b = 0;
  if (!m) return 0;
  while (m >> (b + 1)) b++;
  return b * 24 + (b >= 3 ? (int32_t)((m >> (b - 3)) & 7u) * 3 : 0);
}

static void sg_init(sg_t *g, const sg_cfg_t *cfg, int mic_16k) {
  g->cfg = *cfg;
  g->floor = SG_FLOOR_INIT;
  g->lv = (SG_FLOOR_INIT >> 4) - 16;
  g->peak = SG_FLOOR_INIT + (96 << 4);
  g->agc = SG_AGC_G0;
  g->dc = g->pre_prev = 0;
  g->quiet_n = cfg->win;
  g->env = cfg->off ? 256u : 0u;
  g->ticks = 0;
  g->state = cfg->off ? 0u : 2u;
  g->mic_16k = (uint8_t)(mic_16k != 0);
  g->settled = 0;
}

/* Process one 5 ms half-block IN PLACE (80@16k or 40@8k -> io[0..39]@8k).
   mode: 0 = settle discard, 1 = settle + seed room floor, 2 = live Take 10 gate + AGC. */
static int sg_step(sg_t *g, int16_t *io, int mode) {
  int32_t dc = g->dc, prev = g->pre_prev, pk = 0, floor = g->floor, lv, fl, df, pk2, agc = g->agc, gain;
  uint32_t i, sum = 0, env = g->env, qn = g->quiet_n;
  uint8_t st = g->state;
  int quiet = 0, m16 = g->mic_16k;

  for (i = 0; i < SG_HALF; i++) {
    int32_t v;
    if (m16) {
      int32_t x0 = io[2u * i], x1 = io[2u * i + 1u];
      v = ((x0 - ((prev * 5) >> 3)) + (x1 - ((x0 * 5) >> 3))) >> 1;
      prev = x1;
    } else {
      int32_t x = io[i];
      dc += x - (dc >> 8), x -= dc >> 8;
      v = x - ((prev * 3) >> 3);
      prev = x;
    }
    v = sg_sat16(v);
    io[i] = (int16_t)v;
    if (v < 0) v = -v;
    sum += (uint32_t)v;
    if (v > pk) pk = v;
  }
  g->dc = dc, g->pre_prev = prev;
  if (!mode) return 0;

  lv = sg_db4(sum >> 5);
  if (mode == 1) {
    int32_t lv6 = lv << 4;
    if (lv6 < SG_FLOOR_MIN) lv6 = SG_FLOOR_MIN;
    if (lv6 > SG_FLOOR_MAX) lv6 = SG_FLOOR_MAX;
    floor = g->settled ? floor + ((lv6 - floor) >> 2) : lv6;
    g->floor = floor, g->settled = 1, g->lv = floor >> 4, g->peak = floor + (96 << 4);
    return 0;
  }

  g->ticks++;
  lv = g->lv + ((lv - g->lv + 1) >> 1);
  g->lv = lv;

  fl = floor >> 4;
  df = lv - fl;
  if (df < 0 || (st == 2u && df < SG_MARGIN)) floor += df;
  else if (df < 24 && !(g->ticks & 3u)) floor++;
  if (floor < SG_FLOOR_MIN) floor = SG_FLOOR_MIN;
  if (floor > SG_FLOOR_MAX) floor = SG_FLOOR_MAX;
  g->floor = floor, fl = floor >> 4;

  {
    int32_t p = (lv << 4) > g->peak ? (lv << 4) : g->peak - 3;
    int32_t pmin = floor + (72 << 4);
    if (p < pmin) p = pmin;
    g->peak = p, pk2 = p >> 4;
  }

  if (g->cfg.off) {
    st = 0u, env = 256u;
  } else {
    /* Margin m = min(lv - (floor+5 dB), lv - (peak-30 dB)): quiet <=> m<0, open <=> m>=hyst. */
    int32_t m = lv - (fl + SG_MARGIN), pm = lv - (pk2 - SG_REL);
    int32_t wh = ((int32_t)g->cfg.open << 2) - SG_MARGIN;
    if (pm < m) m = pm;
    if (wh < 0) wh = 0;
    quiet = m < 0;
    if (st == 2u) {
      if (m >= SG_HYST) st = 0u, qn = 0u;
    } else if (st == 1u) {
      if (m >= wh) st = 0u, qn = 0u;
      else if (++qn >= g->cfg.win) st = 2u;
    } else {
      if (m >= SG_HYST) qn = qn > 4u ? qn - 4u : 0u;
      else if (!quiet) { if (qn) qn--; }
      else if (++qn >= g->cfg.mute) st = qn < g->cfg.win ? 1u : 2u;
    }
    if (st) env = env > 128u ? env - 128u : 0u;
    else if (quiet && qn > SG_GRACE) env = env > 56u ? env - 24u : 32u;
    else env = env < 128u ? env + 128u : 256u;
  }
  g->state = st, g->quiet_n = qn, g->env = env;

  if (!st && !quiet) {
    while (pk && ((uint32_t)(pk * agc) >> 22) && agc > SG_AGC_MIN) agc -= (agc >> 3) + 1;
    if (((uint32_t)(pk * agc) >> 20) < 3u && agc < SG_AGC_MAX) agc += (agc >> 6) + 1;
    g->agc = agc;
  }

  gain = (agc * (int32_t)env) >> 8;
  for (i = 0; i < SG_HALF; i++) io[i] = sg_sat16((io[i] * gain) >> 8);
  return !st;
}

#endif
