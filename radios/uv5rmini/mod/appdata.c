/* appdata.c: an app's data from the settings flash (image 10, level 7), read by a RAM module.
 * A test only: kept as an app with data behind it (tools/mini_system.py PORT store ...), the
 * launcher runs it and it reads its data through api->app_data, 200 bytes at a time, and says
 *
 *   appdata n=3000 sum=0005b8d8 tail=c8c9ca
 *
 * (n: the data's length, as app_data(0, 0, 0) gives it; sum: the bytes added up; tail: the
 * last three). Then it waits, polling, until it is stopped (BFMX on the cable, or MENU held a
 * second, which opens the launcher), and returns n. Run from the cable (no data) it says
 * "appdata n=0" and waits the same.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"APP DATA", "TEST", "HOLD MENU", ""};
  uint8_t b[200];
  char t[64], *p;
  uint32_t n, sum = 0, got = 0, tail = 0;

  (void)ram, (void)ram_len;
  api->lines(text, 3);
  n = api->level >= 7 ? api->app_data(0, 0, 0) : 0;
  while (got < n) {
    uint32_t k = api->app_data(got, b, sizeof(b));

    if (!k) break;
    for (uint32_t i = 0; i < k; i++) {
      sum += b[i];
      tail = (tail << 8 | b[i]) & 0xFFFFFFu;
    }
    got += k;
  }
  p = mm_int(mm_put(t, "appdata n="), (int32_t)got);
  if (got) {
    p = mm_hex(mm_put(p, " sum="), sum, 8);
    p = mm_hex(mm_put(p, " tail="), tail, 6);
  }
  api->say(t);
  while (!api->poll()) api->delay_us(10000);
  return (int)got;
}
