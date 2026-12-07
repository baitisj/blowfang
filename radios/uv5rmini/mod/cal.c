/* cal.c: the factory's calibration, read from the Mini's settings flash by a RAM module
 * (nothing keyed, nothing written, nothing flashed).
 *
 * The settings flash shares SPI1 with the display; platform/setflash.h has its two commands,
 * the ID and the read, and nothing that could write. The module says the chip's ID, then the
 * calibration block 0xF000 to 0xF27F sixteen bytes a line, read twice and compared:
 *
 *   cal id=c46015
 *   cal f000 e6e6e6e6e6e6e6e6e6e6e6e6e6e6e6e6
 *   ...
 *   cal end n=640 same=1 sum=1a2b
 *
 * same: 1 when the second read gave the same bytes; sum: the bytes added up, 16 bits. With
 * SPI1 not as the display code leaves it, or a byte that did not end, it says "cal none" and
 * returns 1. What the block holds (the amplifier's bias tables at 0xF000 and 0xF080, the
 * battery's thresholds at 0xF200) is in platform/setflash.h.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../platform/setflash.h"

#define CAL_N (SF_CAL_END - SF_CAL_FIRST)

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  uint8_t id[3], *a = ram, *b = ram + CAL_N;
  uint32_t sum = 0;
  int same = 1;

  if (ram_len < 2u * CAL_N || !sf_read(SF_CMD_ID, 0, id, 3)) {
    api->say("cal none");
    return 1;
  }
  p = mm_put(t, "cal id=");
  for (int i = 0; i < 3; i++) p = mm_hex(p, id[i], 2);
  api->say(t);
  if (api->poll()) return 2;
  if (!sf_read(SF_CMD_READ, SF_CAL_FIRST, a, CAL_N) || !sf_read(SF_CMD_READ, SF_CAL_FIRST, b, CAL_N)) {
    api->say("cal none");
    return 1;
  }
  for (uint32_t i = 0; i < CAL_N; i++) {
    if (a[i] != b[i]) same = 0;
    sum += a[i];
  }
  for (uint32_t at = 0; at < CAL_N; at += 16) {
    p = mm_hex(mm_put(t, "cal "), SF_CAL_FIRST + at, 4);
    *p++ = ' ';
    for (uint32_t i = 0; i < 16; i++) p = mm_hex(p, a[at + i], 2);
    api->say(t);
    if (api->poll()) return 2;
  }
  p = mm_int(mm_put(t, "cal end n="), (int32_t)CAL_N);
  p = mm_int(mm_put(p, " same="), same);
  p = mm_hex(mm_put(p, " sum="), sum & 0xFFFFu, 4);
  api->say(t);
  return same ? 0 : 3;
}
