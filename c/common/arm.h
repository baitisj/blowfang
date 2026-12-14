/* arm.h: the one way a RAM module arms a hands-on bench test (Jeff 2026-12-14: "It still seems
 * like it's consistently a challenge for our little projects to ARM so that, with little delay,
 * [Jeff] can press a button and see things go. Needs to be a consistent design paradigm").
 * docs/armed-tests.md is the convention, the bench runner's `arm` step its other half.
 *
 * arm_go(&a, &cfg), before the test does anything:
 *   1. takes the whole screen (never the image's own hint under it: the 12-14 FSTV run showed
 *      the image's HOLD MENU, Jeff held MENU and the launcher stopped the module), and draws it
 *      again every ARM_REDRAW_MS so nothing else stays on it;
 *   2. with cfg.clear_dbm (a K6 module sent over the air): waits until the channel has been quiet
 *      ARM_CLEAR_MS, so the upload's own carrier is gone;
 *   3. says "ARM ready name=NAME go=KEY dtmf=D cue=C wait_s=S" on the cable: the runner's `arm`
 *      step stamps it in UTC and the thread quotes that time, never a guess;
 *   4. flashes the light (the backlight on the Mini, the green LED on the K6, whose backlight is
 *      held on) and waits, cfg.wait_s at most (ARM_WAIT_S: 30 minutes), for ONE action: the go
 *      key pressed and let go on the radio (a key already down when it arms must be let go
 *      first), or the DTMF digit cfg.dtmf heard on the bench channel for ARM_DTMF_HITS polls in a
 *      row (the radio's own tone detector, so the go works with the cable out and from the
 *      bench's Pluto). The radio's cancel key, the cable's stop or no go in time: "ARM no
 *      via=...", the screen says NO GO / NOTHING SENT, and arm_go returns ARM_NO;
 *   5. on the go says "ARM go via=key|dtmf s=SECONDS-WAITED" and, with cfg.cue (a test run with
 *      the cable out, whose lines the runner cannot read), sends the cue: AG7EW in Morse on the
 *      bench channel (it is the test's first ident too), keyed only once the channel has been
 *      clear ARM_CLEAR_MS, at the radio's lowest transmit setting. The job's `pluto cue` step
 *      hears it and starts the sender within a second or two.
 * arm_ask(&a, &cfg, "TALK NOW", ""): a hands-on step inside a test (talk, plug the cable back):
 * the same screen, light and key, never a timed window (Jeff 2026-12-09: "flashing light and
 * waiting for button presses"). "ARM ask ..." then "ARM asked s=..." or "ARM no via=...".
 *
 * A radio's adapter (c/k6/mod/arm_k6.h, radios/uv5rmini/mod/arm_mini.h) defines ARM_API (its
 * module API type, which starts with RADIO_API_PREFIX_FIELDS), ARM_KEY_TEXT (the go key as the
 * screen says it) and, for a BK4829, ARM_DTMF_COEF_INIT, includes this file and then defines the
 * arm_hw_* calls declared below. No function pointers and no statics: K6 modules have neither.
 * The screen's text keeps to the Mini's: four lines of up to ten characters, A-Z 0-9 . - space.
 * SPDX-License-Identifier: MIT */
#ifndef ARM_H
#define ARM_H
#include <stdint.h>
#include "radio_api.h"

#ifndef ARM_API
#error "define ARM_API (the radio's module API type) before including arm.h: use the radio's arm_*.h"
#endif
#ifndef ARM_KEY_TEXT
#error "define ARM_KEY_TEXT (the go key, as the screen names it) before including arm.h"
#endif
#ifndef ARM_KEY_NAME
#define ARM_KEY_NAME ARM_KEY_TEXT        /* the go key in the ready line */
#endif

#ifndef ARM_WAIT_S
#define ARM_WAIT_S 1800u                 /* the longest wait for a go: 30 minutes, then nothing runs */
#endif
#ifndef ARM_POLL_MS
#define ARM_POLL_MS 10u
#endif
#ifndef ARM_FLASH_ON_MS
#define ARM_FLASH_ON_MS 600u             /* the light: 600 ms lit, 400 ms dark */
#endif
#ifndef ARM_FLASH_MS
#define ARM_FLASH_MS 1000u
#endif
#ifndef ARM_REDRAW_MS
#define ARM_REDRAW_MS 5000u
#endif
#ifndef ARM_ALIVE_MS
#define ARM_ALIVE_MS 300000u             /* "ARM wait s=..." this often while armed */
#endif
#ifndef ARM_CLEAR_MS
#define ARM_CLEAR_MS 1000u               /* quiet this long: the channel is clear */
#endif
#ifndef ARM_DTMF_HITS
#define ARM_DTMF_HITS 3                  /* the digit in this many polls in a row (30 ms) */
#endif
#ifndef ARM_CUE_CLEAR_DBM
#define ARM_CUE_CLEAR_DBM -90            /* the cue keys only with the channel under this */
#endif
#ifndef ARM_CUE_BUSY_MS
#define ARM_CUE_BUSY_MS 30000u           /* a channel busy this long after the go: no cue */
#endif
#ifndef ARM_CUE_DELAY_MS
#define ARM_CUE_DELAY_MS 1500u           /* after the channel clears: a Pluto that just sent the
                                            DTMF go turns round to listen */
