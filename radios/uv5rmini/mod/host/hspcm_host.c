/* hspcm_host.c: a talk kept by mod/hspcm.c (the headset's CVSD bytes, from its voice link's first
 * packet) decoded as the radio decodes it (bt/cvsd.c, afresh on each voice link) and coded as
 * mod/hssotto.c codes it (slim sotto 1200, the same flags), on the PC.
 *
 *   hspcm_host IN.cvsd OUT.raw [--bits OUT.bit]
 *
 * OUT.raw: the 8 kHz samples, 16-bit LE, exactly those the radio's encoder was handed. --bits:
 * the superframes, 6 bytes each, as a hssotto talk of the same voice would put on the air.
 * Prints "hs pcm n=N rms=N peak=N sf=N hash=XXXXXXXX" (FNV-1a of the superframes).
 * tools/hs_pcm_dump.py runs it on each talk it gathers from the cable's lines.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../bt/cvsd.c"
#include "../slim_mini.h"
#include "../slim_small.h"
#include "../../../../c/fixed/sotto_fx_slim.c"
#include "../../../../c/fixed/fx_tables.c"

static int32_t state[8192];

int main(int argc, char **argv) {
  FILE *fi, *fo, *fb = 0;
  static uint8_t air[8000 * 120];
  static int16_t pcm[8000 * 120];
  uint8_t sf[SLIM_BYTES];
  size_t n, k;
  uint32_t hash = 2166136261u, n_sf = 0, peak = 0, i;
  double sq = 0;
  cvsd_dec_t d;
  slim_enc_t *e = (slim_enc_t *)(void *)state;
  if (argc != 3 && !(argc == 5 && !strcmp(argv[3], "--bits"))) {
    fprintf(stderr, "usage: %s IN.cvsd OUT.raw [--bits OUT.bit]\n", argv[0]);
    return 2;
  }
  _Static_assert(sizeof(slim_enc_t) <= sizeof(state), "the encoder's state fits");
  if (!(fi = fopen(argv[1], "rb"))) { perror(argv[1]); return 1; }
  n = fread(air, 1, sizeof air, fi);
  fclose(fi);
  cvsd_dec_init(&d);
  cvsd_decode(&d, air, pcm, (unsigned)n);
  if (!(fo = fopen(argv[2], "wb"))) { perror(argv[2]); return 1; }
  for (k = 0; k < n; k++) {
    uint8_t b[2] = {(uint8_t)pcm[k], (uint8_t)((uint16_t)pcm[k] >> 8)};
    int32_t v = pcm[k] < 0 ? -pcm[k] : pcm[k];
    fwrite(b, 1, 2, fo);
    if ((uint32_t)v > peak) peak = (uint32_t)v;
    sq += (double)v * v;
  }
  fclose(fo);
  if (argc == 5 && !(fb = fopen(argv[4], "wb"))) { perror(argv[4]); return 1; }
  slim_enc_init(e);                                /* hssotto: at the voice link's start */
  for (k = 0; k + 80 <= n; k += 80)                /* (a last part block is never coded there either) */
    if (slim_encode10(e, pcm + k, sf)) {
      for (i = 0; i < SLIM_BYTES; i++) hash = (hash ^ sf[i]) * 16777619u;
      n_sf++;
      if (fb) fwrite(sf, 1, SLIM_BYTES, fb);
    }
  while (slim_flush(e, sf)) {                      /* hssotto's talk end */
    for (i = 0; i < SLIM_BYTES; i++) hash = (hash ^ sf[i]) * 16777619u;
    n_sf++;
    if (fb) fwrite(sf, 1, SLIM_BYTES, fb);
  }
  if (fb) fclose(fb);
  {
    uint32_t rms = 0;
    double m = n ? sq / (double)n : 0;
    while ((double)(rms + 1) * (rms + 1) <= m) rms++;
    printf("hs pcm n=%u rms=%u peak=%u sf=%u hash=%08x\n", (unsigned)n, rms, peak, n_sf, hash);
  }
  return 0;
}
