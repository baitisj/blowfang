/* The UV-21 Pro base in C: the system clock, 120 MHz from the internal clock.
 *
 * The UV-21's crystal does not start (bring-up, 2026-11-23), so the PLL runs from HICK / 2 =
 * 4 MHz, times 30. The order is the AT32F421 manual's: the system clock onto HICK and the PLL
 * stopped (the bootloader leaves both on the PLL at 48 MHz), flash wait states (3 above 96 MHz),
 * the PLL set up while off, started and locked, then the system clock moved onto it with the
 * auto step on (it brings the clock up in steps), and the auto step off again. ADCCLK = SCLK / 6
 * = 20 MHz (the ADC's limit is 28). The same values as radios/uv21/mod/clk120.c's switch. Every
 * wait is bounded: a PLL that never locks leaves the image on HICK (8 MHz) rather than hung, and
 * the start line's sclk_mhz says so.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

#define FLASH_PSR_120 0x153u                /* 3 wait states, prefetch enabled */
/* CRM_CFG: PLLMULT 30 (29 = 0b01_1101: bits 29-30 = 01, bits 18-21 = 1101), PLL from HICK / 2,
   ADCDIV / 6 (bits 14-15 = 10), AHB and APBs undivided */
#define CFG_PLL_120 (1u << 29 | 0xDu << 18 | 2u << 14)
#define SPIN 1000000u

void clock_120mhz(void) {
  uint32_t n;
  CRM_CTRL |= CTRL_HICKEN;
  for (n = SPIN; n && !(CRM_CTRL & CTRL_HICKSTBL); n--) {
  }
  /* the bootloader runs on the PLL (48 MHz): the system clock goes to HICK first, then the PLL
     is stopped, since its multiplier changes only while it is off */
  CRM_CFG &= ~3u;
  for (n = SPIN; n && CFG_SCLKSTS(CRM_CFG) != 0; n--) {
  }
  CRM_CTRL &= ~CTRL_PLLEN;
  for (n = SPIN; n && (CRM_CTRL & CTRL_PLLSTBL); n--) {
  }
  FLASH_PSR = FLASH_PSR_120;
  CRM_PLL = 0;
  CRM_CFG = CFG_PLL_120;
  CRM_CTRL |= CTRL_PLLEN;
  for (n = SPIN; n && !(CRM_CTRL & CTRL_PLLSTBL); n--) {
  }
  if (!n) return;                           /* no lock: stay on HICK */
  CRM_MISC2 = MISC2_AUTO_STEP;
  CRM_CFG = CFG_PLL_120 | CFG_SCLKSEL_PLL;
  for (n = SPIN; n && CFG_SCLKSTS(CRM_CFG) != CFG_SCLKSEL_PLL; n--) {
  }
  CRM_MISC2 = 0;
}
