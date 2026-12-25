/* tts_host: radios/uv21/sotto/uv21_tts.c built for this machine with the image's codec flags, so
 * tests/test_uv21_tts.py can hold the emulated radio's speech to it, sample for sample:
 *
 *   tts_host PARTA.bin HZ [OUT.raw]   says HZ as `um t` does; prints "frames= ids= pcm=HASH n=N"
 *
 * PARTA.bin stands in for the SPI flash's sector (mod/ttsspi.c's part A). SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uv21_tts.h"

static unsigned char spi[4096];
void uv21_tts_spi_read(uint32_t off, uint8_t *buf, uint32_t n) {
  if (off >= sizeof spi || n > sizeof spi - off) return;
  memcpy(buf, spi + off, n);
}
/* the decoder reads no codebook to synthesise raw frames; nothing else is in "SPI flash" */
void sp_flash_read(uint32_t addr, void *buf, unsigned n) { (void)addr, memset(buf, 0xFF, n); }

static _Alignas(8) uint8_t arena[12288 - 640];   /* the firmware's arena less uv21_say's PWM ring */

int main(int argc, char **argv) {
  if (argc < 3) return fprintf(stderr, "usage: tts_host PARTA.bin HZ [OUT.raw]\n"), 2;
  FILE *f = fopen(argv[1], "rb");
  if (!f) return perror(argv[1]), 1;
  memset(spi, 0xFF, sizeof spi);
  fread(spi, 1, sizeof spi, f);
  fclose(f);
  uint8_t ids[UV21_TTS_MAXTOK];
  int n = uv21_tts_freq_ids((uint32_t)strtoul(argv[2], 0, 10), ids, UV21_TTS_MAXTOK);
  int frames = uv21_tts_start(arena, sizeof arena, ids, n);
  FILE *o = argc > 3 ? fopen(argv[3], "wb") : 0;
  int16_t pcm[160];
  int played = 0;
  while (frames > 0 && uv21_tts_frame(arena, pcm)) {
    played++;
    if (o) fwrite(pcm, 2, 160, o);
  }
  if (o) fclose(o);
  printf("frames=%d ids=%d pcm=%08x n=%d\n", frames, n, (unsigned)uv21_tts_hash(arena), played * 160);
  return frames > 0 ? 0 : 1;
}
