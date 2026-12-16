/* r40probe: how fast the deviation register REG_40 can move the carrier (docs/bk-ssb-test-plan.md
   Stage 1, sub-tests 1b and 1d, on the K6: no flash, since the K6's fd_write refuses only
   0x30/0x33/0x36/0x37 while keyed).

   The UV-5R Mini found (jobs mini-cdcss2c, mini-cdcurve*, 2026-12-15/16) that with an all-ones
   CDCSS word primed, REG_51's gain moves the carrier and holds it, up to about +-1.7 kHz, but
   through the sub-audio path's low-pass: steps faster than about 250 Hz smear to the middle. So
   REG_51 carries FT8 but not speech. The plan's claim (unverified) is that REG_40, the deviation
   word, scales the modulation AFTER that filter. If so, with REG_51 held at full gain, writes to
   REG_40 move the carrier at audio rates: a frequency-only (phase-only) SSB transmitter.

   On the pager's frequency (440.850), low power, the run is (times after tx_on):
     AG7EW in MCW (REG_70/71 tone, 20 wpm)
     base     R_BASE_MS   REG_51 = 0: the plain carrier
     prime    0x07 = 0AD7, 0x08 = 0FFF then 87FF, 0x51 = R_51 (0xA07F: all-ones code, full gain),
              REG_40 as tx_on left it, R_HOLD_MS
     exp      REG_40 = (old & 0xF000) | e << 8 | m0 for e = 0 .. e0 + 1, R_STEP_MS each
     m        REG_40 = (old & 0xF000) | e0 << 8 | m for m = k m0 / 4, k = 0..8, R_STEP_MS each
     toggles  m between m0 / 2 and 3 m0 / 2 at e0, a half period of 1/(2 f) for f = 100, 300,
              1000, 2000, 3000 Hz and then the bus flat out, R_TOG_MS each
   (e0, m0: the exponent [11:8] and mantissa [7:0] tx_on left in REG_40; on the Mini 0x350A, where
   REG_51 0xA07F gave +1675 Hz, so every step here stays within about twice that if REG_40 scales
   linearly: the run never asks the exponent past e0 + 1 or the mantissa past 2 m0)
     bus      R_BUS writes of REG_40 timed with ms()
     home     REG_40 and REG_51 put back, AG7EW in MCW, tx_off
   A Pluto capture through the runner's "carrier" decoder (tools/bench_carrier.py: the carrier's
   frequency every 10 ms and 50 ms windows) reads each part; the lines below say when each began.

     K6 MOD say r40 start rx=440850000 r40=XXXX r51=XXXX
     K6 MOD say r40 at P MS            (P: base prime exp m tog bus home, MS after tx_on)
     K6 MOD say r40 tog F us=HALF n=WRITES
     K6 MOD say r40 bus n=N ms=MS
     K6 MOD say r40 end rc=R ms=MS
   Returns 0, or -1 (no level-3 transmitter), -2 (not on 440.850), -3 (tx_on refused), -4 (a key),
   -5 (keyed down partway), -6 (the channel stayed busy for R_WAIT_MS). Writes, all put back: REG_07, REG_08, REG_40, REG_51, REG_70, REG_71.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 3
#include "../k6_mod.h"
K6_MODULE_NAME("R40 PROBE");

#ifndef R_HZ
#define R_HZ 440850000u
#endif
#ifndef R_51
#define R_51 0xA07Fu        /* all-ones CDCSS, normal polarity, gain 127 */
#endif
#ifndef R_BASE_MS
#define R_BASE_MS 600u
#endif
#ifndef R_HOLD_MS
#define R_HOLD_MS 600u
#endif
#ifndef R_STEP_MS
#define R_STEP_MS 200u
#endif
#ifndef R_TOG_MS
#define R_TOG_MS 700u
#endif
#ifndef R_BUS
#define R_BUS 200u
#endif
#define ID_TEXT "AG7EW"
#define ID_HZ 800u
#define ID_WPM 20u
#define UNIT_MS (1200u / ID_WPM)
#define WORD(hz) ((uint16_t)((uint32_t)(hz) * 1032444u / 100000u))
#define REG70_ON ((uint16_t)(0x8000u | (60u << 8)))
#define TX_MS 40000u
#define R_CLEAR_DBM -90     /* the channel counts as clear below this */
#define R_CLEAR_MS 1000u    /* ... for this long before keying up */
#define R_WAIT_MS 15000u

