/* tts_loud.h: Sotto-Micro louder on the UV-21's speaker (Jeff, 2026-12-25: "very quiet -- at least
   9 dB down from the loudness of the static that comes over the speaker when I set MON enabled").
   The voice already peaks near full scale (-1 dBFS), so loud.h's 12 dB, held down by those peaks,
   adds only about 4 dB. Three steps instead, after the network (the playback hash is untouched):
     1. a first-order high-pass at 500 Hz: the little speaker gives back nothing of the energy
        below it (the voice's pitch and first formants), which only used up the headroom
     2. the same peak limiter as loud.h (instant attack, 64 ms release, -1 dBFS) with up to
        24 dB of gain, so the quiet sounds come up to the loud ones
     3. a cubic soft clipper with 12 dB of gain for small signals: the peaks round off smoothly
        (about 9 % of the samples reach full scale)
   Measured through a 500-3400 Hz band (the speaker's): 8.8 dB louder than loud.h on 440.850.
   SPDX-License-Identifier: MIT */
#ifndef TTS_LOUD_H
#define TTS_LOUD_H
#include <stdint.h>

#define TL_HP_A 22124                    /* exp(-2 pi 500 / 8000), Q15 */
#define TL_PEAK 29000                    /* -1 dBFS */
#define TL_GAIN 4064                     /* Q8: 24 dB */
#define TL_CLIP 2718                     /* Q10: 10^(12/20) / 1.5, the clipper's input gain */

typedef struct { int32_t hp_y, hp_x, env; } tts_loud_t;   /* zeros at the start */

static inline int32_t tts_loud(int32_t x, tts_loud_t *s) {
  int32_t h = (int32_t)(((int64_t)TL_HP_A * (s->hp_y + x - s->hp_x)) >> 15);   /* 1 */
  s->hp_y = h, s->hp_x = x;
  int32_t a = h < 0 ? -h : h, e = s->env - (s->env >> 9);                       /* 2 */
  if (a > e) e = a;
  s->env = e;
  int32_t l = h * (e > TL_PEAK * 256 / TL_GAIN ? TL_PEAK * 256 / e : TL_GAIN) >> 8;
  int32_t u = (l * TL_CLIP) >> 10;                                               /* 3: Q15 */
  if (u > 32767) u = 32767;
  if (u < -32767) u = -32767;
  int32_t u3 = (int32_t)(((int64_t)u * u >> 15) * u >> 15);
  int32_t y = (3 * u - u3) >> 1;                                                 /* 1.5u - 0.5u^3 */
  return y > 32767 ? 32767 : y < -32767 ? -32767 : y;
}
#endif