#endif
#ifndef ARM_CUE_UNIT_MS
#define ARM_CUE_UNIT_MS 48u              /* 25 wpm: AG7EW and 4 units of carrier first, ~2.5 s,
                                            inside `pluto cue`'s 1.5-15 s burst */
#endif
#ifndef ARM_CUE_HZ
#define ARM_CUE_HZ 800u
#endif
#ifndef ARM_CUE_REG70
#define ARM_CUE_REG70 0xBC00u            /* tone 1 on, its gain (mod/fstv.c's cue, 12-14) */
#endif
#ifndef ARM_CALL
#define ARM_CALL "AG7EW"
#endif
/* the tone detector's 16 coefficients, 128 cos(2 pi f / fs) for the 8 DTMF tones and their second
   harmonics. The FD6818's (the K6's, c/k6/mod/c4lock.c, a DTMF go proven on the radio 11-18); a
   BK4829 adapter gives the BK4829 stock set-up's (radios/uv21/base/bk.c) */
#ifndef ARM_DTMF_COEF_INIT
#define ARM_DTMF_COEF_INIT {0x6F, 0x6C, 0x67, 0x62, 0x50, 0x46, 0x3A, 0x2D, \
                            0x41, 0x35, 0x27, 0x16, 0xE4, 0xCD, 0xB5, 0xA0}
#endif

#ifndef ARM_ON_READY
#define ARM_ON_READY(a) ((void)(a))      /* a module's own line after the ready line (keygo's) */
#endif

#define ARM_NO 0                         /* no go: nothing of the test may run */
#define ARM_GO_KEY 1
#define ARM_GO_DTMF 2

/* arm_hw_key's answers */
#define ARM_K_NONE 0
#define ARM_K_GO 1                       /* the go key (the Mini's UP; any key on the K6) */
#define ARM_K_CANCEL 2                   /* the key that says no (the Mini's EXIT) */
#define ARM_K_OTHER 3                    /* any other key: ignored */

typedef struct arm_cfg {
  const char *name;                      /* what is loaded, as the screen's top line says it */
  uint32_t wait_s;                       /* the longest wait for the go (0: ARM_WAIT_S) */
  uint32_t hz;                           /* the bench channel: tuned while armed (the DTMF go) and the
                                            cue's; 0 stays where the radio is */
  int dtmf;                              /* the DTMF digit (0-9) that is a go too; -1 none */
  int clear_dbm;                         /* arm once the channel has been under this for ARM_CLEAR_MS
                                            (a module sent over the air); 0 arms at once */
  int cue;                               /* 1: after the go, the cue (AG7EW in Morse on hz) */
  int cable_out;                         /* 1: the screen asks for the cable out before the key */
} arm_cfg_t;

typedef struct arm {
  const ARM_API *api;
  uint32_t saved;                        /* the adapter's: what arm_hw_light(-1) puts back */
  uint32_t t_ready, t_go;                /* api->ms() at the ready and go lines */
  char l2[22], l3[22], ln[64];
} arm_t;

/* the adapter's calls */
static int arm_hw_key(arm_t *a);                                 /* ARM_K_* now */
static void arm_hw_show(arm_t *a, const char *const *l, int n);  /* the whole screen, n <= 4 */
static void arm_hw_light(arm_t *a, int on);                      /* 1 lit, 0 dark, -1 as found */
static int arm_hw_stop(arm_t *a);                                /* nonzero: stop now */
static int arm_hw_tx_on(arm_t *a, uint32_t max_ms);              /* keyed on the tuned channel at
                                                                    the lowest setting: 0, or < 0 */
static void arm_hw_tx_off(arm_t *a);

static inline void arm_init(arm_t *a, const ARM_API *api) {
  a->api = api;
  a->saved = 0;
  a->t_ready = a->t_go = 0;
  a->l2[0] = a->l3[0] = a->ln[0] = 0;
}

static inline char *arm_put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

