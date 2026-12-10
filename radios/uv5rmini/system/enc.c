/* enc.c: sotto squish in the system image (enc.h): sotto's full 10 ms analysis with SOTTO_SQUISH=3
 * (c/fixed/sotto_fx_enc.c) and the slim coder (c/fixed/sotto_fx_slim.c), through the same chain
 * code as the RAM module that was timed on the radio (mod/hsfull_core.h, HF_SLIMC=1), so its
 * superframes are those of sotto's `slim_enc -a full` built with SOTTO_SQUISH=3 (the PC test
 * host/enc_host.c pins the talker's hash, d3072cf0).
 * The codec's calloc goes to a bump pool in the caller's state; free does nothing (enc_close
 * forgets it all).
 * SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <stdint.h>
#include "enc.h"

#define HF_SLIMC 1
#ifndef SOTTO_SQUISH
#define SOTTO_SQUISH 3
#endif
#define calloc enc_calloc
#define free enc_free
void *enc_calloc(size_t n, size_t size);
void enc_free(void *p);
#include "../mod/hsfull_core.h"
#undef calloc
#undef free

#ifndef ENC_HOST
/* the image's memcpy and memset are mod/bt/bt_rt.c's (in bt.o); sotto's analysis also shifts its
   history with memmove, which nothing else in the image has yet */
void *memmove(void *d, const void *s, size_t n) {
  unsigned char *p = d;
  const unsigned char *q = s;
  if (p < q)
    while (n--) *p++ = *q++;
  else
    while (n--) p[n] = q[n];
  return d;
}
#endif

typedef struct {
  hf_enc_t h;
  uint8_t q[HF_SF_MAX][HF_BYTES];       /* superframes waiting for enc_pop */
  uint8_t n, rd;
} enc_head_t;

#define ENC_ALIGN(x) (((x) + 7u) & ~(uint32_t)7u)
static enc_head_t *enc_s;
static uint8_t *enc_next, *enc_end;

void *enc_calloc(size_t n, size_t size) {
  uint8_t *p = enc_next, *q;
  uint32_t b = ENC_ALIGN((uint32_t)(n * size));
  if (!p || (uint32_t)(enc_end - p) < b) return 0;
  enc_next = p + b;
  for (q = p; q < enc_next; q++) *q = 0;
  return p;
}

void enc_free(void *p) { (void)p; }

uint32_t enc_state_bytes(void) {
  /* the head, then the codec's two allocations, each rounded as enc_calloc rounds it */
  return ENC_ALIGN(sizeof(enc_head_t)) + ENC_ALIGN(sotto_fx_enc_bytes()) + ENC_ALIGN(slim_enc_bytes());
}

int enc_open(void *state, uint32_t bytes) {
  enc_s = 0;
  if (!state || ((uintptr_t)state & 3u) || bytes < enc_state_bytes()) return -1;
  enc_next = (uint8_t *)state;
  enc_end = enc_next + bytes;
  enc_s = (enc_head_t *)enc_calloc(1, sizeof(enc_head_t));
  if (!enc_s || hf_enc_open(&enc_s->h)) return enc_s = 0, -1;
  return 0;
}

static int enc_code(const int16_t *pcm) {
  uint8_t sf[HF_SF_MAX][HF_BYTES];
  int k, got;
  if (!enc_s) return 0;
  got = pcm ? hf_enc_block(&enc_s->h, pcm, 0, sf) : hf_enc_flush(&enc_s->h, sf, 0);
  for (k = 0; k < got && enc_s->n < HF_SF_MAX; k++) {
    uint32_t i, w = (enc_s->rd + enc_s->n) % HF_SF_MAX;
    for (i = 0; i < HF_BYTES; i++) enc_s->q[w][i] = sf[k][i];
    enc_s->n++;
  }
  return enc_s->n;
}

int enc_block(const int16_t pcm[ENC_BLOCK]) { return enc_code(pcm); }

int enc_flush(void) { return enc_code(0); }

int enc_pop(uint8_t sf[ENC_SF_BYTES]) {
  uint32_t i;
  if (!enc_s || !enc_s->n) return 0;
  for (i = 0; i < HF_BYTES; i++) sf[i] = enc_s->q[enc_s->rd][i];
  enc_s->rd = (uint8_t)((enc_s->rd + 1u) % HF_SF_MAX);
  enc_s->n--;
  return 1;
}

void enc_close(void) {
  enc_s = 0;
  enc_next = enc_end = 0;
}
