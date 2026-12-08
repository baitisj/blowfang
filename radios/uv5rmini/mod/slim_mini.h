/* slim_mini.h: how the Mini builds the slim sotto 1200 encoder (c/fixed/sotto_fx_slim.c).
 * Include it before sotto_fx_slim.c, in the module and in its PC twin alike.
 *
 * SLIM_SUBH: a Bluetooth headset passes little below 300 Hz, so a low voice loses its first
 * harmonics and its first formant (350-450 Hz) won the pitch search: men came out at three to
 * five times their pitch. The check costs the Mini about half the encoder's time again (it runs
 * at about a quarter of real time at 96 MHz); the K6 builds without it. Numbers:
 * sotto docs/sotto-slim.md, "Bluetooth headsets".
 * SPDX-License-Identifier: MIT */
#ifndef SLIM_MINI_H
#define SLIM_MINI_H
#ifndef SLIM_SUBH
#define SLIM_SUBH 1
#endif
#endif
