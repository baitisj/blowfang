/* batt.c: the Mini's battery, read by a RAM module (nothing keyed, nothing flashed).
 *
 * The board's divider on PB3 through the chip's converter (mod/batt.h has the facts), sixteen
 * readings a few milliseconds apart, and one line with their mean, lowest and highest:
 *
 *   batt raw=731 n8=182 mv=7949 min=730 max=732 n=16
 *
 * raw: the mean of the 10-bit readings; n8: raw >> 2, the number the stock firmware compares
 * with the calibration's thresholds; mv: raw in millivolts on the stock firmware's scale
 * (MM_BATT_MV); n: how many of the sixteen conversions ended in time.
 * With no conversion ended it says "batt none" and returns 1. The converter's control
 * register is put back as found.
 * SPDX-License-Identifier: MIT */
#include "batt.h"

#define BATT_N 16

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  uint32_t was = BATT_ADC_CON, v, sum = 0, lo = 0x3FFu, hi = 0;
  int n = 0;

  (void)ram;
  (void)ram_len;
  batt_once(api, &v);                              /* the first after a channel change: dropped */
  for (int i = 0; i < BATT_N; i++) {
    api->delay_us(5000);
    if (api->poll()) break;
    if (!batt_once(api, &v)) continue;
    sum += v;
    if (v < lo) lo = v;
    if (v > hi) hi = v;
    n++;
  }
  BATT_ADC_CON = was;
  if (!n) {
    api->say("batt none");
    return 1;
  }
  v = (sum + (uint32_t)n / 2u) / (uint32_t)n;
  p = mm_int(mm_put(t, "batt raw="), (int32_t)v);
  p = mm_int(mm_put(p, " n8="), (int32_t)(v >> 2));
  p = mm_int(mm_put(p, " mv="), (int32_t)MM_BATT_MV(v));
  p = mm_int(mm_put(p, " min="), (int32_t)lo);
  p = mm_int(mm_put(p, " max="), (int32_t)hi);
  p = mm_int(mm_put(p, " n="), n);
  api->say(t);
  return 0;
}
