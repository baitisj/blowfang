/* bk_power.c: the factory's amplifier bias tables of the Baofeng-layout BK4819 / BK4829 radios
   (bk_power.h has the layout and where it was read).
   SPDX-License-Identifier: MIT */
#include "bk_power.h"

int bk_pa_place(uint32_t hz) {
  uint32_t mhz = hz / 1000000u, i;

  if (mhz >= 400u) {
    i = (mhz - 400u) / 10u;
    return (int)(i > BK_PA_ROW - 1u ? BK_PA_ROW - 1u : i);
  }
  if (mhz >= 130u && mhz < 300u) {
    i = (mhz - 130u) / 3u;
    return (int)(BK_PA_ROW + (i > BK_PA_ROW - 1u ? BK_PA_ROW - 1u : i));
  }
  return -1;
}

uint32_t bk_pa_bias(const uint8_t *rows, uint32_t hz) {
  int at = bk_pa_place(hz);
  uint32_t v;

  if (at < 0 || !rows) return 0;
  v = rows[at];
  return v == 0x00u || v == 0xFFu ? 0 : v;
}

uint32_t bk_pa_bias_under(const uint8_t *rows, const uint8_t *full_rows, uint32_t hz) {
  int at = bk_pa_place(hz);
  uint32_t v = bk_pa_bias(rows, hz);

  if (!v || !full_rows) return 0;
  if (full_rows[at] == 0xFFu || v > full_rows[at]) return 0;
  return v;
}

uint32_t bk_pa_word(uint32_t bias, uint32_t gain) { return (bias & 0xFFu) << 8 | (gain & 0xFFu); }

uint32_t bk_pa_level_word(const bk_pa_radio_t *radio, unsigned level, uint32_t hz) {
  uint32_t v;

  if (!radio || level >= BK_PA_LEVELS || !radio->gain[level]) return 0;
  if (level != BK_PA_HIGH && radio->rows[BK_PA_HIGH])
    v = bk_pa_bias_under(radio->rows[level], radio->rows[BK_PA_HIGH], hz);
  else
    v = bk_pa_bias(radio->rows[level], hz);
  if (!v) return 0;
  if (radio->cap && v > radio->cap) v = radio->cap;
  return bk_pa_word(v, radio->gain[level]);
}
