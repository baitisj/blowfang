/* jm_glue.c: rt_api_t (radios/rt950/src/rt_api.h) on jaymart1983's RT-950 Pro firmware, the
   base blowfang builds on (github.com/jaymart1983/Radtel-RT950-Pro-Firmware, GPL-3, pinned
   in radios/rt950/README.md). It goes into that tree's src/app/ with surf2.c and
   c/common/surf_core.inc, and a menu entry calls rt950_surf2(). CI compiles it against the
   pinned checkout (.github/workflows/rt950.yml) so the calls below stay true to its drivers;
   it has not run on a radio (Andrew has the only one).

   What it relies on from that firmware, all verified there on hardware unless marked:
   - bk4829_write_reg / bk4829_read_reg: the bit-banged bus on PE10 / PE11 with chip selects PE8
     (chip 0) and PE15 (chip 1). Each call is one 24-bit frame; this file wraps every call in
     an interrupt-off section so nothing else on the bus (the firmware's own tasks don't run
     while SURF loops, but its timer interrupts do) can split a frame.
   - bk4829_set_frequency: REG_38 / REG_39 in 10 Hz units, REG_30 0x0200, ~52 us, REG_30 0xBFF1.
   - rx_path_receive: tunes chip 0 and sets the band relay and LNA (PE12 VHF, PE13 UHF, PB0).
     Chip 1's tunes leave the relays alone: it hears through chip 0's front end (unverified:
     docs/rt950-plan.md, open question 3).
   - REG_67: RSSI in the low 9 bits. The firmware measured its floor at 76-82 and a strong
     signal at 196-226 (src/app/rxgate.c); as BK4819 family dBm that is reg / 2 - RT_RSSI_OFS
     with the offset still to calibrate against the IC-7100 (README, "What needs the radio").
   - audio_speaker_mute / unmute: the speaker amplifier, which the firmware's rxgate owns
     otherwise; it doesn't run while SURF loops.
   - keypad_get_event: the keypad codes its header lists as checked key by key on the radio.
   - The bootloader leaves the watchdog running: key() feeds it, and the app calls key() every
     few milliseconds.
   - lcd_fill_rect / lcd_draw_string(_2x) / lcd_set_window + lcd_gram_write + lcd_write_data: the
     ST7789V, 240 x 320 portrait, 8 x 8 font. SURF draws through them itself (rt_api_t level 3,
     the UV-21's way); this file only passes the calls on.
   SPDX-License-Identifier: GPL-3.0-or-later */
#include <stdint.h>
#include "at32f403a.h"
#include "cortex_m4.h"
#include "debug_uart.h"
#include "drivers/bk4829.h"
#include "drivers/gpio.h"
#include "drivers/uart.h"
#include "app/power.h"
#include "drivers/lcd.h"
#include "app/audio.h"
#include "app/keypad.h"
#include "app/rx_path.h"
#include "kernel/scheduler.h"
#include "rt_api.h"
#include "surf2.h"

#ifndef RT_RSSI_OFS
#define RT_RSSI_OFS 160         /* REG_67 / 2 - 160 dBm: the BK4819's; to calibrate on the BK4829 */
#endif
#define CPU_HZ 120000000u       /* the firmware's clock */
#define IWDG_FEED() (*(volatile uint32_t *)0x40003000UL = 0x0000AAAAUL)

extern uint32_t get_tick(void);

/* SURF's lines on the programming cable (UART4, 115200), in every build: dbg_puts compiles to
   nothing without DEBUG=1, so this writes the UART itself. The base firmware's update listener
   set UART4's baud and its receive side at boot and leaves TX (PC10) to the debug build; this
   turns TX on once (the bench reads the lines with a read-only listen) */
static void say(const char *line) {
  static int up;
  uint16_t n = 0;
  if (!up) {
    gpio_config_pin(GPIOC, GPIO_PIN_10, GPIO_MODE_OUT_2MHZ, GPIO_CNF_AF_PP);
    UART4->CR1 |= USART_CR1_TE | USART_CR1_UE;
    up = 1;
  }
  while (line[n] && n < 200) n++;
  uart_send_buf(UART4, (const uint8_t *)line, n);
  uart_send_buf(UART4, (const uint8_t *)"\r\n", 2);
}

/* the battery as the base firmware's screen shows it (power_get_battery_mv: its 8-bit ADC
   scale, not yet checked against a meter), low by its own calibrated thresholds */
static int batt_mv(int *low) {
  *low = power_get_battery_level() <= BATT_LOW;
  return (int)power_get_battery_mv();
}

static uint32_t ms(void) { return get_tick(); }

