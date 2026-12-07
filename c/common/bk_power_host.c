/* bk_power_host.c: bk_power.c on the PC, against the two radios' tables as they were read.
     cc -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined c/common/bk_power_host.c \
        c/common/bk_power.c -o bk_power_host && ./bk_power_host
   SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>
#include "bk_power.h"

static int bad;
#define CHECK(what, ok)                                   \
  do {                                                    \
    int ok_ = (ok);                                       \
    printf("%s %s\n", ok_ ? "ok  " : "FAIL", what);       \
    bad |= !ok_;                                          \
  } while (0)

/* the UV-5R Mini's rows, read 2026-12-07: UHF filled for 400 to 529 MHz, 0 behind */
static const uint8_t mini_full[BK_PA_ROWS] = {
    0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xF5, 0xF5, 0xF5, 0xF5, 0xF5, 0xF5, 0x00, 0x00, 0x00,
    0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA, 0xFA};
static const uint8_t mini_low[BK_PA_ROWS] = {
    0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0x00, 0x00, 0x00,
    0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4, 0xB4};
/* the UV-21 Pro's, read 2026-11-23: thirteen UHF bytes (400 to 520 by 10), VHF flat */
static uint8_t uv21_high[BK_PA_ROWS], uv21_mid[BK_PA_ROWS], uv21_low[BK_PA_ROWS];

int main(void) {
  static const uint8_t high_uhf[13] = {230, 230, 230, 226, 226, 230, 230, 230, 230, 240, 240, 240, 240};
  bk_pa_radio_t mini = {{mini_low, 0, mini_full}, {0xD7, 0, 0}, 0xB4};   /* as its image: low power only */
  bk_pa_radio_t uv21 = {{uv21_low, uv21_mid, uv21_high}, {0x11, 0x22, 0x33}, 0};
  uint8_t blank[BK_PA_ROWS], over[BK_PA_ROWS];

  memset(uv21_high, 0xFF, sizeof uv21_high);
  memset(uv21_mid, 0xFF, sizeof uv21_mid);
  memset(uv21_low, 0xFF, sizeof uv21_low);
  memcpy(uv21_high, high_uhf, sizeof high_uhf);
  memset(uv21_high + BK_PA_ROW, 240, BK_PA_ROW);
  memset(uv21_mid, 190, 13);
  memset(uv21_mid + BK_PA_ROW, 190, BK_PA_ROW);
  memset(uv21_low, 146, 6);
  memset(uv21_low + 6, 166, 7);
  memset(uv21_low + BK_PA_ROW, 153, BK_PA_ROW);
  memset(blank, 0xFF, sizeof blank);

  CHECK("the places: 10 MHz a byte from 400, 3 MHz a byte from 130, the last byte for all above",
        bk_pa_place(400000000u) == 0 && bk_pa_place(409999999u) == 0 && bk_pa_place(410000000u) == 1 &&
            bk_pa_place(440850000u) == 4 && bk_pa_place(529999999u) == 12 && bk_pa_place(559000000u) == 15 &&
            bk_pa_place(999000000u) == 15 && bk_pa_place(130000000u) == 16 && bk_pa_place(146520000u) == 21 &&
            bk_pa_place(177999999u) == 31 && bk_pa_place(299000000u) == 31);
  CHECK("no place under 130 MHz or from 300 MHz to 400",
        bk_pa_place(0) == -1 && bk_pa_place(129999999u) == -1 && bk_pa_place(300000000u) == -1 &&
            bk_pa_place(399999999u) == -1);
  CHECK("the Mini: low power is 0xB4 on 70 cm and on 2 m, full 0xFA and 0xF5",
        bk_pa_bias(mini_low, 440850000u) == 0xB4 && bk_pa_bias(mini_low, 146520000u) == 0xB4 &&
            bk_pa_bias(mini_full, 440850000u) == 0xFA && bk_pa_bias(mini_full, 475000000u) == 0xF5);
  CHECK("a place the factory did not fill, a blank flash and no rows at all give 0",
        bk_pa_bias(mini_low, 530000000u) == 0 && bk_pa_bias(blank, 440850000u) == 0 &&
            bk_pa_bias(0, 440850000u) == 0 && bk_pa_bias(mini_low, 350000000u) == 0);
  memcpy(over, mini_low, sizeof over);
  over[4] = 0xFB;
  CHECK("a low power over the full power of its place, or beside a blank full power, is not believed",
        bk_pa_bias_under(mini_low, mini_full, 440850000u) == 0xB4 && bk_pa_bias_under(over, mini_full, 440850000u) == 0 &&
            bk_pa_bias_under(over, mini_full, 430000000u) == 0xB4 && bk_pa_bias_under(mini_low, blank, 440850000u) == 0 &&
            bk_pa_bias_under(mini_low, 0, 440850000u) == 0);
  CHECK("the word: the bias above the gain", bk_pa_word(0xB4, 0xD7) == 0xB4D7 && bk_pa_word(0x1B4, 0x1D7) == 0xB4D7);
  CHECK("the Mini's levels: low is its own byte with gain 0xD7; full and middle are not offered",
        bk_pa_level_word(&mini, BK_PA_LOW, 440850000u) == 0xB4D7 && bk_pa_level_word(&mini, BK_PA_HIGH, 440850000u) == 0 &&
            bk_pa_level_word(&mini, BK_PA_MID, 440850000u) == 0 && bk_pa_level_word(&mini, BK_PA_LOW, 530000000u) == 0 &&
            bk_pa_level_word(&mini, BK_PA_LEVELS, 440850000u) == 0 && bk_pa_level_word(0, BK_PA_LOW, 440850000u) == 0);
  mini.cap = 0x50;
  mini.gain[BK_PA_HIGH] = 0xFF;
  CHECK("a cap under the table's byte holds every level's bias",
        bk_pa_level_word(&mini, BK_PA_LOW, 440850000u) == 0x50D7 && bk_pa_level_word(&mini, BK_PA_HIGH, 440850000u) == 0x50FF);
  CHECK("the UV-21's levels on 70 cm and 2 m as its calibration reads (146/190/226, 153/190/240)",
        bk_pa_level_word(&uv21, BK_PA_LOW, 440850000u) == (146u << 8 | 0x11) &&
            bk_pa_level_word(&uv21, BK_PA_MID, 440850000u) == (190u << 8 | 0x22) &&
            bk_pa_level_word(&uv21, BK_PA_HIGH, 440850000u) == (226u << 8 | 0x33) &&
            bk_pa_level_word(&uv21, BK_PA_LOW, 465000000u) == (166u << 8 | 0x11) &&
            bk_pa_level_word(&uv21, BK_PA_LOW, 146520000u) == (153u << 8 | 0x11) &&
            bk_pa_level_word(&uv21, BK_PA_HIGH, 146520000u) == (240u << 8 | 0x33) &&
            bk_pa_level_word(&uv21, BK_PA_HIGH, 535000000u) == 0);
  printf(bad ? "FAILED\n" : "PASS\n");
  return bad;
}
