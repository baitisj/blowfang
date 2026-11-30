/* chirpcap_lin: chirpcap on the linear baseband (AF select 4 with the mic ADC and TX DSP on while
   receiving), for chirp1's second pass (docs/k6-chirp.md).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#define K6_MODULE_OPT s
#define LIN 1
#include "chirpcap.c"