/* a busy wait: the DWT cycle counter, which the Cortex-M4 has */
static void delay_us(uint32_t us) {
  volatile uint32_t *dwt_ctrl = (volatile uint32_t *)0xE0001000u;
  volatile uint32_t *dwt_cyc = (volatile uint32_t *)0xE0001004u;
  volatile uint32_t *demcr = (volatile uint32_t *)0xE000EDFCu;
  uint32_t t0, n = us * (CPU_HZ / 1000000u);
  *demcr |= 1u << 24;
  *dwt_ctrl |= 1u;
  t0 = *dwt_cyc;
  while (*dwt_cyc - t0 < n) {
  }
}

static uint16_t rf_read(int chip, int reg) {
  uint16_t v;
  __disable_irq();
  v = bk4829_read_reg((uint8_t)chip, (uint8_t)reg);
  __enable_irq();
  return v;
}

static void rf_write(int chip, int reg, uint16_t v) {
  __disable_irq();
  bk4829_write_reg((uint8_t)chip, (uint8_t)reg, v);
  __enable_irq();
}

static void rf_tune(int chip, uint32_t hz) {
  __disable_irq();
  if (chip == RT_CHIP_LISTEN) rx_path_receive(hz);
  else bk4829_set_frequency((uint8_t)chip, hz);
  __enable_irq();
}

static int rf_dbm(int chip) { return (int)((rf_read(chip, 0x67) & 0x1FFu) >> 1) - RT_RSSI_OFS; }

static void rf_off(int chip) { rf_write(chip, 0x30, 0x0000); }

static void speaker(int on) {
  if (on) audio_speaker_unmute();
  else audio_speaker_mute();
}

/* the RT-950's keys onto SURF's, the UV-21's map where the keys are the same (src/surf2.c's top):
   UP / DOWN tune (LEFT / RIGHT too), the top side key the next peak up and the bottom one the
   next peak down, V/M the band (the UV-21's middle side key; the RT-950 has two side keys), ABC
   the carets' fall (its A/B), OK = MENU, Back = EXIT. PTT is not on the matrix (PE3) and reaches
   SURF only through a firmware TX path, so it isn't mapped here yet */
static const char MAP[KEY_COUNT] = {
    '1',                        /* KEY_1 */
    '2',                        /* KEY_2 */
    '3',                        /* KEY_3 */
    'W',                        /* KEY_A_VFO: ABC */
    '4',                        /* KEY_4 */
    '5',                        /* KEY_5 */
    '6',                        /* KEY_6 */
    'X',                        /* KEY_B_SCAN: Back */
    '7',                        /* KEY_7 */
    '8',                        /* KEY_8 */
    '9',                        /* KEY_9 */
    'M',                        /* KEY_C_MENU: OK */
    '*',                        /* KEY_STAR */
    '0',                        /* KEY_0 */
    '#',                        /* KEY_HASH */
    'N',                        /* KEY_D_BAND: V/M */
    'U',                        /* KEY_C4R0: up */
    'D',                        /* KEY_C4R1: down */
    'D',                        /* KEY_C4R2: left */
    'U',                        /* KEY_C4R3: right */
    'A',                        /* KEY_SIDE1: the top side key */
    'B',                        /* KEY_SIDE4: the bottom one */
};

/* a key with a long press: SURF gets it when it's let go after a short press, or once with
   RT_LONG when the keypad first repeats it (held 600 ms), never both (the UV-21's Single / Long) */
static int has_long(uint8_t k) { return k == KEY_HASH || k == KEY_D_BAND || k == KEY_C_MENU; }

static int arrow(uint8_t k) { return k >= KEY_C4R0 && k <= KEY_C4R3; }

/* keys from the programming cable, for the bench: a line "k<c>" is SURF's key c (its codes: the
   MAP below, plus 'R' and 'S' for its register and band-scope dumps), "l<c>" the same held. The
   base firmware's UART4 interrupt puts every byte in its CPS ring (after its update listener has
   seen it), and the CPS task that drains it doesn't run while SURF loops */
static int cable_key(void) {
  static char b[4];
  static uint8_t n;
  int16_t c;
  while ((c = uart_cps_rx_read()) >= 0) {
    if (c == '\r' || c == '\n') {
      int k = (n == 2 && (b[0] == 'k' || b[0] == 'l') && b[1] > ' ' && b[1] < 0x7F)
                  ? (b[1] | (b[0] == 'l' ? RT_LONG : 0)) : 0;
      n = 0;
      if (k) return k;
    } else if (n < sizeof b) {
      b[n++] = (char)c;
    }
  }
  return 0;
}

