/* jm_glue.c: rt_api_t (radios/rt950/src/rt_api.h) on jaymart1983's RT-950 Pro firmware, the
   base blowfang builds on (github.com/jaymart1983/Radtel-RT950-Pro-Firmware, GPL-3, pinned
   in radios/rt950/README.md). It goes into that tree's src/app/ with surf2.c and
   c/common/surf_core.inc, and a menu entry calls rt950_surf2(). CI compiles it against the
   pinned checkout (.github/workflows/rt950.yml) so the calls below stay true to its drivers;
   it has not run on a radio (Andrew has the only one).

   What it relies on from that firmware, all verified there on hardware unless marked:
   - bk4829_write_reg / bk4829_read_reg: the bit-banged bus on PE10 / PE11 with chip selects PE8
     (chip 0) and PE15 (chip 1). Each call is one 24-bit frame, run with interrupts on as the
     firmware runs it (no interrupt handler touches the bus; see rf_read).
   - bk4829_set_frequency: REG_38 / REG_39 in 10 Hz units, REG_30 0x0200, ~52 us, REG_30 0xBFF1.
   - The receive paths, which this file sets itself (rx_select), not the firmware's rx_path.c:
     each chip owns its bands with its own path select, chip 0 (PE8) VHF 64-300 MHz on PB0, chip 1
     (PE15) UHF from 300 MHz on PE12, and chip 1's HF below 64 MHz on PE13 with the band relay
     PC4 (FerriteFW's board description, as facts, and stock's relay switch at 0x0801A268). The
     firmware's rx_path.c names them otherwise and turns PE12 on for VHF and PE13 for UHF, so a
     chip 1 tuned to the airband read a flat -144 dBm on the radio (2026-11-30). A tune turns its
     chip's path on, rf_off turns it off; PE13 (HF) and every transmit select stay off, and the
     relay is left alone. The transmit selects PE7 (U3T, UHF), PB1 (V3T, VHF) and PE14 (the
     transmit switch) are driven low once at the first tune, as stock's relay switch has them
     in receive: the firmware's main.c drives PE7 high at boot, calling it "RX/speaker mode",
     which its own rung 5 notes found kills reception (LOW fixed it, as its audio.c has it);
     the radio's pin dump showed PE7 high under SURF while chip 0's settled level sat at
     -71..-79 dBm on every VHF band (2026-11-30).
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

/* the bus with interrupts on, as the firmware runs it everywhere: no interrupt handler touches
   it, and with them off a tune (four writes and the PLL wait, ~0.3 ms) outlasted a byte at
   115200 (87 us), so UART4 overran and dropped bytes of the bench's cable keys: about 4 of 10
   "kN" lines were lost on the radio (2026-11-30) */
static uint16_t rf_read(int chip, int reg) { return bk4829_read_reg((uint8_t)chip, (uint8_t)reg); }

static void rf_write(int chip, int reg, uint16_t v) { bk4829_write_reg((uint8_t)chip, (uint8_t)reg, v); }

/* the receive state stock and FerriteFW leave (FerriteFW head 18e7959 as facts: its bk4829 start-up
   table, its receive tune and its board pins), where the base firmware's differs. A register
   dump of the radio under SURF (2026-12-01) matched FerriteFW's except for these:
   - REG_1C 0x07C0: the base firmware's table has 0x0F80, stock's value shifted left one bit
     (its REG_2A 0xCC00 is stock's 0x6600 shifted too; the receive tune's 0x7400 replaces that);
   - REG_43 0x3028, the wide receive filter (the base firmware left 0x4048);
   - REG_48 0xB2BF, stock's receive audio level (0xB3FF is the start-up's, 8 dB hotter);
   - PA7 high, PC5 low: stock's state for the BK4829s' receive ("the radio state"), which
     FerriteFW puts back whenever the broadcast chip lets go of the antenna input; the base
     firmware drives both low, which is the SI4732's FM broadcast input.
   Every one can be flipped back over the cable (w<c>1C, w<c>43, w<c>48, pA7<0|1>, pC5<0|1>) to
   see which mattered without a flash. */
