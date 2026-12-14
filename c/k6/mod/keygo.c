/* keygo: a bench job's go button on the K6 (2026-11-20, Jeff: "'Arm' means to get ready to go,
   not 'go'"), on the shared armed-test helper since 2026-12-14 (c/common/arm.h,
   docs/armed-tests.md). A job uploads this, then waits for its go (the runner's `arm` step, or
   `wait` for "keygo go") before it sends anything else. It arms once the channel has been quiet
   1 s (an over-the-air upload's carrier gone), shows ARMED / PRESS ANY KEY / OR DTMF 1 with the
   backlight held on and the green LED flashing, and returns at the release of the first key
   press after that, or on DTMF "1" heard on the bench channel. A key held through the arming
   does not count: it must be let go and pressed again. It keys nothing, and writes only the tone
   detector's registers (put back).

   Lines: "ARM ready ..." and "keygo armed", then "ARM go via=key|dtmf s=N" and "keygo go" (or
   "ARM no via=timeout" and "keygo timeout"). Returns 1 on the go, -7 if no go within
   KEYGO_WAIT_MS. The screen needs level 6, the LED 7, the held backlight 10; below them only the
   lines say what happens. Level 4. -D KEYGO_CUE=1: the cue after the go ("ARM cue rc=N").
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 4
#endif
#define K6_MODULE_OPT s
#include "../k6_mod.h"
#define ARM_ON_READY(a) ((a)->api->say("keygo armed"))
#include "arm_k6.h"

#ifndef KEYGO_WAIT_MS
#define KEYGO_WAIT_MS 2400000u /* 40 minutes */
#endif
#ifndef KEYGO_DTMF
#define KEYGO_DTMF 1           /* the DTMF digit that is a go too; -1 none */
#endif
#ifndef KEYGO_CUE
#define KEYGO_CUE 0            /* 1: after the go, the cue (AG7EW in Morse on the K6's own frequency, its
                                  low power): the go of a job whose K6 runs with its cable out, which
                                  the job's `pluto cue` step hears */
#endif
#define KEYGO_CLEAR_DBM -90

int k6_main(const k6_api_t *api) {
  arm_t a;
  arm_cfg_t c;
  c.name = "KEYGO";
  c.wait_s = KEYGO_WAIT_MS / 1000u;
  c.hz = 0;
  c.dtmf = KEYGO_DTMF;
  c.clear_dbm = KEYGO_CLEAR_DBM;
  c.cue = KEYGO_CUE;
  c.cable_out = 0;
  arm_init(&a, api);
  if (arm_go(&a, &c) == ARM_NO) {
    api->say("keygo timeout");
    return -7;
  }
  api->say("keygo go");
  return 1;
}
