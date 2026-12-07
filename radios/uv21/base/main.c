/* The UV-21 Pro base in C. Stage A ("boots"): power latch, start line, 120 MHz clock, console,
 * uptime, and the command 42 reset. Stage B ("drivers"): the RF chip set up receive only, the
 * panel set up and cleared, the calibration, settings and battery thresholds read from the SPI
 * flash (read only), keys, battery and the backlight timer, in the order and with the timing the
 * Rust image was recorded booting with (FACTS.md). Then it idles; SURF comes in stage C,
 * modules in D; README.md.
 *
 * The power switch's sense line (PA15) reads high when the switch is turned off: the base then
 * lets go of the power latch (PA8) once the line has stayed high for 200 ms. Only if the line read
 * "on" at boot: a sense line that reads "off" from the start is not trusted to switch anything
 * off (power_sense_ok=0 on the start line), so a board where it reads wrong stays on.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

#ifndef BUILD_ID
#define BUILD_ID "local"
#endif
#define BANNER "blowfang uv21 port c1 build="
#define SENSE_OFF_TICKS 2000u               /* 200 ms of the switch reading off */
#define HOUSEKEEPING_TICKS 500u             /* 50 ms: battery and backlight */
#define BACKLIGHT_STEP 100u                 /* housekeeping rounds (5 s) a backlight-delay step */

static void power_latch_on(void) {          /* (output then high, as the Rust image does it) */
  gpio_mode(POWER_LATCH, MODE_OUT);
  gpio_set(POWER_LATCH, 1);
}

static int power_sense_ok(void) { return !gpio_get(POWER_SENSE); }

/* the switch turned off: the RF chip's audio, PA and switches off, then let go of the latch and
   wait for the supply to fall (command 42 still resets, from the interrupt) */
static __attribute__((noreturn)) void power_off(void) {
  bk_rf_off(cal.factory ? cal.audio[3] : 25u);
  gpio_set(POWER_LATCH, 0);
  for (;;) __asm volatile("wfi");
}

static uint8_t batt_t[6];
static uint32_t backlight_time, bl_idle, bars = 4;

static uint32_t battery_bars(uint32_t raw) {
  uint32_t v = raw >> 4;
  return v > batt_t[5] ? 4 : v > batt_t[4] ? 3 : v > batt_t[3] ? 2 : v > batt_t[2] ? 1 : 0;
}

/* receive front end: the band's pin high, the other low (stock's way; the Rust image's mode 1) */
static void rx_path_init(int uhf) {
  gpio_set(RX_UHF, uhf ? 1 : 0);
  gpio_set(RX_VHF, uhf ? 0 : 1);
  gpio_pull(RX_UHF, PULL_NONE);
  gpio_pull(RX_VHF, PULL_NONE);
  gpio_mode(RX_UHF, MODE_OUT);
  gpio_mode(RX_VHF, MODE_OUT);
}

int main(void) {
  SYST_CSR = 0;
  NVIC_ICER0 = 0xFFFFFFFFu;
  NVIC_ICPR0 = 0xFFFFFFFFu;
  SCB_VTOR = APP_BASE;

  CRM_AHBEN |= AHB_GPIOA | AHB_GPIOF;
  power_latch_on();

  /* one line at the bootloader's own serial setup before the clock moves, so an image that
     hangs before its banner still shows that it ran */
  if (con_ready_at_entry()) {
    con_puts("blowfang uv21 port start\r\n");
    con_flush();
  }

  clock_120mhz();
  CRM_AHBEN |= AHB_GPIOA | AHB_GPIOB | AHB_GPIOC;
  CRM_APB2EN |= APB2_USART1 | APB2_SPI1 | APB2_ADC;
  CRM_APB1EN |= APB1_SPI2 | APB1_TMR14;
  gpio_mode(PIN(PORT_A, 0), MODE_ANALOG);    /* VOX level and the battery (ADC 0, 1) */
  gpio_mode(PIN(PORT_A, 1), MODE_ANALOG);
  gpio_pull(PIN(PORT_A, 0), PULL_NONE);
  gpio_pull(PIN(PORT_A, 1), PULL_NONE);
  uptime_init();
  gpio_mode(POWER_SENSE, MODE_IN);
  gpio_pull(POWER_SENSE, PULL_NONE);
  gpio_mode(SPEAKER_AMP, MODE_OUT);
  gpio_set(SPEAKER_AMP, 1);
  bk_pins_init();
  nor_init();
  panel_pins_init();
  keys_init();
  for (volatile uint32_t i = 0; i < 1000u; i++) {   /* let the sense input settle */
  }
  const int sense_ok = power_sense_ok();
  con_init();

  con_puts(BANNER BUILD_ID);
  con_kv_hex("sclk_mhz", SCLK_HZ / 1000000u, 2);
  con_kv_hex("power_sense_ok", (uint32_t)sense_ok, 1);
  con_puts(" rx_only=1 nor_read_only=1");
  con_nl();

  panel_init();
  con_puts("rf");
  con_kv_hex("id", bk_read_reg(0x00), 4);
  con_nl();
  bk_init();

  nor_read_calibration();
  con_puts("calibration");
  con_kv_hex("applied", cal.factory, 1);
  con_nl();
  rx_path_init(1);
  bk_gpio_out(5, 0);                        /* GPIO5 driven low once, as stock; GPIO6 left off */
  adc_init();
  backlight_time = nor_read_backlight_setting();
  nor_read_battery_thresholds(batt_t);
  bl_idle = backlight_time * BACKLIGHT_STEP;
  bars = battery_bars(adc_read(BATT_ADC_CH));
  gpio_set(LCD_BL, 1);
  con_puts("boot done");
  con_nl();

  int off_armed = 0;
  uint32_t off_since = 0, t0 = uptime_ticks(), t_alive = t0, t_hk = t0;
  for (;;) {
    uint32_t now = uptime_ticks();
    if (sense_ok && !power_sense_ok()) {
      if (!off_armed) {
        off_armed = 1;
        off_since = now;
      } else if (now - off_since >= SENSE_OFF_TICKS) {
        power_off();
      }
    } else {
      off_armed = 0;
    }
    delay_ms(1);                            /* (stage B idles: keys every millisecond) */
    keys_poll();
    key_event_t e;
    while (keys_pop(&e)) {
      bl_idle = backlight_time * BACKLIGHT_STEP;                      /* a key keeps it lit */
      int c = keys_surf_code(e);
      if (c) {                              /* (stage B: what SURF will get, for the tests) */
        con_puts("surf key");
        con_kv_hex("c", (uint32_t)c, 2);
        con_nl();
      }
    }
    if (now - t_hk >= HOUSEKEEPING_TICKS) {
      t_hk = now;
      bars = battery_bars(adc_read(BATT_ADC_CH));
      if (bl_idle) bl_idle--;
      gpio_set(LCD_BL, backlight_time == 0 || bl_idle > 0);
    }
    if (now - t_alive >= 100000u) {         /* 10 s */
      t_alive = now;
      con_puts("alive base");
      con_kv_hex("stk", stack_spare(), 4);
      con_kv_dec("bat_adc", adc_read(BATT_ADC_CH));
      con_kv_dec("bars", bars);
      con_nl();
    }
  }
}
