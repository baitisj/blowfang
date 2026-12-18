/* wdog_host: c/common/wdog.c on a PC, against a scripted radio (tests/test_k6_wdog.py).
 *
 *   wdog_host BASE_MS MOD_MS BUSY_MS STEP_MS SCRIPT
 *
 * SCRIPT is one character a STEP_MS step; after each one the step's time passes and
 * wdog_service runs once:
 *   '.' nothing checks in       's' a check-in (wdog_seen)
 *   'M' a module starts         'B' the base takes over again
 *   'u' a base operation starts (wdog_busy, BUSY_MS)   'U' the latest one ends
 * It prints "MS RESULT" whenever wdog_service's result changes, then "end LATE LATE_MS".
 * The clock starts at 0xFFFFF000 so every script crosses the 32-bit wrap.
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include "wdog.h"

int main(int argc, char **argv) {
  if (argc != 6) {
    fprintf(stderr, "usage: wdog_host BASE_MS MOD_MS BUSY_MS STEP_MS SCRIPT\n");
    return 2;
  }
  uint32_t t = 0xFFFFF000u, ms = 0;
  uint32_t busy_ms = (uint32_t)strtoul(argv[3], 0, 10), step = (uint32_t)strtoul(argv[4], 0, 10);
  uint32_t tokens[16];
  int nt = 0;
  wdog_t w;
  wdog_init(&w, t, (uint32_t)strtoul(argv[1], 0, 10), (uint32_t)strtoul(argv[2], 0, 10));
  unsigned last = 0xFFu;
  for (const char *p = argv[5]; *p; p++) {
    switch (*p) {
    case 's': wdog_seen(&w); break;
    case 'M': wdog_who(&w, t, WDOG_MOD); break;
    case 'B': wdog_who(&w, t, WDOG_BASE); break;
    case 'u':
      if (nt < 16) tokens[nt++] = wdog_busy(&w, t, busy_ms);
      break;
    case 'U':
      if (nt > 0) wdog_busy_end(&w, t, tokens[--nt]);
      break;
    default: break;
    }
    t += step;
    ms += step;
    unsigned r = wdog_service(&w, t);
    if (r != last) printf("%u %u\n", (unsigned)ms, r);
    last = r;
  }
  printf("end %u %u\n", (unsigned)w.late, (unsigned)w.late_ms);
  return 0;
}
