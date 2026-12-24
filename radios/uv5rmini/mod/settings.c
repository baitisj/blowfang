/* settings.c: the Mini's SETTINGS app (image 14, module level 8). Jeff 2026-12-19: the Mini
 * needs a preferences module too, the same as the K6's. The menu is the shared core
 * (c/common/prefs_menu.h, the K6's c/k6/mod/settings.c uses it too); this file is only the
 * Mini's screen, its four lines of ten characters:
 *
 *     AUTO LOCK          the chosen row
 *     10 S               its value: UP / DOWN change it at once
 *     MENU NEXT          the next row (SAVER: how long with no key before the SAVER app darkens
 *                        and sleeps the screen: 10 S .. 10 MIN or ALWAYS ON; image 15. On image
 *                        14 its minutes instead. TX TIMEOUT: the longest one transmission
 *                        may last, 15 S .. 120 S; image 16)
 *     EXIT SAVE          stores them all, if anything changed, and returns
 *
 * Holding * 3 s still toggles the keypad lock whatever AUTO LOCK says; OFF only stops it coming
 * back by itself. Two minutes with no key, MENU held a second (the launcher) or the bench's stop
 * (BFMX) save and return the same way.
 *
 * Line: "settings lock=S saver=N [tot=S] saved|unchanged|save refused" (N: seconds on
 * image 15, minutes on image 14; tot only on image 16). Returns 1 saved, 0 unchanged,
 * -1 refused by the image, -3 an image before level 8 (its loader refuses this module first).
 * Stored in the launcher as SETTINGS; built with --level 8.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../../../c/common/prefs_menu.h"

#define IDLE_MS 120000u

static const mm_api_t *A;               /* for set(): the image's own call */
static int set(int id, int value, int save) { return A->setting(id, value, save); }

/* Jeff 2026-12-19: one SAVER row, these choices in this order */
static const char *const SAVER_TEXT[7] = {"10 S", "20 S", "30 S", "60 S", "5 MIN", "10 MIN", "ALWAYS ON"};

/* the image 15 saver row first; image 14 refuses its id and keeps the minutes row instead */
static const pm_row_t ROWS[4] = {
  {PREF_LOCK, 6, PM_LOCK_S, 0, "AUTO LOCK", " S", "OFF", 0},
  {PREF_SAVER_10S, 7, PM_SAVER_10S, 0, "SAVER", 0, 0, SAVER_TEXT},
  {PREF_SAVER, 7, PM_SAVER_MIN, 0, "SAVER", " MIN", "OFF", 0},
  {PREF_TOT, 6, PM_TOT, PM_TOT_S, "TX TIMEOUT", " S", 0, 0},
};

static void draw(const pm_t *m) {
  static char v[12];
  static const char *l[4];
  pm_value(v, m, m->row);
  l[0] = ROWS[m->row].label;
  l[1] = v;
  l[2] = "MENU NEXT";
  l[3] = "EXIT SAVE";
  A->lines(l, 4);
}

/* the key just pressed ('U' 'D' 'M' 'X'), 0 for none: a change read the same twice, 20 ms apart */
static int key(uint32_t *was) {
  uint32_t k = A->keys() & 0xFFu, k2;
  A->delay_us(20000);
  k2 = A->keys() & 0xFFu;
  if (k != k2 || k == *was) return 0;
  *was = k;
  return k == MM_KEY_UP ? 'U' : k == MM_KEY_DOWN ? 'D' : k == MM_KEY_MENU ? 'M' : k == MM_KEY_EXIT ? 'X' : 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  pm_t m;
  char t[64], *p;
  uint32_t was, t0;
  int r, k;
  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 8) return -3;
  pm_open(&m, ROWS, 4, set);
  if (m.at[1] >= 0) m.at[2] = m.was[2] = -1;  /* (an image that has both: the seconds row only) */
  draw(&m);
  was = api->keys() & 0xFFu;            /* the key that started it counts only once let go */
  t0 = api->ms();
  while (api->ms() - t0 < IDLE_MS) {
    if (api->poll()) break;             /* MENU held (the launcher) or the bench's stop */
    k = key(&was);
    if (k == 'X') break;
    if (k && pm_key(&m, k, set)) draw(&m);
    if (k) t0 = api->ms();
  }
  r = pm_save(&m, set);
  p = mm_put(t, "settings lock=");
  p = mm_int(p, PM_LOCK_S[m.at[0] < 0 ? 0 : m.at[0]]);
  p = mm_put(p, " saver=");
  p = mm_int(p, m.at[1] >= 0 ? PM_SAVER_10S[m.at[1]] * 10 : PM_SAVER_MIN[m.at[2] < 0 ? 0 : m.at[2]]);
  if (m.at[3] >= 0) p = mm_int(mm_put(p, " tot="), PM_TOT_S[m.at[3]]);
  mm_put(p, r == 0 ? " unchanged" : r < 0 ? " save refused" : " saved");
  api->say(t);
  {
    static const char *l[4] = {"SETTINGS", "", "", ""};
    l[2] = r == 0 ? "UNCHANGED" : r < 0 ? "NOT SAVED" : "SAVED";
    api->lines(l, 4);
  }
  api->delay_us(600000);
  return r;
}
