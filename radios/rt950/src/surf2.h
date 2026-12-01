/* surf2.h: SURF on the RT-950 Pro (radios/rt950/src/surf2.c).
   SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef SURF2_H
#define SURF2_H

#include <stdint.h>
#include "rt_api.h"

#define SURF2_NV 63             /* bins on screen: the middle (the listening frequency) and 31 each side */

/* bin flags (none yet: the two-chip guard's are gone) */

/* one frame's state, for a simulator or a test (sim/rt950_sim.c prints it); SURF draws the
   screen itself through the api's level 3 calls */
struct rt_view {
  const char *band;             /* "70cm" */
  const char *mode;             /* "FM", "DSB", "AM" */
  const char *msg;              /* a key's note ("no peak", "gain -12 dB"), or 0 */
  const char *tune;             /* TUNE's typing with its cursor ("446.5_"), or 0 when not typing */
  uint32_t step;                /* channel step, Hz */
  uint32_t cen;                 /* the listening frequency, Hz */
  uint8_t chip;                 /* the chip receiving it: 0 below 300 MHz, 1 from there up */
  uint32_t span;                /* the last bin's distance from the middle, Hz */
  char span_txt[8];             /* it as the K6's axis labels it: "100k", "2.5M" */
  uint32_t sweep_hz;            /* the last frequency read */
  uint32_t sweeps;
  uint32_t fpass;               /* fast passes over the peaks between full sweeps */
  uint32_t cols;                /* history strip columns */
  uint32_t wake_hz;             /* where the CW wake looks (0: nowhere) */
  uint8_t wseen;                /* a wake was heard */
  int dbm;                      /* the middle's level, dBm */
  int floor_dbm;                /* the settled floor, dBm */
  int gain_db;                  /* fixed gain in dB, or 1 for the AGC */
  uint8_t audio;                /* the speaker is open */
  uint8_t mon;
  uint8_t hold;
  uint8_t ptt;                  /* transmitting: everything stopped and muted */
  uint8_t floor_q;              /* the bars' floor, dBm + 174 */
  uint32_t hz[SURF2_NV];        /* each bin's frequency, 0 outside the band */
  uint8_t lvl[SURF2_NV];        /* each bin's bar, dBm + 174 on the quick scale, 0 unknown */
  uint8_t caret[SURF2_NV];      /* the highest caret over a bin, x 1/8 px (152 the top), 0 none */
  uint8_t flags[SURF2_NV];      /* (0) */
};

/* Runs until EXIT ('X'), starting on hz (the radio's VFO). ram is the work space (at least
   surf2_ram() bytes; more holds more remembered peaks, up to 128). Returns the whole sweeps done,
   or -4 if ram is too small. Receive only: SURF never transmits. Key 'P' / 'p' (the glue's PTT
   down / up) mute and stop everything until PTT is released. */
int surf2_run(const rt_api_t *api, void *ram, uint32_t room, uint32_t hz);

/* a sweep read's wait after its tune, us (3000; the glue's cable poke "s<ms>" sets it) */
extern uint32_t surf2_settle_us;
uint32_t surf2_ram(void);

#endif
