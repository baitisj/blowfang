/* prefs.h: the preferences every blowfang base image may keep, one table for all radios (Jeff
 * 2026-12-19: the K6's Preferences and the Mini's display settings should be one thing). A
 * radio's base image stores the values its own way (the K6 in Aura's settings record, the Mini
 * in a sector of its settings flash) and gives them to modules through one call,
 * setting(id, value, save): value -1 reads, 0 or more sets (for this power-on), save 1 also
 * stores it; the value now, or -1 for an id the radio doesn't keep or a value out of range.
 * The SETTINGS app (c/common/prefs_menu.h) draws its rows from this table.
 * Header only, no statics: each user takes what it needs.
 * SPDX-License-Identifier: MIT */
#ifndef PREFS_H
#define PREFS_H
#include <stdint.h>

/* ids: the K6's KM_SET_* are the same numbers (c/k6/k6_mod.h) */
#define PREF_LIGHT 0u              /* K6: the backlight's idle time, code 0-7 (0 always on) */
#define PREF_LOCK 1u               /* the keypad's auto-lock: seconds with no key, 0 off */
#define PREF_SAVER 2u              /* the screensaver: minutes with no key before it starts, 0 off */
#define PREF_SAVER_10S 3u          /* the Mini (image 15): tens of seconds with no key before the
                                      screensaver starts, 0 never (Jeff 2026-12-19: 10 S .. 10 MIN) */
#define PREF_TOT 4u                /* the transmit timeout: the longest one key-up may last, in
                                      PREF_TOT_UNIT_S (Jeff 2026-12-24); never off */
#define PREF_IDS 5u

#define PREF_LOCK_DEFAULT 10u      /* Jeff 2026-12-18: lock again ten seconds later */
#define PREF_LOCK_MAX 120u         /* and nothing from 1 to 4 s: a lock that fast traps the hand */
#define PREF_SAVER_DEFAULT 10u     /* the bench runner's idle start (mini-saver: 10 min) */
#define PREF_SAVER_MAX 60u
#define PREF_SAVER_10S_DEFAULT 3u  /* 30 s */
#define PREF_SAVER_10S_MAX 60u     /* 10 min */
#define PREF_TOT_UNIT_S 15u        /* Aura's own unit (the K6's settings record, tot_level) */
#define PREF_TOT_MAX 8u            /* 2 min: the K6's WSPR frame is 110.6 s */
#define PREF_TOT_DEFAULT 2u        /* 30 s (the K6 keeps Aura's 8: 2 min, as its modules had) */

/* 1 when value is one id can hold */
static inline int pref_ok(uint32_t id, uint32_t value)
{
  if (id == PREF_LOCK)
    return value == 0u || (value >= 5u && value <= PREF_LOCK_MAX);
  if (id == PREF_SAVER)
    return value <= PREF_SAVER_MAX;
  if (id == PREF_LIGHT)
    return value <= 7u;
  if (id == PREF_SAVER_10S)
    return value <= PREF_SAVER_10S_MAX;
  if (id == PREF_TOT)
    return value >= 1u && value <= PREF_TOT_MAX;
  return 0;
}

#endif