static void rx_state(void) {
  int c;
  gpio_config_pin(GPIOA, GPIO_PIN_7, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
  gpio_config_pin(GPIOC, GPIO_PIN_5, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
  gpio_set_pin(GPIOA, GPIO_PIN_7);
  gpio_clear_pin(GPIOC, GPIO_PIN_5);
  for (c = 0; c < 2; c++) {
    rf_write(c, 0x1C, 0x07C0);
    rf_write(c, 0x43, 0x3028);
    rf_write(c, 0x48, 0xB2BF);
  }
}

/* a chip's receive path select (see the top): PB0 chip 0's, PE12 chip 1's; push-pull outputs,
   since a pin still in its reset state (an input) only gets a weak pull-up from a set */
static void rx_select(int chip, int on) {
  static uint8_t up;
  if (!up) {
    gpio_config_pin(GPIOB, GPIO_PIN_0, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_config_pin(GPIOE, GPIO_PIN_12, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_config_pin(GPIOE, GPIO_PIN_13, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_clear_pin(GPIOE, GPIO_PIN_13);   /* (HF: not SURF's) */
    gpio_config_pin(GPIOE, GPIO_PIN_7, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_config_pin(GPIOB, GPIO_PIN_1, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_config_pin(GPIOE, GPIO_PIN_14, GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
    gpio_clear_pin(GPIOE, GPIO_PIN_7);    /* (the transmit selects: all low in receive) */
    gpio_clear_pin(GPIOB, GPIO_PIN_1);
    gpio_clear_pin(GPIOE, GPIO_PIN_14);
    rx_state();
    up = 1;
  }
  if (chip) {
    if (on) gpio_set_pin(GPIOE, GPIO_PIN_12);
    else gpio_clear_pin(GPIOE, GPIO_PIN_12);
  } else {
    if (on) gpio_set_pin(GPIOB, GPIO_PIN_0);
    else gpio_clear_pin(GPIOB, GPIO_PIN_0);
  }
}

static void rf_tune(int chip, uint32_t hz) {
  bk4829_set_frequency((uint8_t)chip, hz);
  rx_select(chip, 1);
}

static int rf_dbm(int chip) { return (int)((rf_read(chip, 0x67) & 0x1FFu) >> 1) - RT_RSSI_OFS; }

static void rf_off(int chip) {
  rf_write(chip, 0x30, 0x0000);
  rx_select(chip, 0);
}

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

/* "d1" over the cable stops SURF drawing (its calls return at once), "d0" lets it draw again: the
   bench's check of whether the display's bus writes reach the VHF receiver as noise */
static uint8_t lcd_quiet;

/* the bench's pokes, to check the receive paths and gains without a flash per guess. Each
   answers with one line:
   - "p?": GPIOA/B/C/E's CRL CRH ODR IDR, "gpio A 44444444 44444444 0000 0000".
   - "p<port><pin><0|1>" ("pE121"): one of the receive path selects, the antenna input's PA7 /
     PC5, or the noise suspects PB9 / PC12 (see RX_PINS), high or low, made an output (push-pull, 2 MHz) when it isn't one: RX_PINS only. The transmit selects and the band relay
     are not on the list, and this image can't transmit (port/rx-only.patch).
   - "r<chip><RR>" ("r167"): a register of chip 0 or 1, any.
   - "d1" / "d0": SURF's drawing stopped / back (lcd_quiet).
   - "w<chip><RR><VVVV>" ("w11303BE"): a write, to the receive gain / AGC / LDO registers
     only (W_REGS), not REG_30 (receive / transmit) or the synthesizer */
static const struct { char port; uint8_t pin; } RX_PINS[] = {
    {'B', 0},                   /* chip 0's VHF receive path */
    {'E', 12},                  /* chip 1's UHF receive path */
    {'E', 13},                  /* chip 1's HF receive path */
    {'A', 7},                   /* the antenna input: high = the BK4829s' (stock), low = FM broadcast's */
    {'C', 5},                   /* with PA7: low for the BK4829s and FM broadcast, high for AM broadcast */
    {'B', 9},                   /* FerriteFW: the Bluetooth module's power (high = on); the base firmware
                                   calls it the power latch, so a 0 may switch the radio off */
    {'C', 12},                  /* DAC1's audio switch; FerriteFW keeps it low beside the RF */
};
static const uint8_t W_REGS[] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x1C, 0x37, 0x3F, 0x43, 0x48, 0x49, 0x7E};

static GPIO_TypeDef *gpio_of(char c) {
  return c == 'A' ? GPIOA : c == 'B' ? GPIOB : c == 'C' ? GPIOC : c == 'E' ? GPIOE : 0;
}

static int hexn(const char *b, int n) {
  int v = 0, i, d;
  for (i = 0; i < n; i++) {
    char c = b[i];
    d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10
      : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (d < 0) return -1;
    v = v * 16 + d;
  }
  return v;
}

static char *put_hex(char *p, uint32_t v, int n) {
  while (n--) *p++ = "0123456789ABCDEF"[(v >> (4 * n)) & 15];
  return p;
}

static char *put_s(char *p, const char *t) {
  while (*t) *p++ = *t++;
  return p;
}

/* "t<chip>": how long REG_67 takes to settle after a tune, on the chip's own frequency. For each
   wait in T_MS: a hop 1 MHz up (1 ms there), back, the wait, one read; then the same read after
   the receiver has sat 50 ms. Says "settle <chip> <MHz> <ms>:<dBm> ... 50:<dBm>". SURF reads its
   bars SETTLE_US after each tune and the middle after CHECK_US / PARK_US; on the radio the bars sat
   17-22 dB under the middle at the same frequency on both chips (2026-11-30). The chip is left
   as it was (REG_30 too). "s<ms>" then sets SURF's own wait (surf2_settle_us, 1..12 ms) */
static char *put_dec(char *p, int v) {
  char t[8];
  int n = 0;
  if (v < 0) *p++ = '-', v = -v;
  do t[n++] = (char)('0' + v % 10), v /= 10; while (v && n < 7);
  while (n) *p++ = t[--n];
  return p;
}

static void settle(int c) {
  static const uint8_t T_MS[] = {1, 2, 3, 5, 7, 10, 15, 20, 30};
  char o[96], *p;
  uint32_t f = ((uint32_t)rf_read(c, 0x39) << 16 | rf_read(c, 0x38)) * 10u;
  uint16_t r30 = rf_read(c, 0x30);
  unsigned i;
  p = put_s(o, "settle ");
  *p++ = (char)('0' + c);
  *p++ = ' ';
  p = put_dec(p, (int)(f / 1000u));     /* (kHz) */
  for (i = 0; i <= sizeof T_MS; i++) {
    uint32_t w = i < sizeof T_MS ? T_MS[i] : 50u;
    bk4829_set_frequency((uint8_t)c, f + 1000000u);
    delay_us(1000);
    bk4829_set_frequency((uint8_t)c, f);
    delay_us(w * 1000u);
    *p++ = ' ';
    p = put_dec(p, (int)w);
    *p++ = ':';
    p = put_dec(p, rf_dbm(c));
  }
  *p = 0;
  if (r30 != 0xBFF1) rf_write(c, 0x30, r30);
  say(o);
}

static void poke(const char *b, int n) {
  char o[64], *p = o;
  int i, pin = -1, c, r, v;
  GPIO_TypeDef *g;
  if (b[0] == 'p' && n == 2 && b[1] == '?') {
    static const char PORTS[] = "ABCE";
    for (i = 0; i < 4; i++) {
      g = gpio_of(PORTS[i]);
      p = put_s(o, "gpio ");
      *p++ = PORTS[i];
      *p++ = ' ';
      p = put_hex(p, g->CRL, 8);
      *p++ = ' ';
      p = put_hex(p, g->CRH, 8);
      *p++ = ' ';
      p = put_hex(p, g->ODR & 0xFFFFu, 4);
      *p++ = ' ';
      p = put_hex(p, g->IDR & 0xFFFFu, 4);
      *p = 0;
      say(o);
    }
    return;
  }
  if (b[0] == 'p' && (n == 4 || n == 5) && (b[n - 1] == '0' || b[n - 1] == '1')) {
    pin = b[2] - '0';
    if (n == 5) pin = pin * 10 + (b[3] - '0');
    for (i = 0; i < (int)(sizeof RX_PINS / sizeof RX_PINS[0]); i++)
      if (RX_PINS[i].port == b[1] && RX_PINS[i].pin == pin) break;
    if (i == (int)(sizeof RX_PINS / sizeof RX_PINS[0]) || !(g = gpio_of(b[1]))) {
      say("pin refused");
      return;
    }
    {
      volatile uint32_t *cr = pin < 8 ? &g->CRL : &g->CRH;
      int sh = (pin & 7) * 4, was = (int)((g->ODR >> pin) & 1u);
      if (((*cr >> sh) & 3u) == 0) gpio_config_pin(g, (uint16_t)(1u << pin), GPIO_MODE_OUT_2MHZ, GPIO_CNF_PP);
      if (b[n - 1] == '1') gpio_set_pin(g, (uint16_t)(1u << pin));
      else gpio_clear_pin(g, (uint16_t)(1u << pin));
      p = put_s(o, "pin ");
      *p++ = b[1];
      if (pin >= 10) *p++ = (char)('0' + pin / 10);
      *p++ = (char)('0' + pin % 10);
      *p++ = '=';
      *p++ = (char)('0' + ((g->ODR >> pin) & 1u));
      p = put_s(p, " was ");
      *p++ = (char)('0' + was);
      p = put_s(p, " cfg ");
      p = put_hex(p, (*cr >> sh) & 15u, 1);
      *p = 0;
      say(o);
    }
    return;
  }
  if (b[0] == 'd' && n == 2 && (b[1] == '0' || b[1] == '1')) {   /* "d1": the screen still, "d0": drawing */
    lcd_quiet = (uint8_t)(b[1] - '0');
    say(lcd_quiet ? "lcd quiet" : "lcd on");
    return;
  }
  if (b[0] == 's') {                     /* "s<ms>": SURF's sweep settle, 1..12 ms */
    r = n == 2 ? b[1] - '0' : n == 3 ? (b[1] - '0') * 10 + (b[2] - '0') : -1;
    if (r < 1 || r > 12 || b[1] < '0' || b[1] > '9' || (n == 3 && (b[2] < '0' || b[2] > '9'))) {
      say("poke refused");
      return;
    }
    surf2_settle_us = (uint32_t)r * 1000u;
    p = put_dec(put_s(o, "settle_us "), (int)surf2_settle_us);
    *p = 0;
    say(o);
    return;
  }
  c = n > 1 ? b[1] - '0' : -1;
  if (c != 0 && c != 1) {
    say("poke refused");
    return;
  }
  if (b[0] == 't' && n == 2) {           /* the RSSI's settle after a tune (see settle()) */
    settle(c);
    return;
  }
  if (b[0] == 'r' && n == 4 && (r = hexn(b + 2, 2)) >= 0) {
    p = put_s(o, "rd ");
  } else if (b[0] == 'w' && n == 8 && (r = hexn(b + 2, 2)) >= 0 && (v = hexn(b + 4, 4)) >= 0) {
    for (i = 0; i < (int)sizeof W_REGS; i++)
      if (W_REGS[i] == r) break;
    if (i == (int)sizeof W_REGS) {
      say("reg refused");
      return;
    }
    rf_write(c, r, (uint16_t)v);
    p = put_s(o, "wr ");
  } else {
    say("poke refused");
    return;
  }
  *p++ = (char)('0' + c);
  *p++ = ' ';
  p = put_hex(p, (uint32_t)r, 2);
  *p++ = '=';
  p = put_hex(p, rf_read(c, r), 4);
  *p = 0;
  say(o);
}

/* keys from the programming cable, for the bench: a line "k<c>" is SURF's key c (its codes: the
   MAP below, plus 'R' and 'S' for its register and band-scope dumps), "l<c>" the same held; a
   line starting p, r or w is a poke (above). The base firmware's UART4 interrupt puts every byte
   in its CPS ring (after its update listener has seen it), and the CPS task that drains it
   doesn't run while SURF loops */
static int cable_key(void) {
  static char b[10];
  static uint8_t n;
  int16_t c;
  while ((c = uart_cps_rx_read()) >= 0) {
    if (c == '\r' || c == '\n') {
      int k = (n == 2 && (b[0] == 'k' || b[0] == 'l') && b[1] > ' ' && b[1] < 0x7F)
                  ? (b[1] | (b[0] == 'l' ? RT_LONG : 0)) : 0;
      if (n >= 2 && n <= sizeof b && (b[0] == 'p' || b[0] == 'r' || b[0] == 'w' || b[0] == 't' || b[0] == 's' || b[0] == 'd')) poke(b, n);
      n = 0;
      if (k) return k;
    } else if (n < sizeof b) {
      b[n++] = (char)c;
    } else {
      n = sizeof b + 1;                 /* too long: dropped whole */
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
  if (w <= 0 || h <= 0 || lcd_quiet) return;
  lcd_fill_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, c);
}

static int text(int x, int y, const char *t, uint16_t fg, uint16_t bg, int font) {
  int n = 0;
  while (t[n]) n++;
  if (x < 0 || y < 0 || lcd_quiet) return 0;
  if (font) lcd_draw_string_2x((uint16_t)x, (uint16_t)y, t, fg, bg);
  else lcd_draw_string((uint16_t)x, (uint16_t)y, t, fg, bg);
  return n * 8 * (font ? 2 : 1);
}

static void px_begin(int x, int y, int w, int h) {
  if (lcd_quiet) return;
  lcd_set_window((uint16_t)x, (uint16_t)y, (uint16_t)(x + w - 1), (uint16_t)(y + h - 1));
  lcd_gram_write();
}

/* (global and not inlined: the emulated board, sim/rt950/board.py, takes a whole row here) */
__attribute__((noinline)) void rt950_px_put(const uint16_t *px, int n) {
  int i;
  if (lcd_quiet) return;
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
