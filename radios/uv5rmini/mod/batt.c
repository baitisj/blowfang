/* batt.c: the Mini's battery, read by a RAM module (nothing keyed, nothing flashed).
 *
 * The board has a divider from the battery to PB3, the chip's ADC channel 6 (JieLi's
 * adc_api.h: AD_CH_PB3). The stock firmware reads it with 10 bits, drops the low two, and
 * compares the number with six thresholds in the calibration (external flash 0xF200; this
 * radio's: 140 145 155 165 183 205). This module reads the same channel sixteen times, a few
 * milliseconds apart, and says the sum's mean, the lowest and the highest:
 *
 *   batt raw=731 n8=182 min=730 max=732 n=16
 *
 * raw: the mean of the 10-bit readings; n8: raw >> 2, the stock firmware's number; n: how
 * many of the sixteen conversions ended in time. No volts: the divider's ratio is not known.
 * With no conversion ended it says "batt none" and returns 1.
 *
 * The converter's control register is put back as found. The image leaves PB3 as the chip
 * starts it (an input, nothing pulling), which is what the reading needs; a module's own
 * calls into JieLi's port code hung on the radio (2026-12-07), so none are made here.
 * Measured on the radio that day by a bench probe: channel 6 at 731 to 733 on the charger,
 * every other port channel at a rail.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#define ADC_CON (*(volatile uint32_t *)0x1E3100u)
#define ADC_RES (*(volatile uint32_t *)0x1E3104u)
#define ADC_CH_PB3 6u
#define ADC_DONE (1u << 7)
#define BATT_N 16

/* one conversion (the word as mod/ble.c's adc_sample has it, no interrupt): 1 with the ten
 * bits, 0 when it did not end within 2 ms */
static int batt_once(const mm_api_t *api, uint32_t *v) {
  ADC_CON = 6u | 15u << 12 | ADC_CH_PB3 << 8 | 1u << 3 | 1u << 6;
  ADC_CON |= 1u << 4;
  ADC_CON |= 1u << 6;
  for (int k = 0; k < 200; k++) {
    if (ADC_CON & ADC_DONE) {
      *v = ADC_RES & 0x3FFu;
      return 1;
    }
    api->delay_us(10);
  }
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  uint32_t was = ADC_CON, v, sum = 0, lo = 0x3FFu, hi = 0;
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
  ADC_CON = was;
  if (!n) {
    api->say("batt none");
    return 1;
  }
  v = (sum + (uint32_t)n / 2u) / (uint32_t)n;
  p = mm_int(mm_put(t, "batt raw="), (int32_t)v);
  p = mm_int(mm_put(p, " n8="), (int32_t)(v >> 2));
  p = mm_int(mm_put(p, " min="), (int32_t)lo);
  p = mm_int(mm_put(p, " max="), (int32_t)hi);
  p = mm_int(mm_put(p, " n="), n);
  api->say(t);
  return 0;
}
