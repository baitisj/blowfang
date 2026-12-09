/* hsfull_host.c: mod/hsfull.c's chain on the PC (mod/hsfull_core.h): the superframes the module
 * must write.
 *
 *   hsfull_host [--ms N] [--pcm FILE.raw] [--bits FILE.bit]
 *
 * Prints the module's own lines (no times): "hf sf NNN" with eight superframes in hex, then
 * "hf end sf=N hash=XXXXXXXX". --pcm: what the encoder was given (8 kHz 16-bit LE, the talker
 * after the CVSD round trip, the tail blocks included); --bits: the superframes, 6 bytes each.
 * sotto's `sotto_enc_fx -1200 FILE.raw OUT.bit` (or `slim_enc -a full` for -DHF_SLIMC=1) on
 * --pcm must give --bits.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../hsenc_core.h"
#include "../bt/cvsd.c"
#include "../hsfull_core.h"

int main(int argc, char **argv) {
  uint32_t ms = 4000, b, blocks, k;
  FILE *fp = 0, *fb = 0;
  int i;
  static hs_chain_t c;
  static hf_enc_t h;
  uint8_t sf[HF_SF_MAX][HF_BYTES], line[8 * HF_BYTES];
  uint32_t in_line = 0;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--ms") && i + 1 < argc) ms = (uint32_t)atoi(argv[++i]);
    else if (!strcmp(argv[i], "--pcm") && i + 1 < argc) fp = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--bits") && i + 1 < argc) fb = fopen(argv[++i], "wb");
    else {
      fprintf(stderr, "usage: %s [--ms N] [--pcm F.raw] [--bits F.bit]\n", argv[0]);
      return 2;
    }
  }
  if (ms > 600000 || hf_open(&c, &h)) return 2;
  blocks = ms / 10;
  for (b = 0; b < blocks + HF_TAIL; b++) {
    int got;
    hs_air(&c);
    hs_decode(&c);
    if (fp) fwrite(c.pcm, 2, HS_BLOCK, fp);
    got = hf_block(&c, &h, b == blocks + HF_TAIL - 1, sf);
    for (k = 0; k < (uint32_t)got; k++) {
      if (fb) fwrite(sf[k], 1, HF_BYTES, fb);
      memcpy(line + in_line * HF_BYTES, sf[k], HF_BYTES);
      if (++in_line == 8) {
        printf("hf sf %03u ", (unsigned)(c.n_sf - (uint32_t)got + k + 1u - 8u));
        for (i = 0; i < (int)sizeof line; i++) printf("%02x", line[i]);
        printf("\n");
        in_line = 0;
      }
    }
  }
  if (in_line) {
    printf("hf sf %03u ", (unsigned)(c.n_sf - in_line));
    for (k = 0; k < in_line * HF_BYTES; k++) printf("%02x", line[k]);
    printf("\n");
  }
  printf("hf end sf=%u hash=%08x\n", (unsigned)c.n_sf, (unsigned)c.hash);
  if (fp) fclose(fp);
  if (fb) fclose(fb);
  return 0;
}
