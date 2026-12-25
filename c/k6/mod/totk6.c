/* totk6: the K6 base's transmit timeout on the radio (docs/tx-timeout.md; the coordinator's ask,
   2026-12-25: "check that it cuts a too-long over, with the PA off"). On the pager's frequency
   (430-450 MHz only, 440.850 on the bench), at the radio's low power:
     1. KM_SET_TOT read, then set to 1 (15 s) for this power-on only (no save);
     2. tx_on(TK_LONG_MS = 20 s): must be refused (-1) before it keys;
     3. tx_on(TK_ASK_MS = 6 s): keyed; AG7EW in MCW at once and again from 2.6 s, then the
        carrier alone, and the module keeps calling the API past its ask: the base must key down
        at 6 s by itself (the Pluto sees the carrier end there);
     4. tx_off at 9 s (already off), TOT put back as it was.
   Says, after the key-down (nothing is said while keyed):
     tk tot=T long=R1 ask=R2 cut_ms=M back=T2
   cut_ms is when tx_pa(1) first failed (-1: no longer keyed), from the key-up.
   Returns 0, -2 not on 430-450 MHz, -3 an image without KM_SET_TOT, -4 the long ask keyed,
   -5 the short one refused, -6 never cut.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 10
#include "../k6_mod.h"

#ifndef TK_DELAY_MS
#define TK_DELAY_MS 0u                    /* an unkeyed wait first (the Pluto's capture starting) */
#endif
#define TK_LONG_MS 20000u
#define TK_ASK_MS 6000u
#define TK_END_MS 9000u
#define CW_WORD 8260u                     /* REG_71: 800 Hz */
#define CW_ON 0xBC00u                     /* REG_70: tone 1 on */
#define CW_UNIT_MS 50u
#define CW_N 52
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

static char *num(char *p, int32_t v) {
  static const uint32_t p10[6] = {
    100000u,
    10000u,
    1000u,
    100u,
    10u,
    1u,
  };
  uint32_t u = v < 0 ? (uint32_t)-v : (uint32_t)v;
  int i, on = 0;
  if (v < 0) *p++ = '-';
  for (i = 0; i < 6; i++) {
    char d = '0';
    while (u >= p10[i]) {
      u -= p10[i];
      d++;
    }
    if (d != '0' || on || i == 5) {
      *p++ = d;
      on = 1;
    }
  }
  *p = 0;
  return p;
}

/* AG7EW from t0 (ms from key-up), keyed by REG_70's tone 1; the time it ended */
static void cw_id(const k6_api_t *api) {
  int i;
  api->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N; i++) {
    api->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    api->delay_us(CW_UNIT_MS * 1000u);
  }
  api->fd_write(0x70, 0);
}

int k6_main(const k6_api_t *api) {
  uint32_t hz = api->rx_hz(), t0, now;
  int32_t tot, back, r_long, r_ask = 99, cut = -1;
  uint16_t r70 = api->fd_read(0x70), r71 = api->fd_read(0x71);
  char ln[64], *p;
  int rc = 0;
  if (hz < 430000000u || hz > 450000000u) return -2;
  api->delay_us(TK_DELAY_MS * 1000u);
  tot = api->setting(KM_SET_TOT, -1, 0);
  if (tot < 0) return -3;
  api->setting(KM_SET_TOT, 1, 0);
  r_long = api->tx_on(TK_LONG_MS);
  if (r_long == 0) {
    api->tx_off();
    rc = -4;
  } else {
    r_ask = api->tx_on(TK_ASK_MS);
    if (r_ask) {
      rc = -5;
    } else {
      t0 = api->ms();
      cw_id(api);
      while (api->ms() - t0 < 2600u) api->delay_us(1000);
      cw_id(api);
      for (;;) {                          /* the carrier alone, past the ask */
        now = api->ms() - t0;
        if (cut < 0 && api->tx_pa(1) < 0) cut = (int32_t)now;
        if (now >= TK_END_MS) break;
        api->delay_us(2000);
      }
      api->tx_off();
      if (cut < 0) rc = -6;
    }
  }
  back = api->setting(KM_SET_TOT, tot, 0);
  api->fd_write(0x70, r70);
  api->fd_write(0x71, r71);
  p = num(put(ln, "tk tot="), tot);
  p = num(put(p, " long="), r_long);
  p = num(put(p, " ask="), r_ask);
  p = num(put(p, " cut_ms="), cut);
  num(put(p, " back="), back);
  api->say(ln);
  return rc;
}
