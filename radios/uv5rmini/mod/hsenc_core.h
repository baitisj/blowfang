/* hsenc_core.h: the headset-to-sotto chain without Bluetooth (docs/uv5rmini-headset.md, step 1),
 * shared by the RAM module (mod/hsenc.c) and its PC twin (mod/host/hsenc_host.c), so the two
 * must write the same superframes.
 *
 * A made-up talker (vowels through three formant resonators, a pitch that glides from 90 to
 * 210 Hz and back, syllables with onsets, some with a hiss in front, pauses) stands in for the
 * headset's microphone. It is CVSD-coded as a headset would send it, decoded as the Mini will
 * decode the air bytes, and the 8 kHz result goes into the slim sotto 1200 encoder.
 * Integer only.
 * SPDX-License-Identifier: MIT */
#ifndef HSENC_CORE_H
#define HSENC_CORE_H
#include <stdint.h>
#include "bt/cvsd.h"
#include "../../../c/fixed/sotto_slim.h"
#include "slim_mini.h"

#define HS_FS 8000u
#define HS_BLOCK 80u                    /* 10 ms, slim_encode10's block */
#define HS_SYL 2560u                    /* a syllable: 320 ms */
#define HS_VOICED 2080u                 /* of which voiced: 260 ms */
#define HS_HISS 480u                    /* the hiss in front of every third syllable: 60 ms */

typedef struct {
  int16_t a1, a2;                       /* y = x + a1 y1 - a2 y2, Q14 */
} hs_res_t;

/* five vowels, three formants each (F1 F2 F3; bandwidths 90, 110, 170 Hz) at 8 kHz */
static const hs_res_t hs_vowels[5][3] = {
  {
    {26572, 15266},                     /* a: 730 Hz */
    {20568, 15028},                     /* 1090 Hz */
    {-10383, 14336},                    /* 2440 Hz */
  },
  {
    {28929, 15266},                     /* e: 530 Hz */
    {3933, 15028},                      /* 1840 Hz */
    {-11284, 14336},                    /* 2480 Hz */
  },
  {
    {30922, 15266},                     /* i: 270 Hz */
    {-7086, 15028},                     /* 2290 Hz */
    {-21844, 14336},                    /* 3010 Hz */
  },
  {
    {28513, 15266},                     /* o: 570 Hz */
    {24797, 15028},                     /* 840 Hz */
    {-9701, 14336},                     /* 2410 Hz */
  },
  {
    {30756, 15266},                     /* u: 300 Hz */
    {24337, 15028},                     /* 870 Hz */
    {-5744, 14336},                     /* 2240 Hz */
  },
};

typedef struct {
  uint32_t n;                           /* samples so far */
  uint32_t ph;                          /* the pitch phase, 32 bits a period */
  uint32_t rnd;
  int32_t tilt;                         /* the glottal pulse's low-pass */
  int32_t hp;                           /* the hiss's high-pass */
  int32_t y[3][2];                      /* the resonators' last two outputs */
} hs_gen_t;

static inline void hs_gen_init(hs_gen_t *g) {
  uint32_t i;
  g->n = 0;
  g->ph = 0;
  g->rnd = 0x2545F491u;
  g->tilt = 0;
  g->hp = 0;
  for (i = 0; i < 3; i++) g->y[i][0] = g->y[i][1] = 0;
}

static inline int16_t hs_sat16(int32_t v) {
  return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static inline int16_t hs_gen_one(hs_gen_t *g) {
  uint32_t syl = g->n / HS_SYL, t = g->n % HS_SYL, k;
  uint32_t tri = g->n % 24000u;         /* 3 s: up for 1.5 s, down for 1.5 s */
  uint32_t f0 = 90u + (tri < 12000u ? tri : 24000u - tri) / 100u;
  uint32_t inc = f0 * (0xFFFFFFFFu / HS_FS);
  const hs_res_t *v = hs_vowels[syl % 5u];
  int32_t x = 0, env, out = 0;
  g->rnd = g->rnd * 1664525u + 1013904223u;
  /* the voice: a pulse a period, a one-pole tilt, the formants in a row */
  if (t < HS_VOICED) {
    uint32_t was = g->ph;
    g->ph += inc;
    if (g->ph < was) x = 24000;
  }
  g->tilt = x + (g->tilt * 15565 >> 14);          /* 0.95 */
  x = g->tilt;
  for (k = 0; k < 3; k++) {
    int32_t y = x + ((v[k].a1 * g->y[k][0] - v[k].a2 * g->y[k][1]) >> 14);
    g->y[k][1] = g->y[k][0];
    g->y[k][0] = y;
    x = y >> (3 - k);                   /* 3, 2, 1: about -6 dBFS at the peaks */
  }
  /* the level: 40 ms up, 60 ms down at the end of the voiced part */
  env = t < 320u ? (int32_t)(t * 256u / 320u) : t < HS_VOICED - 480u ? 256
      : t < HS_VOICED ? (int32_t)((HS_VOICED - t) * 256u / 480u) : 0;
  out = x * env >> 8;
  /* a hiss in front of every third syllable, under the start of its voice */
  if (syl % 3u == 2u && t < HS_HISS) {
    int32_t w = (int32_t)(g->rnd >> 20) - 2048;   /* +-2048 */
    g->hp = w - g->hp / 2;
    out += g->hp;
  }
  g->n++;
  return hs_sat16(out);
}

static inline void hs_gen(hs_gen_t *g, int16_t *x, uint32_t n) {
  uint32_t i;
  for (i = 0; i < n; i++) x[i] = hs_gen_one(g);
}

/* the chain: test talker -> CVSD as the headset sends it -> the Mini's decoder -> slim sotto */
typedef struct {
  hs_gen_t g;
  cvsd_enc_t ce;
  cvsd_dec_t cd;
  uint32_t hash;                        /* FNV-1a of every superframe written */
  uint32_t n_sf;
  int16_t mic[HS_BLOCK], pcm[HS_BLOCK];
  uint8_t air[HS_BLOCK];
} hs_chain_t;

static inline void hs_init(hs_chain_t *c, slim_enc_t *e) {
  hs_gen_init(&c->g);
  cvsd_enc_init(&c->ce);
  cvsd_dec_init(&c->cd);
  slim_enc_init(e);
  c->hash = 2166136261u;
  c->n_sf = 0;
}

static inline void hs_hash(hs_chain_t *c, const uint8_t *sf) {
  uint32_t i;
  for (i = 0; i < SLIM_BYTES; i++) c->hash = (c->hash ^ sf[i]) * 16777619u;
  c->n_sf++;
}

/* the air bytes of one 10 ms block, as the headset would send them */
static inline void hs_air(hs_chain_t *c) {
  hs_gen(&c->g, c->mic, HS_BLOCK);
  cvsd_encode(&c->ce, c->mic, c->air, HS_BLOCK);
}

/* the Mini's half: decode the block, then code it; hs_slim gives 1 with a superframe in sf */
static inline void hs_decode(hs_chain_t *c) {
  cvsd_decode(&c->cd, c->air, c->pcm, HS_BLOCK);
}

static inline int hs_slim(hs_chain_t *c, slim_enc_t *e, uint8_t sf[SLIM_BYTES]) {
  int got = slim_encode10(e, c->pcm, sf);
  if (got) hs_hash(c, sf);
  return got;
}

/* the run: the blocks asked for, then 6 more for the encoder's own delay */
#define HS_TAIL 6u

#endif
