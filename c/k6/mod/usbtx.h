/* usbtx.h: the USB VFO's transmit half (c/k6/mod/usbtrx.c builds c/k6/mod/usbvfo.c with it, API
   level 21; docs/k6-usbvfo.md). Polar SSB, Tyler F. Carr's way (flux_radio PR 46 and after, MIT:
   his c/k6/mod/ssb_live_dsp.h, unchanged, on his tables for our chip, the FD6818 0x4819):

   - the carrier sits UV_TX_DIAL_HZ (1200 Hz) under the dial (tx_hz), so the voice goes out
     300-2800 Hz over the dial, where the receive half hears it;
   - the FSK modem holds one bit, and REG_70's tone-2 gain sets how far over the carrier it is:
     628 Hz at gain 0 to 5014 at 96 on our K6 (fskhold.c, run k6-fskhold-b, 2026-12-25; the steps
     in c/k6/mod/usbtx_tables.h, tools/k6_usbtx_tables.py);
   - the mic's 8 kHz samples, two a 250 us slot, go through his live DSP: a complex band-pass,
     the phase tracked slot by slot through the gain table (with each driver code's own phase
     shift), the level through a peak-riding gain control to his PA-loop planner, which sends an
     APC target (REG_36's high byte, no higher than SL_APC_MAX: the radio's low-power APC on 2 m,
     60 on 70 cm, where our K6's power loop is steady) smoothed with 2 ms of lookahead and its
     loop's lag undone, and the driver code the modelled gate bias needs. REG_36 goes out SL_LATE
     slots after the phase it belongs to: on 70 cm Tyler's 8 (2 ms, his REG_70 about 1.86 ms
     slower to the air), on 2 m none (our power loop is the slower path there, docs/k6-usbvfo.md);
   - each slot is two pairs for the base's player (level 21's ssb(): TIM15's mic interrupt writes
     REG_70 then REG_36 every sample, each word checked against the radio's low power), every
     REG_36 word cut to the radio's own low power word read after tx_on, so no pair can fail;
   - At the end of each over AG7EW in CW, a UV_CW_HZ tone (gain held) keyed by the envelope:
     PACTL on at the voice's loudest, off between.

   The over ends when PTT is let go (UV_PTT_MS up), a key is pressed, UV_TX_MAX_MS passes, or the
   player stops on a bad word. -D UV_TX_TEST=MS (a bench build): MS ms after the start it keys
   by itself for MS ms with a test tone (UV_TX_TEST_HZ, 1000 Hz, at full scale; with
   UV_TX_TEST_HZ2 a second tone, each at half scale) in place of the mic, so a bench run needs no
   hands and no sound (the cable may stay in). One tone is the clean check (where it lands, the
   lower sideband's image); two tones check the envelope through the PA's own loop.
   SPDX-License-Identifier: MIT */
#ifndef K6_USBTX_H
#define K6_USBTX_H

#ifndef UV_TX_DIAL_HZ
#define UV_TX_DIAL_HZ 1200u      /* Tyler's: the phase reaches 580 Hz under the dial, 3800 over */
#endif
#ifndef UV_TX_CW                         /* AG7EW in CW at each over's end: bench overs always; the */
#define UV_TX_CW 0                       /* operator's off (Jeff 2026-12-25: he identifies by voice) */
#endif
#ifndef UV_TX_MAX_MS
#define UV_TX_MAX_MS 60000u
#endif
#define UV_TX_RING 256u          /* pairs: 32 ms of the player's 8 kHz */
#define UV_MIC_RING 512u         /* samples: 32 ms at 16 kHz (level 22), 64 ms at 8 kHz (level 21) */
#define UV_CW_UNIT 320u          /* samples a Morse unit: 40 ms, 30 wpm */
#define UV_CW_N 52               /* AG7EW in units, first in bit 0, 1 = tone */
#ifndef UV_TX_TEST_HZ
#define UV_TX_TEST_HZ 1000u
#endif
#ifndef UV_TX_TEST_HZ2
#define UV_TX_TEST_HZ2 0u
#endif
#ifndef UV_MIC_GAIN
#define UV_MIC_GAIN 0            /* REG_7D's mic sensitivity [4:0] while keyed, 0-31 (digital DSP gain
                                    downstream of the GP0 1-bit tap: 0 dB effect on GP0, so 0 keeps the
                                    digital FM voice path quiet while REG_18 runs hot); -1 leaves base's */
#endif
#ifndef UV_MIC_PGA
#define UV_MIC_PGA 0xF807u       /* REG_18 analog mic PGA bits OR'd while keyed (ahead of the GP0
                                    1-bit sigma-delta converter, docs/k6-mic-probe.md); 0: base's */
#endif
#ifndef UV_MIC_SETTLE_MS
#define UV_MIC_SETTLE_MS 150u    /* ms of GP0 samples discarded after KM_MIC_OPEN* with PA muted so the
                                    mic-bias turn-on step (-10 dBFS) never blasts the air or latches
                                    s->peak (flux_radio ssb_live.c waits ~140 ms) */
#endif
#ifndef UV_PREEMPH
#define UV_PREEMPH 2             /* 0: flat; 1: gentle (3/8 @ 16k, 2/8 @ 8k); 2: T1 winner (5/8 @ 16k,
                                    +7 dB tilt / -8.4 dB rumble cut; 3/8 @ 8k); 3: strong (6/8 @ 16k) */
#endif
#ifndef UV_TX_TEST_RAMP
#define UV_TX_TEST_RAMP 0        /* 1: the test tone steps down 6 dB every 2 s, 0 to -48 dB, and again
                                    (output against input level: a loud voice that came out weaker) */
#endif
#ifndef UV_TX_TEST_MIC
#define UV_TX_TEST_MIC 0         /* 1: the bench build's over takes the mic, not the test tone */
#endif
#define UV_STOPPED(t) ((t)->ring.bad == 2u ? "TX: CUT (TIMEOUT)" : "TX: PLAYER STOPPED")
#define UV_PH(hz) ((uint32_t)(((uint64_t)(hz) << 32) / 8000u))       /* 8 kHz sample turn, 2^32 a turn */
#define UV_PH_16K(hz) ((uint32_t)(((uint64_t)(hz) << 32) / 16000u))  /* 16 kHz sample turn, 2^32 a turn */

/* the module has no run-time library: ssblive_core.h's divides */
unsigned __aeabi_uidiv(unsigned n, unsigned d) {
  unsigned q = 0, bit = 1;
  if (!d) return 0;
  while (!(d & 0x80000000u) && d < n) {
    d <<= 1;
    bit <<= 1;
  }
  while (bit) {
    if (n >= d) {
      n -= d;
      q |= bit;
    }
    d >>= 1;
    bit >>= 1;
  }
  return q;
}
int __aeabi_idiv(int n, int d) {
  unsigned q = __aeabi_uidiv(n < 0 ? 0u - (unsigned)n : (unsigned)n, d < 0 ? 0u - (unsigned)d : (unsigned)d);
  return (n < 0) != (d < 0) ? -(int)q : (int)q;
}

/* Tyler F. Carr's live SSB (c/k6/mod/ssb_live_dsp.h, from flux_radio) on his 0x4819 PA/driver
   tables + 300-2800 Hz FIR with our K6's held-FSK steps (c/k6/mod/usbtx_tables.h) */
