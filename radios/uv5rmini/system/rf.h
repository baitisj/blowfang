/* SPDX-License-Identifier: MIT
 * The RF chip for the system image: the receiver, and a guarded transmitter for a RAM
 * module's data and tones (rf.c has the rules). */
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
/* A hop, for what sweeps (image 5 on): the frequency alone, as the stock firmware's scan does
 * it. The chip's state never goes to idle, so the audio stays as it is; the filter and the
 * power registers stay as the last rf_tune left them; the band pin and the receive path are
 * cycled only when the hop crosses 300 MHz. There is no wait here: the level needs a moment
 * to settle, and how long is the caller's to say. 0 before the first rf_tune and out of range. */
int rf_hop(uint32_t hz);

/* The bus as rf_init left it: the half bit's wait in passes << 16 | one register read in
 * microseconds (image 4: 60 passes, 1,144 us). */
uint32_t rf_bus(void);
uint32_t rf_bus_retime(void);       /* image 9: the bus timed again at the clock of now */
void rf_audio(int on);              /* the chip's receive audio and the speaker amplifier */
uint32_t rf_hz(void);               /* where it listens, 0 before the first tune */
uint32_t rf_level(void);            /* register 0x67's nine bits: the signal level, half a dB a step */
int rf_squelch_open(void);          /* register 0x0C bit 1 */

/* The transmitter (image 6 on), for a RAM module. Keys up where the receiver is tuned, only
 * inside RF_TX_MIN_HZ..RF_TX_MAX_HZ, the microphone off, for at most max_ms (clamped to
 * the transmit timeout: rf_tx_limit). pa 0: the amplifier and the transmit switches stay off
 * (the chip's leak
 * alone); 1 and up: the transmit path, and the amplifier's bias = pa, clamped to
 * rf_tx_pa_max(). With the battery under RF_TX_BATT_MIN_MV (cal.h BATT_MV of a reading taken
 * at the call; no reading counts as under) only pa 0 keys. 0 keyed, -1 refused, -2 keyed
 * already, -3 refused for the battery. */
#define RF_TX_MIN_HZ 430000000u
#define RF_TX_MAX_HZ 450000000u
#define RF_TX_MAX_MS 30000u         /* the timeout until rf_tx_limit sets it: the preference's default */
#define RF_TX_BATT_MIN_MV 6310u     /* the stock firmware's low-battery mark (145 x 43.5 mV) */
#define RF_TX_PA_MAX 0x20u          /* the most, on a radio whose calibration cannot be believed */
int rf_tx_on(uint32_t max_ms, uint32_t pa);
void rf_tx_limit(uint32_t ms);      /* image 16: the transmit timeout (PREF_TOT), from the next key-up */
/* The most pa can be where the receiver is tuned now: the factory's bias for the stock
 * firmware's low power on this frequency (image 7 on), or RF_TX_PA_MAX without it. */
uint32_t rf_tx_pa_max(void);
void rf_tx_off(void);               /* key down and receive again where it was; nothing when not keyed */
int rf_tx_poll(void);               /* keys down when the time is up; 1 while keyed */

/* A register written for a RAM module. The state, the chip's pins, the power amplifier and
 * the power register (0x30, 0x33, 0x36, 0x37) are refused with -1, as on the K6: a module
 * moves with rf_tune. Everything else is written and gives 0. (0x30's two receive values are
 * written from image 5 on; while keyed 0x30, 0x38, 0x39 and 0x40 are refused whole.) */
int rf_poke(uint32_t reg, uint32_t v);

#endif
