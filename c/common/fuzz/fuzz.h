/* Helpers the fuzz targets share: read the fuzzer's bytes in pieces.
 * SPDX-License-Identifier: MIT */
#ifndef FUZZ_H
#define FUZZ_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
  const uint8_t *p;
  size_t n;
} fz_t;

static inline unsigned fz_byte(fz_t *f) {
  if (!f->n) return 0;
  f->n--;
  return *f->p++;
}

/* up to want bytes into dst (zero-filled past the end); returns how many came from the input */
static inline size_t fz_take(fz_t *f, void *dst, size_t want) {
  size_t k = want < f->n ? want : f->n;
  memcpy(dst, f->p, k);
  memset((uint8_t *)dst + k, 0, want - k);
  f->p += k, f->n -= k;
  return k;
}
#endif
