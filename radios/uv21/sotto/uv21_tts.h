/* uv21_tts.c: Sotto-Micro speaking on the UV-21 Pro. SPDX-License-Identifier: MIT */
#ifndef UV21_TTS_H
#define UV21_TTS_H
#include <stdint.h>

#define UV21_TTS_MAXTOK 112       /* phoneme ids an utterance: BOS, about 25 words, EOS */
#define UV21_TTS_SPI 0x1F8000u    /* part A in SPI flash (mod/ttsspi.c), one 4 KB sector */

/* sets up in ram (the arena) and runs the token stack: the frames it will speak, or < 0
   (-1 bad voice, -2 no room, -3 voice too big, -4 too many ids, -5 the voice's part A isn't in
   SPI flash: run the ttsspi module) */
int uv21_tts_start(uint8_t *ram, uint32_t ram_len, const uint8_t *ids, int n);
/* the next 160 samples (20 ms at 8 kHz) from the ram uv21_tts_start was given: 1, or 0 when done */
int uv21_tts_frame(uint8_t *ram, int16_t pcm[160]);
/* FNV-1a over the samples so far, as bytes (c/k6 sp_pcm_hash's way) */
uint32_t uv21_tts_hash(const uint8_t *ram);
/* after the last frame, or on a stop: the decoder goes back to its pool for the next start */
void uv21_tts_end(uint8_t *ram);
/* "four four zero point eight five megahertz." as ids: how many, or -1 */
int uv21_tts_freq_ids(uint32_t hz, uint8_t *ids, int max);
#endif
