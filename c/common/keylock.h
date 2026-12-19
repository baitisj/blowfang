/* keylock.h: the global keypad lock every blowfang base image carries (Jeff 2026-12-15: "in our
 * base firmware, let's make a global unlock by holding the asterisk button for three seconds,
 * and we can plan a per-model change to this default"). docs/keylock.md has the per-model plan.
 *
 * One gesture, everywhere: hold the lock key (* by default) on its own for KEYLOCK_HOLD_MS and
 * the keypad locks; hold it again and it unlocks. The gesture works on every screen of the base
 * image and inside a running RAM module, so a module that never reads * still can't trap the
 * radio. While locked the radio drops every key but the ones its adapter lets through (PTT,
 * which is no keypad key on any of our radios, always works), and a module's key checks read
 * "no key". The keys of the gesture itself never reach the screen under it either: from the
 * moment the lock flips until every key is up, everything is dropped.
 *
 * The state machine is portable C with no clock or keypad of its own: the radio's base image
 * calls keylock_poll() from its keypad scan with the time and two facts, "the lock key is down"
 * and "some other key is down", and acts on the bits it returns. A radio's adapter chooses:
 *   - which key is the lock key and how long it is held (keylock_init's hold_ms: the per-model
 *     hook; KEYLOCK_HOLD_MS is the default every radio starts from),
 *   - which keys pass while locked (side keys, a knob, the power switch),
 *   - how it shows the lock (a beep, a note, an icon).
 * The auto-lock (keylock_auto, off until a radio sets it) locks again after a time with no key.
 * No statics, no function pointers: one keylock_t lives in the base image's RAM.
 * SPDX-License-Identifier: MIT */
#ifndef KEYLOCK_H
#define KEYLOCK_H
#include <stdint.h>

#ifndef KEYLOCK_HOLD_MS
#define KEYLOCK_HOLD_MS 3000u           /* the default hold to lock or unlock (Jeff 2026-12-15) */
#endif

typedef struct keylock {
  uint32_t t0;                          /* when the lock key went down on its own */
  uint32_t seen;                        /* auto-lock: the last time any key was down */
  uint32_t auto_ms;                     /* auto-lock: lock after this long with no key, 0 never */
  uint16_t hold_ms;                     /* this radio's hold time */
  uint8_t locked;                       /* 1 while the keypad is locked */
  uint8_t timing;                       /* 1 while the lock key is down on its own */
  uint8_t eat;                          /* 1 from a flip until every key is up */
} keylock_t;

/* keylock_poll's bits */
#define KEYLOCK_LOCKED 1u               /* the keypad is locked now */
#define KEYLOCK_DROP 2u                 /* drop this scan's key events (locked, or a flip's keys still down) */
#define KEYLOCK_FLIP 4u                 /* the lock flipped on this call: beep, show it */
#define KEYLOCK_AUTO 8u                 /* with FLIP: the auto-lock locked it (no key for auto_ms) */

/* hold_ms 0 takes KEYLOCK_HOLD_MS. Starts unlocked */
void keylock_init(keylock_t *k, uint32_t hold_ms);

/* now_ms: any free-running millisecond count (it may wrap). lock_down: the lock key is held.
 * other_down: any other keypad key is held (a chord never locks: the gesture is the lock key
 * alone). Call it on every keypad scan, also while nothing is held */
unsigned keylock_poll(keylock_t *k, uint32_t now_ms, int lock_down, int other_down);

/* The auto-lock (Jeff 2026-12-18, PigAlarm road test: "the device should automatically lock
 * the keypad again ten seconds later"; 2026-12-19: on/off and the seconds are a setting, and
 * "regardless of the Key Lock settings, holding * should always toggle the Key Lock"). While
 * unlocked, ms with no key down locks the keypad (KEYLOCK_FLIP | KEYLOCK_AUTO). ms 0 turns it
 * off; the hold gesture works the same either way. The idle time counts from now_ms */
void keylock_auto(keylock_t *k, uint32_t now_ms, uint32_t ms);

/* for a radio's own bookkeeping (a saved setting, a screen icon) */
static inline int keylock_locked(const keylock_t *k) { return k->locked; }
void keylock_set(keylock_t *k, int locked);

#endif
