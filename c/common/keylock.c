/* keylock.c: the global keypad lock's state machine (keylock.h, docs/keylock.md).
 * SPDX-License-Identifier: MIT */
#include "keylock.h"

void keylock_init(keylock_t *k, uint32_t hold_ms) {
  if (hold_ms == 0 || hold_ms > 60000u)
    hold_ms = KEYLOCK_HOLD_MS;
  k->t0 = 0;
  k->seen = 0;
  k->auto_ms = 0;
  k->hold_ms = (uint16_t)hold_ms;
  k->locked = 0;
  k->timing = 0;
  k->eat = 0;
}

void keylock_set(keylock_t *k, int locked) {
  k->locked = locked ? 1 : 0;
  k->timing = 0;
}

void keylock_auto(keylock_t *k, uint32_t now_ms, uint32_t ms) {
  k->auto_ms = ms;
  k->seen = now_ms;
}

unsigned keylock_poll(keylock_t *k, uint32_t now_ms, int lock_down, int other_down) {
  unsigned r = 0;
  if (!lock_down && !other_down)
    k->eat = 0;                         /* every key up: the next press counts again */
  if (lock_down && !other_down && !k->eat) {
    if (!k->timing) {
      k->timing = 1;
      k->t0 = now_ms;
    } else if ((uint32_t)(now_ms - k->t0) >= k->hold_ms) {
      k->locked ^= 1u;
      k->timing = 0;
      k->eat = 1;
      r |= KEYLOCK_FLIP;
    }
  } else {
    k->timing = 0;                      /* let go, or a chord: start over */
  }
  if (lock_down || other_down)
    k->seen = now_ms;
  else if (k->auto_ms && !k->locked && (uint32_t)(now_ms - k->seen) >= k->auto_ms) {
    k->locked = 1;                      /* the auto-lock: no key for auto_ms */
    r |= KEYLOCK_FLIP | KEYLOCK_AUTO;
  }
  if (k->locked)
    r |= KEYLOCK_LOCKED;
  if (k->locked || k->eat)
    r |= KEYLOCK_DROP;
  return r;
}
