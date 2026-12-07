/* SPDX-License-Identifier: MIT
 * The RF chip for the system image: receive only (rf.c). */
#ifndef MINI_RF_H
#define MINI_RF_H
#include <stdint.h>

#define RF_ID      0x4829u          /* register 0 of a BK4829 */
#define RF_MIN_HZ  18000000u
#define RF_MAX_HZ  660000000u

void rf_pins(void);                 /* the bus pins at rest; before anything else here */
uint32_t rf_reg(uint32_t reg);      /* a register, read */
/* The chip reset and set up for receive, idle, audio off. Returns register 0; anything but
 * RF_ID and nothing was written. */
uint32_t rf_init(void);
/* Receive on hz (RF_MIN_HZ..RF_MAX_HZ). 1 when the chip read the frequency back and says it
 * is receiving. The audio is off afterwards. */
int rf_tune(uint32_t hz);
void rf_audio(int on);              /* the chip's receive audio and the speaker amplifier */
uint32_t rf_hz(void);               /* where it listens, 0 before the first tune */
uint32_t rf_level(void);            /* register 0x67's nine bits: the signal level, half a dB a step */
int rf_squelch_open(void);          /* register 0x0C bit 1 */

/* A register written for a RAM module. The state, the chip's pins, the power amplifier and
 * the power register (0x30, 0x33, 0x36, 0x37) are refused with -1, as on the K6: a module
 * moves with rf_tune. Everything else is written and gives 0. */
int rf_poke(uint32_t reg, uint32_t v);

#endif
