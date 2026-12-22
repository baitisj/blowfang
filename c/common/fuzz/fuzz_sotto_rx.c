/* sotto_rx (c/common/sotto_rx.c): a sotto message put back together from M17 and YSF frames.
 * The harness makes frames from the input (an M17 stream frame gets a good CRC-16 half the time,
 * so its payload is read) and fills the gaps at the end.
 * Input: frames, each a kind byte then the frame's bytes.
 * SPDX-License-Identifier: MIT */
#include "../sotto_rx.h"
#include "fuzz.h"

#define MAXS 256

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  fz_t f = {data, size};
  static uint8_t frames[MAXS * SRX_SF], have[MAXS / 8 + 1];
  srx_state s;
  srx_init(&s, frames, have, MAXS);
  while (f.n) {
    unsigned k = fz_byte(&f);
    if (k & 1) {
      m17_frame m;
      memset(&m, 0, sizeof m);
      m.kind = (k & 2) ? M17_STREAM : M17_EOT;
      fz_take(&f, m.data, 18);
      if (k & 4) {
        uint16_t c = srx_crc16(m.data + 2, 12);
        m.data[14] = (uint8_t)(c >> 8), m.data[15] = (uint8_t)c;
      }
      (void)srx_m17(&s, &m);
    } else {
      ysf_frame y;
      memset(&y, 0, sizeof y);
      y.pay = (k & 2) ? YSF_PAY_SOTTO : 0;
      y.fi = (uint8_t)((k >> 2) & 3);
      y.fich_ok = (k >> 4) & 1;
      y.ok = (uint8_t)fz_byte(&f);
      fz_take(&f, &y.at, sizeof y.at);
      fz_take(&f, y.data, 30);
      (void)srx_ysf(&s, &y);
    }
  }
  (void)srx_conceal(&s);
  return 0;
}
