/* armgo.c: the Mini's go button for a bench job (docs/armed-tests.md), the K6's keygo on this
 * radio, and the hands-free check of the armed-test helper (c/common/arm.h, mod/arm_mini.h).
 *
 * It arms on the bench channel (ARMGO_HZ, 440.850), shows ARMED / PRESS UP / OR DTMF 1 with the
 * backlight flashing and waits up to ARMGO_WAIT_S for the go: UP pressed and let go, or DTMF "1"
 * from the bench's Pluto. Then, with -D ARMGO_CUE=1 (--level 3), the cue: AG7EW in Morse on the
 * bench channel at pa 1, as a test run with the cable out sends it. With -D ARMGO_ASK=1 it then
 * asks for a second UP (PLUG CABLE / THEN) as a test with the cable out does at its end.
 *
 * Lines: "ARM ready ...", "ARM go via=key|dtmf s=N", "ARM cue rc=N", "ARM ask ...", "ARM asked
 * s=N" or "ARM no via=...", then "armgo end rc=N". Returns 1 a key, 2 DTMF, 0 no go (nothing
 * sent). A job runs it with `mini.system` "ask": "mod" in the background and an `arm` step after.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "arm_mini.h"

#ifndef ARMGO_HZ
#define ARMGO_HZ 440850000u
#endif
#ifndef ARMGO_WAIT_S
#define ARMGO_WAIT_S 1800u
#endif
#ifndef ARMGO_DTMF
#define ARMGO_DTMF 1
#endif
#ifndef ARMGO_CUE
#define ARMGO_CUE 0
#endif
#ifndef ARMGO_CABLE
#define ARMGO_CABLE 0                    /* 1: the screen asks for the cable out first */
#endif
#ifndef ARMGO_ASK
#define ARMGO_ASK 0
#endif
#if ARMGO_CUE && MM_NEED_LEVEL < 3
#error "ARMGO_CUE needs --level 3 (the cue uses tx_on)"
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  arm_t a;
  arm_cfg_t c;
  char t[32];
  int rc;
  (void)ram;
  (void)ram_len;
  c.name = "ARMGO";
  c.wait_s = ARMGO_WAIT_S;
  c.hz = ARMGO_HZ;
  c.dtmf = ARMGO_DTMF;
  c.clear_dbm = 0;
  c.cue = ARMGO_CUE;
  c.cable_out = ARMGO_CABLE;
  arm_init(&a, api);
  rc = arm_go(&a, &c);
  if (ARMGO_ASK && rc != ARM_NO && !arm_ask(&a, &c, "PLUG CABLE", "THEN")) rc = ARM_NO;
  mm_int(mm_put(t, "armgo end rc="), rc);
  api->say(t);
  return rc;
}
