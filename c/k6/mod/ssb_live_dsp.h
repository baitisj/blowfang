/* Live SSB: audio samples in, RFIC commands out, one slot (250 us) at a time. Fixed point, no
 * statics, no divides, so it runs in a K6 module and in tests/test_ssb_live.py alike. Include a table
 * header from tools/ssb_live_tables.py first (SL_*, sl_*).
 *
 * Each slot takes SL_K samples and gives a REG_70 gain (carrier phase) and a REG_36 word
 * (amplitude). A complex band-pass makes the voice's analytic signal. Its phase goes to the
 * closed-loop tracker of tools/upstream_ssb/mini_fmssb.py, its level through a peak-riding
 * gain control to the PA-loop planner of tools/ssb_paon_gen.py plan(). Levels are dB in Q8,
 * phases 1/65536 turn.
 *
 * Tyler F. Carr's, from flux_radio (github.com/tcarwash/flux_radio, c/k6/mod/ssb_live_dsp.h at
 * 20e54b32, 2026-12-23), unchanged but for this note. The K6's USB transceiver (c/k6/mod/usbtx.h)
 * runs it with c/k6/mod/usbtx_tables.h. SPDX-License-Identifier: MIT */
#ifndef SSB_LIVE_DSP_H
#define SSB_LIVE_DSP_H
#include <stdint.h>

/* SL_AHEAD: slots the planner sees ahead, half its smoothing window */
#define SL_RING 32u
#ifndef SL_TWICE
#define SL_TWICE 1           /* 0: a slot's level is the mean of its ends, which saves a filter run */
#endif
#ifndef SL_POLL
#define SL_POLL(mic) (void)(mic) /* called every few microseconds, to keep the mic's samples on time */
#endif
#define SL_AT(i) ((i) & (SL_RING - 1))

typedef struct {
  int16_t x[2 * SL_TAPS];    /* the last SL_TAPS samples, twice, so they are always in a row */
  uint32_t n;                /* slots so far */
  uint32_t xi;
  int32_t peak;              /* Q16 dB, the level that gets full output */
  int32_t last;              /* Q8 dB, at the last slot's end */
  int32_t near;              /* Q8 dB, the last syllable's level */
  int32_t f, b, carry;       /* Q8: filtered APC target, gate bias gain, APC rounding error */
  uint32_t tx;               /* phase on the air */
  int16_t s[SL_RING];        /* Q7: APC target the loop needs for each slot's level */
  int16_t want[SL_RING];
  uint16_t ph[SL_RING];      /* voice phase at each slot's end */
  uint16_t word[SL_RING];
  void *mic;                 /* for SL_POLL */
  uint32_t ramp, turn;       /* 1/2^32 turn: moves the voice by ramp * SL_RATE a second, set after sl_init */
  int32_t lsb;               /* the voice upside down: then ramp has to move it back up, see SL_LSB_RAMP */
#ifdef SL_BANDS
  int32_t vhf; /* 2 m instead of 70 cm */
  int32_t cap; /* the highest APC target: FM's at the radio's power setting */
  int32_t top; /* Q8 dB, the level of the voice's peaks on the map */
  int32_t on;  /* SL_FULL: slots the carrier stays on, or, negative, off */
#endif
} sl_t;

/* atan(2^-i) in 1/2^24 turn */
static const uint32_t sl_atan[14] = {2097152, 1238021, 654136, 332050, 166669, 83416, 41718,
                                     20860, 10430, 5215, 2608, 1304, 652, 326};
/* 256 * 20 log10(1 + i / 32) */
static const uint16_t sl_db[33] = {0, 68, 135, 199, 262, 323, 382, 440, 496, 551, 604, 657, 708, 758,
                                   807, 855, 902, 947, 992, 1036, 1079, 1121, 1163, 1203, 1243, 1282, 1321,
                                   1359, 1396, 1433, 1469, 1505, 1541};

/* -> angle, and the magnitude's level (Q8 dB, with CORDIC's fixed gain) */
static uint16_t sl_polar(int32_t i, int32_t q, int32_t *level) {
  uint32_t a = 0, k, m, u;
  int32_t e = 24 * 1541;
  if (i < 0) i = -i, q = -q, a = 1u << 23;
  for (k = 0; k < 14; k++) {
    int32_t t = i;
    if (q > 0) i += q >> k, q -= t >> k, a += sl_atan[k];
    else i -= q >> k, q += t >> k, a -= sl_atan[k];
  }
  m = (uint32_t)(i > 0 ? i : 1);
  while (m < (1u << 24)) m <<= 1, e -= 1541;
  while (m >= (1u << 25)) m >>= 1, e += 1541;
  u = m & 0xFFFFFFu, k = u >> 19;
  *level = e + sl_db[k] + (int32_t)(((sl_db[k + 1] - sl_db[k]) * ((u >> 11) & 255u)) >> 8);
  return (uint16_t)((a + 128u) >> 8);
}

