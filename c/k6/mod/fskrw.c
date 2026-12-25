/* fskrw: fskhold.c's over with REG_70 held in other ways instead of the staircase (written once,
   rewritten back to back, every 250 us and 1 ms, two gains alternating, the bit clock at 5 baud),
   to find why the USB transmitter's tones landed at about 0.48 of the held-FSK table's offsets
   (docs/k6-usbvfo.md). Level 4, on the pager's frequency (440.850 on the bench).
   SPDX-License-Identifier: MIT */
#define FH_RW 1
#include "fskhold.c"
