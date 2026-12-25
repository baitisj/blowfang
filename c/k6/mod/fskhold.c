/* fskhold: what REG_70's tone-2 gain does to the K6's carrier while the FSK modem holds one bit,
   for the USB transceiver's polar SSB (docs/k6-usbvfo.md). Polar SSB moves the carrier by the
   speech's instantaneous frequency, and on this chip family the way to move it fast and finely
   is the FSK modulator held on its "one" side with REG_70's gain setting the offset, as the
   Mini's fskdc_probe.c found for its BK4829 (radios/uv5rmini/mod/fskdc_probe.c, FD_CURVE). This
   measures the same table on our K6's FD6818: gain -> Hz above the plain carrier.

   One over on the pager's own frequency (rx_hz: 440.850 on the bench; 430-450 MHz or the 145.750
   test channel only), at the radio's low power, about 8.5 s:
     AG7EW in MCW (800 Hz, 30 wpm)
     plain carrier, FH_BASE_MS                          the reference
     the modem on, sending ones at FH_BAUD, FH_LEAD_MS  (preamble and sync go by)
     holds of REG_70 = 0x80 | g, g = 0, FH_STEP, ... 127, FH_HOLD_MS each
     g = 64 with the modem's output inverted, FH_HOLD_MS (the "zero" side: the other way?)
     modem off, 200 ms, AG7EW again, key down.
   The Pluto records the carrier (decode step "carrier"); the steps are each FH_HOLD_MS long, in
   order, so the staircase lines up by itself. Nothing is said while keyed: after the key-down
     K6 MOD say fh start hz=440850000 r58=xxxx r59=xxxx r70=xxxx r72=xxxx
     K6 MOD say fh seg NAME t=MS                        each segment's start, ms from the first ID
     K6 MOD say fh end rc=0
   -D FH_DELAY_MS=N waits N ms unkeyed first (the Pluto's capture starting).
   c/k6/mod/fskhold21.c (level 21: tx_hz) keys on FH_HZ instead (145.750 unless -D FH_HZ=N): 430-450 MHz or the 145.750 / 223.440
   test channels. The offset isn't the same on every band: the first USB test on 2 m (run
   k6-usbtrx-flash21-a) put the tones at about 0.48 of the 70 cm table's offsets.
   c/k6/mod/fskrw.c (FH_RW) holds REG_70 in other ways instead of the staircase, FH_RW_MS each:
   written once, rewritten with the same value about every 122 us (an fd_write and 20 us: the
   player's 8 kHz),
   every 250 us and every 1000 us, two gains alternating, and the bit clock dropped to 5 baud as
   usbtx.h does. The first USB test (k6-usbtrx-flash21-a), whose player writes REG_70 at every
   8 kHz sample, landed at about 0.48 of this table's offsets; these segments say why.
   c/k6/mod/fskmic.c (FH_MIC, level 20) holds g32 with the mic off, opens the mic (the SSB player
   needs it open), runs the staircase, closes it and holds g32 again: the player's carrier moved
   0.49-0.50 of this table's offsets at every gain (k6-ssbhold-a). Is the mic why?
   -D FH_BAUD=1200 FH_THEN5=1 starts the modem as usbtx.h does, at 1200 baud, and slows it to 5
   baud 60 ms later (k6-ssbhold-b: with the SSB player open, even fd_write's own g32 landed at
   half its offset, so something in usbtx.h's set-up halves it).
   Returns 0, -2 not on an allowed frequency, -3 tx_on refused, -4 a key.
   Put back: REG_58, 59, 5A-5D, 70, 71, 72 as found.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 4
#endif
#include "../k6_mod.h"
#if defined(FH_HZ) && K6_MODULE_LEVEL < 21
#error "FH_HZ needs tx_hz: build c/k6/mod/fskhold21.c"
#endif

#ifndef FH_STEP
#define FH_STEP 8u
#endif
#ifndef FH_GMAX
#define FH_GMAX 127u                      /* the staircase's top gain (-D FH_STEP=1 FH_GMAX=47: each gain) */
#endif
#ifndef FH_DELAY_MS
#define FH_DELAY_MS 0u                    /* unkeyed wait before the over (a recorder starting) */
#endif
#ifndef FH_HOLD_MS
#define FH_HOLD_MS 150u
#endif
#ifndef FH_BASE_MS
#define FH_BASE_MS 300u
#endif
#ifndef FH_LEAD_MS
#define FH_LEAD_MS 600u
#endif
#ifndef FH_BAUD
#define FH_BAUD 50u                       /* the bit clock while it sends ones: 20 ms a bit */
#endif
#ifndef FH_58
#define FH_58 0x00E9u                     /* direct FSK, as the Mini's probe */
#endif
#define FH_59 0x0000u
#define FH_5C 0x5625u                     /* no CRC */
#define FH_SLOW ((uint16_t)((FH_BAUD * 258111ul + 12500ul) / 25000ul))
#define FH_WORDS 32u
#define FH_INV 0x0200u                    /* REG_59: the modem's output inverted */
#define CW_WORD 8260u                     /* REG_71: 800 Hz */
#define CW_ON 0xBC00u                     /* REG_70: tone 1 on */
#define CW_UNIT_MS 40u                    /* 30 wpm */
#define CW_N 52                           /* AG7EW in units, first in bit 0, 1 = tone */
#define OVER_MS 10000u
#define NSEG 56
#ifndef FH_RW_MS
#define FH_RW_MS 300u
#endif
#define FH_SLOW5 ((uint16_t)((5u * 258111ul + 12500ul) / 25000ul))