/* the last sample wanted is x[SL_TAPS - 1]; the filter's second half mirrors its first */
static uint16_t sl_analytic(const int16_t *x, int32_t *level, void *mic) {
  int32_t i = 0, q = 0, a, b;
  const int16_t *y = x + SL_TAPS;
  unsigned k;
  for (k = 0; k < SL_TAPS / 2; k++) {
    if (!(k & 7u)) SL_POLL(mic);
    a = *x++, b = *--y;
    i += (a + b) * sl_ci[k], q += (a - b) * sl_cq[k];
  }
  SL_POLL(mic);
  return sl_polar(i >> 2, q >> 2, level);
}

/* The phase can only be pushed well one way, so LSB goes out as USB does, 300-2800 Hz above where the carrier
 * would be, with the carrier SL_LSB_HZ lower to make up for it. */
#define SL_LSB_HZ 3100u
#define SL_LSB_RAMP (SL_LSB_HZ * (0xffffffffu / SL_RATE))

#ifndef SL_MAP
#define SL_MAP sl_map
#endif
#ifndef SL_MAP_SHIFT
#define SL_MAP_SHIFT 0 /* a map past an APC target of 127 is in Q7 */
#endif

/* PA current, as an APC target, at output level v */
static int32_t sl_current(const sl_t *s, int32_t v) {
  (void)s;
  v -= SL_MAP_LO * 256;
  if (v < 0) v = 0;
  if (v > (SL_MAP_N - 1) * 256 - 1) v = (SL_MAP_N - 1) * 256 - 1;
  return (SL_MAP[v >> 8] + (((SL_MAP[(v >> 8) + 1] - SL_MAP[v >> 8]) * (v & 255)) >> 8)) << SL_MAP_SHIFT;
}

/* A band whose driver codes hardly change the level sends one code and leaves it all to the APC. */
#ifndef SL_DRV
#define SL_DRV(c) sl_drv[c]
#define SL_LV(c) sl_lv[c]
#define SL_FLOOR (sl_lv[SL_CODES - 1] + SL_BIAS)
#define SL_SMOOTH sl_smooth
#define SL_PM(c) sl_pm[c]
#endif
/* A PA that can't hold the levels between a whisper and FM's: SL_FULL sends FM's own carrier while there is voice, so
 * only the phase follows it. SL_GATE: how far under the peaks voice still counts. The mic hears that carrier switch, so
 * it stays on for SL_STAY slots after the voice and then off for SL_REST: without that, silence keeps itself on. */
#ifndef SL_FULL
#define SL_FULL 0
#endif
#ifndef SL_GATE
#define SL_GATE (-20 * 256)
#endif
#define SL_HOLD 8u
#ifndef SL_STAY
#define SL_STAY 160
#endif
#ifndef SL_REST
#define SL_REST 40
#endif

static void sl_init(sl_t *s) {
  uint32_t i;
#ifdef SL_BANDS
  int32_t vhf = s->vhf, cap = s->cap; /* the caller sets these first: the rest depends on them */
#endif
  for (i = 0; i < sizeof *s / 4; i++) ((uint32_t *)(void *)s)[i] = 0;
#ifdef SL_BANDS
  s->vhf = vhf, s->cap = cap;
  s->top = (SL_MAP_LO + SL_MAP_N - 1) * 256;
  while (s->top > SL_MAP_LO * 256 && sl_current(s, s->top) > cap * SL_HEAD) s->top -= 64;
#endif
  s->peak = SL_PEAK_MIN * 65536;
  s->f = SL_REST_APC * 256;
  s->b = SL_BIAS;
  for (i = 0; i < SL_RING; i++) {
    s->want[i] = -60 * 256;
    s->s[i] = SL_REST_APC * 128;
    s->word[i] = (uint16_t)(SL_REST_APC << 8 | SL_DRV(SL_CODES - 1));
  }
}

/* SL_K samples in; *gain is REG_70's gain for the slot that starts now, *word is REG_36 for half
 * a slot later. */
