/* hsfull_core.h: the full sotto 1200 encoder behind the headset chain (mod/hsenc_core.h), shared
 * by the RAM module (mod/hsfull.c) and its PC twin (mod/host/hsfull_host.c), so the two write
 * the same superframes. The includer defines calloc and free (the codec's create calls) first.
 *
 * Default: sotto's own sotto 1200 encoder (c/fixed/sotto_fx_enc.c, the full 10 ms analysis, and
 * c/fixed/sotto_fx_lr_enc.c, the coder), fed one 10 ms block at a time; the superframes equal
 * `sotto_enc_fx -1200` on the same samples. HF_SLIMC=1: the full analysis's 20 ms frames coded
 * by the slim encoder's coder (c/fixed/sotto_fx_slim.c), as sotto's `slim_enc -a full`.
 * Integer only.
 * SPDX-License-Identifier: MIT */
#ifndef HSFULL_CORE_H
#define HSFULL_CORE_H
#include <stdint.h>
/* the pi32v2 multiplies 32 x 32 -> 64 bits in one instruction: sotto's products taken whole, not
   as 16-bit pieces (c/fixed/fx.h FX_WIDE_MUL: the same integers) */
#ifndef FX_WIDE_MUL
#define FX_WIDE_MUL
#endif
extern const int16_t *const hf_cb[];    /* below: codebook stages 0..2 */
extern const int32_t *const hf_cb_e2[];
#ifndef HF_SLIMC
#define HF_SLIMC 0
#endif
#if HF_SLIMC                            /* the slim coder quantizes the shapes: no search in the */
#define SOTTO_SHAPE_SEARCH 0            /* full encoder, nor its codebook energies */
#endif
#if HF_SLIMC                            /* first, and its own short names dropped after it */
#include "slim_small.h"                 /* stages 0..2 by name here too (bit-exact) */
#define code_superframe hf_slim_code_superframe
#define decide hf_slim_decide
#define iabs hf_slim_iabs
#define msb32 hf_slim_msb32
#define put_bits hf_slim_put_bits
#define q_near hf_slim_q_near
#define q_near_u hf_slim_q_near_u
#define wo_index hf_slim_wo_index
#define wpick_err hf_slim_wpick_err
#define wpick_w hf_slim_wpick_w
#include "../../../c/fixed/sotto_fx_slim.c"
#undef code_superframe
#undef decide
#undef iabs
#undef msb32
#undef put_bits
#undef q_near
#undef q_near_u
#undef wo_index
#undef wpick_err
#undef wpick_w
#undef CAL
#undef CBB
#undef DB
#undef DBLC
#undef ENV_POW
#undef FW
#undef HOP
#undef HPS
#undef HUM
#undef IVF_BLK
#undef IVF_MAXP
#undef K
#undef KEEP
#undef LAGW
#undef LMAX
#undef LMIN
#undef MAXH
#undef NC
#undef NPC
#undef NW
#undef NX4
#undef NX8
#undef P8_UV
#undef PATHS
#undef PROBE
#undef PSH
#undef PW
#undef QMIN
#undef RING
#undef S4
#undef STAT
#undef SUB2
#undef SUBDB
#undef SUBG
#undef SUBHI
#undef SUBLO
#undef SUBML
#undef SUBN
#undef SUBNM
#undef SUBV
#undef SUBW
#undef T
#undef TAIL
#undef THT
#undef THV
#undef TLW
#undef TUV
#undef UVBW
#undef VOB
#undef W4
#undef SL_D
#undef SL_NCAND
#undef fft256
#endif
/* sotto's v3.7 encoder (its Makefile's VARIANT=v3.7), whose 8 kHz analysis sotto 1200 takes */
#ifndef SOTTO_V36
#define SOTTO_V36 1
#endif
#ifndef SOTTO_PITCH_THIRD
#define SOTTO_PITCH_THIRD 1
#endif
/* sotto 1200 searches codebook stages 0..2 only (sotto_lr_tables.h LR_NA, LR_BST): the encoder
   takes its stages from hf_cb, which leaves stage 3 (6 KB with its energies) out of the module.
   v3.7's own shape search (msvq_search, stage 3) is linked but never runs: no_shape is set. */
#define fx_cb hf_cb
#define fx_cb_e2 hf_cb_e2
#include "../../../c/fixed/sotto_fx_enc.c"
#if !HF_SLIMC
#define put_bits hf_lr_put_bits         /* the two files' own statics share names: one unit here */
#include "../../../c/fixed/sotto_fx_lr_enc.c"
#undef put_bits
#endif
#include "../../../c/fixed/fx_math.c"
#undef fx_cb
#undef fx_cb_e2
#include "../../../c/fixed/fx_tables.c"
const int16_t *const hf_cb[] = {
    fx_cb0,
    fx_cb1,
    fx_cb2,
    0,
};
const int32_t *const hf_cb_e2[] = {
    fx_cb0_e2,
    fx_cb1_e2,
    fx_cb2_e2,
    0,
};

