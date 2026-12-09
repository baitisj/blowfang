/* hsenc_host.c: mod/hsenc.c's chain on the PC (mod/hsenc_core.h), for the frames the module
 * must write and for listening to what it codes.
 *
 *   hsenc_host [--ms N] [--mic FILE.raw] [--pcm FILE.raw] [--air FILE.cvsd] [--bits FILE.bit] [--snr]
 *
 * Prints the module's own lines (no times): "hs sf NNN" with eight superframes in hex, then
 * "hs end sf=N hash=XXXXXXXX". --mic: the test talker as 8 kHz 16-bit LE; --pcm: the same after
 * the CVSD round trip; --bits: the superframes, 6 bytes each (sotto 1200, decode with the codec's
 * own tools); --air: the CVSD bytes the headset would send (mod/host/hspcm_host's input). --snr: the CVSD round trip's SNR on the talker, best delay of 0..20 samples.
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../hsenc_core.h"
#include "../bt/cvsd.c"
#include "../../../../c/fixed/sotto_fx_slim.c"
#include "../../../../c/fixed/fx_tables.c"

static int32_t state[8192];

int main(int argc, char **argv) {
  uint32_t ms = 4000, b, blocks, k;
  FILE *fm = 0, *fp = 0, *fb = 0, *fa = 0;
  int snr = 0, i;
  static hs_chain_t c;
  static int16_t all_mic[8000 * 60], all_pcm[8000 * 60];
  uint8_t sf[SLIM_BYTES], line[8 * SLIM_BYTES];
  uint32_t in_line = 0, peak = 0;
  slim_enc_t *e = (slim_enc_t *)(void *)state;
  for (i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--ms") && i + 1 < argc) ms = (uint32_t)atoi(argv[++i]);
    else if (!strcmp(argv[i], "--mic") && i + 1 < argc) fm = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--pcm") && i + 1 < argc) fp = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--air") && i + 1 < argc) fa = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--bits") && i + 1 < argc) fb = fopen(argv[++i], "wb");
    else if (!strcmp(argv[i], "--snr")) snr = 1;
    else {
      fprintf(stderr, "usage: %s [--ms N] [--mic F.raw] [--pcm F.raw] [--air F.cvsd] [--bits F.bit] [--snr]\n", argv[0]);
      return 2;
    }
  }
  if (slim_enc_bytes() > sizeof state || ms > 60000) return 2;
  blocks = ms / 10;
  hs_init(&c, e);
  for (b = 0; b < blocks + HS_TAIL; b++) {
    int got;
    hs_air(&c);
    hs_decode(&c);
    got = hs_slim(&c, e, sf);
    if (b < blocks) {
      memcpy(all_mic + b * HS_BLOCK, c.mic, sizeof c.mic);
      memcpy(all_pcm + b * HS_BLOCK, c.pcm, sizeof c.pcm);
      if (fa) fwrite(c.air, 1, sizeof c.air, fa);
      for (k = 0; k < HS_BLOCK; k++) {
        uint32_t a = (uint32_t)abs(c.mic[k]);
        if (a > peak) peak = a;
      }
    }
    if (!got) continue;
    if (fb) fwrite(sf, 1, SLIM_BYTES, fb);
    memcpy(line + in_line * SLIM_BYTES, sf, SLIM_BYTES);
    if (++in_line == 8) {
      printf("hs sf %03u ", (unsigned)(c.n_sf - 8));
      for (k = 0; k < sizeof line; k++) printf("%02x", line[k]);
      printf("\n");
      in_line = 0;
    }
  }
  if (in_line) {
    printf("hs sf %03u ", (unsigned)(c.n_sf - in_line));
    for (k = 0; k < in_line * SLIM_BYTES; k++) printf("%02x", line[k]);
    printf("\n");
  }
  printf("hs end sf=%u hash=%08x\n", (unsigned)c.n_sf, (unsigned)c.hash);
  if (fm) fwrite(all_mic, 2, blocks * HS_BLOCK, fm), fclose(fm);
  if (fp) fwrite(all_pcm, 2, blocks * HS_BLOCK, fp), fclose(fp);
  if (fb) fclose(fb);
  if (fa) fclose(fa);
  if (snr) {
    double best = -99;
    int bd = 0, d;
    uint32_t n = blocks * HS_BLOCK, j;
    for (d = 0; d <= 20; d++) {
      double sxx = 0, err = 0;
      for (j = 400; j + (uint32_t)d < n; j++) {
        double r = all_mic[j] - all_pcm[j + (uint32_t)d];
        sxx += (double)all_mic[j] * all_mic[j];
        err += r * r;
      }
      if (err > 0 && 10 * log10(sxx / err) > best) best = 10 * log10(sxx / err), bd = d;
    }
    fprintf(stderr, "talker peak %u, CVSD round trip SNR %.1f dB at delay %d\n", (unsigned)peak, best, bd);
  }
  return 0;
}
