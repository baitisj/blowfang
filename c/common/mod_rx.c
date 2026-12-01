/* mod_rx: a module's chunks off the air (see mod_rx.h). The K6's km_packet (c/k6/k6_mod.c) without
 * its store and reply bookkeeping. SPDX-License-Identifier: MIT */
#include "mod_rx.h"

const uint8_t *sp_pn9(void);
unsigned sp_crc16(const uint8_t *p, int n);

void mr_reset(mr_t *m) {
  m->active = 0, m->have = 0, m->count = 0, m->bytes = 0;
}

int mr_packet(mr_t *m, const uint8_t *payload, int len, uint8_t *dst, unsigned cap) {
  uint8_t d[128];
  const uint8_t *w;
  unsigned dl, off, n, i, idx, cnt;
  if (len != 64 && len != 128) return MR_NOT_MINE;
  w = sp_pn9();
  if ((payload[0] ^ w[0]) != MR_MAGIC) return MR_NOT_MINE;
  for (i = 0; i < (unsigned)len; i++) d[i] = payload[i] ^ w[i];
  if (sp_crc16(d, len - 2) != ((unsigned)d[len - 2] << 8 | d[len - 1])) return MR_BAD_CRC;
  dl = (unsigned)len - 6u, idx = d[2], cnt = d[3], off = idx * dl;
  if (!cnt || idx >= cnt || (cnt - 1u) * dl >= cap) return MR_BAD_CHUNK;
  if (!m->active && d[1] == m->xfer && cnt == m->count && m->have == cnt) return MR_DUP;   /* done */
  if (!m->active || d[1] != m->xfer || cnt != m->count) {
    for (i = 0; i < sizeof m->seen; i++) m->seen[i] = 0;
    m->xfer = d[1], m->count = (uint8_t)cnt, m->have = 0, m->active = 1, m->bytes = 0;
  }
  if (m->seen[idx >> 3] >> (idx & 7) & 1) return MR_DUP;
  m->seen[idx >> 3] |= (uint8_t)(1u << (idx & 7));
  n = cap - off < dl ? cap - off : dl;
  for (i = 0; i < n; i++) dst[off + i] = d[4 + i];
  if (++m->have < cnt) return MR_CHUNK;
  m->active = 0;
  m->bytes = (cnt - 1u) * dl + n;
  return MR_DONE;
}
