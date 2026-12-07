/* bk_power.h: from a power level to the BK4819 / BK4829 amplifier word (register 0x36), for the
   radios that keep the factory's bias tables in their settings flash in the Baofeng layout: the
   UV-21 Pro (read 2026-11-23, docs/uv21-characteristics.md) and the UV-5R Mini (read 2026-12-07,
   docs/uv5rmini-characteristics.md). Written from those readings; nothing here touches a chip
   or a flash. The board reads the rows and writes the word.

   The layout. A table a power level: 0xF000 full power, 0xF040 middle (the UV-21), 0xF080 low.
   A table starts with two rows of sixteen bytes: UHF, a byte for every 10 MHz from 400 MHz, and
   VHF, a byte for every 3 MHz from 130 MHz; the last byte of a row serves everything above it.
   (The UV-21's 220 MHz row is not read here.) A byte is the amplifier's bias, the high byte of
   register 0x36; the low byte, the gain, is the radio's own and goes with the level (the Mini:
   0xD7 at low power, 0xFF at full).

   What a byte is worth is the radio's too. The Mini, measured 2026-12-07 with gain 0xD7 on
   440.850: nothing but the chip's leak up to bias 72, the amplifier on between 72 and 88, and
   11 dB more from 88 to its own low-power byte, 180.
   SPDX-License-Identifier: MIT */
#ifndef BK_POWER_H
#define BK_POWER_H
#include <stdint.h>

#define BK_PA_REG 0x36u
#define BK_PA_TABLE_HIGH 0xF000u       /* in the settings flash */
#define BK_PA_TABLE_MID 0xF040u
#define BK_PA_TABLE_LOW 0xF080u
#define BK_PA_ROW 16u                  /* bytes a row */
#define BK_PA_ROWS 32u                 /* the two rows read here: UHF, then VHF */

enum {
  BK_PA_LOW,
  BK_PA_MID,
  BK_PA_HIGH,
  BK_PA_LEVELS
};

/* a radio's tables as its board read them, and what goes with them */
typedef struct {
  const uint8_t *rows[BK_PA_LEVELS];   /* BK_PA_ROWS bytes each from the start of the level's
                                          table; 0 for a level the radio has not read */
  uint8_t gain[BK_PA_LEVELS];          /* register 0x36's low byte at that level; 0: this
                                          firmware does not offer the level */
  uint8_t cap;                         /* the most bias this firmware lets out; 0: no cap */
} bk_pa_radio_t;

/* where hz's byte is in a table's first two rows, 0 to 31; -1 for a frequency they do not
   cover (under 130 MHz, and 300 MHz up to 400) */
int bk_pa_place(uint32_t hz);
/* the bias for hz in those rows, 1 to 254; 0 for a place the factory did not fill (0x00, or
   the flash's blank 0xFF) and for a frequency the rows do not cover */
uint32_t bk_pa_bias(const uint8_t *rows, uint32_t hz);
/* the same, and 0 too when the full-power rows are blank at that place or hold less: a low
   power over the full power of the same place is not believed */
uint32_t bk_pa_bias_under(const uint8_t *rows, const uint8_t *full_rows, uint32_t hz);
/* register 0x36's word */
uint32_t bk_pa_word(uint32_t bias, uint32_t gain);
/* the word for a level on hz: the level's byte (checked against full power when the radio
   has read those rows), held to the radio's cap, with the level's gain. 0: a level the
   firmware does not offer, or nothing believable for that level and frequency, so the
   amplifier stays as it is */
uint32_t bk_pa_level_word(const bk_pa_radio_t *radio, unsigned level, uint32_t hz);

#endif
