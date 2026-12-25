/* The base image's polar SSB player: the ring and the check (c/common/ssbtx.h).
 * SPDX-License-Identifier: MIT */
#include "ssbtx.h"
#include "mic.h"

int ssbtx_start(ssbtx_t *s, ssbtx_ring_t *r, uint32_t slots, uint16_t low) {
  s->on = 0;
  if (!r || slots < 16u || (slots & (slots - 1u)))
    return -3;
  r->head = 0;
  r->tail = 0;
  r->mask = slots - 1u;
  r->dry = 0;
  r->late = 0;
  r->bad = 0;
  s->r = r;
  s->low = low;
  s->on = 1;
  return 0;
}

int ssbtx_next(ssbtx_t *s, uint32_t *w) {
  ssbtx_ring_t *r = s->r;
  uint32_t t, v;
  if (!s->on)
    return 0;
  t = r->tail;
  if (t == r->head) {
    r->dry++;
    return 0;
  }
  v = r->w[t & r->mask];
  if ((SSBTX_R70(v) & ~SSBTX_R70_OK) || !mic_pa_ok(SSBTX_R36(v), s->low)) {
    r->bad = 1;
    s->on = 0;
    return -1;
  }
  r->tail = t + 1u;
  *w = v;
  return 1;
}

void ssbtx_stop(ssbtx_t *s) {
  if (s->on && s->r)
    s->r->bad = 2;
  s->on = 0;
}
