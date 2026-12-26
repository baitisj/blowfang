/* The K6 base's mic input backend (docs/mic.md; Jeff 2026-12-23: "Go ahead and add the mic input
 * in the base firmware image").
 *
 * The FD6818's mic converter puts its 1-bit stream on GP0 (PB1) with REG_34 code 12; COMP1
 * watches PB1 and gates TIM3, which counts CPU clocks while the stream is high, and TIM15 runs
 * free beside it (c/k6/mod/gp0gate.h, which RAM modules use the same way: Tyler Carr's flux_radio
 * PR 46, MIT, facts only). Here TIM15's compare 1 interrupts every MK_STEP clocks (8 kHz at
 * 96 MHz), reads both counters and hands them to c/common/mic.c, which puts the samples in the
 * module's ring. About 150 cycles a sample, under 2 % of the CPU.
 *
 * The chip side (REG_30's mic bit, REG_34, REG_33's GP0 enable) and the vector are the caller's:
 * the interrupt can only be taken while the image's SRAM vector table is mapped, which is while
 * the radio is keyed (hal::txdog), and the mic converter only runs keyed, so the image opens the
 * mic only keyed and closes it before keying down.
 *
 * The parts are claimed the way a module claims them: gp0gate.h's start refuses if TIM3 or
 * TIM15 is already clocked, so the base and a module never share them, either way round.
 * SPDX-License-Identifier: MIT */
#include "mic_k6.h"

#define MK_STEP 12000u            /* 96 MHz / MIC_HZ (8 kHz) */
#define MK_STEP_16K 6000u         /* 96 MHz / MIC_HZ_16K (16 kHz) */
#define MK_DIER 0x0Cu
#define MK_SR 0x10u
#define MK_CCR1 0x34u
#define MK_CC1IE (1u << 1)

static int mk_open_rate(mk_t *k, int16_t *ring, uint32_t n, uint16_t step, int dc_block) {
  gg_t r;
  if (k->on)
    return -2;
  if (!ring || n < 16 || (n & (n - 1)))
    return -3;
  if (gg_start(&k->sv))
    return -2;
  r = gg_read();
  mic_start(&k->m, ring, n, step, r.t, r.h);
  if (dc_block)
    mic_dc_block(&k->m, 1);
  k->step = step;
  k->due = (uint16_t)(r.t + step);
  GG_R(GG_TIM15 + MK_CCR1) = k->due;
  GG_R(GG_TIM15 + MK_SR) = 0;
  GG_R(GG_TIM15 + MK_DIER) = MK_CC1IE;
  k->on = 1;
  return 0;
}

int mk_open(mk_t *k, int16_t *ring, uint32_t n) {
  return mk_open_rate(k, ring, n, MK_STEP, 0);
}

int mk_open_16k(mk_t *k, int16_t *ring, uint32_t n) {
  return mk_open_rate(k, ring, n, MK_STEP_16K, 1);
}

void mk_isr(mk_t *k) {
  gg_t r;
  GG_R(GG_TIM15 + MK_SR) = 0;
  r = gg_read();
  mic_feed(&k->m, r.t, r.h);
  k->due = (uint16_t)(k->due + k->step);
  if ((int16_t)(k->due - r.t) < 256) /* late past the next one: on from now */
    k->due = (uint16_t)(r.t + k->step);
  GG_R(GG_TIM15 + MK_CCR1) = k->due;
}

uint32_t mk_read(mk_t *k, int16_t *out, uint32_t n) {
  return k->on ? mic_read(&k->m, out, n) : 0;
}

uint32_t mk_close(mk_t *k) {
  if (!k->on)
    return 0;
  GG_R(GG_TIM15 + MK_DIER) = 0;
  gg_stop(&k->sv);
  k->on = 0;
  k->step = 0;
  return k->m.lost;
}

#ifndef MIC_K6_NO_IMAGE
static mk_t mk;

int mic_k6_open(int16_t *ring, uint32_t n) { return mk_open(&mk, ring, n); }
int mic_k6_open_16k(int16_t *ring, uint32_t n) { return mk_open_16k(&mk, ring, n); }
int mic_k6_is_16k(void) { return mk.on && mk.step == MK_STEP_16K; }
void mic_k6_isr(void) { mk_isr(&mk); }
uint32_t mic_k6_read(int16_t *out, uint32_t n) { return mk_read(&mk, out, n); }
uint32_t mic_k6_close(void) { return mk_close(&mk); }
#endif
