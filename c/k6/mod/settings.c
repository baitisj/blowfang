/* settings: the radio's own settings (module API level 10). Jeff 2026-11-17: "the backlight
   remains on the entire time, draining battery", and "Probably need this as part of a Settings
   module". Jeff 2026-12-19: "enabling /disabling key auto-lock with # of seconds should be in
   the Preferences", headed "AUTO LOCK". The core image keeps both timers (the backlight's in
   radios/k6/fw/src/hal/light.rs, the keypad's in c/common/keylock); this module picks them and
   saves them in Aura's settings record, so they hold after a power cycle and a reflash.

     SETTINGS
     > LIGHT OFF:  10 S         UP / DOWN: always on, 5, 10, 15, 20, 30 s, 1 min, 2 min
       AUTO LOCK:  10 S         UP / DOWN: off, 5, 10, 15, 30, 60 s (level 18 images)
       (what the chosen line does)
     UP/DOWN  MENU: NEXT
     EXIT: SAVE + BACK

   MENU moves the arrow to the next line. A new value works at once, so it can be tried before
   it is kept. EXIT saves, if anything changed, and leaves; two minutes with no key do the same.
   Holding * for 3 s toggles the keypad lock whatever AUTO LOCK says (Jeff 2026-12-19); OFF only
   stops the lock coming back by itself. An image before level 18 refuses the AUTO LOCK id, and
   the line isn't shown.

   Serial: "settings light=N secs=S lock=L saved" (or "unchanged"; lock= only on level 18).
   Returns the light setting (0-7), -1 if the core refused the save, -3 on an image before
   level 10 (the header's level stops it there first). SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 10
#include "../k6_mod.h"
K6_MODULE_NAME("SETTINGS");
#include "k6ui.h"

#define IDLE_MS 120000u

/* the backlight's delays (the core's hal::light::SECS) and how they read on the screen */
static const uint8_t SECS[KM_LIGHT_MAX + 1] = {0, 5, 10, 15, 20, 30, 60, 120};
static const char SHOW[KM_LIGHT_MAX + 1][6] = {"NEVER", "5 S",  "10 S", "15 S",
                                               "20 S",  "30 S", "1 MIN", "2 MIN"};

/* the auto-lock's choices, s (0 off), and how they read */
#define NLOCK 6
static const uint8_t LOCKS[NLOCK] = {0, 5, 10, 15, 30, 60};

static void draw(ui_t *u, int row, int v, int lk) {
  char l[24];
  ui_put(ui_put(ui_put(l, row ? "  " : "> "), "LIGHT OFF: "), SHOW[v]);
  ui_text(u, 1, l);
  if (lk >= 0) {
    char *p = ui_put(ui_put(l, row ? "> " : "  "), "AUTO LOCK: ");
    if (LOCKS[lk])
      ui_put(ui_dec(p, LOCKS[lk], 1), " S");
    else
      ui_put(p, "OFF");
    ui_text(u, 2, l);
  }
  ui_text(u, 3, row ? (LOCKS[lk] ? "  NO KEY: KEYS LOCK" : "  HOLD * 3 S TO LOCK")
                    : (v ? "  AFTER NO KEY OR MSG" : "  ALWAYS ON"));
}

int k6_main(const k6_api_t *api) {
  ui_t u;
  char l[56], *p;
  int v, v0, lk, lk0, s, k, r, row = 0;
  uint32_t t;
  if (api->abi != 1 || api->level < 10) return -3;
  v = v0 = api->setting(KM_SET_LIGHT, -1, 0);
  if (v < 0 || v > KM_LIGHT_MAX) v = v0 = 2;
  /* the auto-lock: level 18 on; a value not in the list shows as the nearest above */
  lk = -1;
  s = api->level >= 18 ? api->setting(KM_SET_LOCK, -1, 0) : -1;
  if (s >= 0)
    for (lk = 0; lk < NLOCK - 1 && LOCKS[lk] < s;) lk++;
  lk0 = lk;
  ui_begin(&u, api, "SETTINGS", "");
  ui_text(&u, 4, lk >= 0 ? "UP/DOWN  MENU: NEXT" : "UP/DOWN: CHANGE");
  ui_text(&u, 5, "EXIT: SAVE + BACK");
  draw(&u, row, v, lk);
  ui_now(&u);
  ui_release(&u);  /* the key that started it */
  t = api->ms();
  while (u.on && api->ms() - t < IDLE_MS) {
    k = ui_key(&u);
    if (k == 'X') break;
    if (k == 'M' && lk >= 0) {
      row ^= 1;
      draw(&u, row, v, lk);
    }
    if ((k == 'U' || k == 'D') && row) {
      lk = k == 'U' ? (lk == NLOCK - 1 ? 0 : lk + 1) : (lk == 0 ? NLOCK - 1 : lk - 1);
      api->setting(KM_SET_LOCK, LOCKS[lk], 0);  /* at once: the next idle stretch uses it */
      draw(&u, row, v, lk);
    } else if (k == 'U' || k == 'D') {
      v = k == 'U' ? (v == KM_LIGHT_MAX ? 0 : v + 1) : (v == 0 ? KM_LIGHT_MAX : v - 1);
      api->setting(KM_SET_LIGHT, v, 0);  /* at once: the light goes out after the new delay */
      draw(&u, row, v, lk);
    }
    if (k) t = api->ms();
    ui_flush(&u, 50);
    api->delay_us(10000);
  }
  /* one save writes the whole record, with both values already set */
  r = v;
  if (v != v0 || lk != lk0)
    r = api->setting(lk != lk0 ? KM_SET_LOCK : KM_SET_LIGHT, lk != lk0 ? LOCKS[lk] : v, 1) < 0 ? -1 : v;
  p = ui_dec(ui_put(l, "settings light="), (uint32_t)v, 1);
  p = ui_dec(ui_put(p, " secs="), SECS[v], 1);
  if (lk >= 0) p = ui_dec(ui_put(p, " lock="), LOCKS[lk], 1);
  ui_put(p, v == v0 && lk == lk0 ? " unchanged" : r < 0 ? " save refused" : " saved");
  api->say(l);
  if (u.on) {
    ui_text(&u, 4, "");
    ui_text(&u, 5, v == v0 && lk == lk0 ? "UNCHANGED" : r < 0 ? "NOT SAVED" : "SAVED");
    ui_now(&u);
    api->delay_us(600000);
  }
  return r;
}
