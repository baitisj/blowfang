/* lz4d (c/common/lz4d.c): a packed module body off the air or out of the SPI flash.
 * Input: one byte picks the output room (0..16 KB), the rest is the block.
 * SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include "../lz4d.h"
#include "fuzz.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  fz_t f = {data, size};
  unsigned cap = fz_byte(&f) * 64u;
  uint8_t *dst = malloc(cap ? cap : 1);   /* exact size: ASan catches a write past cap */
  int r = lz4d(f.p, (unsigned)f.n, dst, cap);
  if (r > (int)cap) abort();
  free(dst);
  return 0;
}
