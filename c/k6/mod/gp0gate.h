/* gp0gate.h: the FD6818's mic converter, read as its raw 1-bit stream on GP0 (2026-12-23,
   docs/k6-mic-probe.md "GP0 mic stream").

   REG_34[3:0] = 12 puts the chip's mic converter output, a 1-bit sigma-delta stream of about
   6.5 Mbit/s, on GP0, which reaches the MCU on PB1 (REG_33 bit 8 clear: GP0 driven). That is
   too fast to read bit by bit (a pin sampled by DMA or by a loop takes some bits twice and
   misses others, which is hiss). Instead one of the KD32F328's comparators watches PB1 and
   gates TIM3, which counts CPU clocks only while the stream is high; TIM15 runs free beside it
   as the time base. Two counter reads, back to back, give the stream's sum over any interval:
     sum = 2 * (high clocks) - (elapsed clocks), +elapsed for all ones, -elapsed for all zeros.
   Nothing is ever lost between reads, so the caller can read whenever it likes.

   The route, as Tyler Carr found it by probing on his K6s (flux_radio PR 46,
   c/k6/mod/ssb_live_gate.h, MIT; facts only here, the code is ours), with the field names of
   the KD32F328 SVD (radios/k6/fw/kd32f328-pac/svd):
     COMP CSR (0x4001001C): COMP1EN bit 0; COMP1VIPSEL bits 3:1 = 4 (PB1); COMP1VINSEL bits 5:4
       = 0 (the comparator DAC); COMP1OUTSEL bits 10:9 = 3 (TIM3 input 1)
     DACCTRL (+4) DACEN bit 0; DAC1DATA (+8) the threshold, GG_DAC of 127 of the supply (112
       was the cleanest of 48-118 on Tyler's bench K6)
     TIM3 CCMR1 CC1S = 01 (TI1); SMCR TS = 101 (TI1FP1), SMS = 101 (gated mode); ARR 0xFFFF
     TIM15 ARR 0xFFFF, free-running
     clocks: TIM3 APB1ENR bit 1, TIM15 APB2ENR bit 16, SYSCFG/COMP APB2ENR bit 0
     PB1 analog (MODER bits 3:2 = 11), no pull, while the comparator watches it
   Our base never uses TIM3, TIM15 or the comparator (it runs on TIM1, TIM6, TIM14; modules use
   TIM17), so gg_start refuses only if TIM3 or TIM15 is already clocked. It resets both timers
   before setting them up, as gg_stop does after.

   The plain sum over a sample period is an integrate-and-dump (a first-order sinc filter): the
   converter's shaped noise above the band folds back in somewhat, but Tyler measured 45.5 dB
   of signal to noise this way against 26.7 dB for the same stream sampled by DMA.
   SPDX-License-Identifier: MIT */
#ifndef K6_GP0GATE_H
#define K6_GP0GATE_H
#include <stdint.h>

#define GG_R(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define GG_RCC 0x40021000u
#define GG_APB2RSTR 0x0Cu
#define GG_APB1RSTR 0x10u
#define GG_APB2ENR 0x18u
#define GG_APB1ENR 0x1Cu
#define GG_COMP 0x4001001Cu /* CSR, then DACCTRL, DAC1DATA */
#define GG_TIM3 0x40000400u
#define GG_TIM15 0x40014000u
#define GG_GPIOB 0x48000400u
#define GG_CR1 0x00u
#define GG_SMCR 0x08u
#define GG_CCMR1 0x18u
#define GG_CNT 0x24u
#define GG_ARR 0x2Cu
#define GG_TIM3EN (1u << 1)
#define GG_TIM15EN (1u << 16)
#define GG_SYSCFGEN (1u << 0)
#define GG_PB1_MODE (3u << 2)
#ifndef GG_DAC
#define GG_DAC 112u
#endif
#ifndef GG_RESET
#define GG_RESET 1 /* 0: no reset before use, as before 2026-12-24 (only to test that it matters) */
#endif

typedef struct {
  uint32_t apb1, apb2, moder, pupdr, csr, dacctrl, dacdata;
} gg_saved_t;

typedef struct {
  uint16_t t, h; /* TIM15 (time) and TIM3 (high time), in CPU clocks */
} gg_t;

/* the stream's sum between two reads: 2 * high - elapsed, in clocks */
static inline int32_t gg_sum(gg_t from, gg_t to) {
  return 2 * (int32_t)(uint16_t)(to.h - from.h) - (int32_t)(uint16_t)(to.t - from.t);
}

/* both counters, back to back with interrupts off (two loads) */
static inline gg_t gg_read(void) {
  volatile uint32_t *t = &GG_R(GG_TIM15 + GG_CNT), *h = &GG_R(GG_TIM3 + GG_CNT);
  uint32_t m, x, y;
  gg_t r;
  __asm volatile("mrs %0, primask\n cpsid i\n ldr %1, [%3]\n ldr %2, [%4]\n msr primask, %0"
                 : "=&l"(m), "=&l"(x), "=&l"(y)
                 : "l"(t), "l"(h)
                 : "memory");
  r.t = (uint16_t)x;
  r.h = (uint16_t)y;
  return r;
}

