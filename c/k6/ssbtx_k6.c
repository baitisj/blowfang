/* The K6 base's polar SSB player (c/common/ssbtx.h, docs/k6-usbvfo.md; Jeff 2026-12-25, the K6
 * upper-sideband transceiver).
 *
 * The mic's 8 kHz interrupt (c/k6/mic_k6.c, TIM15's compare 1) takes the next pair from the
 * module's ring after each sample and writes REG_70 (the FSK tone-2 gain: the frequency offset)
 * then REG_36 (the PA's level: the envelope) with its own bit-bang, each write about 7 us
 * (c/k6/mod/busprobe.c measured 5.5 us with no waits, 7.0 us with one spin, 0 of 256 wrong either
 * way, on our K6 2026-12-25; the image's own write, a microsecond's wait every half bit, takes
 * 102 us). That is about 11 % of the CPU at 8 kHz.
 *
 * The bus is shared with the image's FD6818 driver (fd6818.rs), which sets fd6818_bus_busy for
 * the length of each of its transfers: a tick that finds it set writes nothing and counts late,
 * and the pair goes out on the next tick. The interrupt never preempts itself, and the driver
 * never runs inside it, so a transfer is never cut in two.
 * SPDX-License-Identifier: MIT */
#include "ssbtx_k6.h"

#define SK_R(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define SK_GPIOB 0x48000400u
#define SK_BSRR 0x18u
#define SK_BRR 0x28u
#define SK_SCN (1u << 3)
#define SK_SCK (1u << 5)
#define SK_SDA (1u << 6)
#define SK_REG_70 0x70u
#define SK_REG_36 0x36u

static inline void sk_spin(void) { __asm volatile("nop\n nop\n nop\n nop"); }

void sk_write(uint8_t reg, uint16_t value) {
  uint32_t word = ((uint32_t)(reg & 0x7Fu) << 16) | value, bit;
  SK_R(SK_GPIOB + SK_BRR) = SK_SCN;
  sk_spin();
  for (bit = 1u << 23; bit; bit >>= 1) {
    SK_R(SK_GPIOB + SK_BRR) = SK_SCK;
    SK_R(SK_GPIOB + ((word & bit) ? SK_BSRR : SK_BRR)) = SK_SDA;
    sk_spin();
    SK_R(SK_GPIOB + SK_BSRR) = SK_SCK;
    sk_spin();
  }
  SK_R(SK_GPIOB + SK_BSRR) = SK_SCN;
  sk_spin();
  SK_R(SK_GPIOB + SK_BRR) = SK_SCK;
}

int sk_open(sk_t *k, ssbtx_ring_t *r, uint32_t slots, uint16_t low, const volatile uint8_t *busy) {
  if (k->p.on)
    return -2;
  k->busy = busy;
  k->have = 0;
  k->half = 0;
  return ssbtx_start(&k->p, r, slots, low);
}

void sk_tick(sk_t *k) {
  uint32_t w;
  if (!k->p.on)
    return;
  if (k->busy && *k->busy) {
    k->p.r->late++;
    return;
  }
  if (ssbtx_next(&k->p, &w) == 1) {
    uint16_t r70 = SSBTX_R70(w), r36 = SSBTX_R36(w);
    if (!k->have || r70 != k->last70) {
      sk_write(SK_REG_70, r70);
      k->last70 = r70;
    }
    if (!k->have || r36 != k->last36) {
      sk_write(SK_REG_36, r36);
      k->last36 = r36;
    }
    k->have = 1;
  }
}

void sk_close(sk_t *k) { ssbtx_stop(&k->p); }

#ifndef SSBTX_K6_NO_IMAGE
#include "mic_k6.h"

extern volatile uint8_t fd6818_bus_busy;
static sk_t sk;

int ssbtx_k6_open(ssbtx_ring_t *r, uint32_t slots, uint16_t low) {
  return sk_open(&sk, r, slots, low, &fd6818_bus_busy);
}
void ssbtx_k6_close(void) { sk_close(&sk); }
int ssbtx_k6_on(void) { return sk.p.on; }
void k6_tim15_isr(void) {
  mic_k6_isr();
  if (!mic_k6_is_16k() || (sk.half ^= 1u))
    sk_tick(&sk);
}
#endif