/* n / d by shifts (the K6's M0 has no divide, and a module no runtime library) */
static inline uint32_t arm_udiv(uint32_t n, uint32_t d) {
  uint32_t q = 0, bit = 1;
  if (!d) return 0;
  while (d < n && !(d & 0x80000000u)) {
    d <<= 1;
    bit <<= 1;
  }
  for (; bit; bit >>= 1, d >>= 1)
    if (n >= d) {
      n -= d;
      q |= bit;
    }
  return q;
}

static inline char *arm_num(char *p, int32_t v) {
  static const uint32_t ten[10] = {1000000000u, 100000000u, 10000000u, 1000000u, 100000u,
                                   10000u, 1000u, 100u, 10u, 1u};
  uint32_t u = v < 0 ? (uint32_t)-v : (uint32_t)v;
  int i, any = 0;
  if (v < 0) *p++ = '-';
  for (i = 0; i < 10; i++) {
    char c = '0';
    while (u >= ten[i]) {
      u -= ten[i];
      c++;
    }
    if (c != '0' || any || i == 9) {
      *p++ = c;
      any = 1;
    }
  }
  *p = 0;
  return p;
}

static inline void arm_say(arm_t *a, const char *s) { a->api->say(s); }

static inline void arm_screen(arm_t *a, const char *name, const char *s1, const char *s2,
                              const char *s3) {
  const char *l[4];
  l[0] = name ? name : "";
  l[1] = s1;
  l[2] = s2;
  l[3] = s3;
  arm_hw_show(a, l, 4);
}

static inline int arm_rssi_dbm(arm_t *a) {
  return radio_rssi2((const radio_api_t *)a->api) / 2;
}

/* the tone detector as a DTMF receiver (c/k6/mod/c4lock.c's set-up): REG_09 the coefficients,
   REG_21 the stock radios' DTMF value, REG_24 enabled, DTMF (not single tone), 14 symbols. Its
   result in REG_0B: bit 12 a symbol now, bits 11-8 its code ("1" = 1) */
static inline void arm_dtmf_on(arm_t *a, uint16_t *r21, uint16_t *r24) {
  static const uint8_t coef[16] = ARM_DTMF_COEF_INIT;
  const ARM_API *api = a->api;
  int i;
  *r21 = api->fd_read(0x21);
  *r24 = api->fd_read(0x24);
  for (i = 0; i < 16; i++) api->fd_write(0x09, (uint16_t)((i << 12) | coef[i]));
  api->fd_write(0x21, 0x06D8);
  api->fd_write(0x24, (uint16_t)(0x8000u | (24u << 7) | 0x40u | 0x20u | 0x10u | 0x0Eu));
}

static inline int arm_dtmf_code(arm_t *a) {
  uint16_t b = a->api->fd_read(0x0B);
  return b & 0x1000u ? (b >> 8) & 15 : -1;
}

static inline void arm_dtmf_off(arm_t *a, uint16_t r21, uint16_t r24) {
  a->api->fd_write(0x24, r24);
  a->api->fd_write(0x21, r21);
}

static inline void arm_line_no(arm_t *a, const char *via) {
  arm_say(a, via[0] == 't' ? "ARM no via=timeout" : via[0] == 'c' ? "ARM no via=cancel" : "ARM no via=stop");
}

/* The wait. go_text/then_text: the screen's lines 2 and 3 while it waits. -> ARM_GO_KEY,
   ARM_GO_DTMF, or ARM_NO (*via: "timeout", "cancel", "stop"). dtmf < 0: no detector. */
