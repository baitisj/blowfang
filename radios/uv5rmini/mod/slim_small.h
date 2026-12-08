/* slim_small.h: the slim sotto 1200 encoder (c/fixed/sotto_fx_slim.c) with less of its tables.
 * Include it just before sotto_fx_slim.c. Sotto 1200 searches codebook stages 0..2 only:
 * fetching from them by name keeps fx_cb[] (and with it the 5 KB stage-3 table) out of a module.
 * The DCT rows come from their 21 magnitudes (as the K6's fmsotto.c), not the 800-byte fx_dct.
 * Bit-exact: CI encodes the test talker with and without it (mod/host/hsenc_host.c).
 * SPDX-License-Identifier: MIT */
#ifndef SLIM_SMALL_H
#define SLIM_SMALL_H
#include <stdint.h>
extern const int16_t fx_cb0[];
extern const int16_t fx_cb1[];
extern const int16_t fx_cb2[];
#define SLIM_CB_FETCH(s, v, buf) \
  ((void)(buf), (const signed char *)(const void *)(((s) == 0 ? fx_cb0 : (s) == 1 ? fx_cb1 : fx_cb2) + (v) * 10))
/* fx_dct[j * 20 + i] (j >= 1): round(32768 sqrt(2/20) cos(pi m / 40)), m = (2i + 1) j */
static const int16_t SS_DCTQ[21] = {
    10362,
    10330,
    10235,
    10076,
    9855,
    9573,
    9233,
    8835,
    8383,
    7879,
    7327,
    6730,
    6091,
    5414,
    4704,
    3965,
    3202,
    2419,
    1621,
    813,
    0,
};
static int ss_dct(int j, int i) {
  int m = (2 * i + 1) * j, sg = 1;
  while (m >= 80) m -= 80;
  if (m > 40) m = 80 - m;
  if (m > 20) m = 40 - m, sg = -1;
  return sg * SS_DCTQ[m];
}
#define SLIM_DCT(j, i) ss_dct(j, i)
#define SLIM_DCT_MAG(m) SS_DCTQ[m]
#endif
