/* The K6 base's polar SSB player (c/common/ssbtx.h, docs/k6-usbvfo.md), called by the image's
 * module API (radios/k6/fw/src/app/pager.rs, level 21's ssb call).
 * SPDX-License-Identifier: MIT */
#ifndef K6_SSBTX_K6_H
#define K6_SSBTX_K6_H
#include <stdint.h>
#include "../common/ssbtx.h"

/* the player's state: the image keeps one (ssbtx_k6_*), the emulator test its own (sk_*) */
typedef struct {
  ssbtx_t p;
  const volatile uint8_t *busy;      /* nonzero while the image's own driver is on the bus */
  uint16_t last70, last36;           /* last words written, so unchanged registers skip the bus */
  uint8_t have, half;                /* have: last70/last36 valid; half: 16 kHz -> 8 kHz divider */
} sk_t;

int sk_open(sk_t *k, ssbtx_ring_t *r, uint32_t slots, uint16_t low, const volatile uint8_t *busy);
void sk_tick(sk_t *k);
void sk_close(sk_t *k);
/* one register write on the FD6818's bus (PB3 SCN, PB5 SCK, PB6 SDA), about 7 us */
void sk_write(uint8_t reg, uint16_t value);

/* The player started on r (slots a power of two, 16 or more) with low the radio's low power word
   (REG_36). The caller has checked the rest: keyed inside the transmit gate, the mic open (the
   player writes in its 8 kHz interrupt). 0, -2 already on, -3 the ring. */
int ssbtx_k6_open(ssbtx_ring_t *r, uint32_t slots, uint16_t low);
/* stopped; the ring's counts stay for the module to read */
void ssbtx_k6_close(void);
/* 1 while playing (0 once stopped, by a close or a word that failed the check) */
int ssbtx_k6_on(void);
/* TIM15's interrupt while the mic is open: the mic's sample, then the player's pair */
void k6_tim15_isr(void);

#endif
