/* usbtx.h: the USB VFO's transmit half (c/k6/mod/usbtrx.c builds c/k6/mod/usbvfo.c with it, API
   level 21; docs/k6-usbvfo.md). Polar SSB, as the Mini sends it from its headset
   (radios/uv5rmini/mod/ssblive_core.h, which this includes with the K6's own tables):

   - the carrier sits UV_TX_DIAL_HZ (600 Hz) under the dial (tx_hz), so the voice goes out
     300-2700 Hz over the dial, where the receive half hears it;
   - the FSK modem holds one bit, and REG_70's tone-2 gain sets how far over the carrier it is.
     The table below is our K6's, measured on 440.850 (fskhold.c, run k6-fskhold-b, 2026-12-25):
     628 Hz at gain 0, then 19.5, 39.2 and 78.3 Hz a gain step over 0-32, 32-64 and 64-96 (the
     same doubling shape as the Mini's BK4829, 0.904 of its size), each hold steady to 3 Hz p-p;
   - the mic's 8 kHz samples, 64 at a time, go through ssblive_core.h's sl_block (FFT band-pass
     and Hilbert transform, the phase tracked write by write through the table, the envelope
     through the driver-gain ladder a write in 8, 1.75 ms ahead of the phase), and come out as
     pairs for the base's player (level 21's ssb(): TIM15's mic interrupt writes REG_70 then
     REG_36 every sample, each word checked against the radio's low power);
   - The envelope is the K6's own (UV_ENV, measured on air): REG_36 words that move the APC target
     (the high byte) and the driver code together, each cut to the radio's own low power word read
     after tx_on (APC no higher, fields no higher), so no pair the player checks can fail.
   - At the end of each over AG7EW in CW, a UV_CW_HZ tone (gain held) keyed by the envelope:
     PACTL on at the top ladder code, off between.

   The over ends when PTT is let go (UV_PTT_MS up), a key is pressed, UV_TX_MAX_MS passes, or the
   player stops on a bad word. -D UV_TX_TEST=MS (a bench build): MS ms after the start it keys
   by itself for MS ms with a test tone (UV_TX_TEST_HZ, 1000 Hz, at full scale; with
   UV_TX_TEST_HZ2 a second tone, each at half scale) in place of the mic, so a bench run needs no
   hands and no sound (the cable may stay in). One tone is the clean check (where it lands, the
   lower sideband's image); two tones a beat faster than the envelope's ~250 Hz smoothing (and
   the PA's own APC loop, ~4 ms on the 0x4819: Tyler's model) come out unequal, by design.
   SPDX-License-Identifier: MIT */
#ifndef K6_USBTX_H
#define K6_USBTX_H

#ifndef UV_TX_DIAL_HZ
#define UV_TX_DIAL_HZ 600u
#endif
#ifndef UV_TX_MAX_MS
#define UV_TX_MAX_MS 60000u
#endif
#define UV_TX_RING 256u          /* pairs: 32 ms of the player's 8 kHz */
#define UV_MIC_RING 256u
#define UV_TX_DRIVE 16u          /* sl_init's drive: peaks clipped by 6 dB, as the Mini's default */
#define UV_CW_UNIT 320u          /* samples a Morse unit: 40 ms, 30 wpm */
#define UV_CW_N 52               /* AG7EW in units, first in bit 0, 1 = tone */
#ifndef UV_TX_TEST_HZ
#define UV_TX_TEST_HZ 1000u
#endif
#ifndef UV_TX_TEST_HZ2
#define UV_TX_TEST_HZ2 0u
#endif
#define UV_STOPPED(t) ((t)->ring.bad == 2u ? "TX: CUT (TIMEOUT)" : "TX: PLAYER STOPPED")
#define UV_PH(hz) ((uint32_t)(((uint64_t)(hz) << 32) / 8000u))   /* a sample's turn, 2^32 a turn */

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

#define SL_TABLES_GIVEN
/* our K6 (fskhold.c, k6-fskhold-b): gain 0, 4, 8 ... 96 -> Hz x 10 over the plain carrier (the
   multiples of 8 measured, the fours between them on the straight line each segment is) */
