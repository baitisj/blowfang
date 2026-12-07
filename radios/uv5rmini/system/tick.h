/* SPDX-License-Identifier: MIT
 * Time for the system image: one hardware timer counting the crystal, read by polling. */
#ifndef MINI_TICK_H
#define MINI_TICK_H
#include <stdint.h>

#define TICK_HZ 46875u             /* the 24 MHz crystal over 512: 21.3 us a tick */

void tick_init(void);
uint32_t tick_count(void);         /* ticks since tick_init, wrapping at 32 bits; call it at
                                      least once a second (the timer has 16 bits: 1.4 s) */
uint32_t tick_ms(void);            /* milliseconds since tick_init (the same rule) */
uint32_t tick_100us(void);         /* the same in units of 100 us, wrapping at 32 bits */
void tick_delay_us(uint32_t us);   /* feeds the watchdog while it waits */
extern uint8_t tick_fault;         /* 1: the timer did not count; waits are loop counts then,
                                      and tick_ms goes up one for every 256 calls */

#endif
