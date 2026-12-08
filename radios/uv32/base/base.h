/* The UV-32 base in C: what its parts share. The names are the UV-21 base's (../../uv21/base/
 * base.h) wherever the job is the same, so text.c and the SURF glue read alike.
 * SPDX-License-Identifier: MIT */
#ifndef UV32_BASE_H
#define UV32_BASE_H
#include <stdint.h>

/* start.c */
__attribute__((noreturn)) void base_reset_mcu(void);
uint32_t stack_spare(void);

/* plat.c: pins, time, the battery's converter */
void gpio_mode(uint32_t pin, uint32_t mode);
void gpio_pull(uint32_t pin, uint32_t pull);
void gpio_af(uint32_t pin, uint32_t af);
void gpio_set(uint32_t pin, uint32_t high);
uint32_t gpio_get(uint32_t pin);
void time_init(uint32_t hz);        /* the core clock, as found */
uint32_t clock_hz(void);
void delay_us(uint32_t us);         /* (declared in bk4829.h too) */
void delay_ms(uint32_t ms);
uint32_t uptime_ticks(void);        /* 100 us ticks; look at least every 150 ms */
void wdt_kick(void);
void adc_init(void);
uint32_t adc_read(uint32_t ch);     /* 12 bits, 0xFFFF: the converter doesn't answer */

/* con.c: the serial console on the K-plug (115200 8N1, polled) and the bootloader's command 42 */
uint32_t con_init(void);            /* returns the core clock it worked out, in Hz */
void con_putc(char c);
void con_puts(const char *s);
void con_hex(uint32_t v, int digits);
void con_kv_hex(const char *k, uint32_t v, int digits);
void con_kv_dec(const char *k, uint32_t v);
void con_nl(void);
void con_flush(void);
void con_banner(void);              /* who this is: what kdh.identify asks for with '?' */
void con_service(void);             /* take what came in: '?', and command 42 (which resets) */

/* bk.c: the RF chip's pins and setup (its bus and receive-only gate: c/common/bk4829.h) */
#include "../../../c/common/bk4829.h"
void bk_pins_init(void);
uint32_t bk_init(void);             /* returns REG_00, the chip's ID */
void bk_xtal(uint32_t index);       /* the crystal trim index, 8 = none */
void bk_tune(uint32_t hz, int wide);

/* panel.c: the ST7789-type panel, 240 x 320, on its 8-bit parallel bus */
void panel_init(void);
void panel_fill(int x, int y, int w, int h, uint16_t rgb565);
void panel_window(int x, int y, int w, int h);
void panel_put(const uint16_t *px, int n);
void panel_end(void);
int panel_busy(void);               /* a window is open: the key rows are the bus's */

/* keys.c: SURF's key codes (../../uv21/surf/uv21_surf.h), 0 for none */
void keys_init(void);
int keys_next(void);

/* text.c: font 1 = 6x10, 2 = 10x20 digits (others 6x10 doubled); returns the width drawn */
int text_draw(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font);

/* surf.c: SURF (../../uv21/surf) with the UV-32's layout; returns where the middle was */
uint32_t surf_run(uint32_t start_hz);

#endif