#define HF_BYTES 6                      /* a superframe: 48 bits, 40 ms */
#define HF_SF_MAX 16                    /* superframes one block can give (the last one flushes) */
#define HF_TAIL 8u                      /* blocks after the talker's, so the count is a multiple
                                           of four (sotto_enc_fx -1200 reads 320 samples a go) */

typedef struct {
#if HF_SLIMC
  struct sotto_enc *core;
  slim_enc_t *se;
#else
  struct sotto_lr_enc *e;
#endif
} hf_enc_t;

static inline uint32_t hf_bytes(void) {
#if HF_SLIMC
  return sotto_fx_enc_bytes() + slim_enc_bytes();
#else
  return sotto_fx_lr_enc_bytes();
#endif
}

/* the encoder alone from the start (the image's system/enc.c uses it without the chain);
   0, or -1 if calloc ran out */
static inline int hf_enc_open(hf_enc_t *h) {
#if HF_SLIMC
  h->core = sotto_enc_create();
  h->se = (slim_enc_t *)calloc(1, slim_enc_bytes());
  if (!h->core || !h->se) return -1;
  sotto_enc_set_no_shape(h->core, 1);
  slim_enc_init(h->se);
#else
  h->e = sotto_lr_enc_create();
  if (!h->e) return -1;
#endif
  return 0;
}

#if HF_SLIMC
static inline int hf_frames(hf_enc_t *h, uint8_t sf[][HF_BYTES], int n) {
  fx_fparams_t p;
  while (n < HF_SF_MAX && sotto_enc_pop_frame_p(h->core, 0, &p)) {
    slim_frame_t f;
    int i;
    f.code = p.code, f.wi = p.wi, f.ei = p.ei;
    for (i = 0; i < SLIM_NC; i++) f.c[i] = (int16_t)((p.c[i] + 128) >> 8);
    if (slim_coder_push(h->se, &f, sf[n])) n++;
  }
  return n;
}
#endif

/* the end of the talk: what the analysis and the coder still hold. Gives the number of superframes. */
static inline int hf_enc_flush(hf_enc_t *h, uint8_t sf[HF_SF_MAX][HF_BYTES], int n) {
#if HF_SLIMC
  sotto_enc_flush_core(h->core);
  n = hf_frames(h, sf, n);
  while (n < HF_SF_MAX && slim_coder_flush(h->se, sf[n])) n++;
#else
  while (n < HF_SF_MAX && sotto_lr_enc_flush(h->e, sf[n])) n++;
#endif
  return n;
}

/* code one 10 ms block (80 samples); last: then flush. Gives the number of superframes in sf. */
static inline int hf_enc_block(hf_enc_t *h, const int16_t *pcm, int last, uint8_t sf[HF_SF_MAX][HF_BYTES]) {
  int n = 0;
#if HF_SLIMC
  sotto_enc_analyse_block(h->core, pcm);
  n = hf_frames(h, sf, n);
#else
  sotto_lr_encode_part(h->e, pcm, 1);
  while (n < HF_SF_MAX && sotto_lr_enc_pop(h->e, sf[n])) n++;
#endif
  return last ? hf_enc_flush(h, sf, n) : n;
}

#ifdef HSENC_CORE_H                     /* the headset chain's test talker (mod/hsenc_core.h) */
/* the chain and the encoder from the start; 0, or -1 if calloc ran out */
static inline int hf_open(hs_chain_t *c, hf_enc_t *h) {
  hs_gen_init(&c->g);
  cvsd_enc_init(&c->ce);
  cvsd_dec_init(&c->cd);
  c->hash = 2166136261u;
  c->n_sf = 0;
  return hf_enc_open(h);
}

static inline void hf_hash(hs_chain_t *c, const uint8_t *sf) {
  uint32_t i;
  for (i = 0; i < HF_BYTES; i++) c->hash = (c->hash ^ sf[i]) * 16777619u;
  c->n_sf++;
}

/* code c->pcm (one 10 ms block); last: then flush. Gives the number of superframes in sf. */
static inline int hf_block(hs_chain_t *c, hf_enc_t *h, int last, uint8_t sf[HF_SF_MAX][HF_BYTES]) {
  int k, n = hf_enc_block(h, c->pcm, last, sf);
  for (k = 0; k < n; k++) hf_hash(c, sf[k]);
  return n;
}
#endif

#endif
