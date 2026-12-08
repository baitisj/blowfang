/* hsplay_core.h: a received talk's superframes (sotto 1200) decoded in 20 ms halves, as
 * mod/hsplay.c plays it into the headset and mod/host/hsplay_host.c checks it on the PC: the
 * same calls in the same order, so the hash of the samples (FNV-1a over each sample's 16 bits)
 * is the same on both. Needs c/fixed/sotto_fx_lr.c (sotto_lr_decode_half, sotto_lr_dec_flush_half).
 * SPDX-License-Identifier: MIT */
#ifndef HSPLAY_CORE_H
#define HSPLAY_CORE_H
#include <stdint.h>

typedef struct {
  struct sotto_lr_dec *dec;
  const uint8_t *sf, *got;                         /* the superframes (6 bytes each) and a bit each: heard */
  uint32_t n, at, half, flushed, hash;
} hp_t;

static void hp_init(hp_t *p, struct sotto_lr_dec *dec, const uint8_t *sf, const uint8_t *got, uint32_t n) {
  p->dec = dec, p->sf = sf, p->got = got, p->n = n;
  p->at = p->half = p->flushed = 0;
  p->hash = 2166136261u;
}

/* the next 160 samples: 1, or 0 when the talk and the decoder's delay are all out */
static int hp_next(hp_t *p, int16_t out[160]) {
  int k;
  if (p->at < p->n) {
    int good = (p->got[p->at >> 3] >> (p->at & 7u)) & 1u;
    sotto_lr_decode_half(p->dec, p->sf + p->at * 6u, good, (int)p->half, out);
    if (p->half) p->at++;
  } else if (p->flushed || !sotto_lr_dec_flush_half(p->dec, (int)p->half, out)) {
    p->flushed = 1;
    return 0;
  }
  p->half ^= 1u;
  for (k = 0; k < 160; k++) p->hash = (p->hash ^ (uint16_t)out[k]) * 16777619u;
  return 1;
}
#endif
