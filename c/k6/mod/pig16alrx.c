/* pig16alrx: pig16rx.c built for PigAlarm's K6: the 16-FSK receiver that runs the alarm kept in
   library slot PIG_ALARM_SLOT (named PIGALARM, installed unpacked) on each good packet, inside its
   own RAM, then listens again (pig16hook.h). Built at -Oz to leave the alarm the most room: the
   receiver's code is about 7.5 KB here, and pr_t (about 9 KB) must fit the rest of the
   16,688-byte block; the alarm's code and work space share that same RAM while it runs. -D PIG_ALARM_SLOT=n picks the slot (default 25: PigAlarm's own
   slot in tools/k6_release_modules.txt).
   PIG_CFG 1 (Jeff 2026-12-22, for the release: "Move to settings first"): the frequency it listens
   on is the owner's, from the pigcfg_t block the installer writes into this module (c/common/
   pigcfg.h, modem/pigcfg.py); unset, 145.750 MHz as before.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#define K6_MODULE_OPT z
#ifndef PIG_ALARM_SLOT
#define PIG_ALARM_SLOT 25
#endif
#ifndef K6_NAME
#define K6_NAME "PIG ALARM RX"
#endif
#ifndef PIG_DT_SAY
#define PIG_DT_SAY 0        /* no "pig16 dt" lines: 276 B of code, without which pr_t didn't fit the
                               scratch once the hook had ticks and the copy hold (PigAlarm's pigv2-1,
                               2026-12-18: -8 at the start) */
#endif
#ifndef PIG_CFG
#define PIG_CFG 1
#endif
#include "pig16rx.c"
