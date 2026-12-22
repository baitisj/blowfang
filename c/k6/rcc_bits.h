/* Turning peripheral clocks back off after a job: only the bits the job itself turned on.
 *
 * Code that saves RCC_APB2ENR (or RCC_AHBENR), sets the clocks it needs and later writes the saved
 * word back also undoes any change someone else made in between (the base's speaker player turning
 * TIM1 on, or a module's own clock under a base call that restores). rcc_back keeps those:
 *
 *     uint32_t apb2 = rd(RCC_APB2ENR);
 *     wr(RCC_APB2ENR, apb2 | TIM17EN);
 *     ...
 *     wr(RCC_APB2ENR, rcc_back(rd(RCC_APB2ENR), apb2, TIM17EN));
 *
 * now: the register as it is; saved: as it was before the job; mine: the bits the job set. Clears
 * the bits of mine that were off before and leaves every other bit as it is now. With nothing
 * changed in between it writes the saved word, as before.
 * SPDX-License-Identifier: MIT */
#ifndef RCC_BITS_H
#define RCC_BITS_H
#include <stdint.h>

static inline uint32_t rcc_back(uint32_t now, uint32_t saved, uint32_t mine) {
  return now & ~(mine & ~saved);
}
#endif
