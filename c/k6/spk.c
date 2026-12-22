/* spk.c: level 18's sound player for RAM modules (PigAlarm's ask, handoff doc 2026-12-18; Jeff
 * 2026-12-19: "pull in several of their requests"). The speaker's PWM on PA11 = TIM1_CH4 (AF2),
 * the path the stock voice prompts and hal::pwm_audio use: a 48 kHz carrier (TOP 2000 at
 * 96 MHz), an update every 3 periods = 16 kHz samples. Polled, no DMA and no interrupt: the
 * shared RAM block where pwm_audio's ring lives may hold the running module's code.
 *
 * k6_spk_open saves what it changes (TIM1's clock and channel 4, PA11's mode, speed and
 * function), starts the timer at the middle level and holds it 30 ms while the RC filter
 * settles; k6_spk_play writes samples, each as the timer's next update comes; k6_spk_close
 * holds the middle 20 ms and puts everything back, so a receiver module's PA11 input works
 * again. The core's adapter (radios/k6/fw/src/app/pager.rs mod_spk) mutes the RF chip's audio
 * and switches the speaker amplifier around these. Registers by address (STM32F0 layout, as
 * hal::pwm_audio). SPDX-License-Identifier: MIT */
#include <stdint.h>
#include "spk.h"
#include "rcc_bits.h"

#define RCC_APB2ENR 0x40021018u
#define GPIOA_MODER 0x48000000u
#define GPIOA_OSPEEDR 0x48000008u
#define GPIOA_AFRH 0x48000024u
#define TIM1 0x40012C00u
#define TIM_CR1 (TIM1 + 0x00u)
#define TIM_DIER (TIM1 + 0x0Cu)
#define TIM_SR (TIM1 + 0x10u)
#define TIM_EGR (TIM1 + 0x14u)
#define TIM_CCMR2 (TIM1 + 0x1Cu)
#define TIM_CCER (TIM1 + 0x20u)
#define TIM_PSC (TIM1 + 0x28u)
#define TIM_ARR (TIM1 + 0x2Cu)
#define TIM_RCR (TIM1 + 0x30u)
#define TIM_CCR4 (TIM1 + 0x40u)
#define TIM_BDTR (TIM1 + 0x44u)

#define TOP 2000u
#define MID (TOP / 2u)

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)(uintptr_t)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }

static struct {
  uint32_t apb2, moder, ospeed, afrh, ccmr2, ccer, bdtr;
  uint8_t on;
} sv;

/* the next update, then v queued for the one after it */
static void out(uint32_t v) {
  while (!(rd(TIM_SR) & 1u)) {
  }
  wr(TIM_SR, 0xFFFEu);                  /* rc_w0: clears UIF only */
  wr(TIM_CCR4, v);
}

static void hold(int n) {
  while (n-- > 0) out(MID);
}

int k6_spk_open(void) {
  if (sv.on) return -1;
  sv.apb2 = rd(RCC_APB2ENR), sv.moder = rd(GPIOA_MODER), sv.ospeed = rd(GPIOA_OSPEEDR);
  sv.afrh = rd(GPIOA_AFRH);
  wr(RCC_APB2ENR, sv.apb2 | (1u << 11));   /* TIM1EN */
  sv.ccmr2 = rd(TIM_CCMR2), sv.ccer = rd(TIM_CCER), sv.bdtr = rd(TIM_BDTR);
  wr(TIM_CR1, 0);
  wr(TIM_DIER, 0);
  wr(TIM_PSC, 0);
  wr(TIM_ARR, TOP);
  wr(TIM_RCR, 2);                       /* an update every 3 carrier periods: 16 kHz */
  wr(TIM_CCR4, MID);
  wr(TIM_CCMR2, (sv.ccmr2 & ~0xFF00u) | (6u << 12) | (1u << 11));   /* PWM mode 1, preload */
  wr(TIM_CCER, 1u << 12);               /* CC4E */
  wr(TIM_EGR, 1);
  wr(TIM_SR, 0);
  wr(GPIOA_AFRH, (sv.afrh & ~(0xFu << 12)) | (2u << 12));          /* PA11 AF2 = TIM1_CH4 */
  wr(GPIOA_OSPEEDR, sv.ospeed | (3u << 22));
  wr(GPIOA_MODER, (sv.moder & ~(3u << 22)) | (2u << 22));
  wr(TIM_CR1, (1u << 7) | 1u);          /* ARPE, CEN */
  wr(TIM_BDTR, sv.bdtr | (1u << 15));   /* MOE */
  sv.on = 1;
  hold(480);                            /* 30 ms: the RC filter settles before the amplifier */
  return 0;
}

int k6_spk_play(const int16_t *s, int n) {
  int i;
  if (!sv.on) return -1;
  for (i = 0; i < n; i++) {
    int32_t v = (int32_t)MID + s[i];
    out(v < 0 ? 0u : v > (int32_t)TOP ? TOP : (uint32_t)v);
  }
  return 0;
}

void k6_spk_close(void) {
  if (!sv.on) return;
  hold(320);                            /* 20 ms at the middle before the pin lets go */
  wr(TIM_BDTR, sv.bdtr & ~(1u << 15));
  wr(TIM_CR1, 0);
  wr(TIM_DIER, 0);
  wr(TIM_CCER, sv.ccer);
  wr(TIM_CCMR2, sv.ccmr2);
  wr(GPIOA_MODER, sv.moder);
  wr(GPIOA_OSPEEDR, sv.ospeed);
  wr(GPIOA_AFRH, sv.afrh);
  wr(RCC_APB2ENR, rcc_back(rd(RCC_APB2ENR), sv.apb2, (1u << 11)));
  sv.on = 0;
}
