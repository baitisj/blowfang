/* scan: the K6's fast two-stage sweep ("ultra scan": c/k6/mod/scan.c, docs/k6-scan.md) on the
 * UV-5R Mini, as a RAM module. The sweep is the K6's source as it stands, included below: what
 * it asks of its radio (k6_api_t) this file gives it from the Mini's table of calls, and the
 * lines it says go to the cable unchanged, so tools/k6_scan.py reads a Mini's log as it reads
 * a K6's. Receive only.
 *
 * What the two radios do differently:
 *   moving      On image 5 (level 2) a bin is `hop`: the frequency word and the receiver armed
 *               again, no wait of the image's (the wait is the sweep's quick_us). On image 4
 *               the only way to move is the image's tune, about 50 ms a bin: the module finds
 *               out at its start which image it runs on, and its last line says how many moves
 *               were quick and how many slow.
 *   waits       Short waits (under 5 ms: the quick read's) are counted on the 100 us clock here,
 *               without the image's housekeeping; longer ones are the image's delay, which
 *               looks after the cable and the watchdog.
 *   filter      wide is the image's own filter value, narrow (the refine step) is written to
 *               register 0x43 by the module; the image sets its own again with its tune when
 *               the module returns.
 *   keys        any key or PTT ends the run, and so does the cable's stop (BFMX).
 *   memory      the K6's "scratch" is a static block here (a Mini module may have statics), and
 *               the floors are still on the stack: 8 KB on this radio, so 2,048 bins in all.
 *   screen      the image's four lines of text: the bins a second of the last sweep (`350 BIN-S`),
 *               the newest signal and its level, and what ends the run.
 * Set up for a band with tools/mini_scan.py (the K6 tool's parameter block, found by its
 * magic). Built as it is: 70 cm, 440 to 450 MHz at 25 kHz, for 60 s.
 * Returns what the K6's module returns (the signals on its list, or -8, -11).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

typedef struct k6_api {
  RADIO_API_PREFIX_FIELDS;
  int (*key_down)(void);
  void *(*scratch)(uint32_t *bytes);
  int (*key_poll)(void);
} k6_api_t;
#define KM_RSSI_DBM(reg67) ((int)(((reg67) & 0x1FF) >> 1) - 174)
#define SCAN_API_GIVEN
#define FLMAX 2048
#define ROWMAX 160
#ifndef SCAN_PAR_DEFAULTS
#define SCAN_PAR_DEFAULTS \
  1, 1, 6, 10, 128, 2, {0, 0}, 1500, 12000, 60, 100, 60, {400}, {12500}, 0, {440000000u}, {25000u}
#endif
#include "../../../c/k6/mod/scan.c"

#define BW_WIDE 0x3028u                 /* the image's filter value */
#define BW_NARROW 0x4048u               /* the narrow one of this chip family (the K6's driver) */
#define SHORT_US 5000u
#define DRAW_MS 2000u

static const mm_api_t *M;
static k6_api_t K;
static uint8_t store[sizeof(sw_t) + HOT * sizeof(hot_t) + 8];
static uint8_t fast, wide_now, drawn;
static uint32_t n_fast, n_slow, drew_ms, bps;
static char l_top[11], l_hz[11], l_lvl[11];

static void s_tune(uint32_t hz, int wide) {
  if (!fast) {
    M->tune(hz, 1);
    n_slow++;
    return;
  }
  if ((uint8_t)!!wide != wide_now) {
    wide_now = (uint8_t)!!wide;
    M->fd_write(0x43, wide_now ? BW_WIDE : BW_NARROW);
  }
  M->hop(hz, 0);
  n_fast++;
}

static void s_delay(uint32_t us) {
  if (us >= SHORT_US) {
    M->delay_us(us);
    return;
  }
  for (uint32_t t0 = M->ticks(), n = us / 100u + 1u; M->ticks() - t0 < n;) {}
}

static int s_key(void) {
  uint32_t k = M->keys();
  return M->poll() || (k & 0xFFu) != MM_KEY_NONE || (k & (MM_PTT_A | MM_PTT_B));
}

static void *s_scratch(uint32_t *bytes) {
  *bytes = sizeof store;
  return store;
}

/* a line of the screen from a line's word: capitals, digits, '.', '-' and spaces, ten at most */
static void word(char *to, const char *s) {
  int n = 0;
  for (; *s && *s != ' ' && n < 10; s++) to[n++] = *s;
  to[n] = 0;
}

static void draw(void) {
  const char *lines[4] = {l_top, l_hz, l_lvl, "KEY ENDS"};
  M->lines(lines, 4);
  drew_ms = M->ms();
  drawn = 1;
}

/* the sweep's lines go to the cable as they are; three kinds also feed the screen */
static void s_say(const char *s) {
  M->say(s);
  if (s[0] == 'N' && s[1] == ' ') {             /* N 146.940 -71 fl-137 z0 b123 */
    const char *p = s + 2;
    char *q;
    word(l_hz, p);
    while (*p && *p != ' ') p++;
    if (*p) p++;
    word(l_lvl, p);
    for (q = l_lvl; *q; q++) {}
    if (q - l_lvl <= 6) mm_put(q, " DBM");
    draw();
  } else if (s[0] == 'S' && s[1] >= '0' && s[1] <= '3' && s[2] == ' ') {   /* S0 12 702 c14 h1 */
    const char *p = s + 3;
    uint32_t ms = 0, g = (uint32_t)(s[1] - '0');
    while (*p && *p != ' ') p++;
    if (*p) p++;
    while (*p >= '0' && *p <= '9') ms = ms * 10u + (uint32_t)(*p++ - '0');
    if (ms) bps = PAR.nbins[g] * 1000u / ms;
    if (!drawn || M->ms() - drew_ms >= DRAW_MS) {
      mm_put(mm_int(l_top, (int32_t)(bps > 9999u ? 9999u : bps)), " BIN-S");
      draw();
    }
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[48], *p;
  int r;
  (void)ram;
  (void)ram_len;
  M = api;
  fast = api->level >= 2;
  wide_now = 1;
  K.abi = api->abi;
  K.level = 4;                          /* the K6's: key_poll is there */
  K.say = s_say;
  K.ticks = api->ticks;
  K.fd_read = api->fd_read;
  K.fd_write = api->fd_write;
  K.delay_us = s_delay;
  K.tune = s_tune;
  K.rx_hz = api->rx_hz;
  K.ms = api->ms;
  K.key_down = s_key;
  K.scratch = s_scratch;
  K.key_poll = s_key;
  mm_put(l_top, "ULTRA SCAN");
  mm_put(l_hz, "LISTENING");
  l_lvl[0] = 0;
  draw();
  drawn = 0;
  r = k6_main(&K);
  if (fast && !wide_now) M->fd_write(0x43, BW_WIDE);
  p = mm_put(t, "uscan fast=");
  p = mm_int(p, (int32_t)n_fast);
  p = mm_put(p, " slow=");
  p = mm_int(p, (int32_t)n_slow);
  p = mm_put(p, " level=");
  p = mm_int(p, api->level);
  M->say(t);
  return r;
}
