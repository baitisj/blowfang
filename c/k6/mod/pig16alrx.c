/* pig16alrx: pig16rx.c built for PigAlarm's K6: the 16-FSK receiver that runs the alarm kept in
   library slot PIG_ALARM_SLOT (named PIGALARM, installed unpacked) on each good packet, inside its
   own RAM, then listens again (pig16hook.h). Built at -Oz to leave the alarm the most room: the
   receiver's code is about 6.9 KB here, so the alarm's code and work space share about 9.7 KB
   of the 16,688-byte block. -D PIG_ALARM_SLOT=n picks the slot (default 25: PigAlarm's own
   slot in tools/k6_release_modules.txt).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#define K6_MODULE_OPT z
#ifndef PIG_ALARM_SLOT
#define PIG_ALARM_SLOT 25
#endif
#ifndef K6_NAME
#define K6_NAME "PIG ALARM RX"
#endif
#include "pig16rx.c"