static void sl_step(sl_t *s, const int16_t *in, uint8_t *gain, uint16_t *word) {
  uint32_t n = s->n++, p, i, lo, hi, c;
  int32_t level, w, v, d;
  for (i = 0; i < SL_K; i++) {
    s->x[s->xi] = s->x[s->xi + SL_TAPS] = in[i];
    if (++s->xi == SL_TAPS) s->xi = 0;
    if (SL_TWICE && i == SL_K / 2 - 1) sl_analytic(s->x + s->xi, &level, s->mic);
  }
  c = sl_analytic(s->x + s->xi, &w, s->mic);
  s->turn += s->ramp;
  s->ph[SL_AT(n)] = (uint16_t)((s->lsb ? 0u - c : c) + (s->turn >> 16));
  if (!SL_TWICE) level = (w + s->last) / 2, s->last = w;

  SL_POLL(s->mic);
  /* Gain control: full output follows the voice's peaks up at once and down slowly. */
  s->peak -= SL_RELEASE;
  if (s->peak < SL_PEAK_MIN * 65536) s->peak = SL_PEAK_MIN * 65536;
  if (level * 256 > s->peak) s->peak = level * 256;
  w = level - (s->peak >> 8) + SL_CLIP;
  if (w > 0) w = 0;
  /* Between words, push the mic input's hiss down by twice what it is under SL_QUIET. */
  s->near -= SL_FADE;
  if (level > s->near) s->near = level;
  /* Weak syllables and consonants come up, by SL_COMP / 256 of what they are under the loudest. */
  d = (((s->peak >> 8) - s->near) * SL_COMP) >> 8;
  w += d < SL_BOOST ? d : SL_BOOST;
  if (s->near < SL_QUIET) w -= 2 * (SL_QUIET - s->near);
  if (w < -60 * 256) w = -60 * 256;
  s->want[SL_AT(n)] = (int16_t)(w += SL_TRIM + SL_BIAS);
  v = SL_FLOOR;
  s->s[SL_AT(n)] = (int16_t)((sl_current(s, w > v ? w : v) + ((SL_KB * SL_BIAS) >> 12)) >> 1);

  /* APC target for slot p: the smoothed need, with the target filter's lag undone. */
  p = n - SL_AHEAD;
  for (v = 0, i = 0; i <= 2 * SL_AHEAD; i++) v += s->s[SL_AT(n - i)] * SL_SMOOTH[i];
  v = (v >> 11) + s->carry;
  if (v < 0x36 * 256) v = 0x36 * 256;
  if (v > SL_APC_MAX * 256) v = SL_APC_MAX * 256;
  w = (v + 128) >> 8;
  s->carry = v - w * 256;

  SL_POLL(s->mic);
  /* Driver code: what the wanted level needs at the gate bias the loop has now. */
  v = s->want[SL_AT(p)] - s->b;
  for (c = 0; !SL_FULL && c < SL_CODES - 1; c++)
    if (v * 2 > SL_LV(c) + SL_LV(c + 1)) break;
  s->word[SL_AT(p)] = (uint16_t)((uint32_t)w << 8 | SL_DRV(c));
  for (i = 0; i < 2; i++) {
    s->f += ((w * 256 - s->f) * SL_TS) >> 12;
    d = s->f - sl_current(s, SL_LV(c) + s->b) - ((SL_KB * s->b) >> 12);
    s->b += (d * (d > 0 ? SL_UP : SL_DOWN) + 2048) >> 12;
    if (s->b < -25 * 256) s->b = -25 * 256;
    if (s->b > 22 * 256) s->b = 22 * 256;
  }
  *word = s->word[SL_AT(p - SL_LATE)];
#ifdef SL_BANDS
  if (SL_FULL) {
    for (i = 0, v = -32768; i < SL_HOLD; i++) {
      d = s->want[SL_AT(p - SL_LATE + SL_HOLD / 2 - i)];
      if (d > v) v = d;
    }
    if (s->on < 0) s->on++;
    else if (v > SL_GATE + SL_TRIM + SL_BIAS) s->on = SL_STAY;
    else if (s->on && !--s->on) s->on = -SL_REST;
    *word = (uint16_t)(s->on > 0 ? SL_FULL_WORD : SL_REST_APC << 8 | SL_DRV(SL_CODES - 1));
  }
#endif

  SL_POLL(s->mic);
  /* Phase: be where slot p should start by the end of the slot before it. */
  v = (int32_t)(uint16_t)(s->ph[SL_AT(p - 1)] - SL_PM(c) - s->tx + SL_WINDOW) - SL_WINDOW;
  for (lo = 0, hi = SL_GAINS - 1; lo < hi;) {
    uint32_t mid = (lo + hi) >> 1;
    if (v > sl_adv[mid] + sl_adv[mid + 1]) lo = mid + 1;
    else hi = mid;
  }
  s->tx += (uint32_t)(sl_adv[lo] * 2);
  *gain = (uint8_t)lo;
}
#endif
