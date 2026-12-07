/* The UV-21 Pro base in C: the ADC, one conversion at a time by software trigger.
 * SPDX-License-Identifier: MIT
 *
 * The battery is channel 1 (PA1, analog). The board's divider hasn't been measured, so the
 * counts go out as counts; bars come from the radio's own thresholds (nor.c). */
#include "base.h"
#include "hw.h"

void adc_init(void) {
  ADC_CTRL2 |= ADC_ADCEN;
  ADC_CTRL2 |= ADC_ADCALINIT;
  for (uint32_t t = 0; (ADC_CTRL2 & ADC_ADCALINIT) && t < 1000000u; t++) {
  }
  ADC_CTRL2 |= ADC_ADCAL;
  for (uint32_t t = 0; (ADC_CTRL2 & ADC_ADCAL) && t < 1000000u; t++) {
  }
  ADC_CTRL2 |= ADC_OCTESEL_SW | ADC_OCTEN;
}

uint32_t adc_read(uint32_t ch) {          /* channels 0-9 */
  uint32_t sh = ch * 3u;
  ADC_SPT2 = (ADC_SPT2 & ~(7u << sh)) | 6u << sh;   /* the slow sample time */
  ADC_OSQ3 = (ADC_OSQ3 & ~0x1Fu) | ch;
  ADC_CTRL2 |= ADC_OCSWTRG;
  for (uint32_t t = 0; !(ADC_STS & ADC_CCE) && t < 1000000u; t++) {
  }
  return ADC_ODT & 0xFFFFu;
}
