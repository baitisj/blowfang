/* hsplay_host.c: mod/hsplay.c's decoding on the PC (mod/hsplay_core.h), for the hash its
 * "hs play end" line must carry and for listening to what it plays.
 *
 *   hsplay_host FILE.bit [--lose N,N,...] [--pcm FILE.raw]
 *
 * FILE.bit: the superframes of one talk, 6 bytes each (sotto 1200, as mod/hssotto.c sends them
 * and tools/bench_hs_air.py keeps them). --lose: superframes taken as not heard (concealed).
 * Prints "hs play end sf=N hash=XXXXXXXX" (the module's fields that do not depend on timing) and
 * the samples' count; --pcm writes them as 8 kHz 16-bit LE.
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define FX_MP_ROWGEN 1                  /* as mod/hsplay.c */
#include "../../../../c/fixed/fx_tables.c"
#include "../../../../c/fixed/fx_math.c"
#include "../../../../c/fixed/sotto_fx_dec.c"
#define unpack lr_unpack
#include "../../../../c/fixed/sotto_fx_lr.c"
#undef unpack
#include "../hsplay_core.h"

#define MAX_SF 500                      /* mod/hsplay.c HS_Q_SF at HS_TALK_S 20 */

int main(int argc, char **argv) {
  static uint8_t sf[MAX_SF * 6], got[(MAX_SF + 7) / 8];
  static int16_t out[160];
  FILE *f, *fp = 0;
  long n;
  uint32_t k, samples = 0;
  hp_t p;
  struct sotto_lr_dec *d;
  int i;
  if (argc < 2) {
    fprintf(stderr, "usage: hsplay_host FILE.bit [--lose N,N,...] [--pcm FILE.raw]\n");
    return 2;
  }
  if (!(f = fopen(argv[1], "rb"))) { perror(argv[1]); return 2; }
  n = (long)fread(sf, 1, sizeof sf, f) / 6;
  fclose(f);
  memset(got, 0xFF, sizeof got);
  for (i = 2; i + 1 < argc; i += 2) {
    if (!strcmp(argv[i], "--pcm")) {
      if (!(fp = fopen(argv[i + 1], "wb"))) { perror(argv[i + 1]); return 2; }
    } else if (!strcmp(argv[i], "--lose")) {
      char *s = argv[i + 1];
      while (*s) {
        k = (uint32_t)strtoul(s, &s, 10);
        if (k < MAX_SF) got[k >> 3] &= (uint8_t)~(1u << (k & 7u));
        if (*s == ',') s++;
        else if (*s) { fprintf(stderr, "--lose: numbers and commas\n"); return 2; }
      }
    } else {
      fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  d = sotto_lr_dec_create();
  hp_init(&p, d, sf, got, (uint32_t)n);
  while (hp_next(&p, out)) {
    samples += 160;
    if (fp) fwrite(out, 2, 160, fp);
  }
  if (fp) fclose(fp);
  sotto_lr_dec_destroy(d);
  printf("hs play end sf=%u hash=%08X\nsamples=%u\n", (unsigned)p.at, (unsigned)p.hash, (unsigned)samples);
  return 0;
}
