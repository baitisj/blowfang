/* keylock_host: c/common/keylock.c on a PC, against a scripted keypad (tests/test_k6_keylock.py).
 *
 *   keylock_host HOLD_MS STEP_MS SCRIPT [AUTO_MS]
 *
 * SCRIPT is one character a STEP_MS step: '.' nothing held, '*' the lock key alone, 'k' another
 * key alone, 'c' the lock key with another (a chord). At each step it calls keylock_poll and
 * prints one line "MS BITS" whenever the returned bits change, then "end LOCKED" (keylock_locked).
 * AUTO_MS turns the auto-lock on (keylock_auto at the start).
 * The clock starts at 0xFFFFF000 so every script crosses the 32-bit wrap.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include "keylock.h"

int main(int argc, char **argv) {
  if (argc != 4 && argc != 5) {
    fprintf(stderr, "usage: keylock_host HOLD_MS STEP_MS SCRIPT [AUTO_MS]\n");
    return 2;
  }
  keylock_t k;
  keylock_init(&k, (uint32_t)strtoul(argv[1], 0, 10));
  uint32_t step = (uint32_t)strtoul(argv[2], 0, 10), t = 0xFFFFF000u, ms = 0;
  unsigned last = 0xFFu;
  if (argc == 5)
    keylock_auto(&k, t, (uint32_t)strtoul(argv[4], 0, 10));
  for (const char *p = argv[3]; *p; p++, t += step, ms += step) {
    int lock = *p == '*' || *p == 'c', other = *p == 'k' || *p == 'c';
    unsigned r = keylock_poll(&k, t, lock, other);
    if (r != last)
      printf("%u %u\n", (unsigned)ms, r);
    last = r;
  }
  printf("end %d\n", keylock_locked(&k));
  return 0;
}
