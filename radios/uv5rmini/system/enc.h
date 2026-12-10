/* enc.h: sotto squish in the system image (image 9 on): the full sotto analysis, NLP every other
 * block (SOTTO_SQUISH=3), coded by the slim sotto 1200 coder; one 10 ms block of 8 kHz audio in at
 * a time, 40 ms superframes (6 bytes) out. Integer only. The state lives in the caller's memory
 * (a module's arena), so the image keeps none of its own beyond a pointer.
 * Timing (radio, 120 MHz): 6.5 ms per block on average, the worst 40 ms superframe 47 ms, so a
 * caller needs 120 MHz while coding and about one block of input queue beyond a superframe.
 * SPDX-License-Identifier: MIT */
#ifndef ENC_H
#define ENC_H
#include <stdint.h>

#define ENC_BLOCK 80                    /* samples in, 10 ms at 8 kHz */
#define ENC_SF_BYTES 6                  /* a superframe out: 48 bits, 40 ms of speech */

/* bytes enc_open needs (about 27.6 KB) */
uint32_t enc_state_bytes(void);
/* start a talk in state[0..bytes) (4-byte aligned): 0, or -1 if it is too small or not aligned */
int enc_open(void *state, uint32_t bytes);
/* code one block; gives the number of superframes waiting for enc_pop */
int enc_block(const int16_t pcm[ENC_BLOCK]);
/* end of the talk: codes what is left; gives the number of superframes waiting */
int enc_flush(void);
/* 1 and the next superframe in sf, or 0 when none waits */
int enc_pop(uint8_t sf[ENC_SF_BYTES]);
/* forget the state (the caller may reuse its memory); enc_open starts again */
void enc_close(void);
#endif
