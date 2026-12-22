/* pager_rx (c/common/pager_rx.c): sotto pager packets put back into a message. The harness
 * writes each packet's CRC and whitens it as the air does, so the fuzzer reaches the header and
 * frame bookkeeping. Input: packets, each a length byte (odd: 128, even: 64) then its bytes.
 * SPDX-License-Identifier: MIT */
#include "../pager_rx.h"
#include "../pager_tx.h"
#include "fuzz.h"

#define MAXF 96

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  fz_t f = {data, size};
  static uint8_t frames[MAXF * PT_FRAME_BYTES], have[MAXF / 8 + 1];
  prx_state r;
  prx_init(&r, frames, have, MAXF);
  while (f.n) {
    uint8_t pkt[128];
    unsigned len = (fz_byte(&f) & 1) ? 128u : 64u;
    fz_take(&f, pkt, len);
    unsigned crc = pt_crc16(pkt, len - 2u);
    pkt[len - 2] = (uint8_t)(crc >> 8), pkt[len - 1] = (uint8_t)crc;
    pt_whiten(pkt, len);
    if (prx_packet(&r, pkt, len) == PRX_DONE) (void)prx_conceal(&r);
  }
  (void)prx_conceal(&r);
  return 0;
}
