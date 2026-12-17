/* doghang: bench test of the permanent watchdog (hal::dog, c/common/wdog.h, docs/watchdog.md;
   Jeff 2026-12-17). Receive only: it never keys up. Three hangs, by build flag:
     -D DOGHANG=1 (default) a greedy module: says "dog hang: clock spin", then spins on api->ms()
       and calls nothing else. The supervisor sees no base API call for 13 s and reboots the
       radio at once; the next boot says
         K6 WDOG last boot: module quiet 13xxx ms: rebooted
     -D DOGHANG=2 (doghang_dead.c) a dead loop: says "dog hang: dead spin", then spins calling nothing at all.
       Nothing services the supervisor, so the IWDG runs out (about 30 s: LSI / 256, reload
       4095) and the next boot's line is `K6 WDOG on csr=..... iwdg-reset`.
     -D DOGHANG=3 (doghang_polite.c) a polite module: says "dog hang: polite", then calls key_poll every 5 s for
       DOGHANG_S seconds (default 60) and returns 0. The watchdog must leave it alone: proof that
       a module calling the base API less often than the hardware period still runs.
   A HardFault at rest (dogfault.c) also ends in the IWDG's reset now, instead of the
   bootloader's `b .` freeze. On an image without the watchdog, modes 1 and 2 hang the radio
   until a power cycle. Upload it without ARQ. API level 4 (key_poll). SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#include "../k6_mod.h"

#ifndef DOGHANG
#define DOGHANG 1
#endif
#ifndef DOGHANG_S
#define DOGHANG_S 60
#endif

int k6_main(const k6_api_t *api) {
#if DOGHANG == 1
  api->say("dog hang: clock spin");
  for (;;) (void)api->ms();
#elif DOGHANG == 2
  uint32_t t = api->ticks();
  api->say("dog hang: dead spin");
  while (((api->ticks() - t) & 0xFFFF) < 2000) {}   /* 200 ms: the say line leaves first */
  for (;;) __asm volatile("nop");
#else
  uint32_t t0 = api->ms(), next = t0 + 5000u;
  api->say("dog hang: polite");
  while (api->ms() - t0 < DOGHANG_S * 1000u) {
    if ((int32_t)(api->ms() - next) >= 0) {
      next += 5000u;
      (void)api->key_poll();
    }
  }
  api->say("dog hang: polite done");
  return 0;
#endif
}
