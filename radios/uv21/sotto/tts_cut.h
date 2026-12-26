/* tts_cut.h: [S14] the neural voice's level for the UV-21 Pro's speaker. With the receiver off while
   it speaks (PR #632) the voice was "much better but still not quite as loud as the PA audio" (Jeff,
   2026-12-26). The speaker plays little below ~400 Hz, where 40 % of Sotto-Micro's energy is, and the
   compressor's peaks were spent on it. Jeff picked, by ear, step 4 of mod/voicecut.c: a 300 Hz
   high-pass (2nd-order Butterworth, Q14), the clip's peaks put back at -1 dBFS (x 317 / 256), then
   loud.h's compressor allowed 18 dB instead of 12. No clipping: the compressor holds every peak at
   -1 dBFS. After the decoder, so the playback hash (uv21_tts_hash) is untouched.
   SPDX-License-Identifier: MIT */
#ifndef TTS_CUT_H
#define TTS_CUT_H
#include <stdint.h>

#define TC_B0 13868                      /* scipy.signal.butter(2, 300 / 4000, "high") x 16384 */
#define TC_B1 (-27737)
#define TC_B2 13868
#define TC_A1 (-27348)
#define TC_A2 11741
#define TC_POST 317                      /* Q8 */
#define TC_PEAK 29000                    /* -1 dBFS */
#define TC_GAIN 2031                     /* Q8: 18 dB */

typedef struct { int32_t x1, x2, y1, y2, env; } tts_cut_t;   /* all 0 at the start */

static inline int32_t tts_cut(tts_cut_t *c, int32_t x) {
  int64_t acc = (int64_t)TC_B0 * x + (int64_t)TC_B1 * c->x1 + (int64_t)TC_B2 * c->x2
                - (int64_t)TC_A1 * c->y1 - (int64_t)TC_A2 * c->y2;   /* (can pass 2^31) */
  int32_t y = (int32_t)(acc >> 14);
  c->x2 = c->x1, c->x1 = x, c->y2 = c->y1, c->y1 = y;
  int32_t v = y * TC_POST >> 8;
  int32_t a = v < 0 ? -v : v, e = c->env - (c->env >> 9);       /* 64 ms to let go at 8 kHz */
  if (a > e) e = a;
  c->env = e;
  return v * (e > TC_PEAK * 256 / TC_GAIN ? TC_PEAK * 256 / e : TC_GAIN) >> 8;
}
#endif
