/* SPDX-License-Identifier: MIT */
#ifndef MINI_PLATFORM_H
#define MINI_PLATFORM_H
#include <stdint.h>

uint32_t plat_irq_save(void);
void plat_irq_restore(uint32_t);
void p33_or(uint32_t addr, uint32_t val);
void p33_and(uint32_t addr, uint32_t val);
void p33_write(uint32_t addr, uint32_t val);
void wdt_clear(void);
void pin_out(uint32_t port, uint32_t pin, int level);
void pin_in_pullup(uint32_t port, uint32_t pin);
int  pin_get(uint32_t port, uint32_t pin);
int  update_keys_held(void);
/* lcd.c: white text on black, up to four lines of ten characters (A-Z, 0-9, space) */
void lcd_text(const char *const *lines, uint32_t n);
void lcd_wait(uint32_t tenths_ms);
extern volatile uint32_t lcd_fault;

#endif