/* the gate (SL_QUIET, Q8 dB), the gain control's floor (SL_PEAK_MIN, dB), mic sensitivity
   (REG_7D [4:0], -1: the base's), PA hush threshold (Q8 dB), pre-emphasis mode (0..3), analog
   mic PGA OR mask (REG_18, 0: base's) and upward-compression cap (SL_BOOST, Q8 dB) of one over.
   Right after the sl_t in uv_tx_t, so that -D UV_LADDER can point the DSP's macros at them. */
typedef struct {
  int32_t quiet, peak_min, mic_gain;
  int32_t hush;                /* Q8 dB: initial noise floor (0: disable PA hush) */
  int32_t margin;              /* Q8 dB above adaptive hush_floor to close; cold opens +UV_HUSH_HYST */
  int32_t rel;                 /* Q8 dB below peak (smoothed, unboosted) to close; cold opens +HYST */
  int32_t hang;                /* slots of quiet before 0x0040 PA mute (beats RX AGC hiss climb) */
  int32_t warm;                /* slots of quiet before cold +UV_HUSH_HYST reopen lock latches */
  int32_t warm_hyst;           /* Q8 dB extra reopen margin while warm-muted (0..1 dB) */
  int32_t grace;               /* slots of quiet before progressive APC taper starts */
  int32_t mic_pga, preemph, boost;
} uv_knobs_t;
#ifndef UV_QUIET_INIT
#define UV_QUIET_INIT 27648      /* 108 dB Q8 initial expander knee; tracks hush_floor + 2 dB */
#endif
#ifndef UV_HUSH
#define UV_HUSH 28160            /* 110 dB Q8 initial noise floor estimate; 0: disable PA hush */
#endif
#ifndef UV_HUSH_MARGIN
#define UV_HUSH_MARGIN (5 * 256) /* 5 dB Q8 above symmetric room floor to close; cold opens +8 dB */
#endif
#ifndef UV_HUSH_HYST
#define UV_HUSH_HYST (3 * 256)   /* 3 dB Q8 cold-pause Schmitt hysteresis between close and open */
#endif
#ifndef UV_HUSH_REL
#define UV_HUSH_REL (30 * 256)   /* Q8 dB below peak to close (spares quiet unstressed words) */
#endif
#ifndef UV_HUSH_HANG
#define UV_HUSH_HANG 320u        /* slots: 80 ms PA mute (Take 10 rung 2, the operator's pick) */
#endif
#ifndef UV_HUSH_WARM
#define UV_HUSH_WARM 1000u       /* slots: 250 ms warm-muted window (soft words reopen easily) */
#endif
#ifndef UV_HUSH_WARM_HYST
#define UV_HUSH_WARM_HYST 0      /* Q8 dB extra reopen margin while warm-muted (0 = thr_close) */
#endif
#ifndef UV_HUSH_GRACE
#define UV_HUSH_GRACE 100u       /* slots: 25 ms untouched before progressive APC taper starts */
#endif
#ifndef UV_HUSH_TAPER_MIN
#define UV_HUSH_TAPER_MIN 16u    /* hush_env taper floor during hang (APC ~45: silent < 75 ms) */
#endif
#ifndef UV_HUSH_REL_STEP
#define UV_HUSH_REL_STEP 8u      /* hush_env step/slot after PA mute triggers (finishes to 0x0040) */
#endif
#ifndef UV_HUSH_ATK_STEP
#define UV_HUSH_ATK_STEP 8u      /* hush_env step/slot on attack (32 slots = 8 ms clickless fade-in) */
#endif
#ifndef UV_HUSH_APC_MIN
#define UV_HUSH_APC_MIN 44u      /* 2 m APC cutoff floor during glide (below PA conduction) */
#endif
#ifndef UV_HUSH_GAIN
#define UV_HUSH_GAIN 0u          /* REG_70 gain parked ONLY once fully muted (hush_env == 0): -572 Hz */
#endif
#define UV_HUSH_WORD 0x0040u     /* APC 0, the driver at its least: the ladder probe's off word */
/* Dynamic SL_QUIET via uv_knobs_t (right after sl_t in uv_tx_t): tracks hush_floor + 2 dB so
   SL_BOOST never pumps room noise up by +15 dB during the hang, without touching ssb_live_dsp.h. */
#ifndef SL_QUIET
#define SL_QUIET (((const uv_knobs_t *)(const void *)(s + 1))->quiet)
#endif
#ifdef UV_LADDER
#define SL_PEAK_MIN (((const uv_knobs_t *)(const void *)(s + 1))->peak_min)
#define SL_BOOST (((const uv_knobs_t *)(const void *)(s + 1))->boost)
#define UV_RUNG_N 4u
/* {hang_slots, warm_slots, warm_hyst_q8} — Take 10 ladder (all +5 dB, 30 dB rel, 25 ms grace):
   Decouples RF PA mute (0x0040 at 70-80 ms, beating IC-7100 AGC climb on APC=45 so hiss stays
   ~5 ms) from cold-gate +3 dB hysteresis (waits 200-250 ms so soft words after 70-100 ms gaps
   like "meters"/"eight"/"is" still wake easily at +5..+6 dB):
   0: short mute (70 ms PA mute, 200 ms warm window, +5 dB warm reopen)
   1: anti-chatter guard (70 ms PA mute, 200 ms warm window, +6 dB warm reopen)
   2: default (80 ms PA mute, 250 ms warm window, +5 dB warm reopen): wider cushion
   3: Take 9 R2 control (110 ms coupled PA mute + cold lock, direct A/B baseline) */
static const int32_t UV_RUNGS[UV_RUNG_N][3] = {
    {280, 800, 0},
    {280, 800, 1 * 256},
    {320, 1000, 0},
    {440, 440, 0},
};
#else
#ifndef SL_PEAK_MIN
#define SL_PEAK_MIN 134          /* matches K6 GP0 speech peaks (-33..-18 dBFS -> 137..152 dB) */
#endif
#endif
#include "usbtx_tables.h"
#include "ssb_live_dsp.h"

/* sin over a quarter turn in 32 steps, Q15 */
static const int16_t UV_SIN[33] = {
    0,
    1608,
    3212,
    4808,
    6393,
    7962,
    9512,
    11039,
    12539,
    14010,
    15446,
    16846,
    18204,
    19519,
    20787,
    22005,
    23170,
    24279,
    25329,
    26319,
    27245,
    28105,
    28898,
    29621,
    30273,
    30852,
    31356,
    31785,
    32137,
    32412,
    32609,
    32728,
    32767,
};

static const uint32_t UV_CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

#ifndef UV_GATE_UI
#ifdef UV_LADDER
#define UV_GATE_UI 0             /* the ladder sets the gate itself */
#else
#define UV_GATE_UI 1             /* the settings screen (gateui.h) */
#endif
#endif

#define UV_BLK 32u               /* 8 kHz mic samples a read: 16 slots, 4 ms */
#define UV_BLK_16K 64u           /* 16 kHz mic samples a read: 16 slots, 4 ms */

/* the talk gate's values, as gateui.h changes and keeps them: the mute and the easy window's end in
   5 ms steps after the last talk (win = mute: no window), the level over the floor that reopens it
   inside the window, in dB */
typedef struct {
  uint8_t mute, win, open;
} uv_gate_t;
#define UV_GATE_HOME {UV_HUSH_HANG / 20u, UV_HUSH_WARM / 20u, (UV_HUSH_MARGIN + UV_HUSH_WARM_HYST) / 256}

#if UV_GATE_UI
/* the level each 4 ms of the over, for gateui.h: at the scratch's end, behind it the picture's
   rows, so it outlives the over */
