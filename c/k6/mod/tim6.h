/* tim6.h: TIM6, the basic timer the firmware keeps for its AFSK and SSTV senders' clocks
   (radios/k6/fw/src/hal/timer.rs: it sets PSC, ARR and CR1 itself each time it starts), as a
   free-running 16-bit counter for a receiver module: read once a sample, it says how long the
   pause before that sample was, to 2 us (PSC 191 at the 96 MHz clock: it wraps after 131 ms; a
   16-FSK decode pauses the sampling about 65 ms, pig16tim1 2026-12-17). Its clock is on
   from boot (hal/clock.rs). tim6_free() saves PSC and ARR, tim6_stop() puts them back and stops it.
   SPDX-License-Identifier: MIT */
#ifndef K6_TIM6_H
#define K6_TIM6_H
#include <stdint.h>

#define TIM6_BASE 0x40001000u
#define TIM6_CR1 (TIM6_BASE + 0x00u)
#define TIM6_SR (TIM6_BASE + 0x10u)
#define TIM6_EGR (TIM6_BASE + 0x14u)
#define TIM6_CNT (TIM6_BASE + 0x24u)
#define TIM6_PSC (TIM6_BASE + 0x28u)
#define TIM6_ARR (TIM6_BASE + 0x2Cu)
#define TIM6_PSC_2US 191u            /* 96 MHz / 192: 2 us a count (the module measures it) */

typedef struct {
  uint32_t psc, arr;
} tim6_t;

static inline uint32_t tim6_rd(uint32_t a) { return *(volatile uint32_t *)(uintptr_t)a; }
static inline void tim6_wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }

__attribute__((unused)) static void tim6_free(tim6_t *t) {
  t->psc = tim6_rd(TIM6_PSC);
  t->arr = tim6_rd(TIM6_ARR);
  tim6_wr(TIM6_CR1, 0);
  tim6_wr(TIM6_PSC, TIM6_PSC_2US);
  tim6_wr(TIM6_ARR, 0xFFFFu);
  tim6_wr(TIM6_EGR, 1);          /* the prescaler takes effect now */
  tim6_wr(TIM6_SR, 0);
  tim6_wr(TIM6_CR1, 1);
}

static inline uint32_t tim6_now(void) { return tim6_rd(TIM6_CNT) & 0xFFFFu; }

__attribute__((unused)) static void tim6_stop(const tim6_t *t) {
  tim6_wr(TIM6_CR1, 0);
  tim6_wr(TIM6_PSC, t->psc);
  tim6_wr(TIM6_ARR, t->arr);
  tim6_wr(TIM6_SR, 0);
}
#endif
