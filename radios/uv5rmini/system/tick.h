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
void tick_delay_us(uint32_t us);   /* the watchdog's supervisor looks while it waits (no check-in) */
extern uint8_t tick_fault;         /* 1: the timer did not count; waits are loop counts then,
                                      and tick_ms goes up one for every 256 calls */

/* the permanent watchdog (image 13): every clock read lets the supervisor look (every 128 ms) */
void dog_start(void);              /* at boot: P33 on for 16.4 s, the supervisor with the base */
void dog_seen(void);               /* the context running now made progress */
void dog_who(uint32_t who);        /* WDOG_MOD while a module runs, WDOG_BASE after */
void dog_set(uint32_t con);        /* the P33 register's time and switch */
void dog_back(void);               /* the P33 watchdog as found at boot (before the update core) */
void dog_late(uint32_t who, uint32_t quiet_ms);    /* main.c: say it, restart */

#endif
