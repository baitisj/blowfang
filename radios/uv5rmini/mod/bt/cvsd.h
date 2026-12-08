/* cvsd.h: CVSD, the Bluetooth synchronous links' narrowband speech coding (the HFP headset's
 * microphone and earpiece when no wideband codec is agreed), written from the Bluetooth Core
 * specification (Vol 2, Part B, 9.2) for docs/uv5rmini-headset.md.
 *
 * The air side is 64,000 bits a second: one bit a sample at 64 kHz, sent least significant bit
 * of each byte first. The PCM side here is 8 kHz, 16-bit: one byte of air for one PCM sample.
 * A 64-tap low-pass at 64 kHz (cutoff 3.6 kHz) takes the decoder's output down to 8 kHz and
 * the encoder's input up from it.
 *
 * Integer only, no state outside the structs, the same bits on the PC and on the radio.
 * SPDX-License-Identifier: MIT */
#ifndef MINI_CVSD_H
#define MINI_CVSD_H
#include <stdint.h>

#define CVSD_TAPS 64                    /* the 64 kHz low-pass, 8 output periods long */

typedef struct {
  int32_t acc;                          /* the accumulator x^(k), Q10 */
  int32_t step;                         /* the step size delta(k), Q10 */
  uint32_t run;                         /* the last bits, newest in bit 0 */
} cvsd_core_t;

typedef struct {
  cvsd_core_t c;
  int16_t hist[CVSD_TAPS];              /* the decoder's last 64 kHz samples, a ring */
  uint32_t at;
} cvsd_dec_t;

typedef struct {
  cvsd_core_t c;
  int16_t hist[CVSD_TAPS / 8];          /* the encoder's last 8 kHz samples, a ring */
  uint32_t at;
} cvsd_enc_t;

void cvsd_dec_init(cvsd_dec_t *d);
/* n bytes of air in, n samples at 8 kHz out */
void cvsd_decode(cvsd_dec_t *d, const uint8_t *air, int16_t *pcm, unsigned n);

void cvsd_enc_init(cvsd_enc_t *e);
/* n samples at 8 kHz in, n bytes of air out */
void cvsd_encode(cvsd_enc_t *e, const int16_t *pcm, uint8_t *air, unsigned n);

/* the two filters' delay together, in 8 kHz samples (for comparing a round trip) */
#define CVSD_ROUND_TRIP_DELAY 8

#endif
