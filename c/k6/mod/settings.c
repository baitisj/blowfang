/* settings: the radio's own settings (module API level 10). Jeff 2026-11-17: "the backlight
   remains on the entire time, draining battery", and "Probably need this as part of a Settings
   module". Jeff 2026-12-19: "enabling /disabling key auto-lock with # of seconds should be in
   the Preferences", headed "AUTO LOCK". The core image keeps both timers (the backlight's in
   radios/k6/fw/src/hal/light.rs, the keypad's in c/common/keylock); this module picks them and
   saves them in Aura's settings record, so they hold after a power cycle and a reflash.

     SETTINGS
     > LIGHT OFF:  10 S         UP / DOWN: always on, 5, 10, 15, 20, 30 s, 1 min, 2 min
       AUTO LOCK:  10 S         UP / DOWN: off, 5, 10, 15, 30, 60 s (level 18 images)
       TX TIMEOUT: 120 S        UP / DOWN: 15, 30, 45, 60, 90, 120 s (images that have it)
       (what the chosen line does)
     MENU NEXT  EXIT SAVE       (two lines, with UP/DOWN, on an image without TX TIMEOUT)

   MENU moves the arrow to the next line. A new value works at once, so it can be tried before
   it is kept. EXIT saves, if anything changed, and leaves; two minutes with no key do the same.
   Holding * for 3 s toggles the keypad lock whatever AUTO LOCK says (Jeff 2026-12-19); OFF only
   stops the lock coming back by itself. An image before level 18 refuses the AUTO LOCK id, and
   the line isn't shown; the same for TX TIMEOUT, the longest one transmission may last (Jeff
   2026-12-24).

   Serial: "settings light=N secs=S lock=L tot=T saved" (or "unchanged"; lock= only on level
   18, tot= in seconds only where the image has it).
   Returns the light setting (0-7), -1 if the core refused the save, -3 on an image before
   level 10 (the header's level stops it there first). SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 10
#include "../k6_mod.h"
K6_MODULE_NAME("SETTINGS");
#include "k6ui.h"

#define IDLE_MS 120000u
#include "../../common/prefs_menu.h"

/* the backlight's delays (the core's hal::light::SECS) and how they read on the screen */
static const uint8_t SECS[KM_LIGHT_MAX + 1] = {0, 5, 10, 15, 20, 30, 60, 120};
static const uint8_t CODES[KM_LIGHT_MAX + 1] = {0, 1, 2, 3, 4, 5, 6, 7};
static const char SHOW[KM_LIGHT_MAX + 1][6] = {"NEVER", "5 S",  "10 S", "15 S",
                                               "20 S",  "30 S", "1 MIN", "2 MIN"};

/* the menu is the shared core (c/common/prefs_menu.h, the Mini's SETTINGS too); this draws it:
   row 0 the light (its own words for the delays), row 1 the auto-lock (the core's),
   row 2 the transmit timeout, which takes the line the hint has without it */
static void draw(ui_t *u, const pm_t *m) {
  char l[24];
  int lk = m->at[1], v = m->at[0], tot = m->at[2] >= 0;
  ui_put(ui_put(ui_put(l, m->row ? "  " : "> "), "LIGHT OFF: "), SHOW[v]);
  ui_text(u, 1, l);
  if (lk >= 0) {
    pm_value(ui_put(ui_put(l, m->row == 1 ? "> " : "  "), "AUTO LOCK: "), m, 1);
    ui_text(u, 2, l);
  }
  if (tot) {
    pm_value(ui_put(ui_put(l, m->row == 2 ? "> " : "  "), "TX TIMEOUT: "), m, 2);
    ui_text(u, 3, l);
  }
  ui_text(u, tot ? 4 : 3, m->row == 2 ? "  LONGEST TRANSMIT"
                       : m->row ? (PM_LOCK_S[lk] ? "  NO KEY: KEYS LOCK" : "  HOLD * 3 S TO LOCK")
                       : (v ? "  AFTER NO KEY OR MSG" : "  ALWAYS ON"));
}

int k6_main(const k6_api_t *api) {
  ui_t u;
  pm_t m;
  pm_row_t rows[3];
  char l[64], *p;
  int v, k, r, ch;
  uint32_t t;
  if (api->abi != 1 || api->level < 10) return -3;
  /* the rows, field by field (a position-independent module keeps no table of addresses) */
  rows[0].id = KM_SET_LIGHT;
  rows[0].n = KM_LIGHT_MAX + 1;
  rows[0].vals = CODES;
  rows[0].show = SECS;
  rows[0].label = "LIGHT OFF";
  rows[0].unit = " S";
  rows[0].zero = "NEVER";
  rows[1].id = KM_SET_LOCK;
  rows[1].n = sizeof PM_LOCK_S;
  rows[1].vals = PM_LOCK_S;
  rows[1].show = 0;
  rows[1].label = "AUTO LOCK";
  rows[1].unit = " S";
  rows[1].zero = "OFF";
  rows[2].id = KM_SET_TOT;
  rows[2].n = sizeof PM_TOT;
  rows[2].vals = PM_TOT;
  rows[2].show = PM_TOT_S;
  rows[2].label = "TX TIMEOUT";
  rows[2].unit = " S";
  rows[2].zero = "";
  rows[0].text = rows[1].text = rows[2].text = 0;
  /* the auto-lock only from level 18 (an older image doesn't know the id) */
  pm_open(&m, rows, api->level >= 18 ? 3 : 1, api->setting);
  if (m.at[0] < 0) m.at[0] = m.was[0] = 2;  /* a light the core won't read: its default */
  if (api->level < 18) m.at[1] = m.was[1] = m.at[2] = m.was[2] = -1;
  ui_begin(&u, api, "SETTINGS", "");
  if (m.at[2] < 0) ui_text(&u, 4, m.at[1] >= 0 ? "UP/DOWN  MENU: NEXT" : "UP/DOWN: CHANGE");
  ui_text(&u, 5, m.at[2] < 0 ? "EXIT: SAVE + BACK" : "MENU NEXT  EXIT SAVE");
  draw(&u, &m);
  ui_now(&u);
  ui_release(&u);  /* the key that started it */
  t = api->ms();
  while (u.on && api->ms() - t < IDLE_MS) {
    k = ui_key(&u);
    if (k == 'X') break;
    if (pm_key(&m, k, api->setting)) draw(&u, &m);  /* a new value works at once */
    if (k) t = api->ms();
    ui_flush(&u, 50);
    api->delay_us(10000);
  }
  /* one save writes the whole record, with every value already set */
  v = m.at[0];
  ch = pm_changed(&m);
  r = ch ? (pm_save(&m, api->setting) < 0 ? -1 : v) : v;
  p = ui_dec(ui_put(l, "settings light="), (uint32_t)v, 1);
  p = ui_dec(ui_put(p, " secs="), SECS[v], 1);
  if (m.at[1] >= 0) p = ui_dec(ui_put(p, " lock="), PM_LOCK_S[m.at[1]], 1);
  if (m.at[2] >= 0) p = ui_dec(ui_put(p, " tot="), PM_TOT_S[m.at[2]], 1);
  ui_put(p, !ch ? " unchanged" : r < 0 ? " save refused" : " saved");
  api->say(l);
  if (u.on) {
    ui_text(&u, 4, "");
    ui_text(&u, 5, !ch ? "UNCHANGED" : r < 0 ? "NOT SAVED" : "SAVED");
    ui_now(&u);
    api->delay_us(600000);
  }
  return r;
}
