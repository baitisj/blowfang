/* The base image's mic input: the transmit gate and the sample feed (mic.h, docs/mic.md).
 * SPDX-License-Identifier: MIT */
#include "mic.h"

static int within(uint32_t hz, uint32_t lo, uint32_t hi) {
  return hz >= lo + MIC_AIR_EDGE && hz <= hi - MIC_AIR_EDGE;
}

int mic_air_ok(uint32_t hz) {
  return within(hz, MIC_AIR_70CM_LO, MIC_AIR_70CM_HI) || within(hz, MIC_AIR_2M_LO, MIC_AIR_2M_HI) ||
#ifdef MIC_AIR_6M
         within(hz, MIC_AIR_6M_LO, MIC_AIR_6M_HI) ||
#endif
         within(hz, MIC_AIR_125_LO, MIC_AIR_125_HI);
}

int mic_pa_ok(uint16_t value, uint16_t low) {
  return !(value & MIC_PA_RSVD & ~low) && (value & MIC_PA_APC) <= (low & MIC_PA_APC) &&
         (value & MIC_PA_DRV) <= (low & MIC_PA_DRV) && (value & MIC_PA_GAIN) <= (low & MIC_PA_GAIN);
}

int mic_start(mic_t *m, int16_t *ring, uint32_t n, uint32_t step, uint16_t t, uint16_t h) {
  if (!ring || n < 16 || (n & (n - 1)) || step < 64 || step > 0x7FFF)
    return -1;
  m->ring = ring;
  m->mask = n - 1;
  m->head = m->tail = 0;
  m->lost = m->fills = 0;
  m->dc = 0;
  m->step = (uint16_t)step;
  m->t = t;
  m->h = h;
  m->dc_on = 0;
  return 0;
}

void mic_dc_block(mic_t *m, int on) {
  m->dc = 0;
  m->dc_on = on ? 1u : 0u;
}

uint32_t mic_feed(mic_t *m, uint16_t t, uint16_t h) {
  uint32_t dt = (uint16_t)(t - m->t), step = m->step, slots, head, i;
  int32_t s, x;
  if (dt < step / 2)
    return 0;
  s = 2 * (int32_t)(uint16_t)(h - m->h) - (int32_t)dt;
  m->t = t;
  m->h = h;
  /* the mean over the read, at full scale MIC_FS (|s| <= dt < 2^16, so s * MIC_FS fits) */
  x = s * MIC_FS / (int32_t)dt;
  if (x > MIC_FS)
    x = MIC_FS;
  if (x < -MIC_FS)
    x = -MIC_FS;
  slots = (dt + step / 2) / step;
  if (slots > 1)
    m->fills++;
  head = m->head;
  for (i = 0; i < slots; i++) {
    int32_t y = x;
    if (m->dc_on) {
      m->dc += (y * 256 - m->dc) >> 9;
      y -= m->dc >> 8;
      if (y > 32767)
        y = 32767;
      if (y < -32768)
        y = -32768;
    }
    if (head - m->tail > m->mask) {
      m->lost++;
      continue;
    }
    m->ring[head & m->mask] = (int16_t)y;
    head++;
  }
  m->head = head;
  return slots;
}

uint32_t mic_read(mic_t *m, int16_t *out, uint32_t n) {
  uint32_t tail = m->tail, have = m->head - tail, i;
  if (n > have)
    n = have;
  for (i = 0; i < n; i++)
    out[i] = m->ring[(tail + i) & m->mask];
  m->tail = tail + n;
  return n;
}
