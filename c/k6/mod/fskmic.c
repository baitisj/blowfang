/* fskmic: fskhold.c's staircase with the mic open (level 20), between two g32 holds with it shut:
   does the mic converter being on scale the held-FSK offset? (docs/k6-usbvfo.md)
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 20
#define FH_MIC 1
#include "fskhold.c"
