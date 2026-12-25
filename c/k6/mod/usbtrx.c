/* usbtrx: the USB VFO with its transmit half (c/k6/mod/usbvfo.c, c/k6/mod/usbtx.h;
   docs/k6-usbvfo.md), for a level-21 base: PTT sends upper sideband from the mic at the dial,
   at the radio's low power, on 144-148, 222-225 and 430-450 MHz (Jeff's choice, 2026-12-25), with
   AG7EW in CW at the end of each over. On an older base the loader refuses it: use usbvfo.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 21
#define K6_MODULE_OPT z
#define K6_NAME "USB TRX"
#define UV_TX 1
#include "usbvfo.c"
