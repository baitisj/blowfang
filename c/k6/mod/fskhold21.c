/* fskhold21: fskhold.c on a level-21 base, keyed with tx_hz on FH_HZ (145.750 MHz unless -D
   FH_HZ=N: 430-450 MHz or the 145.750 / 223.440 test channels), for the held-FSK table on 2 m and
   1.25 m (docs/k6-usbvfo.md). SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 21
#ifndef FH_HZ
#define FH_HZ 145750000u
#endif
#include "fskhold.c"
