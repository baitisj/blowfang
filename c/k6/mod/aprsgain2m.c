/* aprsgain2m: aprsdfsk (the plain FSK receiver as a sampler, Bell 202) on 145.750 MHz with the
   receiver's gain frozen at -D DF_GAIN (REG_13: LNA short [9:8], LNA [7:5], mixer [4:3], PGA
   [2:0]; 0 leaves the AGC): Jeff's crossband repeater (input 440.850 + 100 Hz CTCSS) reaches the
   K6 at about -2 dBm, so is the K6 overloaded? PigAlarm stage 2 (pigalarm docs/RADIO_RELAY.md).
   Receive only. SPDX-License-Identifier: MIT */
#define K6_MODULE_OPT z
#define APRS_FSK
#define FSK_PLAIN
#ifndef APRS_HZ
#define APRS_HZ 145750000u              /* -D APRS_HZ=440850000: the Mini direct, no repeater */
#endif
#ifndef RUN_MS
#define RUN_MS 400000u
#endif
#define DF_SET "gain2m"
#include "aprsclk.c"
