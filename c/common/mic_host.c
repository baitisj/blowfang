/* mic_host: c/common/mic.c on a PC (tests/test_mic.py).
 *
 *   mic_host gate HZ...                 one line per HZ: "HZ 0|1" (mic_air_ok)
 *   mic_host pa LOW VALUE...            one line per VALUE (hex): "VALUE 0|1" (mic_pa_ok)
 *   mic_host ssb LOW SLOTS PAIR...      c/common/ssbtx.h: the ring started with SLOTS slots (low
 *                                       power word LOW, hex), each PAIR (hex, REG_70 << 16 |
 *                                       REG_36) queued, then one "next R WORD" line per
 *                                       ssbtx_next until two in a row write nothing, then
 *                                       "dry D late L bad B"
 *   mic_host feed RING STEP T0 H0 [T H]...   mic_start, then mic_feed per pair; prints
 *                                       "feed SLOTS" per pair, then "lost L fills F" and the
 *                                       ring's samples as "read N S1 S2 ..." (mic_read)
 *   mic_host stream RING STEP N DENSITY TONE_HZ AMP JITTER
 *                                       a modelled 1-bit stream (first order, density + a tone)
 *                                       read N times about every STEP clocks (+-JITTER), every
 *                                       counter 16-bit; prints the samples as "s V" lines
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mic.h"
#include "ssbtx.h"

static void dump(mic_t *m) {
  int16_t out[65536];
  uint32_t n = mic_read(m, out, 65536), i;
  printf("lost %u fills %u\n", (unsigned)m->lost, (unsigned)m->fills);
  printf("read %u", (unsigned)n);
  for (i = 0; i < n; i++)
    printf(" %d", out[i]);
  printf("\n");
}

int main(int argc, char **argv) {
  static int16_t ring[65536];
  mic_t m;
  if (argc >= 2 && !strcmp(argv[1], "gate")) {
    for (int i = 2; i < argc; i++) {
      uint32_t hz = (uint32_t)strtoul(argv[i], 0, 10);
      printf("%u %d\n", (unsigned)hz, mic_air_ok(hz));
    }
    return 0;
  }
  if (argc >= 3 && !strcmp(argv[1], "pa")) {
    uint16_t low = (uint16_t)strtoul(argv[2], 0, 16);
    for (int i = 3; i < argc; i++) {
      uint16_t v = (uint16_t)strtoul(argv[i], 0, 16);
      printf("%04x %d\n", (unsigned)v, mic_pa_ok(v, low));
    }
    return 0;
  }
  if (argc >= 4 && !strcmp(argv[1], "ssb")) {
    static uint32_t mem[8 + 4096];
    ssbtx_ring_t *r = (ssbtx_ring_t *)mem;
    ssbtx_t s;
    uint32_t w = 0, i;
    int k, idle = 0;
    printf("start %d\n", ssbtx_start(&s, r, (uint32_t)strtoul(argv[3], 0, 10),
                                     (uint16_t)strtoul(argv[2], 0, 16)));
    if (!s.on)
      return 0;
    for (i = 4; i < (uint32_t)argc && r->head - r->tail <= r->mask; i++)
      r->w[r->head++ & r->mask] = (uint32_t)strtoul(argv[i], 0, 16);
    while (idle < 2) {
      w = 0;
      k = ssbtx_next(&s, &w);
      printf("next %d %08x\n", k, (unsigned)w);
      idle = k == 1 ? 0 : idle + 1;
    }
    printf("dry %u late %u bad %u\n", (unsigned)r->dry, (unsigned)r->late, (unsigned)r->bad);
    return 0;
  }
  if (argc >= 6 && !strcmp(argv[1], "feed")) {
    uint32_t n = (uint32_t)strtoul(argv[2], 0, 10);
    int r = mic_start(&m, n ? ring : 0, n, (uint32_t)strtoul(argv[3], 0, 10),
                      (uint16_t)strtoul(argv[4], 0, 10), (uint16_t)strtoul(argv[5], 0, 10));
    printf("start %d\n", r);
    if (r)
      return 0;
    for (int i = 6; i + 1 < argc; i += 2)
      printf("feed %u\n", (unsigned)mic_feed(&m, (uint16_t)strtoul(argv[i], 0, 10),
                                             (uint16_t)strtoul(argv[i + 1], 0, 10)));
    dump(&m);
    return 0;
  }
  if (argc == 9 && (!strcmp(argv[1], "stream") || !strcmp(argv[1], "stream_dc"))) {
    uint32_t rn = (uint32_t)strtoul(argv[2], 0, 10), step = (uint32_t)strtoul(argv[3], 0, 10);
    long n = strtol(argv[4], 0, 10), jit = strtol(argv[8], 0, 10);
    double dens = atof(argv[5]), f = atof(argv[6]), a = atof(argv[7]), clk = 96e6, fb = 6.5e6;
    double t = 0, S = 0;
    uint64_t c = 0, ones = 0, ck = 0;
    int16_t out[64];
    srand(7);
    mic_start(&m, ring, rn, step, 0, 0);
    if (!strcmp(argv[1], "stream_dc"))
      mic_dc_block(&m, 1);
    for (long k = 0; k < n; k++) {
      long dc = (long)step + (jit ? (rand() % (2 * jit + 1)) - jit : 0);
      uint64_t c1 = c + (uint64_t)dc;
      double t1 = (double)c1 / clk, w = 2 * M_PI * f;
      S += fb * (dens * (t1 - t) + a * (cos(w * t) - cos(w * t1)) / w);
      ones = (uint64_t)floor(S);
      ck = (uint64_t)((double)ones * clk / fb);
      c = c1;
      t = t1;
      mic_feed(&m, (uint16_t)c, (uint16_t)ck);
      uint32_t got;
      while ((got = mic_read(&m, out, 64)) != 0)
        for (uint32_t i = 0; i < got; i++)
          printf("s %d\n", out[i]);
    }
    printf("lost %u fills %u\n", (unsigned)m.lost, (unsigned)m.fills);
    return 0;
  }
  fprintf(stderr, "usage: see the header\n");
  return 2;
}