static const uint16_t SL_HZ10[25] = {
    6280,
    7064,
    7847,
    8638,
    9429,
    10196,
    10963,
    11747,
    12530,
    14092,
    15654,
    17227,
    18800,
    20363,
    21925,
    23499,
    25072,
    28196,
    31319,
    34456,
    37593,
    40729,
    43865,
    47002,
    50139,
};
/* The K6's own envelope (k6-ladder-b and k6-ladder-d, 2026-12-25, 440.850 at low power, the
   Pluto's carrier level against the loudest): REG_36 words, loudest first. The driver codes alone
   (the Mini's ladder) span only the top 5 dB here, because the APC loop holds the carrier level
   above about 0xC3. The APC target (the high byte) moves it from 0 dB at the low word's own down
   to about -10 dB at 70 and gone under 60, and together the two reach about -25 dB.
   docs/k6-usbvfo.md has the measurements. Each word is cut to the radio's low word (uv_word). */
#define UV_ENV_N 20u
static const uint16_t UV_ENV[UV_ENV_N] = {
    0xAAD6,   /*    0.0 dB */
    0x96D6,   /*   -0.6 dB */
    0x8CD6,   /*   -1.1 dB */
    0x82D6,   /*   -1.7 dB */
    0x78D6,   /*   -2.6 dB */
    0x6ED6,   /*   -3.6 dB */
    0xAAC3,   /*   -4.8 dB */
    0x5AD6,   /*   -6.0 dB */
    0x50D6,   /*   -7.3 dB */
    0x46D6,   /*   -9.4 dB */
    0xAAC2,   /*  -10.3 dB */
    0x64C2,   /*  -12.0 dB */
    0xAAC1,   /*  -12.9 dB */
    0xAAC0,   /*  -13.7 dB */
    0x50C3,   /*  -14.3 dB */
    0x50C2,   /*  -19.5 dB */
    0x46C3,   /*  -21.0 dB */
    0x50C1,   /*  -22.8 dB */
    0x50C0,   /*  -23.7 dB */
    0x46C2,   /*  -24.8 dB */
};
/* in ssblive_core's form: the code is an index into UV_ENV, and under is the level (Q15 of the
   peak) under which the next one is nearer, halfway between in dB */
static const struct {
  uint8_t code;
  uint16_t under;
} SL_LADDER[UV_ENV_N] = {
    {0, 31656},
    {1, 29713},
    {2, 27890},
    {3, 25583},
    {4, 22932},
    {5, 20205},
    {6, 17597},
    {7, 15239},
    {8, 12530},
    {9, 10543},
    {10, 9077},
    {11, 7815},
    {12, 7087},
    {13, 6538},
    {14, 4682},
    {15, 3184},
    {16, 2633},
    {17, 2254},
    {18, 2009},
    {19, 0},
};
#define SL_FFT(x) sl_fft_sw(x)
#define SL_YIELD() \
  do {             \
  } while (0)
#define SL_SQRT_WIN 1           /* a sine window before the FFT too: no block-rate sidebands */
#include "../../../radios/uv5rmini/mod/ssblive_core.h"

static const uint32_t UV_CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

typedef struct {
  sl_state sl;
  int16_t mic[UV_MIC_RING];
  int16_t blk[SL_HOP];
  uint8_t out[SL_HOP];
  uint16_t keep[9];
  uint16_t apc, low;           /* REG_36's APC byte (<< 8) and the low word's low byte */
  uint32_t ph[2];              /* the test signal's two phases (2^32 a turn) */
  uint8_t gain, env;
  uint16_t word;               /* the envelope's REG_36 word now (uv_block) */
  ssbtx_ring_t ring;           /* last: its UV_TX_RING words follow */
} uv_tx_t;

/* a ladder code cut to the low power word's fields (driver and PA gains, bit 6), PACTL kept */
static uint8_t uv_cut(uint8_t c, uint8_t low) {
  uint8_t d = c & 0x38u, g = c & 7u;
  if (d > (low & 0x38u)) d = low & 0x38u;
  if (g > (low & 7u)) g = low & 7u;
  return (uint8_t)((c & 0x80u) | (c & low & 0x40u) | d | g);
}

