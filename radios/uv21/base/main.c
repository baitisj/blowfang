/* The UV-21 Pro base in C, stage A ("boots"): power latch, start line, 120 MHz clock, console,
 * uptime, and the command 42 reset; then it idles, still listening for command 42.
 * Later stages add the drivers (B), SURF (C) and modules (D); README.md.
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

static void power_latch_on(void) {
  gpio_set(POWER_LATCH, 1);
  gpio_mode(POWER_LATCH, MODE_OUT);
}

static int power_sense_ok(void) { return !gpio_get(POWER_SENSE); }

/* the switch turned off: let go of the latch and wait for the supply to fall (command 42 still
   resets, from the interrupt) */
static __attribute__((noreturn)) void power_off(void) {
  gpio_set(POWER_LATCH, 0);
  for (;;) __asm volatile("wfi");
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
  uptime_init();
  gpio_mode(POWER_SENSE, MODE_IN);
  gpio_pull(POWER_SENSE, PULL_NONE);
  for (volatile uint32_t i = 0; i < 1000u; i++) {   /* let the input settle */
  }
  const int sense_ok = power_sense_ok();
  con_init();

  con_puts(BANNER BUILD_ID);
  con_kv_hex("sclk_mhz", SCLK_HZ / 1000000u, 2);
  con_kv_hex("power_sense_ok", (uint32_t)sense_ok, 1);
  con_puts(" rx_only=1 nor_read_only=1");
  con_nl();
  con_puts("boot done");
  con_nl();

  uint32_t off_since = 0, t_alive = uptime_ticks();
  for (;;) {
    uint32_t now = uptime_ticks();
    if (sense_ok && !power_sense_ok()) {
      if (!off_since) off_since = now | 1u;
      else if (now - off_since >= SENSE_OFF_TICKS) power_off();
    } else {
      off_since = 0;
    }
    if (now - t_alive >= 100000u) {         /* 10 s */
      t_alive = now;
      con_puts("alive base");
      con_kv_hex("stk", stack_spare(), 4);
      con_nl();
    }
  }
}
