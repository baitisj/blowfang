/* The base image's polar SSB player, shared by every blowfang radio (docs/k6-usbvfo.md; Jeff
 * 2026-12-25, the K6 upper-sideband transceiver).
 *
 * Polar SSB from the BK4819 family: the frequency follows the speech's analytic signal (the FSK
 * modulator held on its "one" side, REG_70's tone-2 gain setting the offset) and the envelope goes
 * on the PA's level (REG_36). That is two register writes a sample, 8,000 samples a second, too
 * many for a module's API writes (about 100 us each on the K6). So the module computes the pairs
 * and puts them in a ring, and the base writes them from its 8 kHz mic interrupt with its own
 * fast bus (about 5.5 us a write on the K6). The module never writes the PA here; the base checks
 * every word on its way out.
 *
 * This part is the ring and the check, with no hardware: ssbtx_next hands the radio's interrupt
 * the next pair to write. A pair is played only if REG_70's word is tone 2 alone (high byte 0)
 * and REG_36's passes mic_pa_ok against the radio's low power word given at the open. The first
 * pair that fails stops the player for good (bad counts it); nothing of it is written. An empty
 * ring writes nothing (dry counts the ticks), so the last pair holds.
 * SPDX-License-Identifier: MIT */
#ifndef BLOWFANG_SSBTX_H
#define BLOWFANG_SSBTX_H

#include <stdint.h>

#define SSBTX_PAIR(r70, r36) (((uint32_t)(r70) << 16) | (uint16_t)(r36))
#define SSBTX_R70(w) ((uint16_t)((w) >> 16))
#define SSBTX_R36(w) ((uint16_t)(w))
#define SSBTX_R70_OK 0x00FFu         /* REG_70: tone 2's enable and gain only */

/* the module's ring, in its own memory; the module writes head and w, the player tail and the
   counts */
typedef struct {
  volatile uint32_t head;            /* the next slot the module fills */
  volatile uint32_t tail;            /* the next slot the player plays */
  uint32_t mask;                     /* slots - 1 (a power of two, 16 or more) */
  volatile uint32_t dry;             /* ticks with the ring empty */
  volatile uint32_t late;            /* ticks the bus was busy (the pair waits for the next) */
  volatile uint32_t bad;             /* 1 once a word failed the check (the player stopped); 2 once
                                        the base stopped it (ssbtx_stop: the module's close, or the
                                        base keying down, its transmit timeout too), so a module
                                        waiting for room in the ring stops waiting */
  uint32_t w[];                      /* SSBTX_PAIR(REG_70, REG_36) */
} ssbtx_ring_t;

typedef struct {
  ssbtx_ring_t *r;
  uint16_t low;                      /* the radio's low power word (REG_36) */
  volatile uint8_t on;
} ssbtx_t;

/* The player set up on r (slots counted in r->mask, a power of two minus one, 15 or more) with
   low the radio's low power word. head and tail set to 0, the counts cleared. 0, or -3 for a
   ring it can't use. */
int ssbtx_start(ssbtx_t *s, ssbtx_ring_t *r, uint32_t slots, uint16_t low);

/* The interrupt's next pair into *w: 1 to write it, 0 nothing (stopped, or the ring empty),
   -1 a word failed the check (the player stops) */
int ssbtx_next(ssbtx_t *s, uint32_t *w);

/* stopped (the ring stays the module's) */
void ssbtx_stop(ssbtx_t *s);

#endif