/* a UV_ENV word cut to the radio's own low word: APC no higher, fields per uv_cut */
static uint16_t uv_word(const uv_tx_t *t, uint16_t w) {
  uint32_t a = w & 0xFF00u;
  if (a > t->apc) a = t->apc;
  return (uint16_t)(a | uv_cut((uint8_t)w, (uint8_t)t->low));
}

/* sin(2 pi p / 2^32) x 2^14 from SL_SIN (Q15, a quarter turn in 32 steps) */
static int32_t uv_sin(uint32_t p) {
  uint32_t k = p >> 25;                 /* 128 steps a turn */
  int32_t v = k < 32u ? SL_SIN[k] : k < 64u ? SL_SIN[64u - k] : k < 96u ? -SL_SIN[k - 64u] : -SL_SIN[128u - k];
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

/* one block of sl_block's 64 writes as 64 pairs: the envelope's slots hold the gain, the gain's
   slots hold the envelope */
static int uv_block(const k6_api_t *api, uv_tx_t *t) {
  uint32_t i;
  sl_block(&t->sl, t->blk, t->out);
  for (i = 0; i < SL_HOP; i++) {
    if (!(i & 7u)) t->word = uv_word(t, UV_ENV[t->out[i] < UV_ENV_N ? t->out[i] : UV_ENV_N - 1u]);
    else t->gain = t->out[i];
    if (uv_push(api, t, 0x80u | t->gain, t->word, 1)) return -1;
  }
  return 0;
}

/* the modem on, sending ones: preamble and sync at 1200 baud (about 33 ms), then the bit clock
   slowed to UV_TX_BAUD so its 512 bits of ones outlast the over (5 baud: 102 s). The preamble's
   wobble goes out with the PA's level at its least (the caller's REG_36 write). */
#ifndef UV_TX_BAUD
#define UV_TX_BAUD 5u
#endif
static void uv_fsk_hold(const k6_api_t *api) {
  uint32_t i;
  api->fd_write(0x70, 0);
  api->fd_write(0x58, 0x00E9u);         /* direct FSK, as fskhold.c */
  api->fd_write(0x72, 0x3065u);         /* 1200 baud (fd6818.rs FSK_BAUD_1200) */
  api->fd_write(0x5A, 0xFFFFu);         /* the sync word all ones too */
  api->fd_write(0x5B, 0xFFFFu);
  api->fd_write(0x5C, 0x5625u);         /* no CRC */
  api->fd_write(0x5D, (uint16_t)(63u << 8));
  api->fd_write(0x70, 0x0080u);
  api->fd_write(0x59, 0xC000u);         /* both FIFOs cleared */
  api->fd_write(0x59, 0x0000u);
  for (i = 0; i < 32u; i++) api->fd_write(0x5F, 0xFFFFu);
  api->fd_write(0x59, 0x0800u);         /* send */
  api->delay_us(60000u);
  api->fd_write(0x72, (uint16_t)((UV_TX_BAUD * 258111ul + 12500ul) / 25000ul));
}

static const uint8_t UV_TX_REGS[9] = {0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x70, 0x71, 0x72};

/* the gain whose place is nearest UV_TX_DIAL_HZ + hz over the carrier */
static uint8_t uv_gain_at(const uv_tx_t *t, uint32_t hz) {
  return (uint8_t)sl_near(t->sl.inc, (int32_t)(hz * 33554u + (hz * 432u) / 1000u));   /* 2^28 / 8000 */
}

/* AG7EW in CW: a UV_CW_HZ tone over the dial, keyed by the envelope (PACTL on at the top
   ladder code, off between), with lead units of silence before it and 2 after; 0, or -1 once
   the player stopped */
static int uv_cw(const k6_api_t *api, uv_tx_t *t, uint32_t lead) {
  uint8_t g = uv_gain_at(t, UV_CW_HZ), on = uv_cut(0xD6u, (uint8_t)t->low), off = uv_cut(0x40u, (uint8_t)t->low);
  uint32_t i;
  int r = uv_push(api, t, 0x80u | g, t->apc | off, lead * UV_CW_UNIT);
  for (i = 0; i < UV_CW_N && !r; i++)
    r = uv_push(api, t, 0x80u | g, t->apc | ((UV_CW_UNITS[i >> 5] >> (i & 31) & 1u) ? on : off), UV_CW_UNIT);
  if (!r) r = uv_push(api, t, 0x80u | g, t->apc | off, 2u * UV_CW_UNIT);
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
static const char *uv_tx(const k6_api_t *api, uint32_t dial, int (*held)(void *), void *ctx, uint32_t test) {
  uint32_t bytes, got = 0, i, t_end;
  uv_tx_t *t = (uv_tx_t *)api->scratch(&bytes);
  const char *why = 0;
  int r;
  if (bytes < sizeof *t + 4u * UV_TX_RING) return "TX: NO ROOM";
  if (api->tx_hz(dial - UV_TX_DIAL_HZ)) return "TX: NOT THIS BAND";
  for (i = 0; i < 9u; i++) t->keep[i] = api->fd_read(UV_TX_REGS[i]);
  if (api->tx_on(UV_TX_MAX_MS + 3000u)) return "TX REFUSED";
  t_end = api->ms() + UV_TX_MAX_MS;
  api->tx_pa(1);
  {
    uint16_t w = api->fd_read(0x36);    /* the radio's low power word, as the base set it */
    t->apc = w & 0xFF00u;
    t->low = w & 0x00FFu;
  }
  sl_init(&t->sl, 0, UV_TX_DRIVE);
  t->gain = uv_gain_at(t, 0);
  t->env = uv_cut(0x40u, (uint8_t)t->low);
  t->word = (uint16_t)(t->apc | t->env);
  t->ph[0] = t->ph[1] = 0;
  api->fd_write(0x36, (uint16_t)(t->apc | t->env));   /* the PA at its least for the preamble */
  /* the modem first, then the mic: the mic open (its converter on) when the modem started
     halved every held-FSK offset (k6-ssbhold-d, docs/k6-usbvfo.md) */
  uv_fsk_hold(api);
#ifdef UV_TX_HOLD
  uv_hold_g32(api, t);                  /* g32 before the mic opens, 300 ms */
#endif
  if (api->mic(KM_MIC_OPEN, t->mic, UV_MIC_RING) != KM_MIC_GP0) {
    why = "TX: NO MIC";
  } else {
#ifdef UV_TX_HOLD
    uv_hold_g32(api, t);                /* and after, before the player opens */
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
        int n = api->mic(KM_MIC_READ, t->blk + got, (int)(SL_HOP - got));
        got += n > 0 ? (uint32_t)n : 0u;
        if (got < SL_HOP) {
          api->delay_us(500);
          continue;
        }
        got = 0;
        if (test) {
          for (i = 0; i < SL_HOP; i++) {
            int32_t v = uv_sin(t->ph[0]);
            if (UV_TX_TEST_HZ2) v += uv_sin(t->ph[1]);
            else v *= 2;
            t->blk[i] = (int16_t)(v > 32767 ? 32767 : v);
            t->ph[0] += UV_PH(UV_TX_TEST_HZ);
            t->ph[1] += UV_PH(UV_TX_TEST_HZ2);
          }
        }
        if (uv_block(api, t)) {
          why = UV_STOPPED(t);
          break;
        }
      }
      /* AG7EW in CW at the end */
      if (!why) {
        r = uv_cw(api, t, 8u);
        while (!r && t->ring.tail != t->ring.head && !t->ring.bad) api->delay_us(1000);
        if (r || t->ring.bad) why = UV_STOPPED(t);
      }
      api->ssb(KM_SSB_CLOSE, &t->ring, 0);
    }
    api->mic(KM_MIC_CLOSE, 0, 0);
  }
  api->fd_write(0x59, 0);
  api->fd_write(0x58, 0);
  api->fd_write(0x70, 0);
  api->tx_off();
  for (i = 0; i < 9u; i++) api->fd_write(UV_TX_REGS[i], t->keep[i]);
  return why;
}

#endif
