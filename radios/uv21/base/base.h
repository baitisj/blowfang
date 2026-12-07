/* The UV-21 Pro base in C: what its parts share. SPDX-License-Identifier: MIT */
#ifndef UV21_BASE_H
#define UV21_BASE_H
#include <stdint.h>

/* start.c */
__attribute__((noreturn)) void base_reset_mcu(void);
uint32_t stack_spare(void);

/* clock.c: 120 MHz from the internal 8 MHz clock (HICK / 2 x 30), 3 flash wait states */
void clock_120mhz(void);

/* gpio.c */
void gpio_mode(uint32_t pin, uint32_t mode);
void gpio_pull(uint32_t pin, uint32_t pull);
void gpio_af(uint32_t pin, uint32_t af);
void gpio_set(uint32_t pin, uint32_t high);
uint32_t gpio_get(uint32_t pin);

/* con.c: the serial console on USART1 (115200 8N1) and the bootloader's command 42 */
int con_ready_at_entry(void);       /* the bootloader left USART1 on, so a line can go out now */
void con_init(void);
void con_putc(char c);
void con_puts(const char *s);
void con_hex(uint32_t v, int digits);
void con_kv_hex(const char *k, uint32_t v, int digits);
void con_kv_dec(const char *k, uint32_t v);
void con_nl(void);
void con_flush(void);
int con_getc(void);                 /* a received byte, -1 for none */

/* uptime.c: TMR14 counts 100 us ticks */
void uptime_init(void);
uint32_t uptime_ticks(void);        /* 32 bits, from the 16-bit counter */

#endif
