/* morsecw: morse.c for CW receive bench runs (Jeff, 2026-12-06): BFO on from the start (a plain
   keyed carrier on the pager's frequency decodes onto the tape and into the "rx" say line, with
   the receiver MR_TONE under it at the zero IF), receive only (MR_TX 0: the paddles are practice),
   and it ends by itself after MR_RUN_MS so a runner job gets its lines back. # still switches to
   MCW. SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 6
#define K6_MODULE_OPT z
#define K6_NAME "CW RX"
#define MR_CW 1
#define MR_TX 0
#define MR_RUN_MS 120000
#include "morse.c"
