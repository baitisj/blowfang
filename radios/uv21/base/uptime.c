/* The UV-21 Pro base in C: the uptime, TMR14 free-running at 100 us a tick (10 kHz from the
   120 MHz APB1 clock: DIV 11999), widened to 32 bits by whoever reads it often enough (it wraps
   every 6.55 s). SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

static uint16_t last;
static uint32_t high;

void uptime_init(void) {
  T14_CTRL1 = 0;
  T14_DIV = SCLK_HZ / 10000u - 1u;
  T14_PR = 0xFFFFu;
  T14_SWEVT = 1;                            /* load DIV now */
  T14_CTRL1 = 1;
}

uint32_t uptime_ticks(void) {
  uint16_t n = (uint16_t)T14_CVAL;
  if (n < last) high += 0x10000u;
  last = n;
  tx_clock_seen();
  return high + n;
}
