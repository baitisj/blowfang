/* doghang.c: bench test of the Mini's permanent watchdog (image 13 on: system/tick.c dog_*,
 * c/common/wdog.h, docs/watchdog.md; Jeff 2026-12-17). Receive only: it never keys up.
 *   -D DOGHANG=1 (default) a greedy module: says "dog hang: clock spin", then spins on api->ms()
 *     and calls nothing else. ms() keeps the supervisor looking but is no check-in, so after
 *     13 s the image says "BFSY 13 wdog late mod 13xxx" and resets itself; the module's record
 *     makes the next boot say "mod hung" and its serial (mini.system "expect": "hung").
 *   -D DOGHANG=3 a polite module: says "dog hang: polite", then checks in through api->poll()
 *     every 5 s (longer than the hardware's 4 s) for DOGHANG_S seconds (default 30) and returns
 *     0x600D. The watchdog must leave it alone ("expect": "end").
 * The dead loop (calls nothing at all; the hardware's 4 s ends it) is mod/hang.c.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef DOGHANG
#define DOGHANG 1
#endif
#ifndef DOGHANG_S
#define DOGHANG_S 30
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  (void)ram, (void)ram_len;
#if DOGHANG == 1
  static const char *const text[4] = {"RAM MODULE", "DOG HANG", "CLOCK SPIN", "WAIT 13 S"};
  api->lines(text, 4);
  api->say("dog hang: clock spin");
  for (;;) (void)api->ms();
#else
  static const char *const text[4] = {"RAM MODULE", "DOG HANG", "POLITE", "5 S CHECKS"};
  uint32_t t0, next;

  api->lines(text, 4);
  api->say("dog hang: polite");
  t0 = api->ms();
  next = t0 + 5000u;
  while (api->ms() - t0 < DOGHANG_S * 1000u) {
    if ((int32_t)(api->ms() - next) >= 0) {
      next += 5000u;
      if (api->poll())
        return 1;
    }
  }
  api->say("dog hang: polite done");
  return 0x600D;
#endif
}
