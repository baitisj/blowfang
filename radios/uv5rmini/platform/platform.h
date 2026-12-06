/* SPDX-License-Identifier: MIT */
#ifndef MINI_PLATFORM_H
#define MINI_PLATFORM_H
#include <stdint.h>

uint32_t plat_irq_save(void);
void plat_irq_restore(uint32_t);
void p33_or(uint32_t addr, uint32_t val);
void p33_write(uint32_t addr, uint32_t val);
void wdt_clear(void);
void gpio_out(uint32_t port, uint32_t pin, int level);
void gpio_in_pullup(uint32_t port, uint32_t pin);
int  gpio_get(uint32_t port, uint32_t pin);
int  update_keys_held(void);

#endif