static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};

typedef struct {
  const k6_api_t *api;
  uint32_t t0, next;
  int rc;
  int n;
  uint16_t seg_ms[NSEG];
  uint8_t seg_g[NSEG];                    /* 200 base, 201 lead, 202 inverted, 203 home */
} fh_t;

static int wait_ms(fh_t *f, uint32_t ms) {
  const k6_api_t *api = f->api;
  if (f->rc) return f->rc;
  f->next += ms;
  while ((int32_t)(api->ms() - f->next) < 0) {
    if (api->key_poll()) return f->rc = -4;
    api->delay_us(500);
  }
  return 0;
}

static void seg(fh_t *f, uint8_t g) {
  if (f->n < NSEG) {
    f->seg_ms[f->n] = (uint16_t)(f->api->ms() - f->t0);
    f->seg_g[f->n++] = g;
  }
}

static int cw_id(fh_t *f) {
  int i;
  f->api->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N && !f->rc; i++) {
    f->api->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    wait_ms(f, CW_UNIT_MS);
  }
  f->api->fd_write(0x70, 0);
  return f->rc;
}

static void fsk_start(fh_t *f) {
  const k6_api_t *api = f->api;
  uint32_t i;
  api->fd_write(0x70, 0);
  api->fd_write(0x58, FH_58);
  api->fd_write(0x72, FH_SLOW);
  api->fd_write(0x5A, 0xFFFFu);           /* the sync word all ones too */
  api->fd_write(0x5B, 0xFFFFu);
  api->fd_write(0x5C, FH_5C);
  api->fd_write(0x5D, (uint16_t)((2u * FH_WORDS - 1u) << 8));
  api->fd_write(0x70, 0x0080u);
  api->fd_write(0x59, FH_59 | 0xC000u);   /* both FIFOs cleared */
  api->fd_write(0x59, FH_59);
  for (i = 0; i < FH_WORDS; i++) api->fd_write(0x5F, 0xFFFFu);
  api->fd_write(0x59, FH_59 | 0x0800u);   /* send: ones at FH_BAUD outlast the over */
#ifdef FH_THEN5
  api->delay_us(60000u);                  /* as usbtx.h: started at FH_BAUD, then 5 baud */
  api->fd_write(0x72, FH_SLOW5);
#endif
}

#ifdef FH_RW
/* REG_70 = 0x80 | ga for FH_RW_MS, rewritten every us (0: once, 1: about every 122 us), alternating
   with gb */
static int rw_hold(fh_t *f, uint32_t ga, uint32_t gb, uint32_t us) {
  const k6_api_t *api = f->api;
  uint32_t n = 0, v = ga;
  if (f->rc) return f->rc;
  f->next += FH_RW_MS;
  api->fd_write(0x70, (uint16_t)(0x80u | ga));
  while ((int32_t)(api->ms() - f->next) < 0) {
    if ((++n & 63u) == 0 && api->key_poll()) return f->rc = -4;
    if (!us) {
      api->delay_us(500);
      continue;
    }
    api->delay_us(us > 125u ? us - 102u : 20u);   /* 1: one write each ~122 us, the player's 8 kHz */
    v = v == ga ? gb : ga;
    api->fd_write(0x70, (uint16_t)(0x80u | v));
  }
  return 0;
}

#define RW_N 10
static const uint8_t RW_A[RW_N] = {32, 32, 32, 32, 64, 32, 32, 32, 32, 32};
static const uint8_t RW_B[RW_N] = {32, 32, 32, 32, 64, 64, 64, 64, 32, 32};
static const uint16_t RW_US[RW_N] = {0, 1, 250, 1000, 1, 1000, 250, 1, 0, 1};
static const char RW_NAME[RW_N][8] = {
  "once32",
  "rw32",
  "rw32q",
  "rw32m",
  "rw64",
  "alt1m",
  "alt1q",
  "alt1",
  "s5once",
  "s5rw32",
};
#endif

static void fsk_stop(const k6_api_t *api) {
  api->fd_write(0x59, FH_59);
  api->fd_write(0x58, 0);
  api->fd_write(0x70, 0);
}

