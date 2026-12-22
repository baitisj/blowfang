/* The receivers that take audio samples: M17 (m17_rx.c), YSF (ysf_rx.c), the K6 pager's FSK
 * (fsk_rx.c) and the range test's (range_rx.c). Built once per receiver (-DRX_M17 and so on).
 * Input: 16-bit little-endian samples.
 * SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include "fuzz.h"

#if defined(RX_M17)
#include "../m17_rx.h"
#elif defined(RX_YSF)
#include "../ysf_rx.h"
#elif defined(RX_FSK)
#include "../fsk_rx.h"
#elif defined(RX_RANGE)
#include "../range_rx.h"
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  size_t n = size / 2;
  int16_t *x = malloc((n ? n : 1) * sizeof *x);
  for (size_t i = 0; i < n; i++) x[i] = (int16_t)(data[2 * i] | data[2 * i + 1] << 8);
#if defined(RX_M17)
  static m17_rx r;
  m17_frame out;
  m17_init(&r);
  for (size_t i = 0; i < n; i++) (void)m17_push(&r, x[i], &out);
#elif defined(RX_YSF)
  static ysf_rx r;
  ysf_frame out;
  ysf_init(&r);
  for (size_t i = 0; i < n; i++) (void)ysf_push(&r, x[i], &out);
#elif defined(RX_FSK)
  static fr_state r;
  fr_init(&r);
  for (size_t at = 0; at < n;) {
    unsigned used = 0;
    (void)fr_push(&r, x + at, (unsigned)(n - at), &used);
    if (!used) break;
    at += used;
  }
#elif defined(RX_RANGE)
  static rr_state r;
  rr_init(&r, 8000);
  for (size_t at = 0; at < n;) {
    unsigned used = 0;
    (void)rr_push(&r, x + at, (unsigned)(n - at), &used);
    if (!used) break;
    at += used;
  }
#endif
  free(x);
  return 0;
}
