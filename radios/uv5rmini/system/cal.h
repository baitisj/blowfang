/* SPDX-License-Identifier: MIT
 * The radio's own numbers for the system image (image 7 on): the factory's calibration, read
 * once from the settings flash, and the battery through the chip's converter. Nothing here
 * writes anything. */
#ifndef MINI_CAL_H
#define MINI_CAL_H
#include <stdint.h>

/* Once, when the display is up (it sets SPI1 up, and the settings flash is on the same bus).
 * Reads the flash's ID and the amplifier's four bias tables, twice. */
void cal_load(void);
/* 1 when the tables were read: SPI1 finished every byte, both reads alike, and an ID that is
 * not all zeros or all ones. */
int cal_ok(void);
uint32_t cal_id(void);              /* the flash's ID, three bytes; 0 before cal_load and when SPI1 hung */
/* The amplifier's bias at the stock firmware's LOW power on hz, 1 to 254; 0 when the tables
 * were not read, hz is in neither band they cover, or the byte for hz cannot be believed
 * (0x00 or 0xFF, a place the factory did not fill, or more than the full-power byte of the
 * same place). */
uint32_t cal_pa_low(uint32_t hz);

/* The battery: the board's divider on PB3 through the chip's 10-bit converter (channel 6),
 * one reading, the converter's control register put back. 0 when the converter did not
 * answer. The stock firmware compares reading >> 2 with six thresholds in the calibration. */
uint32_t batt_read(void);
/* That reading in millivolts, on the stock firmware's own scale: its voltage screen shows
 * (reading >> 2) x 0.0435 V, so a count of the ten bits is 87/8 mV (a two-cell pack: 772 would
 * be 8.40 V). A fact about the stock firmware, not yet checked with a meter on this radio. */
#define BATT_MV(n10) ((uint32_t)(n10) * 87u / 8u)

#endif
