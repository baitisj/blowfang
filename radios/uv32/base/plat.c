/* The UV-32 base in C: pins, time and the battery's converter, as the bring-up image did them
 * (../bringup/bringup.c, run in the emulator; not on the radio yet).
 *
 * Time is SysTick alone, the one timer certain to be there on a chip whose other peripherals are
 * still to be confirmed. It runs free at the core clock with the longest reload (2^24 cycles:
 * 175 ms at 96 MHz) and is never an interrupt: every wait and every look at the uptime adds the
 * cycles since the last look. So something must look at least every 150 ms; SURF's waits and its
 * poll do, many times over.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

static inline uint32_t gbase(uint32_t pin) { return GPIO_BASE(pin >> 4); }

static void gfield(uint32_t pin, uint32_t off, uint32_t v) {   /* the pin's 2-bit field */
  uint32_t s = (pin & 15) * 2;
  REG(gbase(pin) + off) = (REG(gbase(pin) + off) & ~(3u << s)) | (v << s);
}

void gpio_mode(uint32_t pin, uint32_t mode) { gfield(pin, G_MODER, mode); }
void gpio_pull(uint32_t pin, uint32_t pull) { gfield(pin, G_PUPDR, pull); }
void gpio_set(uint32_t pin, uint32_t high) { REG(gbase(pin) + (high ? G_BSRR : G_BRR)) = 1u << (pin & 15); }
uint32_t gpio_get(uint32_t pin) { return (REG(gbase(pin) + G_IDR) >> (pin & 15)) & 1u; }

void gpio_af(uint32_t pin, uint32_t n) {
  uint32_t b = pin & 15, off = b < 8 ? G_AFRL : G_AFRH, s = (b & 7) * 4;
  REG(gbase(pin) + off) = (REG(gbase(pin) + off) & ~(15u << s)) | (n << s);
}

void wdt_kick(void) { IWDG_KR = 0xAAAA; }   /* reload, in case the bootloader started it */

/* ---- time ---- */

static uint32_t core_hz, per_us, per_tick, last_cvr, frac, ticks;

void time_init(uint32_t hz) {
  core_hz = hz;
  per_us = hz / 1000000u;
  if (!per_us) per_us = 1;
  per_tick = per_us * 100u;
  SYST_CSR = 0;
  SYST_RVR = 0xFFFFFFu;
  SYST_CVR = 0;
  SYST_CSR = 5;                             /* on, the core clock, no interrupt */
  last_cvr = SYST_CVR;
}

uint32_t clock_hz(void) { return core_hz; }

static uint32_t elapsed(void) {             /* cycles since the last look */
  uint32_t v = SYST_CVR, d = (last_cvr - v) & 0xFFFFFFu;
  last_cvr = v;
  return d;
}

uint32_t uptime_ticks(void) {
  frac += elapsed();
  while (frac >= per_tick) {                /* (no divide on a Cortex-M0: at most 1,750 turns) */
    frac -= per_tick;
    ticks++;
  }
  return ticks;
}

void delay_us(uint32_t us) {
  uint32_t want = us * per_us, got = 0;     /* (under 44 s) */
  frac += elapsed();                        /* the wait starts now, not at the last look */
  while (got < want) {
    uint32_t d = elapsed();
    got += d;
    frac += d;
    if (frac >= 0x40000000u) (void)uptime_ticks();
    wdt_kick();
  }
}

void delay_ms(uint32_t ms) {
  while (ms--) delay_us(1000);
}

/* ---- the battery's converter (ADC channel 1); every wait gives up ---- */

static uint32_t adc_ok;

static int adc_wait(volatile uint32_t *reg, uint32_t mask, uint32_t want) {
  for (uint32_t n = 0; n < 200000u; n++) {
    if ((*reg & mask) == want) return 1;
    wdt_kick();
  }
  return 0;
}

void adc_init(void) {
  RCC_APB2ENR |= APB2_ADC;
  gpio_mode(PIN(PORT_A, ADC_BATT), MODE_ANALOG);
  ADC_CFGR2 = 2u << 30;                     /* clocked from the bus clock / 4: no second oscillator */
  ADC_CR = 1u << 31;                        /* calibrate */
  if (!adc_wait(&ADC_CR, 1u << 31, 0)) return;
  ADC_CR |= 1u;                             /* enable */
  if (!adc_wait(&ADC_ISR, 1u, 1u)) return;
  ADC_SMPR = 7;                             /* the longest sample time */
  adc_ok = 1;
}

uint32_t adc_read(uint32_t ch) {
  if (!adc_ok) return 0xFFFF;
  ADC_CHSELR = 1u << ch;
  ADC_ISR = 1u << 2;
  ADC_CR |= 1u << 2;                        /* start */
  if (!adc_wait(&ADC_ISR, 1u << 2, 1u << 2)) return 0xFFFF;
  return ADC_DR & 0xFFFFu;
}
