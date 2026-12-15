/* aprslad_o2m: aprslad_o (each packet tuned to its opening flags' offset, DF_OFFT) on 145.750 MHz,
   the output of Jeff's crossband repeater (input 440.850 + 100 Hz CTCSS): does Bell 202 AFSK
   survive the repeater's audio path, and how far off is its transmitter? PigAlarm stage 2
   (pigalarm docs/RADIO_RELAY.md). Receive only. SPDX-License-Identifier: MIT */
#define K6_MODULE_OPT z
#define APRS_FSK
#define FSK_PLAIN
#define APRS_HZ 145750000u
#ifndef RUN_MS
#define RUN_MS 400000u
#endif
#define DF_SET "offt2m"
#define DF_OFFT 1
#include "aprsclk.c"