/* TIM15's count alone, for waiting */
static inline uint16_t gg_now(void) { return (uint16_t)GG_R(GG_TIM15 + GG_CNT); }

/* the comparator on PB1 gating TIM3, TIM15 running. 0, or -1 if TIM3 or TIM15 is in use */
static int __attribute__((unused)) gg_start(gg_saved_t *s) {
  s->apb1 = GG_R(GG_RCC + GG_APB1ENR);
  s->apb2 = GG_R(GG_RCC + GG_APB2ENR);
  if ((s->apb1 & GG_TIM3EN) || (s->apb2 & GG_TIM15EN)) return -1;
  s->moder = GG_R(GG_GPIOB + 0x00u);
  s->pupdr = GG_R(GG_GPIOB + 0x0Cu);
  GG_R(GG_RCC + GG_APB2ENR) = s->apb2 | GG_TIM15EN | GG_SYSCFGEN;
  GG_R(GG_RCC + GG_APB1ENR) = s->apb1 | GG_TIM3EN;
  /* both timers reset first: a timer's registers outlive its clock, and something before us (the
     first take after a boot, 2026-12-24, never saw TIM3 count, while the same set-up worked
     after a reset) may have left a prescaler, polarity or mode in TIM3 */
  if (GG_RESET) {
    GG_R(GG_RCC + GG_APB1RSTR) |= GG_TIM3EN;
    GG_R(GG_RCC + GG_APB1RSTR) &= ~GG_TIM3EN;
    GG_R(GG_RCC + GG_APB2RSTR) |= GG_TIM15EN;
    GG_R(GG_RCC + GG_APB2RSTR) &= ~GG_TIM15EN;
  }
  s->csr = GG_R(GG_COMP);
  s->dacctrl = GG_R(GG_COMP + 4u);
  s->dacdata = GG_R(GG_COMP + 8u);
  GG_R(GG_COMP + 4u) = 1u;                              /* the comparator's DAC on */
  GG_R(GG_COMP + 8u) = GG_DAC;                          /* its threshold */
  GG_R(GG_GPIOB + 0x0Cu) = s->pupdr & ~GG_PB1_MODE;     /* PB1: no pull */
  GG_R(GG_GPIOB + 0x00u) = s->moder | GG_PB1_MODE;      /* PB1: analog */
  GG_R(GG_COMP) = 1u | 4u << 1 | 3u << 9;               /* COMP1 on, PB1 against the DAC, out to TIM3 in 1 */
  GG_R(GG_TIM3 + GG_ARR) = 0xFFFFu;
  GG_R(GG_TIM15 + GG_ARR) = 0xFFFFu;
  GG_R(GG_TIM3 + GG_CCMR1) = 1u;                        /* CC1S = TI1 */
  GG_R(GG_TIM3 + GG_SMCR) = 5u << 4 | 5u;               /* TS = TI1FP1, SMS = gated */
  GG_R(GG_TIM15 + GG_CR1) = 1u;
  GG_R(GG_TIM3 + GG_CR1) = 1u;
  return 0;
}

/* everything back: the comparator, both timers reset and unclocked, PB1's mode and pull */
static void __attribute__((unused)) gg_stop(const gg_saved_t *s) {
  GG_R(GG_COMP) = s->csr;
  GG_R(GG_COMP + 4u) = s->dacctrl;
  GG_R(GG_COMP + 8u) = s->dacdata;
  GG_R(GG_RCC + GG_APB1RSTR) |= GG_TIM3EN;
  GG_R(GG_RCC + GG_APB1RSTR) &= ~GG_TIM3EN;
  GG_R(GG_RCC + GG_APB2RSTR) |= GG_TIM15EN;
  GG_R(GG_RCC + GG_APB2RSTR) &= ~GG_TIM15EN;
  GG_R(GG_GPIOB + 0x00u) = (GG_R(GG_GPIOB + 0x00u) & ~GG_PB1_MODE) | (s->moder & GG_PB1_MODE);
  GG_R(GG_GPIOB + 0x0Cu) = (GG_R(GG_GPIOB + 0x0Cu) & ~GG_PB1_MODE) | (s->pupdr & GG_PB1_MODE);
  GG_R(GG_RCC + GG_APB2ENR) = s->apb2;
  GG_R(GG_RCC + GG_APB1ENR) = s->apb1;
}

/* n / d, unsigned, without a library (the M0 has no divide) */
static uint32_t __attribute__((noinline, unused)) gg_udiv(uint32_t n, uint32_t d) {
  uint32_t q = 0, bit = 1;
  if (!d) return 0;
  while (!(d & 0x80000000u) && d < n) {
    d <<= 1;
    bit <<= 1;
  }
  while (bit) {
    if (n >= d) {
      n -= d;
      q |= bit;
    }
    d >>= 1;
    bit >>= 1;
  }
  return q;
}

#endif