#define UV_GATE_LV 512u              /* 2 s; a power of two */
typedef struct {
  uint32_t n;                        /* levels noted this over; lv is a ring */
  uint8_t lv[UV_GATE_LV];            /* dB over the floor, 0-24 */
} uv_gate_log_t;
#define UV_GATE_ROOM ((uint32_t)sizeof(uv_gate_log_t) + 480u)
#endif

typedef struct {
  sl_t sl;
  uv_knobs_t k;                /* right after sl: UV_LADDER's macros find it at &sl + 1 */
  int16_t mic[UV_MIC_RING];
  int16_t blk[UV_BLK_16K];
  uint16_t keep[11];
  uint16_t r18_used;           /* REG_18 written during this over (reported in uv_mic_say) */
  uint16_t apc, low;           /* REG_36's APC byte (<< 8) and the low word's low byte */
  uint32_t ph[2];              /* the test signal's two phases (2^32 a turn) */
  uint8_t gain, env;
  int16_t pre_prev;            /* 1-pole pre-emphasis state (previous mic sample) */
  uint16_t word;               /* REG_36 now */
  uint16_t cw, rest;           /* REG_36 for the CW's tone (the voice's loudest) and for quiet */
  uint16_t lv[64];             /* the mic's 4 ms blocks by mean |x|, 1.5 dB bins (0: under 1) */
  int32_t hush_lv;             /* Q8 dB symmetric 4 ms smoothed unboosted slot level */
  int32_t hush_floor;          /* Q8 dB adaptive room/mic noise floor estimate (100..118 dB) */
  uint16_t hush_n;             /* leaky quiet slot counter (up to k.hang) */
  uint16_t hush_env;           /* smooth PA gate gain 0..256 (0: muted 0x0040, 256: full) */
  uint16_t rb;                 /* UV_TX_TEST_RAMP: blocks at this step, and the step (6 dB each) */
  uint8_t rk;
  uint8_t mic_16k;             /* 1: level 22 KM_MIC_OPEN_16K active; 0: 8 kHz KM_MIC_OPEN fallback */
  uint8_t hush_on;             /* 1: gate closing/closed (uses +UV_HUSH_HYST open threshold) */
#if UV_GATE_UI
  uv_gate_log_t *log;          /* gateui.h's levels (0: none) */
#endif
  ssbtx_ring_t ring;           /* last: its UV_TX_RING words follow */
} uv_tx_t;

#if UV_GATE_UI
/* the log, or 0 without the room for it; *left: the scratch in front of it, the over's */
static uv_gate_log_t *uv_gate_log(const k6_api_t *api, uint32_t *left) {
  uint8_t *b = (uint8_t *)api->scratch(left);
  if (*left < sizeof(uv_tx_t) + 4u * UV_TX_RING + UV_GATE_ROOM) return 0;
  *left = (*left - UV_GATE_ROOM) & ~3u;
  return (uv_gate_log_t *)(b + *left);
}

/* the level the gate decides by: over the room floor, or over what the talk's peak asks (rel under
   it closes) if that is more. So 5 dB closes, 8 opens again, whichever rules */
static __attribute__((noinline)) void uv_gate_note(uv_tx_t *t, int32_t peak) {
  int32_t a = t->hush_lv - t->hush_floor, b = t->hush_lv - peak + t->k.rel + t->k.margin;
  if (b < a) a = b;
  a >>= 8;
  t->log->lv[t->log->n++ & (UV_GATE_LV - 1u)] = (uint8_t)(a < 0 ? 0 : a > 24 ? 24 : a);
}
#endif

/* a driver code cut to the low power word's fields (driver and PA gains, bit 6), PACTL kept */
static uint8_t uv_cut(uint8_t c, uint8_t low) {
  uint8_t d = c & 0x38u, g = c & 7u;
  if (d > (low & 0x38u)) d = low & 0x38u;
  if (g > (low & 7u)) g = low & 7u;
  return (uint8_t)((c & 0x80u) | (c & low & 0x40u) | d | g);
}

/* a REG_36 word cut to the radio's own low word: APC no higher, fields per uv_cut */
static uint16_t uv_word(const uv_tx_t *t, uint16_t w) {
  uint32_t a = w & 0xFF00u;
  if (a > t->apc) a = t->apc;
  return (uint16_t)(a | uv_cut((uint8_t)w, (uint8_t)t->low));
}

/* sin(2 pi p / 2^32) x 2^14 */
static int32_t uv_sin(uint32_t p) {
  uint32_t k = p >> 25;                 /* 128 steps a turn */
  int32_t v = k < 32u ? UV_SIN[k] : k < 64u ? UV_SIN[64u - k] : k < 96u ? -UV_SIN[k - 64u] : -UV_SIN[128u - k];
  return v >> 1;
}

/* n pairs into the ring, waiting for room; 0, or -1 once the player stopped */
static int uv_push(const k6_api_t *api, uv_tx_t *t, uint32_t r70, uint32_t r36, uint32_t n) {
  ssbtx_ring_t *r = &t->ring;
  while (n--) {
    while (r->head - r->tail > r->mask) {
      if (r->bad) return -1;
      api->delay_us(200);
    }
    r->w[r->head & r->mask] = SSBTX_PAIR(r70, r36);
    r->head++;
  }
  return r->bad ? -1 : 0;
}

/* one slot (250 us) from four 16 kHz samples, as two of the player's 8 kHz pairs: the slot's gain
   in both, REG_36 the last slot's in the first and this slot's in the second, half a slot after
   the gain (Tyler's ssb_live.c writes it 0.44 of a slot after). */