static const char tab[] = "~~ETIANMSURWDKGOHVF~L~PJBXCYZQ~~54~3~~~2~~+~~~~16=/~~~~~7~~~8~90";
static const uint16_t tog_hz[] = {   /* f, and below its half period in us */
  100,
  300,
  1000,
  2000,
  3000,
  0,                        /* as fast as the bus goes */
};
static const uint16_t tog_us[] = {
  5000,
  1667,
  500,
  250,
  167,
  0,
};

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

static char *dec(char *p, uint32_t v) {     /* no divide on the M0 */
  static const uint32_t pw[] = {1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
                                10000u, 1000u, 100u, 10u, 1u};
  int i, started = 0;
  for (i = 0; i < 10; i++) {
    char d = '0';
    while (v >= pw[i]) { v -= pw[i]; d++; }
    if (d != '0' || started || i == 9) { *p++ = d; started = 1; }
  }
  return p;
}

static char *hex4(char *p, uint32_t v) {
  int i;
  for (i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[(v >> i) & 15u];
  return p;
}

static void say_at(const k6_api_t *api, const char *what, uint32_t t0) {
  char line[40], *p = put(line, "r40 at ");
  p = put(p, what);
  *p++ = ' ';
  p = dec(p, api->ms() - t0);
  *p = 0;
  api->say(line);
}

static int code_of(char c) {
  int i;
  for (i = 2; i < (int)sizeof tab - 1; i++)
    if (tab[i] == c && c != '~') return i;
  return 0;
}

/* 0 while keyed, -5 once the core keyed down, -4 on a key */
static int ok(const k6_api_t *api) {
  if (api->key_down()) return -4;
  return api->tx_pa(1) < 0 ? -5 : 0;
}

static int hold(const k6_api_t *api, uint32_t ms) {
  uint32_t t = api->ms();
  int r = ok(api);
  while (!r && api->ms() - t < ms) api->delay_us(1000);
  return r;
}

static int mcw(const k6_api_t *api) {
  const char *s;
  int r = 0;
  api->fd_write(0x71, WORD(ID_HZ));
  for (s = ID_TEXT; *s && !r; s++) {
    int c = code_of(*s), b;
    for (b = 31; !(c >> b); b--) {}
    while (b-- && !r) {
      api->fd_write(0x70, REG70_ON);
      r = hold(api, ((c >> b) & 1 ? 3u : 1u) * UNIT_MS);
      api->fd_write(0x70, 0);
      if (!r) r = hold(api, (b ? 1u : 3u) * UNIT_MS);
    }
  }
  api->fd_write(0x70, 0);
  return r;
}

static uint16_t mant(uint32_t m) { return (uint16_t)(m > 255u ? 255u : m); }

/* toggle REG_40 between lo and hi every half_us for R_TOG_MS; writes made */
static uint32_t toggle(const k6_api_t *api, uint16_t lo, uint16_t hi, uint32_t half_us, int *r) {
  uint32_t t = api->ms(), n = 0;
  while (api->ms() - t < R_TOG_MS) {
    api->fd_write(0x40, (n & 1u) ? lo : hi);
    n++;
    if (half_us) api->delay_us(half_us);
    if ((n & 255u) == 0 && (*r = ok(api)) != 0) break;
  }
  return n;
}

static int run(const k6_api_t *api) {
  char line[64], *p;
  uint16_t r40, r51, top, lo, hi, mid;
  uint32_t t0, i, e0, m0;
  int r;
  if (api->level < 3) return -1;
  p = put(line, "r40 start rx=");
  p = dec(p, api->rx_hz());
  *p = 0;
  api->say(line);
  if (api->rx_hz() != R_HZ) return -2;
  {                                       /* never key up on a busy channel */
    uint32_t start = api->ms(), clear = start;
    while (api->ms() - clear < R_CLEAR_MS) {
      if (KM_RSSI_DBM(api->fd_read(0x67)) >= R_CLEAR_DBM) clear = api->ms();
      if (api->ms() - start > R_WAIT_MS) return -6;
      if (api->key_down()) return -4;
      api->delay_us(10000);
    }
  }
  if (api->tx_on(TX_MS) != 0) return -3;
  t0 = api->ms();
  r40 = (uint16_t)api->fd_read(0x40);
  r51 = (uint16_t)api->fd_read(0x51);
  top = (uint16_t)(r40 & 0xF000u);
  e0 = (r40 >> 8) & 15u;
  m0 = r40 & 255u;
  lo = (uint16_t)(top | e0 << 8 | mant(m0 >> 1));
  hi = (uint16_t)(top | e0 << 8 | mant(m0 + (m0 >> 1)));
  mid = (uint16_t)(top | e0 << 8 | m0);
  api->fd_write(0x70, 0);
  r = mcw(api);
  if (!r) {
    say_at(api, "base", t0);
    api->fd_write(0x51, 0);
    r = hold(api, R_BASE_MS);
  }
  if (!r) {
    say_at(api, "prime", t0);
    api->fd_write(0x07, 0x0AD7u);
    api->fd_write(0x08, 0x0FFFu);
    api->fd_write(0x08, 0x87FFu);
    api->fd_write(0x51, R_51);
    r = hold(api, R_HOLD_MS);
  }
  if (!r) {
    say_at(api, "exp", t0);
    for (i = 0; i <= e0 + 1 && i < 16 && !r; i++) {
      api->fd_write(0x40, (uint16_t)(top | i << 8 | m0));
      r = hold(api, R_STEP_MS);
    }
  }
  if (!r) {
    say_at(api, "m", t0);
    for (i = 0; i <= 8 && !r; i++) {
      api->fd_write(0x40, (uint16_t)(top | e0 << 8 | mant((m0 * i) >> 2)));
      r = hold(api, R_STEP_MS);
    }
  }
  if (!r) say_at(api, "tog", t0);
  for (i = 0; !r && i < sizeof tog_hz / sizeof tog_hz[0]; i++) {
    uint32_t half = tog_us[i], n;
    n = toggle(api, lo, hi, half, &r);
    p = put(line, "r40 tog ");
    p = dec(p, tog_hz[i]);
    p = put(p, " us=");
    p = dec(p, half);
    p = put(p, " n=");
    p = dec(p, n);
    *p = 0;
    api->say(line);
    if (!r) {                                /* a gap at the middle between parts */
      api->fd_write(0x40, mid);
      r = hold(api, 150);
    }
  }
  if (!r) {
    uint32_t t = api->ms();
    say_at(api, "bus", t0);
    for (i = 0; i < R_BUS; i++) api->fd_write(0x40, i & 1u ? lo : hi);
    t = api->ms() - t;
    p = put(line, "r40 bus n=");
    p = dec(p, R_BUS);
    p = put(p, " ms=");
    p = dec(p, t);
    *p = 0;
    api->say(line);
  }
  api->fd_write(0x40, r40);
  api->fd_write(0x51, r51);
  if (!r) {
    say_at(api, "home", t0);
    r = hold(api, 300);
    if (!r) r = mcw(api);
  }
  api->fd_write(0x70, 0);
  api->fd_write(0x71, 0);
  api->tx_off();
  p = put(line, "r40 end rc=");
  if (r < 0) { *p++ = '-'; p = dec(p, (uint32_t)-r); } else p = dec(p, (uint32_t)r);
  p = put(p, " r40=");
  p = hex4(p, r40);
  p = put(p, " r51=");
  p = hex4(p, r51);
  p = put(p, " ms=");
  p = dec(p, api->ms() - t0);
  *p = 0;
  api->say(line);
  return r;
}

int k6_main(const k6_api_t *api) {
  return run(api);
}