static int key(void) {
  static uint8_t pend = KEY_NONE;       /* a key with a long press, down: which */
  static uint8_t longed;                /* ... and its long press sent */
  static uint32_t polled;               /* when the keypad was last scanned */
  key_event_t e;
  int k;
  IWDG_FEED();
  /* the keypad's debounce and repeat count calls, not time: the base firmware scans it every
     TICK_KEYPAD_MS (20 ms: 60 ms debounce, first repeat at 600 ms). SURF asks at every sweep
     step, so scanning each time would repeat a short tap and make a tap a long press */
  if ((uint32_t)(ms() - polled) < TICK_KEYPAD_MS) return 0;
  polled = ms();
  /* the power switch: the base firmware's own 50 Hz poll (its scheduler, which runs it, doesn't
     run while SURF loops), so turning the knob off powers the radio down as it does outside SURF
     (Jeff 2026-11-30: SURF ignored it). TICK_POWER_BTN_MS is the keypad's 20 ms too */
  power_button_poll();
  if ((k = cable_key()) != 0) return k;
  if (!keypad_get_event(&e) || e.key >= KEY_COUNT) return 0;
  if (e.type == KEY_EVT_PRESS) {
    if (!has_long(e.key)) return MAP[e.key];
    pend = e.key;
    longed = 0;
    return 0;
  }
  if (e.type == KEY_EVT_REPEAT) {
    if (arrow(e.key)) return MAP[e.key];
    if (e.key != pend || longed) return 0;
    longed = 1;
    return MAP[e.key] | RT_LONG;
  }
  if (e.type == KEY_EVT_RELEASE && e.key == pend) {
    pend = KEY_NONE;
    if (!longed) return MAP[e.key];
  }
  return 0;
}

/* ---- the screen (level 3): SURF's calls onto the base firmware's ST7789V driver ---- */

/* (clipped to the screen: lcd_fill_rect's window would wrap) */
static void fill(int x, int y, int w, int h, uint16_t c) {
  if (x < 0) w += x, x = 0;
  if (y < 0) h += y, y = 0;
  if (x + w > LCD_WIDTH) w = LCD_WIDTH - x;
  if (y + h > LCD_HEIGHT) h = LCD_HEIGHT - y;
  if (w <= 0 || h <= 0) return;
  lcd_fill_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, c);
}

static int text(int x, int y, const char *t, uint16_t fg, uint16_t bg, int font) {
  int n = 0;
  while (t[n]) n++;
  if (x < 0 || y < 0) return 0;
  if (font) lcd_draw_string_2x((uint16_t)x, (uint16_t)y, t, fg, bg);
  else lcd_draw_string((uint16_t)x, (uint16_t)y, t, fg, bg);
  return n * 8 * (font ? 2 : 1);
}

static void px_begin(int x, int y, int w, int h) {
  lcd_set_window((uint16_t)x, (uint16_t)y, (uint16_t)(x + w - 1), (uint16_t)(y + h - 1));
  lcd_gram_write();
}

/* (global and not inlined: the emulated board, sim/rt950/board.py, takes a whole row here) */
__attribute__((noinline)) void rt950_px_put(const uint16_t *px, int n) {
  int i;
  for (i = 0; i < n; i++) {
    lcd_write_data((uint8_t)(px[i] >> 8));
    lcd_write_data((uint8_t)px[i]);
  }
}

static void px_end(void) {}

static const rt_api_t API = {
    RT_API_LEVEL,
    say,
    ms,
    delay_us,
    rf_read,
    rf_write,
    rf_tune,
    rf_dbm,
    rf_off,
    speaker,
    key,
    0,                          /* show: none (SURF draws the screen itself) */
    0,                          /* us: none until the TX path below */
    0,                          /* tx_on: the base firmware has no TX rung yet; its PTT relay */
    0,                          /* tx_hz:  (active low), V3T_EN PB1 and SW3T_EN PE14 and the PA */
    0,                          /* tx_power:  calibration come with it, on Andrew's radio */
    0,                          /* tx_off */
    fill,
    text,
    px_begin,
    rt950_px_put,
    px_end,
    batt_mv,
};

/* the menu entry: SURF from the VFO's frequency, until Back; the radio then listens there again
   and its own tasks take over */
int rt950_surf2(uint32_t vfo_hz) {
  static uint32_t ram[1792];    /* 7 KB: the state with the history strip and a frame (~5.4 KB)
                                   and 128 remembered peaks (1 KB) */
  return surf2_run(&API, ram, sizeof ram, vfo_hz);
}