static int uv_slot4(const k6_api_t *api, uv_tx_t *t, const int16_t in[4]) {
  uint16_t next;
  uint8_t gain;
  sl_step(&t->sl, in, &t->gain, &next);
  gain = t->gain;
  if (t->k.hush) {
    sl_t *s = &t->sl;
    /* Recover exact unboosted/un-expanded slot level (undoing SL_COMP/SL_BOOST and SL_QUIET's
       3:1 expander when not clamped at -60 dB), floored at 96 dB so hush_lv never sinks into an
       80 dB well during silence. Symmetric 4 ms smoothing avoids upward Rayleigh peak bias. */
    int32_t peak = s->peak >> 8;
    int32_t comp_d = ((peak - s->near) * SL_COMP) >> 8;
    int32_t w_out = (int32_t)s->want[SL_AT(s->n - 1u)] - (SL_TRIM + SL_BIAS);
    int32_t slot_lv, thr_close;
    if (w_out <= -60 * 256) {
      slot_lv = 96 * 256;
    } else {
      int32_t raw_rel = w_out - (comp_d < SL_BOOST ? comp_d : SL_BOOST);
      if (s->near < SL_QUIET) raw_rel += 2 * (SL_QUIET - s->near);
      if (raw_rel > 0) raw_rel = 0;
      slot_lv = peak + raw_rel;
      if (slot_lv < 96 * 256) slot_lv = 96 * 256;
    }
    t->hush_lv += (slot_lv - t->hush_lv + 8) >> 4;
    /* Adaptive noise floor tracker (100..118 dB): tracks ambient noise symmetrically (>>8, ~64 ms,
       rounded to eliminate two's-complement downward valley bias) while cold-muted (< thr_close);
       while open/warm, tracks down gently (>>8) and drifts up only ~4 dB/s so speech never pulls it. */
    {
      int32_t df = t->hush_lv - t->hush_floor;
      if (df < 0) {
        t->hush_floor += (df + 128) >> 8;
        if (t->hush_floor < 100 * 256) t->hush_floor = 100 * 256;
      } else if (t->hush_on == 2u && df < t->k.margin) {
        t->hush_floor += (df + 128) >> 8;
        if (t->hush_floor > 118 * 256) t->hush_floor = 118 * 256;
      } else if (df < (6 * 256) && !(s->n & 3u)) {
        if (t->hush_floor < 118 * 256) t->hush_floor++;
      }
    }
    /* Keep sl_step()'s expander knee right above the room floor (+2 dB, clamped 106..120 dB) so
       SL_BOOST does not pump room noise by +15 dB during the hang window. */
    {
      int32_t q = t->hush_floor + (2 * 256);
      if (q < 106 * 256) q = 106 * 256;
      if (q > 120 * 256) q = 120 * 256;
      t->k.quiet = q;
    }
#if UV_GATE_UI
    if (t->log && !(s->n & 15u)) uv_gate_note(t, peak);
#endif
    thr_close = t->hush_floor + t->k.margin;
    {
      int loud = (t->hush_lv >= thr_close + UV_HUSH_HYST) &&
                 (t->hush_lv >= peak - (t->k.rel - UV_HUSH_HYST));
      int quiet = (t->hush_lv < thr_close) || (t->hush_lv < peak - t->k.rel);
      if (t->hush_on == 2u) {
        /* Cold-muted: require full +UV_HUSH_HYST above close threshold to re-open (no chatter). */
        if (loud) {
          t->hush_on = 0u;
          t->hush_n = 0u;
        }
      } else if (t->hush_on == 1u) {
        /* Warm-muted: PA is already off (0x0040, zero hiss), but soft connected words reopen easily
           at thr_close + warm_hyst until k.warm elapses and latches full cold hysteresis. */
        int warm_open = (t->hush_lv >= thr_close + t->k.warm_hyst) &&
                        (t->hush_lv >= peak - (t->k.rel - t->k.warm_hyst));
        if (warm_open) {
          t->hush_on = 0u;
          t->hush_n = 0u;
        } else if (t->hush_n < (uint16_t)t->k.warm) {
          t->hush_n++;
        } else {
          t->hush_on = 2u;
        }
      } else {
        /* Open: loud speech drains hush_n at 4x; hysteresis-band speech drains gently at 1x (so
           soft unstressed words stay open and refresh hang, while brief 10 ms room bumps cannot
           reset a closing tail); quiet counts to k.hang, cutting 0x0040 before RX AGC climbs. */
        if (loud) {
          t->hush_n = t->hush_n > 4u ? (uint16_t)(t->hush_n - 4u) : 0u;
        } else if (!quiet) {
          if (t->hush_n) t->hush_n--;
        } else if (t->hush_n < (uint16_t)t->k.hang) {
          t->hush_n++;
        } else {
          t->hush_on = t->hush_n < (uint16_t)t->k.warm ? 1u : 2u;
        }
      }
      if (t->hush_on) {
        t->hush_env = t->hush_env > UV_HUSH_REL_STEP ? (uint16_t)(t->hush_env - UV_HUSH_REL_STEP) : 0u;
      } else if (quiet && t->hush_n > (uint16_t)t->k.grace) {
        /* Past k.grace of quiet during hang: smoothly taper APC down toward cutoff (APC ~45). */
        if (t->hush_env > UV_HUSH_TAPER_MIN)
          t->hush_env = t->hush_env > UV_HUSH_TAPER_MIN + 2u ? (uint16_t)(t->hush_env - 2u) : (uint16_t)UV_HUSH_TAPER_MIN;
      } else if (t->hush_env < 256u) {
        uint32_t e = (uint32_t)t->hush_env + UV_HUSH_ATK_STEP;
        t->hush_env = (uint16_t)(e > 256u ? 256u : e);
      }
    }
    if (t->hush_env == 0u) {
      next = UV_HUSH_WORD;              /* 0x0040: PACTL off (-78 dB) */
    } else if (t->hush_env < 256u) {
      /* Smooth APC glide between PA cutoff (44 on 2 m) and next's APC; REG_70 stays on voice
         phase throughout the glide so there is zero frequency chirp on release or attack. */
      uint32_t hi = (uint32_t)(next >> 8);
      uint32_t lo = (s->vhf && hi > UV_HUSH_APC_MIN) ? UV_HUSH_APC_MIN : 0u;
      uint32_t apc = lo + ((((hi - lo) * (uint32_t)t->hush_env) + 128u) >> 8);
      next = (uint16_t)((apc << 8) | (next & 0xFFu));
    }
  }
#ifdef UV_TX_FIXED_WORD
  next = UV_TX_FIXED_WORD;              /* a bench build: the phase alone, REG_36 held */
#endif
  /* Park REG_70 (-572 Hz) strictly while REG_36 is already UV_HUSH_WORD (zero chirp on close). */
  if (uv_push(api, t, 0x80u | ((t->k.hush && t->hush_env == 0u && t->word == UV_HUSH_WORD) ? (uint8_t)UV_HUSH_GAIN : gain), t->word, 1))
    return -1;
  t->word = uv_word(t, next);
  if (t->k.hush && t->hush_env == 0u) gain = (uint8_t)UV_HUSH_GAIN;
  return uv_push(api, t, 0x80u | gain, t->word, 1);
}

/* 8 kHz fallback (level 21 base): repeat each sample twice for sl_step()'s 16 kHz FIR */
static int uv_slot(const k6_api_t *api, uv_tx_t *t, int16_t a, int16_t b) {
  int16_t in[4];
  in[0] = in[1] = a;
  in[2] = in[3] = b;
  return uv_slot4(api, t, in);
}

/* the modem on, sending ones: preamble and sync at 1200 baud, then bit clock slowed to
   UV_TX_BAUD_WORD (0x0020 = ~3.1 baud, flux_radio ssb_live.c: 66 bytes of ones outlast a 2 min
   over). The preamble's wobble goes out with the PA at its least (caller's REG_36 write). */
#ifndef UV_TX_BAUD_WORD
#define UV_TX_BAUD_WORD 0x0020u
#endif
static void uv_fsk_hold(const k6_api_t *api) {
  uint32_t i;
  api->fd_write(0x70, 0);
  api->fd_write(0x58, 0x00E1u);         /* direct FSK, aligned with flux_radio ssb_live.c */
  api->fd_write(0x72, 0x3065u);         /* 1200 baud (fd6818.rs FSK_BAUD_1200) */
  api->fd_write(0x5A, 0xFFFFu);         /* the sync word all ones too */
  api->fd_write(0x5B, 0xFFFFu);
  api->fd_write(0x5C, 0x5625u);         /* no CRC */
  api->fd_write(0x5D, 0x4100u);         /* 66 bytes (33 words), flux_radio ssb_live.c */
  api->fd_write(0x70, 0x0080u);
  api->fd_write(0x59, 0x8008u);         /* TX FIFO cleared, flux_radio ssb_live.c */
  api->fd_write(0x59, 0x0008u);
  for (i = 0; i < 33u; i++) api->fd_write(0x5F, 0xFFFFu);
  api->fd_write(0x59, 0x0808u);         /* send */
  api->delay_us(100000u);
  api->fd_write(0x72, (uint16_t)UV_TX_BAUD_WORD);
}

/* Leave REG_50 untouched: its TX mute bit (bit 15) also silences the FSK path carrying the phase
   (flux_radio ssb_live.c:331). */
