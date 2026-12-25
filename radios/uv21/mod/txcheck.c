/* txcheck: the UV-21 Pro's level-2 base after its flash (radios/uv21/base/tx.c), hands-free: the
   transmitter and the mic while keyed. The K6's micbase (c/k6/mod/micbase.c) for this radio.

   Cable in, no hands. On 440.850 only, never onto a busy channel: keyed up (tx_on, the radio's
   own low power), the CW ID (AG7EW) by PA keying, then with the PA off the mic opened through the
   base and read: 1,024 samples for the stream's rest level, then 4,096 for their spread. The same
   4,096 again with the PA on, the mic closed, the CW ID again, keyed down: one key-up of about
   10 s. The mic gains are set as micpb1 set them (REG_18 |= 0xF807, REG_7D [4:0] = 31) and put
   back.

     tc start level=2 hz=440850000 rssi=-118.0
     tc on=0 36=92d7                            (tx_on's return, REG_36 as the base keyed it)
     tc open=1                                  (UM_MIC_GP0)
     tc off n=4096 rest=-10 dev=5 lo=-33 hi=16
     tc on n=4096 rest=-12 dev=6 lo=-40 hi=20
     tc close keyed=1
     tc pass                                    (or tc FAIL ...)

   rest: the mean of the first 1,024 samples, in UM_MIC_FS (24,000) full scale; a stream stuck at
   all zeros or ones reads -24000 or +24000. dev: the mean distance from rest over the 4,096.
   Pass: keyed with tx_on 0, open returned UM_MIC_GP0, every read got its samples, still keyed
   after them, rest inside +-12,000 and dev 2 or more. Returns 0x21 on a pass, 1 on a fail, -1
   below level 2, -4 busy, -5 tx_on refused.
   SPDX-License-Identifier: MIT */
#include "uv21_mod.h"

#define BENCH_HZ 440850000u
#define RSSI_ON2 (-90 * 2)                /* a busy channel, dBm x 2 */
#define CW ".- --. --... . .--"           /* AG7EW */
#ifndef UNIT_US
#define UNIT_US 60000u                    /* 20 wpm */
#endif
#ifndef SETTLE_MS
#define SETTLE_MS 800u                    /* the mic's bias (Tyler: 800 ms) */
#endif
#define TX_MS 15000u
#define CHUNK 256
#define N_REST 1024
#define N_DEV 4096

typedef struct {
  char ln[64];
  int16_t buf[CHUNK];
} mem_t;

static void cw(const um_api_t *api) {
  for (const char *c = CW; *c; c++) {
    if (*c == ' ') {
      um_wait_us(api, 2u * UNIT_US);      /* 3 units between letters, 1 already waited */
      continue;
    }
    api->tx_pa(1);
    um_wait_us(api, *c == '-' ? 3u * UNIT_US : UNIT_US);
    api->tx_pa(0);
    um_wait_us(api, UNIT_US);
  }
}

/* n samples: their mean (rest == 0x7FFFFFFF asks for it) or their mean distance from rest, and
   the lowest / highest; -1 if a read came back short */
static int take(const um_api_t *api, mem_t *m, int n, int32_t rest, int32_t *out, int32_t *lo,
                int32_t *hi) {
  int32_t sum = 0;
  *lo = 32767;
  *hi = -32768;
  for (int k = 0; k < n; k += CHUNK) {
    if (api->mic(UM_MIC_READ, m->buf, CHUNK) != CHUNK) return -1;
    for (int i = 0; i < CHUNK; i++) {
      int32_t s = m->buf[i];
      if (s < *lo) *lo = s;
      if (s > *hi) *hi = s;
      sum += rest == 0x7FFFFFFF ? s : (s > rest ? s - rest : rest - s);
    }
  }
  *out = sum / n;
  return 0;
}

static void stats(const um_api_t *api, mem_t *m, const char *what, int32_t rest, int32_t dev,
                  int32_t lo, int32_t hi) {
  char *p = um_put(m->ln, what);
  p = um_int(um_put(p, " n=4096 rest="), rest);
  p = um_int(um_put(p, " dev="), dev);
  p = um_int(um_put(p, " lo="), lo);
  um_int(um_put(p, " hi="), hi);
  api->say(m->ln);
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  mem_t *m = (mem_t *)ram;
  char *p;
  int32_t rest = 0, dev = 0, lo, hi, rest_on = 0, dev_on = 0;
  int ok = 1, rc;
  if (ram_len < sizeof(mem_t)) return 1;
  if (api->level < 2) {
    api->say("tc below level 2");
    return -1;
  }
  api->tune(BENCH_HZ, 1);
  um_wait_us(api, 200000u);
  int r2 = um_rssi2(api);
  p = um_int(um_put(m->ln, "tc start level="), (int32_t)api->level);
  p = um_int(um_put(p, " hz="), (int32_t)BENCH_HZ);
  um_half_db(um_put(p, " rssi="), r2);
  api->say(m->ln);
  if (r2 > RSSI_ON2) {
    api->say("tc busy: nothing keyed");
    return -4;
  }
  uint16_t r18 = api->fd_read(0x18), r7d = api->fd_read(0x7D);
  rc = api->tx_on(TX_MS);
  p = um_int(um_put(m->ln, "tc on="), rc);
  um_hex(um_put(p, " 36="), api->fd_read(0x36), 4);
  api->say(m->ln);
  if (rc) return -5;
  api->tx_pa(0);
  um_wait_us(api, 300000u);
  cw(api);

  api->fd_write(0x18, (uint16_t)(r18 | 0xF807u));
  api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | 31u));
  rc = api->mic(UM_MIC_OPEN, 0, 0);
  um_int(um_put(m->ln, "tc open="), rc);
  api->say(m->ln);
  if (rc != UM_MIC_GP0) ok = 0;
  if (ok) {
    um_wait_us(api, SETTLE_MS * 1000u);
    if (take(api, m, N_REST, 0x7FFFFFFF, &rest, &lo, &hi) ||
        take(api, m, N_DEV, rest, &dev, &lo, &hi))
      ok = 0;
    else
      stats(api, m, "tc off", rest, dev, lo, hi);
  }
  if (ok) {
    api->tx_pa(1);
    if (take(api, m, N_REST, 0x7FFFFFFF, &rest_on, &lo, &hi) ||
        take(api, m, N_DEV, rest_on, &dev_on, &lo, &hi))
      ok = 0;
    else
      stats(api, m, "tc on", rest_on, dev_on, lo, hi);
    api->tx_pa(0);
  }
  api->mic(UM_MIC_CLOSE, 0, 0);
  api->fd_write(0x18, r18);
  api->fd_write(0x7D, r7d);
  int still = api->tx_pa(0) == 0;               /* (-1 once keyed down) */
  um_int(um_put(m->ln, "tc close keyed="), still);
  api->say(m->ln);
  if (still) {
    um_wait_us(api, 300000u);
    cw(api);
  }
  api->tx_off();
  if (!still || rest < -12000 || rest > 12000 || dev < 2) ok = 0;
  if (ok) {
    api->say("tc pass");
    return 0x21;
  }
  p = um_int(um_put(m->ln, "tc FAIL rest="), rest);
  um_int(um_put(p, " dev="), dev);
  api->say(m->ln);
  return 1;
}
