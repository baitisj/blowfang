/* mod_rx (c/common/mod_rx.c): module chunks off the air into a fixed block. The harness sets
 * each packet's CRC so the fuzzer reaches the chunk bookkeeping (a packet with a wrong CRC stops
 * at the first test). The air's whitening is left out (sp_pn9 here is all zeros).
 * Input: packets, each a length byte (odd: 128, even: 64) then its bytes.
 * SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include "../mod_rx.h"
#include "../pager_tx.h"
#include "fuzz.h"

static const uint8_t zeros[128];
const uint8_t *sp_pn9(void) { return zeros; }
unsigned sp_crc16(const uint8_t *p, int n) { return pt_crc16(p, (unsigned)n); }

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  fz_t f = {data, size};
  mr_t m = {0};
  unsigned cap = 1024u + fz_byte(&f) * 16u;
  uint8_t *dst = malloc(cap);
  while (f.n) {
    uint8_t pkt[128];
    int len = (fz_byte(&f) & 1) ? 128 : 64;
    fz_take(&f, pkt, (size_t)len);
    pkt[0] = MR_MAGIC;
    unsigned crc = pt_crc16(pkt, (unsigned)len - 2u);
    pkt[len - 2] = (uint8_t)(crc >> 8), pkt[len - 1] = (uint8_t)crc;
    int r = mr_packet(&m, pkt, len, dst, cap);
    if (r == MR_DONE && m.bytes > cap) abort();
  }
  free(dst);
  return 0;
}