static const uint8_t UV_TX_REGS[11] = {0x18, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x70, 0x71, 0x72, 0x7D};

/* the gain whose place is nearest hz over the dial (sl_adv: 65536 / 8000 a Hz, 33554 / 4096 here) */
static uint8_t uv_gain_at(uint32_t hz) {
  int32_t want = (int32_t)((hz * 33554u) >> 12), best = 0x7FFFFFFF;
  uint32_t g, at = 0;
  for (g = 0; g < SL_GAINS; g++) {
    int32_t d = sl_adv[g] - want;
    if (d < 0) d = -d;
    if (d < best) best = d, at = g;
  }
  return (uint8_t)at;
}

/* AG7EW in CW: a UV_CW_HZ tone over the dial, keyed by the envelope (PACTL on at the voice's
   loudest, the APC target at SL_APC_MAX with the top driver code, off between), with lead units of silence before it and 2 after; 0, or -1 once
   the player stopped */
#define UV_CW_ON(t) ((t)->cw)
static int uv_cw(const k6_api_t *api, uv_tx_t *t, uint32_t lead) {
  uint8_t g = uv_gain_at(UV_CW_HZ);
  uint16_t on = UV_CW_ON(t), off = (uint16_t)(t->apc | uv_cut(0x40u, (uint8_t)t->low));
  uint32_t i;
  int r = uv_push(api, t, 0x80u | g, off, lead * UV_CW_UNIT);
  for (i = 0; i < UV_CW_N && !r; i++)
    r = uv_push(api, t, 0x80u | g, (UV_CW_UNITS[i >> 5] >> (i & 31) & 1u) ? on : off, UV_CW_UNIT);
  if (!r) r = uv_push(api, t, 0x80u | g, off, 2u * UV_CW_UNIT);
  return r;
}

#ifdef UV_TX_HOLD
/* a bench probe build (-D UV_TX_HOLD, with UV_TX_TEST): in place of the test tone, the player
   holds fixed pairs, UV_HOLD_N samples each (300 ms), so the Pluto can set the player's carrier
   beside the held-FSK table that fd_write made (fskhold.c): gains 0, 8, 16, 32, 64, 96 at the top
   envelope code, 32 at the least, 16 and 24 alternating each sample, then each 8 samples, 32 with
   REG_36 at the radio's own low power word, then the ring left dry (the player writes nothing)
   while fd_write sets REG_70 to 32 itself, 300 ms as it is and 300 ms after each of the
   receiver's settings goes back to the pager's (uv_hold_step: REG_47, 3D, 73, the gains, the
   squelch) */
#define UV_HOLD_N 2400u
#define UV_HOLD_STEPS 8u
static void uv_hold_step(void *ctx, uint32_t k);   /* the receiver's registers back, one by one */
#define UV_HOLD_SEGS 10u
static const uint8_t UV_HOLD_G[UV_HOLD_SEGS] = {0, 8, 16, 32, 64, 96, 32, 16, 16, 32};
static const uint8_t UV_HOLD_G2[UV_HOLD_SEGS] = {0, 8, 16, 32, 64, 96, 32, 24, 24, 32};
static const uint8_t UV_HOLD_EVERY[UV_HOLD_SEGS] = {1, 1, 1, 1, 1, 1, 1, 1, 8, 1};
static void uv_hold_g32(const k6_api_t *api, uv_tx_t *t) {
  api->fd_write(0x36, (uint16_t)(t->apc | uv_cut(0xD6u, (uint8_t)t->low)));
  api->fd_write(0x70, 0x80u | 32u);
  api->delay_us(300000u);
  api->fd_write(0x36, (uint16_t)(t->apc | t->env));
}

static int uv_hold(const k6_api_t *api, uv_tx_t *t, void *ctx) {
  uint8_t on = uv_cut(0xD6u, (uint8_t)t->low), least = uv_cut(0x40u, (uint8_t)t->low);
  uint32_t k, i;
  for (k = 0; k < UV_HOLD_SEGS; k++)
    for (i = 0; i < UV_HOLD_N; i++)
      if (uv_push(api, t, 0x80u | ((i / UV_HOLD_EVERY[k]) & 1u ? UV_HOLD_G2[k] : UV_HOLD_G[k]),
                  k == 9u ? t->apc | t->low : t->apc | (k == 6u ? least : on), 1))
        return -1;
  while (t->ring.tail != t->ring.head && !t->ring.bad) api->delay_us(1000);
  for (k = 0; k < UV_HOLD_STEPS; k++) {   /* the player open, its ring dry: fd_write's own 32 */
    uv_hold_step(ctx, k);
    api->fd_write(0x70, 0x80u | 32u);
    api->delay_us(300000u);
  }
  return t->ring.bad ? -1 : 0;
}
#endif

#ifdef UV_TX_LADDER
/* a bench probe build (-D UV_TX_LADDER, with UV_TX_TEST): in place of the test tone, the carrier
   held at gain 32 while REG_36's low byte steps through every code the low power word allows,
   0xC0 to 0xD7 (bit 6 and PACTL on, driver gain 0-2, PA gain 0-7), UV_HOLD_N samples (300 ms)
   each, between two with PACTL off (0x40), for the Pluto to measure the K6's own envelope ladder
   (k6-ladder-a; UV_ENV now has the K6's own levels) */
