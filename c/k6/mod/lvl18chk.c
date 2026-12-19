/* lvl18chk: a hands-free check of the K6 core's level 18 calls on the radio, run once after the
   level 18 base flash (PR 579). Each call is tried and said on the cable as "l18 ..." lines;
   the last line is "l18 done pass=N fail=M". Nothing transmits.
     battery_mv   a plausible reading (5000-9500 mV)
     udiv, dec    a few sums against known answers
     setting      KM_SET_LOCK reads 0 or 5-120
     key_held     0 with no key down (the bench leaves the keypad alone)
     lamp         backlight on reads 1; flashlight on reads 1 for 1 s, then off reads 0
     lcd_big      line 1 big for 2 s (the screen grab or Jeff's eye checks the pixels)
     cable_read   returns 0..n and never waits
     spk          open, a 1 kHz beep for 0.5 s, a second open refused, close
   Returns 0x18 when every check passed, else 0x80 + the number that failed.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 18
#include "../k6_mod.h"

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}


/* ms milliseconds, checking in (key_poll) every 100 */
static void wait_ms(const k6_api_t *api, uint32_t ms) {
  uint32_t i, c = 0;
  for (i = 0; i < ms; i++) {
    api->delay_us(1000);
    if (++c == 100) {                  /* no % on the M0: no divide instruction */
      c = 0;
      api->key_poll();
    }
  }
}

static void check(const k6_api_t *api, int *n, const char *what, int ok, uint32_t v) {
  char line[48], *p = put(line, "l18 ");
  p = put(p, what);
  p = put(p, ok ? " ok " : " FAIL ");
  p = api->dec(p, v, 1);
  api->say(line);
  n[ok ? 0 : 1]++;              /* n[0] passed, n[1] failed (no writable statics) */
}

int k6_main(const k6_api_t *api) {
  char t[16], *e;
  uint8_t buf[16];
  int16_t b[16];
  uint32_t ms = 0, t0;
  int v, i, k, ok, n[2] = {0, 0};
  if (api->level < 18) {
    api->say("l18 image below level 18");
    return 0x7F;
  }

  v = api->battery_mv();
  check(api, n, "battery_mv", v >= 5000 && v <= 9500, (uint32_t)v);

  e = api->dec(t, 1234, 6);
  ok = api->udiv(100000u, 7u) == 14285u && api->udiv(5u, 0u) == 0u && e == t + 6 && !*e &&
       t[0] == '0' && t[1] == '0' && t[2] == '1' && t[5] == '4';
  check(api, n, "udiv_dec", ok, api->udiv(0xFFFFFFFFu, 10u));

  v = api->setting(KM_SET_LOCK, -1, 0);
  check(api, n, "auto_lock_secs", v == 0 || (v >= 5 && v <= 120), (uint32_t)v);

  v = api->key_held(&ms);
  check(api, n, "key_held_none", v == 0, (uint32_t)v);

  v = api->lamp(KM_LAMP_LIGHT, 1);
  check(api, n, "backlight_on", v == 1 && api->lamp(KM_LAMP_LIGHT, -1) == 1, (uint32_t)v);
  v = api->lamp(KM_LAMP_FLASH, 1);
  ok = v == 1 && api->lamp(KM_LAMP_FLASH, -1) == 1;
  wait_ms(api, 1000);
  api->lamp(KM_LAMP_FLASH, 0);
  check(api, n, "flashlight", ok && api->lamp(KM_LAMP_FLASH, -1) == 0, (uint32_t)v);
  check(api, n, "lamp_unknown", api->lamp(7, -1) == -1, 0);

  api->lcd_text(0, "LEVEL 18 CHECK");
  api->lcd_text(1, "BIG TEXT");
  api->lcd_text(3, "small line 3");
  api->lcd_text(4, "small line 4");
  api->lcd_big(1, 1);
  v = api->lcd_flush();
  check(api, n, "lcd_big_flush", v == 0, (uint32_t)v);
  wait_ms(api, 2000);                  /* 2 s on screen */

  t0 = api->ms();
  v = api->cable_read(buf, sizeof buf);
  check(api, n, "cable_read", v >= 0 && v <= (int)sizeof buf && api->ms() - t0 < 20, (uint32_t)v);

  v = api->spk(KM_SPK_OPEN, 0, 0);
  ok = v == 0 && api->spk(KM_SPK_OPEN, 0, 0) == -1;
  for (i = 0; i < 16; i++) b[i] = i < 8 ? 600 : -600;
  t0 = api->ms();
  for (i = 0, k = 0; i < 500 && !k; i++) k = api->spk(KM_SPK_PLAY, b, 16);
  t0 = api->ms() - t0;
  api->spk(KM_SPK_CLOSE, 0, 0);
  check(api, n, "spk_beep_ms", ok && (k || (t0 >= 450 && t0 <= 600)), t0);

  api->lcd_big(1, 0);
  e = put(t, "pass=");
  e = api->dec(e, (uint32_t)n[0], 1);
  api->lcd_text(1, t);
  api->lcd_flush();
  {
    char line[48], *p = put(line, "l18 done pass=");
    p = api->dec(p, (uint32_t)n[0], 1);
    p = put(p, " fail=");
    api->dec(p, (uint32_t)n[1], 1);
    api->say(line);
  }
  return n[1] ? 0x80 + n[1] : 0x18;
}
