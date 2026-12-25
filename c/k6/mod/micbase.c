/* micbase: the level-20 base mic API (api->mic, c/k6/mic_k6.c) after a base flash, hands-free.

   Cable in, no sound, no hands. On 440.850 only, never onto a busy channel: keyed up (tx_on, the
   radio's low power), the CW ID (AG7EW) by PA keying, then the mic opened through the core with
   the PA off and read: 1,024 samples for the stream's rest level, then 4,096 more for their
   spread. The same again with the PA on (the transmit gate: in 70 cm the core keeps the mic bit
   on with the PA on), then closed, the CW ID again, keyed down. The mic gains are set as micgp0
   and Tyler Carr's route set them (REG_18 |= 0xF807, REG_7D [4:0] = 31) and put back.

     mb start level=20 rx=1a46d650
     mb open=1                                  (KM_MIC_GP0)
     mb off n=4096 rest=+140 dev=35 lo=-210 hi=+260
     mb on n=4096 rest=+150 dev=40 lo=-200 hi=+270 36=....
     mb close lost=0
     mb pass                                    (or mb FAIL ...)

   rest: the mean of the first 1,024 samples, in KM_MIC_FS (24,000) full scale; a stream stuck at
   all zeros or all ones reads -24000 or +24000 (the 2026-12-24 bug's flat read). dev: the mean
   distance from rest over the 4,096 (room noise is a few tens). Pass: open returned KM_MIC_GP0,
   both halves got their samples within 2 s with nothing lost, rest inside +-12,000 and dev 2 or
   more. Returns 0x20 on a pass, 1 on a fail, -1 below level 20, -2 not on 440.850, -4 busy,
   -5 tx_on refused or the core keyed down, -6 a key. Level 20.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 20
#endif
#include "../k6_mod.h"

#define BENCH_HZ 440850000u
#define RSSI_ON -90 /* dBm */
#define CW_TEXT "AG7EW"
#define UNIT_US 60000u /* 20 wpm */
#define TX_MS 30000u
#define SETTLE_MS 800u /* the mic's bias settles in 800 ms (Tyler) */
#define RING 256
#define N_REST 1024u
#define N_DEV 4096u
#define READ_MS 2000u

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

static char *hexn(char *p, uint32_t v, int n) {
  const char *x = "0123456789abcdef";
  int i;
  for (i = 4 * (n - 1); i >= 0; i -= 4) *p++ = x[(v >> i) & 15];
  return p;
}

static char *dec(char *p, uint32_t v) { /* (no divide on the M0: subtract powers of ten) */
  static const uint32_t pw[] = {
      100000u,
      10000u,
      1000u,
      100u,
      10u,
      1u,
  };
  int i, started = 0;
  for (i = 0; i < 6; i++) {
    char d = '0';
    while (v >= pw[i]) {
      v -= pw[i];
      d++;
    }
    if (d != '0' || started || i == 5) {
      *p++ = d;
      started = 1;
    }
  }
  return p;
}

static char *sdec(char *p, int32_t v) {
  *p++ = v < 0 ? '-' : '+';
  return dec(p, (uint32_t)(v < 0 ? -v : v));
}

/* Morse by code, as cwid.c: start at 1, then 0 for a dot and 1 for a dash (E = 2, A = 5) */
static int code_of(char c) {
  static const char tab[] = "~~ETIANMSURWDKGOHVF~L~PJBXCYZQ~~54~3~~~2~~+~~~~16=/~~~~~7~~~8~90";
  int i;
  for (i = 2; i < (int)sizeof tab - 1; i++)
    if (tab[i] == c) return i;
  return 0;
}

/* the PA on or off for n units; 0, -5 (the core keyed down) or -6 (a key) */
static int hold(const k6_api_t *api, int on, int n) {
  if (api->tx_pa(on) < 0) return -5;
  while (n--) {
    if (api->key_poll()) return -6;
    api->delay_us(UNIT_US);
  }
  return 0;
}

static int cwid(const k6_api_t *api) {
  const char *t;
  int e = hold(api, 0, 5);
  for (t = CW_TEXT; *t && !e; t++) {
    int cd = code_of(*t), b;
    for (b = 31; !(cd >> b); b--) {}
    while (b-- && !e) {
      e = hold(api, 1, (cd >> b) & 1 ? 3 : 1);
      if (!e) e = hold(api, 0, b ? 1 : 3);
    }
  }
  return e;
}

/* read and drop for ms (the ring holds only 32 ms) */
static void drain(const k6_api_t *api, int16_t *chunk, uint32_t ms) {
  uint32_t t0 = api->ms();
  while (api->ms() - t0 < ms) {
    while (api->mic(KM_MIC_READ, chunk, RING / 2) > 0) {}
    api->delay_us(4000);
  }
}