static char *hex4(char *p, uint32_t v) {
  int i;
  for (i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[(v >> i) & 15u];
  *p = 0;
  return p;
}

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

static char *dec(char *p, uint32_t v) {
  static const uint32_t p10[10] = {
    1000000000u,
    100000000u,
    10000000u,
    1000000u,
    100000u,
    10000u,
    1000u,
    100u,
    10u,
    1u,
  };
  int i, on = 0;
  for (i = 0; i < 10; i++) {
    char d = '0';
    while (v >= p10[i]) {
      v -= p10[i];
      d++;
    }
    if (d != '0' || on || i == 9) {
      *p++ = d;
      on = 1;
    }
  }
  *p = 0;
  return p;
}

int k6_main(const k6_api_t *api) {
  static const uint8_t regs[9] = {0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x70, 0x71, 0x72};
  static const char names[6][7] = {
    "base",
    "lead",
    "inv64",
    "home",
    "pre32",
    "post32",
  };
#ifdef FH_MIC
  int16_t micbuf[64];
  int mic_rc = -9;
#endif
  uint16_t keep[9];
#ifdef FH_HZ
  uint32_t hz = FH_HZ, g;
#else
  uint32_t hz = api->rx_hz(), g;
#endif
  char ln[64], *p;
  fh_t f;
  int i;

  if (api->level < K6_MODULE_LEVEL) return -1;
  if (!((hz >= 430000000u && hz <= 450000000u) || hz == 145750000u || hz == 223440000u)) return -2;
#ifdef FH_HZ
  if (api->tx_hz(hz)) return -2;
#endif
  for (i = 0; i < 9; i++) keep[i] = api->fd_read(regs[i]);
  f.api = api;
  f.rc = 0;
  f.n = 0;
  f.next = api->ms();
  if (FH_DELAY_MS && wait_ms(&f, FH_DELAY_MS)) return f.rc;
  if (api->tx_on(OVER_MS)) return -3;
  f.t0 = f.next = api->ms();
  if (!cw_id(&f)) {
    seg(&f, 200);
    if (!wait_ms(&f, FH_BASE_MS)) {
      seg(&f, 201);
      fsk_start(&f);
      if (!wait_ms(&f, FH_LEAD_MS)) {
#ifdef FH_MIC
        seg(&f, 204);                     /* g32 with the mic off, then the staircase with it on */
        api->fd_write(0x70, 0x80u | 32u);
        wait_ms(&f, FH_HOLD_MS);
        mic_rc = api->mic(KM_MIC_OPEN, micbuf, 64);
#endif
#ifdef FH_RW
        for (g = 0; g < RW_N && !f.rc; g++) {
          if (g == 8u) api->fd_write(0x72, FH_SLOW5);
          seg(&f, (uint8_t)(210u + g));
          rw_hold(&f, RW_A[g], RW_B[g], RW_US[g]);
        }
#else
        for (g = 0; !f.rc; g += FH_STEP) {
          if (g > FH_GMAX) g = FH_GMAX;
          seg(&f, (uint8_t)g);
          api->fd_write(0x70, (uint16_t)(0x80u | g));
          wait_ms(&f, FH_HOLD_MS);
          if (g == FH_GMAX) break;
        }
#ifdef FH_MIC
        api->mic(KM_MIC_CLOSE, 0, 0);
        if (!f.rc) {
          seg(&f, 205);
          api->fd_write(0x70, 0x80u | 32u);
          wait_ms(&f, FH_HOLD_MS);
        }
#endif
        if (!f.rc) {
          seg(&f, 202);
          api->fd_write(0x70, 0x80u | 64u);
          api->fd_write(0x59, FH_59 | 0x0800u | FH_INV);
          wait_ms(&f, FH_HOLD_MS);
        }
#endif
      }
      fsk_stop(api);
      if (!f.rc) {
        seg(&f, 203);
        if (!wait_ms(&f, 200u)) cw_id(&f);
      }
    }
  }
  fsk_stop(api);
  api->tx_off();
  for (i = 0; i < 9; i++) api->fd_write(regs[i], keep[i]);

  p = dec(put(ln, "fh start hz="), hz);
  p = hex4(put(p, " r58="), keep[0]);
  p = hex4(put(p, " r59="), keep[1]);
  p = hex4(put(p, " r70="), keep[6]);
  hex4(put(p, " r72="), keep[8]);
  api->say(ln);
#ifdef FH_MIC
  p = put(ln, mic_rc < 0 ? "fh mic open rc=-" : "fh mic open rc=");
  dec(p, (uint32_t)(mic_rc < 0 ? -mic_rc : mic_rc));
  api->say(ln);
#endif
  for (i = 0; i < f.n; i++) {
    p = put(ln, "fh seg ");
#ifdef FH_RW
    if (f.seg_g[i] >= 210) p = put(p, RW_NAME[f.seg_g[i] - 210]);
    else
#endif
    if (f.seg_g[i] >= 200) p = put(p, names[f.seg_g[i] - 200]);
    else p = dec(put(p, "g"), f.seg_g[i]);
    dec(put(p, " t="), f.seg_ms[i]);
    api->say(ln);
  }
  p = put(ln, f.rc ? "fh end rc=-" : "fh end rc=");
  dec(p, (uint32_t)-f.rc);
  api->say(ln);
  return f.rc;
}
