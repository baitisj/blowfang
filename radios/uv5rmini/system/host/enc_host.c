/* enc_host.c: the image's sotto squish encoder (system/enc.c) on the PC, through its own API,
 * fed the headset chain's test talker (mod/hsenc_core.h, the samples mod/hsfull.c codes). Its
 * superframes must be the RAM module's, timed on the radio: "enc end sf=102 hash=d3072cf0".
 *
 *   enc_host [--ms N] [--bits FILE.bit]
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ENC_HOST 1                      /* the C library's memmove */
#include "../enc.c"
#include "../../mod/hsenc_core.h"
#include "../../mod/bt/cvsd.c"

int main(int argc, char **argv) {
  uint32_t ms = 4000, b, blocks, n_sf = 0, hash = 2166136261u, bytes = enc_state_bytes(), i;
  FILE *fb = 0;
  static hs_chain_t c;
  uint8_t sf[ENC_SF_BYTES];
  uint32_t *state;
  int a;
  for (a = 1; a < argc; a++) {
    if (!strcmp(argv[a], "--ms") && a + 1 < argc) ms = (uint32_t)atoi(argv[++a]);
    else if (!strcmp(argv[a], "--bits") && a + 1 < argc) fb = fopen(argv[++a], "wb");
    else {
      fprintf(stderr, "usage: %s [--ms N] [--bits F.bit]\n", argv[0]);
      return 2;
    }
  }
  state = (uint32_t *)malloc(bytes);
  if (ms > 600000 || !state) return 2;
  if (enc_open(state, bytes - 1) != -1 || enc_open((uint8_t *)state + 2, bytes) != -1) {
    printf("enc open accepted a short or unaligned state\n");
    return 1;
  }
  if (enc_open(state, bytes)) return 2;
  hs_gen_init(&c.g);
  cvsd_enc_init(&c.ce);
  cvsd_dec_init(&c.cd);
  blocks = ms / 10 + HF_TAIL;
  for (b = 0; b <= blocks; b++) {
    if (b < blocks) {
      hs_air(&c);
      hs_decode(&c);
      enc_block(c.pcm);
    } else {
      enc_flush();
    }
    while (enc_pop(sf)) {
      for (i = 0; i < ENC_SF_BYTES; i++) hash = (hash ^ sf[i]) * 16777619u;
      n_sf++;
      if (fb) fwrite(sf, 1, ENC_SF_BYTES, fb);
    }
  }
  enc_close();
  printf("enc end sf=%u hash=%08x state=%u\n", (unsigned)n_sf, (unsigned)hash, (unsigned)bytes);
  if (fb) fclose(fb);
  free(state);
  return 0;
}
