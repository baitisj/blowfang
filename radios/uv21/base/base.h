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

/* delay.c: busy waits on SysTick (delay_us is declared in bk4829.h too) */
void delay_us(uint32_t us);
void delay_ms(uint32_t ms);

/* bk.c: the BK4829's pins and setup (its bus and receive-only gate: c/common/bk4829.h) */
#include "../../../c/common/bk4829.h"
void bk_pins_init(void);
void bk_init(void);
void bk_rf_off(uint32_t wide_volume);   /* before the latch drops */
void rx_path_mode(uint32_t mode);       /* the band switch: 0 SWD, 1 stock (default), 2 inverted, 3 */
uint32_t rx_path_get_mode(void);
void bk_rf_gpio56(uint32_t on);         /* the chip's GPIO5/6 follow the band */
void bk_xtal(uint32_t index);           /* calibration 0xF216: crystal trim index, 8 = none */
void bk_tune(uint32_t hz, int wide);
uint32_t bk_tuned_hz(void);             /* the last bk_tune's, 0 before one */
int bk_tuned_wide(void);
void bk_freq(uint32_t hz);              /* the frequency word alone (tx.c) */
void bk_rx_pins_off(void);              /* PA13 / PA14 low (tx.c's key-up) */

/* tx.c: the transmitter for RAM modules (um_api_t level 2) and the RF write gate */
extern uint8_t surf_batt_t[6];       /* the battery thresholds (main.c, 0xF200) */
#define TX_MAX_MS 15000u                /* the longest key-up a module gets */
#define TX_PA_CAP 150u                  /* the most PA bias, whatever the tables say (low: 146) */
int tx_on(uint32_t max_ms);             /* 0 keyed, -1 refused, -2 keyed already, -3 battery */
void tx_off(void);
int tx_poll(void);                      /* keys down at the limit; 1 while keyed */
int tx_pa(int on);
uint32_t tx_keyed(void);
uint32_t tx_pa_word(void);              /* the PA word of the key-up, 0 for the PA off */
uint32_t tx_pa_for(uint32_t hz);
void tx_clock_seen(void);               /* uptime.c: the deadman reloaded while not keyed */
int tx_mic_open(void);
int tx_mic_read(int16_t *buf, int n);
int tx_mic_close(void);

/* panel.c: the ST7735S, 128 x 160 */
void panel_pins_init(void);
void panel_init(void);
void panel_fill(int x, int y, int w, int h, uint16_t rgb565);
void panel_window(int x, int y, int w, int h);
void panel_put(const uint16_t *px, int n);
void panel_end(void);

/* nor.c: the SPI flash, read only */
typedef struct {
  uint8_t factory;          /* 0xF000 isn't blank */
  uint8_t audio[11];        /* 0xF210 */
  uint8_t sql_open[10], sql_close[10];
  uint8_t sql_off[4][16];   /* UHF 400, UHF 350, VHF 136, 200 */
} cal_t;
extern cal_t cal;
void nor_init(void);
void nor_read(uint32_t addr, uint8_t *buf, uint32_t n);
void nor_read_calibration(void);
uint32_t nor_read_backlight_setting(void);
void nor_read_battery_thresholds(uint8_t t[6]);

/* keys.c: key numbers (the console's "key id=") and events */
enum {
  K_0, K_1, K_2, K_3, K_4, K_5, K_6, K_7, K_8, K_9, K_STAR, K_POUND, K_MENU, K_EXIT, K_UP, K_DOWN,
  K_VM, K_AB, K_SIDE_BOT, K_SIDE_TOP, K_SIDE_MID, K_COUNT
};
enum { KEV_PRESS, KEV_RELEASE, KEV_SINGLE, KEV_LONG, KEV_REPEAT };
typedef struct {
  uint8_t key, kind;
} key_event_t;
void keys_init(void);
void keys_poll(void);
int keys_pop(key_event_t *e);
int keys_surf_code(key_event_t e);

/* text.c: font 0 = 5x5 (font55), 1 = mono 6x10, 2 = mono 10x20 digits; returns the width drawn */
int text_draw(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font);

/* surf.c: SURF on the base (radios/uv21/surf), returns the centre to start from next; the 12 KB
   arena it shares with modules and the receiver */
#define ARENA_BYTES 12288u
extern uint8_t *const arena;
uint32_t surf_run(uint32_t start_hz);
void surf_note_activity(void);
void surf_check_power_off(void);
void surf_alive_while_waiting(int state);

/* umod.c: RAM modules over the cable; sotto.c: the sotto 1200 receiver */
#include "../mod/uv21_mod.h"
#define UM_LINE_MAX 160u
int umod_service(void);
int umod_pending(void);
void umod_run_session(const um_api_t *api, void (*check_power)(void));
void umod_run_air(const um_api_t *api, uint32_t off, uint32_t len);
void umod_request_sotto(uint32_t hz, uint32_t listen_s);
int umod_sotto_requested(void);
int umod_take_sotto(uint32_t *hz, uint32_t *listen_s);
void umod_request_tts(uint32_t hz);
int umod_tts_requested(void);
int umod_take_tts(uint32_t *hz);
void sotto_run(const um_api_t *api, uint32_t hz, uint32_t listen_s);
void tts_run(const um_api_t *api, uint32_t hz);
void sotto_say_last(void);

/* adc.c: the battery */
void adc_init(void);
uint32_t adc_read(uint32_t ch);

#endif