#ifndef UV_HOLD_N
#define UV_HOLD_N 2400u
#endif
static int uv_ladder(const k6_api_t *api, uv_tx_t *t) {
  uint32_t c, i;
#if UV_TX_LADDER == 6
  /* -D UV_TX_LADDER=6: does the carrier's frequency follow REG_70 as fast as the player writes it?
     REG_36 held at 0x58D7 throughout (a steady word on 2 m), the gain through the player: holds at
     32, 0 and 96, then square waves between two gains held h ticks each, then pulse trains (one or
     two ticks of one gain in a run of another), 300 ms each, then 32 again. A path as fast as the
     player gives each square's mean frequency at the mean of its two (the holds give them); a
     slower or sampled one shows as a mean pulled away, worse for the shorter h. (k6-usbtrx-fsk-a:
     the far two-tone's phase flips came out short on air.) */
  static const uint8_t SQ[][3] = {
    {0u, 96u, 1u},
    {0u, 96u, 2u},
    {0u, 96u, 3u},
    {0u, 96u, 4u},
    {0u, 96u, 8u},
    {0u, 96u, 16u},
    {0u, 96u, 40u},
    {24u, 72u, 1u},
    {24u, 72u, 2u},
    {24u, 72u, 4u},
  };
  static const uint8_t PU[][4] = {     /* {base, pulse, ticks of the pulse, ticks in the run} */
    {32u, 96u, 1u, 8u},
    {32u, 96u, 2u, 16u},
    {64u, 0u, 1u, 8u},
    {64u, 0u, 2u, 16u},
  };
  uint32_t k, n;
  uint16_t w = uv_word(t, 0x58D7u);
  if (uv_push(api, t, 0x80u | 32u, w, UV_HOLD_N)) return -1;
  if (uv_push(api, t, 0x80u, w, UV_HOLD_N)) return -1;
  if (uv_push(api, t, 0x80u | 96u, w, UV_HOLD_N)) return -1;
  for (k = 0; k < sizeof SQ / sizeof SQ[0]; k++)
    for (n = 0; n < UV_HOLD_N; n += 2u * SQ[k][2])
      if (uv_push(api, t, 0x80u | SQ[k][0], w, SQ[k][2]) || uv_push(api, t, 0x80u | SQ[k][1], w, SQ[k][2]))
        return -1;
  for (k = 0; k < sizeof PU / sizeof PU[0]; k++)
    for (n = 0; n < UV_HOLD_N; n += PU[k][3])
      if (uv_push(api, t, 0x80u | PU[k][1], w, PU[k][2]) ||
          uv_push(api, t, 0x80u | PU[k][0], w, PU[k][3] - PU[k][2]))
        return -1;
  if (uv_push(api, t, 0x80u | 32u, w, UV_HOLD_N)) return -1;
  while (t->ring.tail != t->ring.head && !t->ring.bad) api->delay_us(1000);
  return t->ring.bad ? -1 : 0;
#endif
#if UV_TX_LADDER == 5
  /* -D UV_TX_LADDER=5: the PA loop's model, after Tyler's c/k6/mod/ssb_pa_dyn.c (flux_radio, MIT):
     gain 32 held while REG_36 steps through pseudo-random APC targets (UV_PA_APCS, 16 of them,
     each held 8-39 steps) and driver codes (11 of his 0x4819 ones, each held 1-8 steps), a step
     each 4 player ticks (500 us), 8000 steps, between two marker bursts (20 ms at the low word,
     then 30 ms off). tools/k6_pa_fit.py fits the model to the Pluto's slice. */
#ifndef UV_PA_APCS
#define UV_PA_APCS 40, 48, 54, 58, 62, 66, 70, 76, 82, 90, 100, 112, 126, 140, 155, 170
#endif
  static const uint8_t PA[16] = {UV_PA_APCS};
  static const uint8_t PD[11] = {215, 214, 213, 207, 212, 206, 205, 211, 204, 210, 209};
  uint32_t x = 2463534242u, ha = 0, hc = 0, av = 0, cc = 0, k;
  uint16_t off = (uint16_t)uv_cut(0x40u, (uint8_t)t->low), mark = uv_word(t, 0xFFD7u);
  if (uv_push(api, t, 0x80u | 32u, off, 2400u)) return -1;
  for (k = 0; k < 2u; k++) {
    if (k && uv_push(api, t, 0x80u | 32u, off, 240u)) return -1;
    if (uv_push(api, t, 0x80u | 32u, mark, 160u) || uv_push(api, t, 0x80u | 32u, off, 240u)) return -1;
    for (i = 0; !k && i < 8000u; i++) {
      x ^= x << 13;
      x ^= x >> 17;
      x ^= x << 5;
      if (!ha) av = PA[x & 15u], ha = 8u + (x >> 4 & 31u);
      if (!hc) {
        cc = x >> 12 & 15u;
        if (cc > 10u) cc -= 11u;
        hc = 1u + (x >> 16 & 7u);
      }
      ha--, hc--;
      if (uv_push(api, t, 0x80u | 32u, uv_word(t, (uint16_t)(av << 8 | PD[cc])), 4u)) return -1;
    }
  }
  return 0;
#endif
#if UV_TX_LADDER == 4
  /* -D UV_TX_LADDER=4: is the carrier steady at the planner's words? 400 ms each: through the
     player, gain 32 with REG_36 at the low word's own APC (0xD6), 88 (0xD7, the voice's loudest),
     65 (0xD6, a steady tone's) and 55 (0xC8, the quiet word), then gains 0 and 96 at the low
     word's (where the held steps land); then the ring left dry and each of the first three words
     written once by fd_write instead (the player writing nothing) */
  static const uint16_t W4[4] = {0xFFD6u, 0x58D7u, 0x41D6u, 0x37C8u};
  uint32_t k;
  for (k = 0; k < 6u; k++) {
    uint16_t w = uv_word(t, W4[k < 4u ? k : 0u]);
    uint32_t g = k == 4u ? 0u : k == 5u ? 96u : 32u;
    for (i = 0; i < UV_HOLD_N * 4u / 3u; i++)
      if (uv_push(api, t, 0x80u | g, w, 1)) return -1;
  }
  while (t->ring.tail != t->ring.head && !t->ring.bad) api->delay_us(1000);
  for (k = 0; k < 3u; k++) {
    api->fd_write(0x70, 0x80u | 32u);
    api->fd_write(0x36, uv_word(t, W4[k]));
    api->delay_us(400000u);
  }
  return t->ring.bad ? -1 : 0;
#endif
#if UV_TX_LADDER == 3
  /* -D UV_TX_LADDER=3: both, 200 ms each: APC 60, 70, 80, 100, 130 and the low word's, each
     with driver codes 0xC0, 0xC1, 0xC2, 0xC3, 0xC5 and 0xD6, between two with PACTL off */
  static const uint8_t A3[6] = {60, 70, 80, 100, 130, 0xFF};
  static const uint8_t C3[6] = {0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xD6};
  /* nested loops, no division: the M0 has no divide instruction */
  uint32_t a3;
  for (i = 0; i < UV_HOLD_N * 2u / 3u; i++)
    if (uv_push(api, t, 0x80u | 32u, 0x40u, 1)) return -1;
  for (a3 = 0; a3 < 6u; a3++)
    for (c = 0; c < 6u; c++) {
      uint32_t apc = A3[a3] == 0xFFu ? (uint32_t)t->apc : (uint32_t)A3[a3] << 8;
      uint8_t code = uv_cut(C3[c], (uint8_t)t->low);
      if (apc > t->apc) apc = t->apc;
      for (i = 0; i < UV_HOLD_N * 2u / 3u; i++)
        if (uv_push(api, t, 0x80u | 32u, apc | code, 1)) return -1;
    }
  for (i = 0; i < UV_HOLD_N * 2u / 3u; i++)
    if (uv_push(api, t, 0x80u | 32u, 0x40u, 1)) return -1;
  return 0;
#endif
#if UV_TX_LADDER == 2
  /* -D UV_TX_LADDER=2: the APC target instead, REG_36's high byte 0, 10, ... 160 then the low
     word's own, at the top driver code (k6-ladder-a: the driver codes move the carrier only up to
     about 0xC3, the APC loop holding it level above) */
  for (c = 0; c <= 19u; c++) {
    uint32_t apc = c == 0u || c == 19u ? 0u : c == 18u ? (uint32_t)t->apc : (c - 1u) * 0x0A00u;
    uint8_t code = c == 0u || c == 19u ? 0x40u : uv_cut(0xD6u, (uint8_t)t->low);
    if (apc > t->apc) apc = t->apc;
    for (i = 0; i < UV_HOLD_N; i++)
      if (uv_push(api, t, 0x80u | 32u, apc | code, 1)) return -1;
  }
  return 0;
#endif
  for (c = 0xBFu; c <= 0xD8u; c++) {
    uint8_t code = (c == 0xBFu || c == 0xD8u) ? 0x40u : uv_cut((uint8_t)c, (uint8_t)t->low);
    for (i = 0; i < UV_HOLD_N; i++)
      if (uv_push(api, t, 0x80u | 32u, t->apc | code, 1)) return -1;
  }
  return 0;
}
#endif

/* the over: keyed at the dial (USB), until the operator lets go; 0, or why not. A bench test
   (test) sends AG7EW first as well as last. */
static char *uv_hex4(char *p, uint32_t v) {
  int s;
  for (s = 12; s >= 0; s -= 4) {
    uint32_t d = (v >> s) & 15u;
    *p++ = (char)(d < 10u ? '0' + d : 'a' + (d - 10u));
  }
  *p = 0;
  return p;
}