typedef struct {
  uint32_t n, dev;
  int32_t rest, lo, hi;
} st_t;

/* N_REST samples for the rest level, then N_DEV for the spread; 0, or -1 if they were late */
static int take(const k6_api_t *api, int16_t *ring, int16_t *chunk, st_t *s) {
  int32_t sum = 0;
  uint32_t got = 0, t0 = api->ms();
  s->n = s->dev = 0;
  s->lo = 32767;
  s->hi = -32768;
  while (got < N_REST + N_DEV) {
    int k = api->mic(KM_MIC_READ, chunk, RING / 2), i;
    if (api->ms() - t0 > READ_MS) return -1;
    if (k <= 0) {
      api->delay_us(2000);
      continue;
    }
    for (i = 0; i < k && got < N_REST + N_DEV; i++, got++) {
      int32_t x = chunk[i];
      if (got < N_REST) {
        sum += x;
        if (got == N_REST - 1) s->rest = sum / 1024; /* (a shift: the compiler's, not a divide) */
        continue;
      }
      s->dev += (uint32_t)(x > s->rest ? x - s->rest : s->rest - x);
      if (x < s->lo) s->lo = x;
      if (x > s->hi) s->hi = x;
      s->n++;
    }
  }
  s->dev >>= 12;
  (void)ring;
  return 0;
}

static char *stats(char *p, const st_t *s) {
  p = dec(put(p, " n="), s->n);
  p = sdec(put(p, " rest="), s->rest);
  p = dec(put(p, " dev="), s->dev);
  p = sdec(put(p, " lo="), s->lo);
  p = sdec(put(p, " hi="), s->hi);
  return p;
}

static int good(const st_t *s, int late) {
  return !late && s->n == N_DEV && s->rest > -12000 && s->rest < 12000 && s->dev >= 2;
}

int k6_main(const k6_api_t *api) {
  uint32_t room;
  int16_t *ring = (int16_t *)(((uint32_t)api->scratch(&room) + 7) & ~7u), *chunk = ring + RING;
  char line[64], *p;
  uint16_t r18, r7d;
  st_t off, on;
  int e = 0, src = -9, late_off = 1, late_on = 1, lost = -1, pass = 0;
  p = dec(put(line, "mb start level="), (uint32_t)api->level);
  p = hexn(put(p, " rx="), api->rx_hz(), 8);
  *p = 0;
  api->say(line);
  if (api->level < 20) return -1;
  off.n = on.n = 0;
  if (api->rx_hz() != BENCH_HZ) return -2;
  if (KM_RSSI_DBM(api->fd_read(0x67)) >= RSSI_ON) return -4;
  r18 = api->fd_read(0x18);
  r7d = api->fd_read(0x7D);
  if (api->tx_on(TX_MS) != 0) return -5;
  e = cwid(api);
  if (!e && api->tx_pa(0) < 0) e = -5;
  if (!e) {
    api->fd_write(0x18, (uint16_t)(r18 | 0xF807u));
    api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | 31u));
    src = api->mic(KM_MIC_OPEN, ring, RING);
    p = sdec(put(line, "mb open="), src);
    *p = 0;
    api->say(line);
  }
  if (!e && src == KM_MIC_GP0) {
    drain(api, chunk, SETTLE_MS);
    late_off = take(api, ring, chunk, &off);
    p = stats(put(line, "mb off"), &off);
    *p = 0;
    api->say(line);
    if (api->tx_pa(1) < 0) e = -5;
    if (!e) {
      drain(api, chunk, 100);
      late_on = take(api, ring, chunk, &on);
      p = stats(put(line, "mb on"), &on);
      p = hexn(put(p, " 36="), api->fd_read(0x36), 4);
      *p = 0;
      api->say(line);
    }
    lost = api->mic(KM_MIC_CLOSE, 0, 0);
    p = sdec(put(line, "mb close lost="), lost);
    *p = 0;
    api->say(line);
  }
  api->fd_write(0x18, r18);
  api->fd_write(0x7D, r7d);
  if (!e) e = cwid(api);
  api->tx_off();
  pass = !e && src == KM_MIC_GP0 && lost == 0 && good(&off, late_off) && good(&on, late_on);
  p = put(line, pass ? "mb pass" : "mb FAIL");
  if (!pass) {
    p = sdec(put(p, " e="), e);
    p = sdec(put(p, " src="), src);
    p = sdec(put(p, " lost="), lost);
    p = dec(put(p, " late="), (uint32_t)(late_off * 10 + late_on));
  }
  *p = 0;
  api->say(line);
  if (e) return e;
  return pass ? 0x20 : 1;
}
