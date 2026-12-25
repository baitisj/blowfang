/* prefs_menu.h: the SETTINGS app's menu, one core for every radio (Jeff 2026-12-19: the K6's
 * Preferences and the Mini's display settings as one thing; c/common/prefs.h has the ids). Each
 * radio's SETTINGS module (c/k6/mod/settings.c, radios/uv5rmini/mod/settings.c) is a thin screen
 * around it: it lists its rows, passes the keys in and draws the lines this gives.
 *
 * A row is one preference with a short list of choices. The image's own setting(id, value, save)
 * call (the same on the K6 and the Mini) reads each row at the start: a row the image refuses
 * (-1: an older image, an id this radio doesn't keep) is left out. Keys, as k6ui.h names them:
 *   'M'  the next row
 *   'U'  the next choice of the chosen row (from the last back to the first), set at once
 *   'D'  the one before
 * pm_save stores them at the end, once, if anything changed (one store writes the radio's whole
 * record on both radios).
 *
 * Header only, no statics, no library: it builds into a position-independent RAM module.
 * SPDX-License-Identifier: MIT */
#ifndef PREFS_MENU_H
#define PREFS_MENU_H
#include <stdint.h>
#include "prefs.h"

#define PM_ROWS 4                  /* rows a menu holds at most */

typedef int (*pm_set_fn)(int id, int value, int save);

typedef struct pm_row {
  uint8_t id;                      /* PREF_* */
  uint8_t n;                       /* choices */
  const uint8_t *vals;             /* the values setting() takes, in order */
  const uint8_t *show;             /* the numbers shown for them (0 shows zero), or 0: vals */
  const char *label;               /* "AUTO LOCK" */
  const char *unit;                /* " S", " MIN" */
  const char *zero;                /* what a shown 0 reads: "OFF", "ALWAYS ON" */
  const char *const *text;         /* or each choice's own text ("5 MIN"), or 0: as above
                                      (a pointer table: not in a K6 module, -fropi) */
} pm_row_t;

typedef struct pm {
  const pm_row_t *rows;
  int8_t at[PM_ROWS];              /* each row's choice, -1 for a row the image refused */
  int8_t was[PM_ROWS];             /* as read at the start */
  uint8_t n;                       /* rows */
  uint8_t row;                     /* the chosen row */
} pm_t;

/* the shared choices */
static const uint8_t PM_LOCK_S[6] = {0, 5, 10, 15, 30, 60};
static const uint8_t PM_SAVER_MIN[7] = {0, 1, 2, 5, 10, 30, 60};
/* the Mini's screensaver, tens of seconds, in Jeff's order (2026-12-19): 10 S .. 10 MIN, then
   ALWAYS ON (no saver) */
static const uint8_t PM_SAVER_10S[7] = {1, 2, 3, 6, 30, 60, 0};

/* the transmit timeout, PREF_TOT_UNIT_S each, and the seconds shown */
static const uint8_t PM_TOT[6] = {
  1,
  2,
  3,
  4,
  6,
  8,
};
static const uint8_t PM_TOT_S[6] = {
  15,
  30,
  45,
  60,
  90,
  120,
};

/* the choice that is v; else the first at or above it (the last when v is above them all) */
static inline int pm_find(const pm_row_t *r, int v)
{
  int i = 0;
  while (i < r->n && r->vals[i] != v)
    i++;
  if (i < r->n)
    return i;
  i = 0;
  while (i < r->n - 1 && r->vals[i] < v)
    i++;
  return i;
}

/* reads every row through set; the first row shown is chosen. The number of rows shown */
static inline int pm_open(pm_t *m, const pm_row_t *rows, int n, pm_set_fn set)
{
  int i, shown = 0;
  m->rows = rows;
  m->n = (uint8_t)(n > PM_ROWS ? PM_ROWS : n);
  m->row = 0xFF;
  for (i = 0; i < m->n; i++) {
    int v = set(rows[i].id, -1, 0);
    m->at[i] = m->was[i] = (int8_t)(v < 0 ? -1 : pm_find(&rows[i], v));
    if (v >= 0) {
      if (m->row == 0xFF)
        m->row = (uint8_t)i;
      shown++;
    }
  }
  if (m->row == 0xFF)
    m->row = 0;
  return shown;
}

/* one key: 1 when something changed (draw again), else 0 */
static inline int pm_key(pm_t *m, int k, pm_set_fn set)
{
  const pm_row_t *r = &m->rows[m->row];
  int i = m->row, a = m->at[i];
  if (k == 'M') {
    do
      i = i + 1 == m->n ? 0 : i + 1;
    while (m->at[i] < 0 && i != m->row);
    if (i == m->row)
      return 0;
    m->row = (uint8_t)i;
    return 1;
  }
  if ((k != 'U' && k != 'D') || a < 0)
    return 0;
  a = k == 'U' ? (a + 1 == r->n ? 0 : a + 1) : (a == 0 ? r->n - 1 : a - 1);
  m->at[i] = (int8_t)a;
  set(r->id, r->vals[a], 0);       /* at once: it can be tried before it is kept */
  return 1;
}

/* 1 when a row differs from the start */
static inline int pm_changed(const pm_t *m)
{
  int i;
  for (i = 0; i < m->n; i++)
    if (m->at[i] != m->was[i])
      return 1;
  return 0;
}

/* stores everything once if anything changed: 0 unchanged, 1 stored, -1 refused */
static inline int pm_save(const pm_t *m, pm_set_fn set)
{
  int i;
  for (i = 0; i < m->n; i++)
    if (m->at[i] != m->was[i])
      return set(m->rows[i].id, m->rows[i].vals[m->at[i]], 1) < 0 ? -1 : 1;
  return 0;
}

/* the value row i shows now, the number (0 for zero) */
static inline int pm_shown(const pm_t *m, int i)
{
  const pm_row_t *r = &m->rows[i];
  return r->show ? r->show[m->at[i]] : r->vals[m->at[i]];
}

static inline char *pm_put(char *p, const char *s)
{
  while (*s)
    *p++ = *s++;
  return p;
}

/* row i's value as text, "OFF" or "10 S", then a 0; returns the end. No division (the K6's M0
 * has none): numbers are under 256 */
static inline char *pm_value(char *p, const pm_t *m, int i)
{
  const pm_row_t *r = &m->rows[i];
  int v = pm_shown(m, i), h = 0, t = 0;
  if (r->text) {
    p = pm_put(p, r->text[m->at[i]]);
  } else if (!v) {
    p = pm_put(p, r->zero);
  } else {
    /* (the empty asm keeps the compiler from turning the loops back into a division) */
    while (v >= 100) { v -= 100; h++; __asm__("" : "+r"(v)); }
    while (v >= 10) { v -= 10; t++; __asm__("" : "+r"(v)); }
    if (h) *p++ = (char)('0' + h);
    if (h || t) *p++ = (char)('0' + t);
    *p++ = (char)('0' + v);
    p = pm_put(p, r->unit);
  }
  *p = 0;
  return p;
}

#endif