/* the last over's mic levels, from the scratch it ran in (kept until the next over): "usbvfo mic
   n=BLOCKS p10= p50= p90= p99= top=" (<= 58 chars, within say()'s 60-char limit) plus a short
   second line with the base and applied REG_18 and REG_7D values */
static void uv_mic_say(const k6_api_t *api) {
  uint32_t bytes = 0, n = 0, c = 0, i, k;
  const uv_tx_t *t = (const uv_tx_t *)api->scratch(&bytes);
  uint32_t want[5];
  char l[64], *p;
  if (!t || bytes < sizeof *t) return;
  for (i = 0; i < 64u; i++) n += t->lv[i];
  if (!n) return;
  want[0] = ui_udiv(n, 10u) + 1u;      /* (no divides in a module: ui_udiv) */
  want[1] = (n >> 1) + 1u;
  want[2] = n - ui_udiv(n, 10u);
  want[3] = n - ui_udiv(n, 100u);
  want[4] = n;
  p = ui_dec(ui_put(l, "usbvfo mic n="), n, 1);
  for (k = 0, i = 0; i < 64u && k < 5u; i++) {
    c += t->lv[i];
    while (k < 5u && c >= want[k]) {
      /* bin i: log2(mean |x|) = (i - 1) / 4, so (60 - (i - 1)) * 1.505 dB under 32768 */
      uint32_t db = i ? (uint32_t)(((60u - (i - 1u)) * 385u) >> 8) : 96u;
      p = ui_dec(ui_put(p, k == 0u ? " p10=-" : k == 1u ? " p50=-" : k == 2u ? " p90=-" : k == 3u ? " p99=-" : " top=-"), db, 1);
      k++;
    }
  }
  api->say(l);
  p = uv_hex4(ui_put(l, "usbvfo r18="), t->keep[0]);
  p = uv_hex4(ui_put(p, "->"), t->r18_used);
  p = ui_dec(ui_put(p, " 7d="), t->keep[10] & 0x1Fu, 1);
  ui_put(p, t->mic_16k ? " 16k" : " 8k");
  api->say(l);
}

