/* The K6 base's mic input backend (c/k6/mic_k6.c, c/common/mic.h, docs/mic.md), called by the
 * image's module API (radios/k6/fw/src/app/pager.rs, level 20's mic call).
 * SPDX-License-Identifier: MIT */
#ifndef K6_MIC_K6_H
#define K6_MIC_K6_H
#include <stdint.h>
#include "../common/mic.h"
#include "mod/gp0gate.h"

/* the backend's state: the image keeps one (mic_k6_*), the emulator test its own (mk_*) */
typedef struct {
  mic_t m;
  gg_saved_t sv;
  uint16_t due;
  uint16_t step;
  uint8_t on;
} mk_t;

int mk_open(mk_t *k, int16_t *ring, uint32_t n);
int mk_open_16k(mk_t *k, int16_t *ring, uint32_t n);
void mk_isr(mk_t *k);
uint32_t mk_read(mk_t *k, int16_t *out, uint32_t n);
uint32_t mk_close(mk_t *k);

/* COMP1, TIM3 and TIM15 claimed and the feed started into ring (n samples, a power of two, 16
   or more), TIM15's compare interrupt enabled in the timer (the caller points its vector and
   unmasks it). 0, -2 (open already, or TIM3 / TIM15 in use: a module has them), -3 (the ring).
   mic_k6_open runs at 8 kHz (raw DC); mic_k6_open_16k runs at 16 kHz with running DC removal. */
int mic_k6_open(int16_t *ring, uint32_t n);
int mic_k6_open_16k(int16_t *ring, uint32_t n);
/* 1 while open at 16 kHz, 0 otherwise (used by k6_tim15_isr to keep ssbtx at 8 kHz) */
int mic_k6_is_16k(void);
/* TIM15's interrupt: the counters read, the samples since the last into the ring */
void mic_k6_isr(void);
/* up to n samples into out (0 when closed) */
uint32_t mic_k6_read(int16_t *out, uint32_t n);
/* stopped and everything put back (the caller masks the interrupt first); the samples lost to a
   full ring since the open */
uint32_t mic_k6_close(void);

#endif
