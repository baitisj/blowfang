/* loud.h: [S12] the player's compressor. sotto's speech peaks near full scale and averages 22 dB below
   it, so the UV-21 played it quiet with the knob at full (Jeff, 2026-11-30). 12 dB up, with the gain
   held down by the peaks so none passes -1 dB; as tonelvl.c played it on the radio ("much louder", clean).
   After the decoder, so the playback hash (sp_pcm_hash) is untouched. SPDX-License-Identifier: MIT */
#ifndef LOUD_H
#define LOUD_H
#include <stdint.h>
#define LOUD_PEAK 29000                  /* -1 dBFS */
#define LOUD_GAIN 1020                   /* Q8: 12 dB */

/* one sample (already at the message's gain) through it; env: its peak memory, 0 at the start */
static inline int32_t loud(int32_t x, int32_t *env) {
  int32_t a = x < 0 ? -x : x, e = *env - (*env >> 9);   /* 64 ms to let go at 8 kHz */
  if (a > e) e = a;
  *env = e;
  return x * (e > LOUD_PEAK * 256 / LOUD_GAIN ? LOUD_PEAK * 256 / e : LOUD_GAIN) >> 8;
}
#endif
