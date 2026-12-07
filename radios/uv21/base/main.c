/* The UV-21 Pro base in C. Stage A ("boots"): power latch, start line, 120 MHz clock, console,
 * uptime, and the command 42 reset. Stage B ("drivers"): the RF chip set up receive only, the
 * panel set up and cleared, the calibration, settings and battery thresholds read from the SPI
 * flash (read only), keys, battery and the backlight timer, in the order and with the timing the
 * Rust image was recorded booting with (FACTS.md). Stage C: then SURF, the only screen (surf.c),
 * which starts again where it was if it ever returns. Modules come in D; README.md.
 *
 * The power switch's sense line (PA15) reads high when the switch is turned off: SURF's poll then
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

static void power_latch_on(void) {          /* (output then high, as the Rust image does it) */
  gpio_mode(POWER_LATCH, MODE_OUT);
  gpio_set(POWER_LATCH, 1);
}

static int power_sense_ok(void) { return !gpio_get(POWER_SENSE); }

uint8_t surf_batt_t[6];                     /* surf.c's housekeeping reads these */
uint32_t surf_backlight_time;
int surf_sense_ok;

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
  if (cal.factory) bk_xtal(cal.audio[6]);
  rx_path_mode(1);                          /* the band switch, stock's way */
  bk_rf_gpio56(0);                          /* GPIO5 driven low once, as stock; GPIO6 left off */
  adc_init();
  surf_backlight_time = nor_read_backlight_setting();
  nor_read_battery_thresholds(surf_batt_t);
  surf_note_activity();
  (void)adc_read(BATT_ADC_CH);              /* the first battery reading, as the Rust image takes */
  gpio_set(LCD_BL, 1);
  con_puts("boot done");
  con_nl();

  surf_sense_ok = sense_ok;
  uint32_t start = 439500000u;              /* SURF, the only screen; it starts again where it was */
  for (;;) {
    uint32_t cen = surf_run(start);
    if (cen) start = cen;
  }
}