static const char *uv_tx(const k6_api_t *api, uint32_t dial, int (*held)(void *), void *ctx, uint32_t test,
                         uint32_t rung, const uv_gate_t *gate) {
  uint32_t bytes, got = 0, i, t_end, blk_n, shift;
  uv_tx_t *t = (uv_tx_t *)api->scratch(&bytes);
  const char *why = 0;
  int r, live_mic = !test || UV_TX_TEST_MIC;
  if (bytes < sizeof *t + 4u * UV_TX_RING) return "TX: NO ROOM";
#if UV_GATE_UI
  t->log = live_mic ? uv_gate_log(api, &bytes) : 0;
  if (t->log) t->log->n = 0;
#endif
  if (api->tx_hz(dial - UV_TX_DIAL_HZ)) return "TX: NOT THIS BAND";
  for (i = 0; i < 11u; i++) t->keep[i] = api->fd_read(UV_TX_REGS[i]);
  if (api->tx_on(UV_TX_MAX_MS + 3000u)) return "TX REFUSED";
  t_end = api->ms() + UV_TX_MAX_MS;
  api->tx_pa(1);
  {
    uint16_t w = api->fd_read(0x36);    /* the radio's low power word, as the base set it */
    t->apc = w & 0xFF00u;
    t->low = w & 0x00FFu;
  }
  {
    sl_t *s = &t->sl;                   /* the tables' band macros read s->vhf and s->cap */
#ifdef UV_LADDER
    t->k.quiet = UV_QUIET_INIT;
    t->k.peak_min = 134;
    t->k.mic_gain = UV_MIC_GAIN;
    t->k.hush = UV_HUSH;
    t->k.margin = UV_HUSH_MARGIN;
    t->k.rel = UV_HUSH_REL;
    t->k.hang = UV_RUNGS[rung][0];
    t->k.warm = UV_RUNGS[rung][1];
    t->k.warm_hyst = UV_RUNGS[rung][2];
    t->k.grace = (int32_t)UV_HUSH_GRACE;
    t->k.preemph = UV_PREEMPH;
    (void)gate;
    t->k.boost = 3840;
    t->k.mic_pga = (int32_t)UV_MIC_PGA;
#else
    (void)rung;
    t->k.quiet = UV_QUIET_INIT;
    t->k.peak_min = SL_PEAK_MIN;
    t->k.mic_gain = UV_MIC_GAIN;
    t->k.hush = UV_HUSH;
    t->k.margin = UV_HUSH_MARGIN;
    t->k.rel = UV_HUSH_REL;
    t->k.hang = 20 * gate->mute;
    t->k.warm = 20 * gate->win;
    t->k.warm_hyst = 256 * gate->open - UV_HUSH_MARGIN;
    t->k.grace = (int32_t)UV_HUSH_GRACE;
    t->k.preemph = UV_PREEMPH;
    t->k.boost = SL_BOOST;
    t->k.mic_pga = (int32_t)UV_MIC_PGA;
#endif
    t->hush_floor = t->k.hush ? t->k.hush : 28160;
    if (t->k.hush) t->k.quiet = t->hush_floor + (2 * 256);
    if (live_mic && t->k.hush) {
      t->hush_on = 2u;
      t->hush_n = (uint16_t)t->k.warm;
      t->hush_env = 0;
      t->hush_lv = t->hush_floor - (4 * 256);
    } else {
      t->hush_on = 0;
      t->hush_n = 0;
      t->hush_env = 256u;
      t->hush_lv = t->k.peak_min * 256;
    }
    s->vhf = dial < 300000000u;         /* 2 m: our own PA model (usbtx_tables.h) */
    s->cap = t->apc >> 8;
    sl_init(s);
    t->cw = uv_word(t, (uint16_t)((s->vhf ? (uint32_t)(s->cap * SL_HEAD) >> 8 : (uint32_t)SL_APC_MAX) << 8 | 0xD7u));
    t->rest = uv_word(t, (uint16_t)(SL_REST_APC << 8 | SL_DRV(SL_CODES - 1)));
  }
  t->gain = uv_gain_at(0);
  for (i = 0; i < 64u; i++) t->lv[i] = 0;
  t->rb = 0;
  t->rk = 0;
  t->mic_16k = 0;
  t->pre_prev = 0;
  t->env = uv_cut(0x40u, (uint8_t)t->low);
  t->word = (live_mic && t->k.hush) ? UV_HUSH_WORD : t->rest;
  t->ph[0] = t->ph[1] = 0;
  api->fd_write(0x36, (uint16_t)(t->apc | t->env));   /* the PA at its least for the preamble */
  /* the modem first, then the mic: the mic open (its converter on) when the modem started
     halved every held-FSK offset (k6-ssbhold-d, docs/k6-usbvfo.md) */
  uv_fsk_hold(api);
#ifdef UV_TX_HOLD
  uv_hold_g32(api, t);                  /* g32 before the mic opens, 300 ms */
#endif
  {
    char l[48], *p;
    p = ui_dec(ui_put(l, "usbvfo 7d gain="), t->keep[10] & 0x1Fu, 1);  /* the base's, before ours */
    uv_hex4(ui_put(p, " r18="), t->keep[0]);
    api->say(l);
  }
  t->r18_used = t->k.mic_pga ? (uint16_t)(t->keep[0] | (uint16_t)t->k.mic_pga) : t->keep[0];
  if (t->k.mic_pga) api->fd_write(0x18, t->r18_used);
  if (t->k.mic_gain >= 0)
    api->fd_write(0x7D, (uint16_t)((t->keep[10] & ~0x001Fu) | ((uint32_t)t->k.mic_gain & 0x1Fu)));
  r = api->level >= 22u ? api->mic(KM_MIC_OPEN_16K, t->mic, UV_MIC_RING) : -1;
  if (r == KM_MIC_GP0) {
    t->mic_16k = 1;
  } else {
    r = api->mic(KM_MIC_OPEN, t->mic, UV_MIC_RING);
  }
  blk_n = t->mic_16k ? UV_BLK_16K : UV_BLK;
  shift = t->mic_16k ? 6u : 5u;
  if (r != KM_MIC_GP0) {
    why = "TX: NO MIC";
  } else {
#ifdef UV_TX_HOLD
    uv_hold_g32(api, t);                /* and after, before the player opens */
#endif
    /* Discard the mic-bias turn-on transient while the PA is still muted (flux_radio ssb_live.c
       settles ~140 ms before its first sample), so the -10 dBFS step never blasts the air or
       latches s->peak. */
#if UV_MIC_SETTLE_MS
    if (live_mic) {
      uint32_t drop = UV_MIC_SETTLE_MS * (t->mic_16k ? 16u : 8u);
      while (drop && (test ? !api->key_poll() : held(ctx)) && (int32_t)(api->ms() - t_end) < 0) {
        uint32_t want = drop < blk_n ? drop : blk_n;
        int n = api->mic(KM_MIC_READ, t->blk, (int)want);
        if (n > 0) {
          t->pre_prev = t->blk[n - 1];
          drop -= (uint32_t)n;
        } else {
          api->delay_us(500);
        }
      }
    }
#endif
    if (api->ssb(KM_SSB_OPEN, &t->ring, UV_TX_RING)) {
      why = "TX: OUTSIDE THE GATE";
    } else {
      if (test && uv_cw(api, t, 2u)) why = UV_STOPPED(t);
      if (test) t_end = api->ms() + test;  /* the test tone's time, after the ID */
#ifdef UV_TX_HOLD
      if (!why && uv_hold(api, t, ctx)) why = UV_STOPPED(t);
      t_end = api->ms();
#endif
#ifdef UV_TX_LADDER
      if (!why && uv_ladder(api, t)) why = UV_STOPPED(t);
      t_end = api->ms();
#endif
      /* the voice */
      while (!why && (test ? !api->key_poll() : held(ctx)) && (int32_t)(api->ms() - t_end) < 0) {
        int n = api->mic(KM_MIC_READ, t->blk + got, (int)(blk_n - got));
        got += n > 0 ? (uint32_t)n : 0u;
        if (got < blk_n) {
          api->delay_us(500);
          continue;
        }
        got = 0;
        {
          /* the mic's level: mean |x - the block's mean| (at 8 kHz the stream rests at +150..+315;
             at 16 kHz the base already DC-blocks), as log2 with two fraction bits */
          uint32_t m = 0, b = 0;
          int32_t dc = 0, d;
          for (i = 0; i < blk_n; i++) dc += t->blk[i];
          dc >>= shift;                 /* UV_BLK 32 (>>5) or UV_BLK_16K 64 (>>6) */
          for (i = 0; i < blk_n; i++) d = t->blk[i] - dc, m += (uint32_t)(d < 0 ? -d : d);
          m >>= shift;
          if (m) {
            while (m >> (b + 1)) b++;
            b = 4u * b + 1u + ((b >= 2u ? m >> (b - 2u) : m << (2u - b)) & 3u);
          }
          if (t->lv[b < 63u ? b : 63u] < 0xFFFFu) t->lv[b < 63u ? b : 63u]++;
        }
        if (UV_TX_TEST_RAMP && ++t->rb >= 500u) {   /* 2 s of 4 ms blocks */
          t->rb = 0;
          t->rk = t->rk >= 8u ? 0u : (uint8_t)(t->rk + 1u);
        }
        if (test && !UV_TX_TEST_MIC) {
          uint32_t dp0 = t->mic_16k ? UV_PH_16K(UV_TX_TEST_HZ) : UV_PH(UV_TX_TEST_HZ);
          uint32_t dp1 = t->mic_16k ? UV_PH_16K(UV_TX_TEST_HZ2) : UV_PH(UV_TX_TEST_HZ2);
          for (i = 0; i < blk_n; i++) {
            int32_t v = uv_sin(t->ph[0]);
            if (UV_TX_TEST_HZ2) v += uv_sin(t->ph[1]);
            else v *= 2;
            if (UV_TX_TEST_RAMP) v >>= t->rk;
            t->blk[i] = (int16_t)(v > 32767 ? 32767 : v);
            t->ph[0] += dp0;
            t->ph[1] += dp1;
          }
        } else if (t->k.preemph) {
          /* 1-pole pre-emphasis (alpha in eighths):
             1: gentle (3/8 @ 16 kHz, 2/8 @ 8 kHz)
             2: Take 4 T1 winner (5/8 @ 16 kHz = +7.0 dB tilt / -8.4 dB rumble cut; 3/8 @ 8 kHz)
             3: strong rumble cut (6/8 @ 16 kHz = +9.4 dB tilt / -11.8 dB rumble cut; 4/8 @ 8 kHz) */
          static const uint8_t A16[3] = {3u, 5u, 6u};
          static const uint8_t A8[3] = {2u, 3u, 4u};
          uint32_t idx = (uint32_t)(t->k.preemph - 1);
          int32_t a8 = (int32_t)(t->mic_16k ? A16[idx < 3u ? idx : 2u] : A8[idx < 3u ? idx : 2u]);
          for (i = 0; i < blk_n; i++) {
            int32_t x = t->blk[i];
            int32_t y = x - ((t->pre_prev * a8) >> 3);
            t->pre_prev = (int16_t)x;
            t->blk[i] = (int16_t)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
          }
        }
        if (t->mic_16k) {
          for (i = 0; i < blk_n && !why; i += 4u)
            if (uv_slot4(api, t, t->blk + i)) why = UV_STOPPED(t);
        } else {
          for (i = 0; i < blk_n && !why; i += 2u)
            if (uv_slot(api, t, t->blk[i], t->blk[i + 1])) why = UV_STOPPED(t);
        }
      }
      /* AG7EW in CW at the end (bench overs; the operator identifies by voice), then the ring
         played out */
      if (!why) {
        r = test || UV_TX_CW ? uv_cw(api, t, 8u) : 0;
        while (!r && t->ring.tail != t->ring.head && !t->ring.bad) api->delay_us(1000);
        if (r || t->ring.bad) why = UV_STOPPED(t);
      }
      {
        /* the player's ticks with the ring empty (the voice falling behind) and with the bus busy */
        char l[40];
        ui_dec(ui_put(ui_dec(ui_put(l, "usbvfo tx dry="), t->ring.dry, 1), " late="), t->ring.late, 1);
        api->say(l);
      }
      uv_mic_say(api);
      api->ssb(KM_SSB_CLOSE, &t->ring, 0);
    }
    api->mic(KM_MIC_CLOSE, 0, 0);
  }
  api->fd_write(0x59, 0x0008u);
  api->fd_write(0x59, 0x8008u);
  api->fd_write(0x59, 0x0008u);
  api->fd_write(0x58, 0);
  api->fd_write(0x70, 0);
  api->tx_off();
  for (i = 0; i < 11u; i++) api->fd_write(UV_TX_REGS[i], t->keep[i]);
  return why;
}

#endif
