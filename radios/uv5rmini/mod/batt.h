/* batt.h: the Mini's battery through the chip's converter, for a RAM module.
 *
 * The board has a divider from the battery to PB3, the chip's ADC channel 6 (JieLi's
 * adc_api.h: AD_CH_PB3). The stock firmware reads it with 10 bits, drops the low two, and
 * compares the number with six thresholds in the calibration (external flash 0xF200; this
 * radio's: 140 145 155 165 183 205). No volts here: the divider's ratio is not known.
 *
 * The image leaves PB3 as the chip starts it (an input, nothing pulling), which is what the
 * reading needs; a module's own calls into JieLi's port code hung on the radio (2026-12-07),
 * so none are made. Measured that day by a bench probe: channel 6 at 731 to 733 on the
 * charger, every other port channel at a rail.
 * SPDX-License-Identifier: MIT */
#ifndef MINI_BATT_H
#define MINI_BATT_H
#include "mini_mod.h"

#define BATT_ADC_CON (*(volatile uint32_t *)0x1E3100u)
#define BATT_ADC_RES (*(volatile uint32_t *)0x1E3104u)
#define BATT_ADC_CH 6u                  /* PB3 */
#define BATT_ADC_DONE (1u << 7)

/* one conversion (the word as mod/ble.c's adc_sample has it, no interrupt): 1 with the ten
 * bits, 0 when it did not end within 2 ms. The control register is the caller's to put back. */
static inline int batt_once(const mm_api_t *api, uint32_t *v) {
  BATT_ADC_CON = 6u | 15u << 12 | BATT_ADC_CH << 8 | 1u << 3 | 1u << 6;
  BATT_ADC_CON |= 1u << 4;
  BATT_ADC_CON |= 1u << 6;
  for (int k = 0; k < 200; k++) {
    if (BATT_ADC_CON & BATT_ADC_DONE) {
      *v = BATT_ADC_RES & 0x3FFu;
      return 1;
    }
    api->delay_us(10);
  }
  return 0;
}

/* the battery now: the ten bits of one reading (the first after the channel's change is
 * dropped), 0 when the converter did not answer. The control register is put back. */
static inline uint32_t batt_now(const mm_api_t *api) {
  uint32_t was = BATT_ADC_CON, v = 0;
  batt_once(api, &v);
  if (!batt_once(api, &v)) v = 0;
  BATT_ADC_CON = was;
  return v;
}
#endif
