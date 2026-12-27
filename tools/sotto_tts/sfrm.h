/* Unquantized 10 ms Sotto analysis half-frame record (92 bytes, little-endian).
 * Shared between sotto_analyze_dump, sotto_synth_oracle, and Python training tools.
 * SPDX-License-Identifier: MIT
 */
#ifndef SOTTO_TTS_SFRM_H
#define SOTTO_TTS_SFRM_H

#include <stdint.h>

#define SFRM_K 20

typedef struct {
  float f0_hz;         /* fundamental frequency in Hz (50..500) */
  float en_db;         /* rate-K harmonic energy in dB (Sotto int16 PCM scale) */
  int32_t v;           /* voicing class: 0=unvoiced, 1=voiced, 2=MIXED (<1 kHz voiced) */
  float rk[SFRM_K];    /* zero-mean rate-K mel spectral envelope in dB (200..3700 Hz) */
} sfrm_t;

#endif
