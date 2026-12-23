/* ssblive_host.c: ssblive_core.h on the PC, a filter: 16-bit samples at 8 kHz in, the writes out
 * (a byte each, 8,000 a second). tools/mini_ssblive.py runs it and scores what a USB receiver
 * would hear. usage: ssblive_host ITERS DRIVE < pcm > writes. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#define SL_YIELD() ((void)0)
#define SL_FFT(x) sl_fft_sw(x)
#include "ssblive_core.h"

int main(int argc, char **argv) {
  static sl_state s;
  int16_t pcm[SL_HOP];
  uint8_t out[SL_HOP];
  if (argc != 3) return 2;
  sl_init(&s, (uint32_t)atoi(argv[1]), (uint32_t)atoi(argv[2]));
  while (fread(pcm, 2, SL_HOP, stdin) == SL_HOP) {
    sl_block(&s, pcm, out);
    fwrite(out, 1, SL_HOP, stdout);
  }
  return 0;
}
