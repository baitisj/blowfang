/* The UV-21 Pro base in C: busy waits on SysTick at the core clock. SPDX-License-Identifier: MIT
 *
 * One SysTick count is one core cycle (120 per microsecond). A wait loads the reload register,
 * starts the counter from zero and waits for its wrap flag. The 24-bit counter holds at most
 * 139,810 us, so longer waits go in pieces. The emulator charges each wait its reload + 1 cycles
 * (sim/uv21/board.py) and replaces delay_us outright on its fast bus, so the name stays. */
#include "base.h"
#include "hw.h"

#define CYCLES_PER_US (SCLK_HZ / 1000000u)
#define MAX_US (0x1000000u / CYCLES_PER_US)

static void wait_cycles(uint32_t n) {     /* 1 <= n <= 2^24 */
  SYST_RVR = n - 1u;
  SYST_CVR = 0;
  SYST_CSR = SYST_ENABLE | SYST_CORECLK;
  while (!(SYST_CSR & SYST_COUNTFLAG)) {
  }
  SYST_CSR = 0;
}

void delay_us(uint32_t us) {
  if (!us) us = 1;
  while (us > MAX_US) {
    wait_cycles(MAX_US * CYCLES_PER_US);
    us -= MAX_US;
  }
  wait_cycles(us * CYCLES_PER_US);
}

void delay_ms(uint32_t ms) {
  while (ms--) wait_cycles(SCLK_HZ / 1000u);
}
