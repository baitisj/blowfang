/* tts_bench: the stand-in SPI flash for uv21_tts.c on the Cortex-M4 bench (bench_uv21.py tts): the
 * bench writes part A into tts_bench_spi, as mod/ttsspi.c writes it into the radio's sector.
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <string.h>

uint8_t tts_bench_spi[4096];

void uv21_tts_spi_read(uint32_t off, uint8_t *buf, uint32_t n) {
  if (off >= sizeof tts_bench_spi || n > sizeof tts_bench_spi - off) return;
  memcpy(buf, tts_bench_spi + off, n);
}
