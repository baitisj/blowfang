/* settings.c: the Mini's SETTINGS app (image 14, module level 8). Jeff 2026-12-19: the Mini
 * needs a preferences module too, the same as the K6's. The menu is the shared core
 * (c/common/prefs_menu.h, the K6's c/k6/mod/settings.c uses it too); this file is only the
 * Mini's screen, its four lines of ten characters:
 *
 *     AUTO LOCK          the chosen row
 *     10 S               its value: UP / DOWN change it at once
 *     MENU NEXT          the next row (SAVER: minutes with no key before the SAVER app starts)
 *     EXIT SAVE          stores both, if anything changed, and returns
 *
 * Holding * 3 s still toggles the keypad lock whatever AUTO LOCK says; OFF only stops it coming
 * back by itself. Two minutes with no key, MENU held a second (the launcher) or the bench's stop
 * (BFMX) save and return the same way.
 *
 * Line: "settings lock=S saver=M saved|unchanged|save refused". Returns 1 saved, 0 unchanged,
 * -1 refused by the image, -3 an image before level 8 (its loader refuses this module first).
 * Stored in the launcher as SETTINGS; built with --level 8.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../../../c/common/prefs_menu.h"

#define IDLE_MS 120000u

static const mm_api_t *A;               /* for set(): the image's own call */
static int set(int id, int value, int save) { return A->setting(id, value, save); }

static const pm_row_t ROWS[2] = {
  {PREF_LOCK, 6, PM_LOCK_S, 0, "AUTO LOCK", " S", "OFF"},
  {PREF_SAVER, 7, PM_SAVER_MIN, 0, "SAVER", " MIN", "OFF"},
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
  pm_open(&m, ROWS, 2, set);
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
  p = mm_int(p, PM_SAVER_MIN[m.at[1] < 0 ? 0 : m.at[1]]);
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
