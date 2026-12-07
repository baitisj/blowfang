/* levels.c: the level where the image listens, a line a second, for a level test against a
 * signal generator (the bench's Pluto sends an identified signal at set levels; the lines
 * and the generator's times together give the receiver's level scale and its floor).
 *
 * Each second: "lv t=SS n=N min=XXX avg=XXX max=XXX no=XX gl=XX sq=N". min, avg and max are
 * the raw level (register 0x67, nine bits; by the chip's own scale dBm = raw / 2 - 174) over
 * the second's N readings, no and gl the chip's noise and glitch indicators (0x65, 0x63) at
 * the second's end, sq the squelch bit. It ends after LV_S seconds (60, or -D LV_S=n when it
 * is built) or when the cable asks (BFMX), and returns the seconds it reported. The radio's
 * screen says what runs and counts along.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef LV_S
#define LV_S 60
#endif
#define LV_EVERY_MS 100u

static char l2[11], l3[11], l4[11];

static char *dec(char *p, uint32_t v, int digits) {
  for (int i = digits - 1; i >= 0; i--) {
    p[i] = (char)('0' + v % 10);
    v /= 10;
  }
  p[digits] = 0;
  return p + digits;
}

static void screen(const mm_api_t *api, uint32_t hz, uint32_t lv, uint32_t s) {
  static const char *text[4] = {"LEVELS", l2, l3, l4};
  char *p;

  p = dec(l2, hz / 1000000u, 3);                /* 440.8500 */
  *p++ = '.';
  dec(p, hz / 100u % 10000u, 4);
  p = mm_put(l3, "LV ");
  dec(p, lv, 3);
  p = mm_put(l4, "T ");
  p = dec(p, s, 3);
  p = mm_put(p, " OF ");
  mm_int(p, LV_S);
  api->lines(text, 4);
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[96], *p;
  uint32_t hz = api->rx_hz(), t0, next, s = 0;
  uint32_t n = 0, lo = 0x1FF, hi = 0, sum = 0;

  (void)ram;
  (void)ram_len;
  p = mm_put(t, "levels: hz ");
  p = mm_int(p, (int32_t)hz);
  p = mm_put(p, " seconds ");
  p = mm_int(p, LV_S);
  api->say(t);
  screen(api, hz, api->fd_read(0x67) & 0x1FFu, 0);
  t0 = api->ms();
  next = LV_EVERY_MS;
  while (s < (uint32_t)LV_S) {
    uint32_t now = api->ms() - t0, lv;

    if (api->poll())
      break;
    if (now < next)
      continue;
    next += LV_EVERY_MS;
    lv = api->fd_read(0x67) & 0x1FFu;
    n++;
    sum += lv;
    if (lv < lo) lo = lv;
    if (lv > hi) hi = lv;
    if (now < (s + 1u) * 1000u)
      continue;
    s++;
    p = mm_put(t, "lv t=");
    p = mm_int(p, (int32_t)s);
    p = mm_put(p, " n=");
    p = mm_int(p, (int32_t)n);
    p = mm_put(p, " min=");
    p = mm_hex(p, lo, 3);
    p = mm_put(p, " avg=");
    p = mm_hex(p, (sum + n / 2u) / n, 3);
    p = mm_put(p, " max=");
    p = mm_hex(p, hi, 3);
    p = mm_put(p, " no=");
    p = mm_hex(p, api->fd_read(0x65) & 0x7Fu, 2);
    p = mm_put(p, " gl=");
    p = mm_hex(p, api->fd_read(0x63) & 0xFFu, 2);
    p = mm_put(p, " sq=");
    p = mm_int(p, (api->fd_read(0x0C) >> 1) & 1);
    api->say(t);
    screen(api, hz, (sum + n / 2u) / n, s);
    n = 0, lo = 0x1FF, hi = 0, sum = 0;
    next = api->ms() - t0 + LV_EVERY_MS;        /* the line and the screen took their time */
  }
  return (int)s;
}
