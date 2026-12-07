/* SPDX-License-Identifier: MIT */
#ifndef MINI_PLATFORM_H
#define MINI_PLATFORM_H
#include <stdint.h>

uint32_t plat_irq_save(void);
void plat_irq_restore(uint32_t);
void p33_or(uint32_t addr, uint32_t val);
void p33_and(uint32_t addr, uint32_t val);
void p33_write(uint32_t addr, uint32_t val);
uint32_t p33_read(uint32_t addr);
void wdt_clear(void);
void pin_out(uint32_t port, uint32_t pin, int level);
void pin_in_pullup(uint32_t port, uint32_t pin);
int  pin_get(uint32_t port, uint32_t pin);
int  update_keys_held(void);
/* lcd.c: white text on black, up to four lines of ten characters (A-Z, 0-9, space, a point
 * and a minus sign) */
void lcd_text(const char *const *lines, uint32_t n);
/* lcd.c, for a system image: a block of the 128 x 128 glass, clipped to it. lcd_window opens
 * w x h at (x, y) and returns the pixels it takes; lcd_pixels sends some of them (16 bits,
 * 5-6-5, left to right, then down); lcd_window_end closes it. lcd_fill is all three with one
 * colour. */
uint32_t lcd_window(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void lcd_pixels(const uint16_t *px, uint32_t n);
void lcd_window_end(void);
void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb565);
void lcd_wait(uint32_t tenths_ms);
extern volatile uint32_t lcd_fault;

#endif