static inline int arm_wait(arm_t *a, const arm_cfg_t *c, const char *s1, const char *s2,
                           const char *s3, int dtmf, const char **via) {
  const ARM_API *api = a->api;
  uint32_t t0 = api->ms(), drawn = t0, alive = t0, flip = t0 + ARM_FLASH_ON_MS, wait_ms;
  uint16_t r21 = 0, r24 = 0;
  int held = 1, hits = 0, rc = ARM_NO, k, lit = 1;
  wait_ms = (c->wait_s ? c->wait_s : ARM_WAIT_S) * 1000u;
  *via = "timeout";
  if (dtmf >= 0) arm_dtmf_on(a, &r21, &r24);
  arm_screen(a, c->name, s1, s2, s3);
  arm_hw_light(a, 1);
  for (;;) {
    uint32_t t = api->ms();
    if (arm_hw_stop(a)) {
      *via = "stop";
      break;
    }
    if (t - t0 >= wait_ms) break;
    k = arm_hw_key(a);
    if (k == ARM_K_NONE) {
      if (held == 2) {
        rc = ARM_GO_KEY;
        break;
      }
      if (held == 3) {
        *via = "cancel";
        break;
      }
      held = 0;
    } else if (!held) {                  /* a press that began while armed: its release counts */
      held = k == ARM_K_GO ? 2 : k == ARM_K_CANCEL ? 3 : 1;
    }
    if (dtmf >= 0) {
      hits = arm_dtmf_code(a) == dtmf ? hits + 1 : 0;
      if (hits >= ARM_DTMF_HITS) {
        rc = ARM_GO_DTMF;
        break;
      }
    }
    if ((int32_t)(t - flip) >= 0) {      /* the light: ARM_FLASH_ON_MS lit, the rest dark */
      lit = !lit;
      flip = t + (lit ? ARM_FLASH_ON_MS : ARM_FLASH_MS - ARM_FLASH_ON_MS);
      arm_hw_light(a, lit);
    }
    if (t - drawn >= ARM_REDRAW_MS) {    /* nothing else stays on the screen */
      drawn = t;
      arm_screen(a, c->name, s1, s2, s3);
    }
    if (t - alive >= ARM_ALIVE_MS) {
      char *p = arm_put(a->ln, "ARM wait s=");
      alive = t;
      arm_num(p, (int32_t)arm_udiv(t - t0, 1000u));
      arm_say(a, a->ln);
    }
    api->delay_us(ARM_POLL_MS * 1000u);
  }
  if (dtmf >= 0) arm_dtmf_off(a, r21, r24);
  arm_hw_light(a, -1);
  return rc;
}

/* the cue: AG7EW in Morse (tone 1 keyed in REG_70) on the bench channel, after the channel has
   been clear ARM_CLEAR_MS and ARM_CUE_DELAY_MS more. -> 0 sent, -9 the channel stayed busy,
   or tx_on's refusal */
static inline int arm_cue(arm_t *a, const arm_cfg_t *c) {
  static const uint8_t morse[36] = {
      0x05, 0x18, 0x1A, 0x0C, 0x02, 0x12, 0x0E, 0x10, 0x04, 0x17, 0x0D, 0x14,
      0x07, 0x06, 0x0F, 0x16, 0x1D, 0x0A, 0x08, 0x03, 0x09, 0x11, 0x0B, 0x19,
      0x1B, 0x1C, 0x3F, 0x2F, 0x27, 0x23, 0x21, 0x20, 0x30, 0x38, 0x3C, 0x3E}; /* A-Z 0-9: a
      leading 1, then the elements from the top, 1 a dah */
  const ARM_API *api = a->api;
  const char *s;
  uint32_t t0 = api->ms(), quiet = t0, t;
  int rc, i;
  if (c->hz) api->tune(c->hz, 1);
  for (;;) {                             /* the sender's carrier (a DTMF go, its ID) gone */
    t = api->ms();
    if (arm_rssi_dbm(a) >= ARM_CUE_CLEAR_DBM) quiet = t;
    if (t - quiet >= ARM_CLEAR_MS) break;
    if (t - t0 >= ARM_CUE_BUSY_MS || arm_hw_stop(a)) return -9;
    api->delay_us(ARM_POLL_MS * 1000u);
  }
  for (t = api->ms(); api->ms() - t < ARM_CUE_DELAY_MS;) api->delay_us(ARM_POLL_MS * 1000u);
  api->fd_write(0x70, 0);
  api->fd_write(0x71, (uint16_t)(ARM_CUE_HZ * 1032444u / 100000u));
  rc = arm_hw_tx_on(a, 8000u);
  if (rc == 0) {
    t = api->ms() + 4u * ARM_CUE_UNIT_MS;           /* 4 units of carrier first */
    while ((int32_t)(api->ms() - t) < 0) api->delay_us(1000);
    for (s = ARM_CALL; *s; s++) {
      int v = *s >= 'A' && *s <= 'Z' ? morse[*s - 'A'] : *s >= '0' && *s <= '9' ? morse[26 + *s - '0'] : 0;
      for (i = 7; i > 0 && !(v >> i); i--) {}
      while (i-- > 0) {
        api->fd_write(0x70, ARM_CUE_REG70);
        t += ((v >> i) & 1 ? 3u : 1u) * ARM_CUE_UNIT_MS;
        while ((int32_t)(api->ms() - t) < 0) api->delay_us(1000);
        api->fd_write(0x70, 0);
        t += (i ? 1u : 3u) * ARM_CUE_UNIT_MS;
        while ((int32_t)(api->ms() - t) < 0) api->delay_us(1000);
      }
    }
    arm_hw_tx_off(a);
  }
  api->fd_write(0x70, 0);
  api->fd_write(0x71, 0);
  return rc;
}

