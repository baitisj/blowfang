/* ft8wf for the receive-only FT8 sensitivity sweep (docs/k6-ft8-wspr.md "FT8 sweep"): the same
   module, run 20 minutes instead of 3, with a status line (and its RSSI) every 5 s instead of
   15, so that most of the Pluto's 15 s frames get a meter reading. The Pluto sends the frames
   (tools/pluto_bench.py ft8). SPDX-License-Identifier: MIT */
#define K6_MODULE_OPT z
#define FT8_SECONDS 1200
#define FT8_STAT 125
#include "ft8wf.c"
