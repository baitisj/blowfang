/* tts_cut.h: [S14/S15] the neural voice's level for the UV-21 Pro's speaker. With the receiver off while
   it speaks (PR #632) and a 300 Hz cut (PR #634, mod/voicecut.c step 4) the voice was "better but still
   rather quiet" (Jeff, 2026-12-26). From Gemini's plan (docs/uv21-tts-loudness-plan.md, branch
   uv21-tts-loudness-plan a377323) Jeff picked mod/voicecut2.c step 3 ("Step 3 was good"): the 300 Hz
   high-pass (2nd-order Butterworth, Q14), a 4-stage 1st-order all-pass (c = 0.55, flat magnitude) that
   spreads the voice's phase-0 pitch pulses, x 317 / 256, then the compressor with its ceiling at
   -0.1 dBFS, a 16 ms release and 21 dB at most. No clipping. After the decoder, so the playback hash
   (uv21_tts_hash) is untouched. SPDX-License-Identifier: MIT */
#ifndef TTS_CUT_H
#define TTS_CUT_H
#include <stdint.h>

#define TC_B0 13868                      /* scipy.signal.butter(2, 300 / 4000, "high") x 16384 */
#define TC_B1 (-27737)
#define TC_B2 13868
#define TC_A1 (-27348)
#define TC_A2 11741
#define TC_POST 317                      /* Q8 */
#define TC_AP_C 18022                    /* the all-pass's c = 0.55, Q15 */
#define TC_PEAK 32400                    /* -0.1 dBFS */
#define TC_REL 7                         /* the peak memory lets go in 16 ms at 8 kHz */
#define TC_GAIN 2896                     /* Q8: 21 dB */

typedef struct { int32_t x1, x2, y1, y2, env, apx[4], apy[4]; } tts_cut_t;   /* all 0 at the start */

static inline int32_t tts_cut(tts_cut_t *c, int32_t x) {
  int64_t acc = (int64_t)TC_B0 * x + (int64_t)TC_B1 * c->x1 + (int64_t)TC_B2 * c->x2
                - (int64_t)TC_A1 * c->y1 - (int64_t)TC_A2 * c->y2;   /* (can pass 2^31) */
  int32_t y = (int32_t)(acc >> 14);
  c->x2 = c->x1, c->x1 = x, c->y2 = c->y1, c->y1 = y;
  for (int k = 0; k < 4; k++) {
    int32_t ny = ((TC_AP_C * (c->apy[k] - y)) >> 15) + c->apx[k];
    c->apx[k] = y, c->apy[k] = ny, y = ny;
  }
  int32_t v = y * TC_POST >> 8;
  int32_t a = v < 0 ? -v : v, e = c->env - (c->env >> TC_REL);
  if (a > e) e = a;
  c->env = e;
  return v * (e > TC_PEAK * 256 / TC_GAIN ? TC_PEAK * 256 / e : TC_GAIN) >> 8;
}
#endif