/* Arm, wait for the go, cue. -> ARM_GO_KEY or ARM_GO_DTMF (the test runs now), or ARM_NO
   (nothing of the test runs: the module returns) */
static inline int arm_go(arm_t *a, const arm_cfg_t *c) {
  const ARM_API *api = a->api;
  const char *via;
  char *p;
  int rc, dtmf = c->dtmf >= 0 && c->dtmf <= 9 ? c->dtmf : -1;
  if (c->hz) api->tune(c->hz, 1);
  if (c->clear_dbm) {                    /* an upload's own carrier first: gone */
    uint32_t t0 = api->ms(), quiet = t0, t;
    arm_screen(a, c->name, "ARMING", "CHANNEL", "BUSY");
    for (;;) {
      t = api->ms();
      if (arm_rssi_dbm(a) >= c->clear_dbm) quiet = t;
      if (t - quiet >= ARM_CLEAR_MS) break;
      if (arm_hw_stop(a) || t - t0 >= (c->wait_s ? c->wait_s : ARM_WAIT_S) * 1000u) {
        arm_line_no(a, arm_hw_stop(a) ? "stop" : "timeout");
        arm_screen(a, c->name, "NO GO", "NOTHING", "SENT");
        return ARM_NO;
      }
      api->delay_us(ARM_POLL_MS * 1000u);
    }
  }
  arm_put(arm_put(a->l2, c->cable_out ? "PULL CABLE" : "PRESS "), c->cable_out ? "" : ARM_KEY_TEXT);
  if (c->cable_out)
    arm_put(arm_put(a->l3, "THEN "), ARM_KEY_TEXT);
  else if (dtmf >= 0)
    arm_num(arm_put(a->l3, "OR DTMF "), dtmf);
  else
    a->l3[0] = 0;
  p = arm_put(a->ln, "ARM ready name=");
  for (const char *s = c->name ? c->name : "-"; *s && p < a->ln + 24; s++) *p++ = *s == ' ' ? '_' : *s;
  p = arm_put(arm_put(p, " go="), ARM_KEY_NAME);
  p = arm_num(arm_put(p, " dtmf="), dtmf);
  p = arm_num(arm_put(p, " cue="), c->cue ? 1 : 0);
  arm_num(arm_put(p, " wait_s="), (int32_t)(c->wait_s ? c->wait_s : ARM_WAIT_S));
  arm_screen(a, c->name, "ARMED", a->l2, a->l3);   /* the screen first, then the line */
  a->t_ready = api->ms();
  arm_say(a, a->ln);
  ARM_ON_READY(a);
  rc = arm_wait(a, c, "ARMED", a->l2, a->l3, dtmf, &via);
  if (rc == ARM_NO) {
    arm_line_no(a, via);
    arm_screen(a, c->name, "NO GO", "NOTHING", "SENT");
    return ARM_NO;
  }
  a->t_go = api->ms();
  p = arm_put(a->ln, rc == ARM_GO_KEY ? "ARM go via=key s=" : "ARM go via=dtmf s=");
  arm_num(p, (int32_t)arm_udiv(a->t_go - a->t_ready, 1000u));
  arm_say(a, a->ln);
  if (c->cue) {
    int r;
    arm_screen(a, c->name, "GO", "SENDING ID", "");
    r = arm_cue(a, c);
    arm_num(arm_put(a->ln, "ARM cue rc="), r);
    arm_say(a, a->ln);                   /* (with the cable out nobody hears it) */
  }
  arm_screen(a, c->name, "GO", "RUNNING", "");
  return rc;
}

/* A hands-on step inside a test: s1, s2 on the screen, then PRESS KEY; the light flashes until
   the go key is pressed and let go (no DTMF: Jeff's hands are on the radio). -> 1, or 0 (cancel,
   stop, or c->wait_s gone) */
static inline int arm_ask(arm_t *a, const arm_cfg_t *c, const char *s1, const char *s2) {
  const char *via;
  char *p = arm_put(a->ln, "ARM ask ");
  uint32_t t0 = a->api->ms();
  p = arm_put(p, s1);
  if (s2[0]) arm_put(arm_put(p, " "), s2);
  arm_say(a, a->ln);
  arm_put(arm_put(a->l3, "PRESS "), ARM_KEY_TEXT);
  if (arm_wait(a, c, s1, s2, a->l3, -1, &via) == ARM_NO) {
    arm_line_no(a, via);
    return 0;
  }
  arm_num(arm_put(a->ln, "ARM asked s="), (int32_t)arm_udiv(a->api->ms() - t0, 1000u));
  arm_say(a, a->ln);
  return 1;
}

#endif
