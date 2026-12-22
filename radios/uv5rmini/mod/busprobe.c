/* busprobe.c: how fast the BK4829 takes writes (mod/bus_fast.h), with no flash and nothing keyed.
 * For each wait a half bit, at 48 MHz and then at BP_MHZ: BP_N words written fast to 0x38 and read
 * back the image's way, and what one write costs over BP_T of them.
 *   bp mhz=M image us=U                    the image's own write, for comparison
 *   bp mhz=M wait=W us10=T bad=B/N         T tenths of a microsecond a write
 *   bp end
 *   -D BP_MHZ=120 (48: that clock alone, for the simulator)  -D BP_N=256  -D BP_T=512
 * Build: tools/mini_mod.py build ../mod/busprobe.c --level 6 -o busprobe.m5u
 * SPDX-License-Identifier: MIT */
#include "bus_fast.h"
#include "cpu_clk.h"

#ifndef BP_MHZ
#define BP_MHZ 120u
#endif
#ifndef BP_T
#define BP_T 512u
#endif
#ifndef BP_N
#define BP_N 256u
#endif

static char ln[80];

static int one_clock(const mm_api_t *api, uint32_t mhz) {
  static const uint8_t waits[] = {
    120,
    60,
    30,
    20,
    12,
    8,
    4,
    2,
    1,
    0,
  };
  uint32_t i, k, t, keep = api->fd_read(0x38);
  char *p;

  t = api->ticks();
  for (i = 0; i < 100u; i++) api->fd_write(0x38, (uint16_t)keep);
  t = api->ticks() - t;
  p = mm_put(ln, "bp mhz=");
  p = mm_int(p, (int32_t)mhz);
  p = mm_put(p, " image us=");
  mm_int(p, (int32_t)t);
  api->say(ln);
  for (k = 0; k < sizeof waits; k++) {
    uint32_t bad = bf_bad(api, waits[k], BP_N);
    t = api->ticks();
    for (i = 0; i < BP_T; i++) bf_write(0x38u, keep, waits[k]);
    t = api->ticks() - t;
    p = mm_put(ln, "bp mhz=");
    p = mm_int(p, (int32_t)mhz);
    p = mm_put(p, " wait=");
    p = mm_int(p, waits[k]);
    p = mm_put(p, " us10=");
    p = mm_int(p, (int32_t)(t * 1000u / BP_T));
    p = mm_put(p, " bad=");
    p = mm_int(p, (int32_t)bad);
    p = mm_put(p, "/");
    mm_int(p, (int32_t)BP_N);
    api->say(ln);
    if (api->poll()) return -1;
  }
  api->fd_write(0x38, (uint16_t)keep);
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  int rc;

  (void)ram;
  (void)ram_len;
  rc = one_clock(api, 48u);
  if (!rc && BP_MHZ != 48u) {
    if (cpu_clk_set(api, BP_MHZ) == (int)BP_MHZ) rc = one_clock(api, BP_MHZ);
    else api->say("bp cpu refused");
    cpu_clk_restore(api);
  }
  api->say("bp end");
  return rc;
}
