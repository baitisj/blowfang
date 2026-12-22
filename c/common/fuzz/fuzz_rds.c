/* rds.h: RDS groups from an FM chip (the K6's RDA5807M) into station name, text and clock.
 * Input: groups, each four 16-bit blocks, an error-level byte and a byte whose bit 0 says strict.
 * SPDX-License-Identifier: MIT */
#include "../rds.h"
#include "fuzz.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  fz_t f = {data, size};
  rds_t s;
  rds_init(&s);
  while (f.n >= 10) {
    uint16_t b[4];
    fz_take(&f, b, sizeof b);
    unsigned e = fz_byte(&f);
    int strict = (int)(fz_byte(&f) & 1u);
    (void)rds_group(&s, b, e, strict);
    if (s.rtend > sizeof s.rt + 1) __builtin_trap();
  }
  return 0;
}
