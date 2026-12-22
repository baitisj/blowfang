/* fmssb.c: speech as frequency-only SSB from the UV-5R Mini on image 10, no flash
 * (docs/bk-ssb-test-plan.md, Probe 2a-ii; mod/fskdc_probe.c found the control, run mini-fskdc2).
 *
 * The BK4829's FSK modulator, sending a payload of ones at 50 baud with the least preamble and a
 * sync word of ones, holds its "one" side, and REG_70's 7-bit gain (0x80 | g) then sets how far
 * the carrier sits above its plain place, at audio rates (a 32/96 square wave kept its full swing
 * to the bus's ~1.7 kHz). fmssb_seq.h (tools/mini_fmssb.py) holds one gain a write: a speech
 * clip's instantaneous frequency (or a test sweep), FS_DIAL_HZ added, through the measured
 * gain-to-Hz table. A USB receiver with its dial FS_DIAL_HZ over the plain carrier hears the
 * speech hard-clipped (no amplitude: that would need REG_36 keyed, a new image).
 *
 * One over on 440.850 MHz under the image's 10 s: AG7EW in Morse (800 Hz tone, 30 wpm), the
 * modulator started and FS_LEAD_MS for its preamble, the FS_N writes paced at FS_RATE on the
 * 100 us clock, the modulator stopped, AG7EW again.
 *   fms start hz=440850000 pa=1 bat=NNN n=N rate=R dial=D text=...
 *   fms key rc=0 r40=XXXX
 *   fms play t=MS                        (ms from key-up)
 *   fms end rc=N late=L ms=MS            (late: writes skipped because their slot had passed)
 *   -D FS_PA=1  -D FS_HZ=440850000  -D FS_LEAD_MS=600
 * -D FS_SPLIT=K plays a longer clip as two overs: AG7EW, writes 0..K-1, a re-key (the modulator
 * started again with its lead), writes K..FS_N-1, AG7EW ("fms rekey t=MS" between them).
 * -D FS_CW_SSB=1 (image 11, a clip with an envelope): the IDs are sent inside the SSB as real CW,
 * not as the 800 Hz FM tone (which a USB receiver hears as a spread of 800 Hz sidebands): the
 * modulator holds FS_CW_G (a FS_CW_NOTE_HZ note on the dial) and REG_36's bias keys it, the
 * amplifier off (CW_MUTE) between elements; FS_CW_PARK_MS into each gap the carrier parks at g 0
 * (89 Hz on the dial, under the passband), so the bias's slow fall is all a receiver hears.
 * -D FS_FAST=W (image 12 on, --level 6, a clip with a driver-gain envelope): the
 * clip's writes go over the module's own bus writer (mod/bus_fast.h, W passes a half bit), checked
 * first ("fms fast wait=W us10=T", T tenths of a microsecond a write; "fms fast no": the image's
 * writes instead), and are paced on timer 2's 21.3 us counts instead of the
 * 100 us clock, so 6,000 and 8,000 writes a second fit.
 * -D FS_LIVE (a clip written by tools/mini_ssblive.py; with FS_FAST and FS_CPU_MHZ=120): the clip
 * is speech, and the writes are made from it on the radio while they are sent, 8,000 a second,
 * the FFTs on the chip's FFT block (mod/ssblive.h; LV_ITERS and LV_DRIVE there).
 * Build: tools/mini_mod.py build ../mod/fmssb.c --level 4 -o fmssb.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#ifdef FS_CPU_MHZ
#include "cpu_clk.h"                       /* -D FS_CPU_MHZ=96|120 (build --level 6): faster writes */
#endif
#ifdef FS_SEQ_ALT
#include "fmssb_seq_alt.h"   /* a clip mini_fmssb.py wrote beside this file (bench builds; CI's envelope build) */
#else
#include "fmssb_seq.h"
#endif

#ifdef FS_FAST
#include "bus_fast.h"
#if !FS_ENV_DIV || !defined(FS_ENVG)
#error "FS_FAST is for a clip with a driver-gain envelope (mini_fmssb.py --gains)"
#endif
#define T2_CNT (*(volatile uint32_t *)0x1E0604u)   /* the image's clock: 46,875 Hz, 16 bits, only read */
#define STEP_T2 ((uint32_t)((46875ull * 65536ull) / FS_RATE))
#endif

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef FS_HZ
#define FS_HZ 440850000u
#endif
#ifndef FS_PA
#define FS_PA 1u
#endif
#ifndef FS_BUS_N
#define FS_BUS_N 200u     /* writes timed for the "fms bus" line (fewer in the simulator) */
#endif
#ifndef FS_LEAD_MS
#define FS_LEAD_MS 600u
#endif
#ifndef FS_ENV_DIV
#define FS_ENV_DIV 0u                      /* the clip carries no envelope (image 10's way) */
#endif
#ifndef FS_SPLIT
#define FS_SPLIT 0u
#endif
#ifndef FS_CW_SSB
#define FS_CW_SSB 0u
#endif
#ifndef FS_CW_G
#define FS_CW_G 28u      /* tools/data/fskhold_cal.json: 689 + 21.7 x 28 = 1297 Hz over the plain carrier */
#endif
#define FS_CW_NOTE_HZ 697 /* FS_CW_G's place less FS_DIAL_HZ (600) */
#ifndef FS_CW_PARK_MS
#define FS_CW_PARK_MS 20u
#endif
#define CW_MUTE 64u       /* tools/data/bias_cal.json: at or under 72 the amplifier is off (the chip's leak) */
#if FS_CW_SSB && !FS_ENV_DIV
#error "FS_CW_SSB keys the bias: build with a clip that has an envelope (mini_fmssb.py --env) on image 11"
#endif
#define OVER_MS 9800u
#define CW_WORD 8260u
#define CW_ON 0xBC00u
#define CW_UNIT_MS 40u
#define CW_N 52
#define STEP_Q16 ((uint32_t)((100000ull * 65536ull / 10ull) / FS_RATE))   /* 100 us ticks a write, Q16 */
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};
#ifdef FS_LIVE
#ifndef FS_FAST
#error "FS_LIVE sends 8,000 writes a second: build with -D FS_FAST=W too"
#endif
#define SEQ_AT(i) 0u                       /* the carrier parked until the first block is out */
#define ENV_AT(i) 0xC3u
#else
#define SEQ_AT(i) FS_SEQ[i]
#define ENV_AT(i) FS_ENV[(i) / FS_ENV_DIV]
#endif
#if FS_SPLIT
_Static_assert(FS_SPLIT < FS_N, "FS_SPLIT inside the clip");
_Static_assert((uint64_t)FS_SPLIT * 10000u / FS_RATE + FS_LEAD_MS * 10u + CW_N * CW_UNIT_MS * 10u + 4000u
               + FS_CW_SSB * 3200u < OVER_MS * 10u, "the first part, its lead and an ID must fit one over");
_Static_assert((uint64_t)(FS_N - FS_SPLIT) * 10000u / FS_RATE + FS_LEAD_MS * 10u + CW_N * CW_UNIT_MS * 10u + 4000u
               + FS_CW_SSB * 3200u < OVER_MS * 10u, "the second part, its lead and an ID must fit one over");
#else
_Static_assert((uint64_t)FS_N * 10000u / FS_RATE + FS_LEAD_MS * 10u + 2u * CW_N * CW_UNIT_MS * 10u + 4000u
               + FS_CW_SSB * 6400u < OVER_MS * 10u, "the clip, its lead and two IDs must fit one over");
#endif

static const mm_api_t *A;
static uint32_t t0, t_next, pa_on;
static int stopped;
static char ln[120];

static int chores(void) {
  if ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll()) stopped = 1;
  return stopped;
}

static int wait_ticks(uint32_t ticks) {
  uint32_t n = 0;
  if (stopped) return -1;
  t_next += ticks;
  while ((int32_t)(A->ticks() - t_next) < 0) {
    if ((++n & 63u) == 0 && chores()) return -1;
    A->delay_us(200);
  }
  return 0;
}

#if !FS_CW_SSB
static int cw_id(void) {
  int i;
  A->fd_write(0x71, CW_WORD);
  for (i = 0; i < CW_N; i++) {
    A->fd_write(0x70, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? CW_ON : 0);
    if (wait_ticks(CW_UNIT_MS * 10u)) break;
  }
  A->fd_write(0x70, 0);
  return stopped ? -1 : 0;
}
#endif

#if FS_CW_SSB
/* AG7EW as CW inside the SSB: the modulator is running; key-down writes the note then the bias,
   key-up drops the bias and, FS_CW_PARK_MS later, parks the carrier at g 0 */
static int cw_ssb(void) {
  uint32_t i, on, was = 0, mute = CW_MUTE < pa_on ? CW_MUTE : 0u;
  for (i = 0; i < CW_N; i++) {
    on = CW_UNITS[i >> 5] >> (i & 31) & 1u;
    if (on && !was) {
      A->fd_write(0x70, (uint16_t)(0x80u | FS_CW_G));
      A->fd_write(0x36, (uint16_t)(pa_on << 8 | 0xD7u));
    } else if (!on && was) {
      A->fd_write(0x36, (uint16_t)(mute << 8 | 0xD7u));
      if (wait_ticks(FS_CW_PARK_MS * 10u)) break;
      A->fd_write(0x70, 0x80u);
      if (wait_ticks((CW_UNIT_MS - FS_CW_PARK_MS) * 10u)) break;
      was = on;
      continue;
    }
    if (wait_ticks(CW_UNIT_MS * 10u)) break;
    was = on;
  }
  A->fd_write(0x36, (uint16_t)(mute << 8 | 0xD7u));
  wait_ticks(FS_CW_PARK_MS * 10u);
  A->fd_write(0x70, 0x80u);
  return stopped ? -1 : 0;
}
#endif

static void fsk_start(uint32_t g) {
  uint32_t i;
  A->fd_write(0x70, 0);
  A->fd_write(0x58, 0x00E9u);            /* direct FSK, as the data link */
  A->fd_write(0x72, 0x0204u);            /* 50 baud: 20 ms a bit */
  A->fd_write(0x5A, 0xFFFFu);            /* the sync word all ones */
  A->fd_write(0x5B, 0xFFFFu);
  A->fd_write(0x5C, 0x5625u);            /* no CRC */
  A->fd_write(0x5D, (uint16_t)(63u << 8));
  A->fd_write(0x70, (uint16_t)(0x80u | g));
  A->fd_write(0x59, 0xC000u);            /* the least preamble, 2-byte sync; FIFOs cleared */
  A->fd_write(0x59, 0x0000u);
  for (i = 0; i < 32u; i++) A->fd_write(0x5F, 0xFFFFu);   /* 512 ones: 10 s at 50 baud */
  A->fd_write(0x59, 0x0800u);            /* send */
}

static void fsk_stop(void) {
  A->fd_write(0x59, 0x0000u);
  A->fd_write(0x02, 0);
  A->fd_write(0x58, 0);
  A->fd_write(0x72, 0x60CBu);
  A->fd_write(0x70, 0);
}

/* REG_36 keyed (image 11 on): the bias for write i, never over the pa the image keyed with; the
   low byte is the stock low power's gain, as the image wants it */
static void env_set(uint32_t i) {
#if FS_ENV_DIV && defined(FS_ENVG)
  /* image 12 on (mini_fmssb.py --gains): the bias held at FS_PA, FS_ENV the driver-gain codes
     (REG_36's low byte; a byte a write, so 11 s at 4,000 writes a second still fits a module) */
  uint32_t b = FS_PA;
  A->fd_write(0x36, (uint16_t)((b < pa_on ? b : pa_on) << 8 | ENV_AT(i)));
#elif FS_ENV_DIV
  uint32_t b = FS_ENV[i / FS_ENV_DIV];
  A->fd_write(0x36, (uint16_t)((b < pa_on ? b : pa_on) << 8 | 0xD7u));
#else
  (void)i;
#endif
}

static void env_full(void) {
#if FS_ENV_DIV
  A->fd_write(0x36, (uint16_t)(pa_on << 8 | 0xD7u));   /* the ID at the keyed level */
#endif
}

#ifdef FS_FAST
static uint32_t fast_ok, key_t, fast_us10;
#ifdef FS_LIVE
#include "ssblive.h"
#endif

#ifndef FS_LIVE
/* play() over the module's own bus. Before each write: inside the over's time still (past it the
   image has keyed down, and REG_36 is not to be touched). The image's clock is asked every 64
   writes, far inside timer 2's 1.4 s round, which also keeps its own over time and feeds the watchdog.
   The keys wait for the part's end: one look at them takes the image 0.54 ms, four slots. */
static uint32_t play_fast(uint32_t from, uint32_t to) {
  uint32_t i, late = 0, due = 0, frac = 0, now = 0, b = pa_on < FS_PA ? pa_on : FS_PA;
  uint16_t last = (uint16_t)T2_CNT, c;
  for (i = from; i < to; i++) {
    uint32_t next = due;                 /* timer counts from the clip's start: this slot's, the next's */
    frac += STEP_T2;
    next += frac >> 16;
    frac &= 0xFFFFu;
    if ((i & 63u) == 63u && A->ticks() - key_t >= OVER_MS * 10u - 100u) break;
    do {
      c = (uint16_t)T2_CNT;
      now += (uint16_t)(c - last);
      last = c;
    } while ((int32_t)(now - due) < 0);
    due = next;
    if ((int32_t)(now - next) >= 0) { late++; continue; }
    if (i % FS_ENV_DIV == 0u) bf_write(0x36u, b << 8 | FS_ENV[i / FS_ENV_DIV], FS_FAST);
    else bf_write(0x70u, 0x80u | FS_SEQ[i], FS_FAST);
  }
  t_next = A->ticks();
  chores();
  return late;
}
#endif

/* the fast bus, before the key-up: every envelope byte one the image's gate takes (its driver
   gains at or under D7's), and the chip taking fast writes right */
static void fast_check(void) {
#ifdef FS_LIVE
  const uint32_t codes = sizeof SL_LADDER / sizeof *SL_LADDER;
#define CODE_AT(k) SL_LADDER[k].code
#else
  const uint32_t codes = sizeof FS_ENV;
#define CODE_AT(k) FS_ENV[k]
#endif
  uint32_t i, t;
  char *p;
  fast_ok = 1;
  for (i = 0; i < codes; i++)
    if ((CODE_AT(i) & 0xC0u) != 0xC0u || (CODE_AT(i) & 0x38u) > 0x10u) fast_ok = 0;
  if (fast_ok) fast_ok = (uint32_t)bf_ok(A, FS_FAST);
  p = mm_put(ln, fast_ok ? "fms fast wait=" : "fms fast no wait=");
  p = mm_int(p, FS_FAST);
  if (fast_ok) {
    uint32_t v = A->fd_read(0x38);
    t = A->ticks();
    for (i = 0; i < 200u; i++) bf_write(0x38u, v, FS_FAST);
    p = mm_put(p, " us10=");
    fast_us10 = (A->ticks() - t) * 5u;
    mm_int(p, (int32_t)fast_us10);
  }
  A->say_q(ln);
}
#endif

static uint32_t play(uint32_t from, uint32_t to) {
#ifdef FS_LIVE
  return lv_play(from, to);
#else
  uint32_t i, late = 0, acc = 0, base;
#ifdef FS_FAST
  if (fast_ok) return play_fast(from, to);
#endif
  base = A->ticks();
  for (i = from; i < to; i++) {
    uint32_t due = base + (acc >> 16);
    acc += STEP_Q16;
    /* a write whose next slot has already begun is skipped: the clip keeps its time (a slow bus
       costs writes, never pitch or length) */
    if ((int32_t)(A->ticks() - (base + (acc >> 16))) >= 0) { late++; continue; }
    while ((int32_t)(A->ticks() - due) < 0) {}
#if FS_ENV_DIV
    /* every FS_ENV_DIV-th slot sets the envelope in REG_70's place (two writes would not fit a
       slot: the frequency holds one slot longer) */
    if (i % FS_ENV_DIV == 0u) {
      env_set(i);
      continue;
    }
#endif
    A->fd_write(0x70, (uint16_t)(0x80u | FS_SEQ[i]));
    if ((i & 511u) == 511u && chores()) break;
  }
  t_next = A->ticks();
  return late;
#endif
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  const char *l[4] = {"SSB VOICE", "440.850 TX", FS_ENV_DIV ? "ENVELOPE" : "FREQ ONLY", "EXIT: STOP"};
  uint16_t s58, s59, s5a, s5b, s5c, s5d, s70, s71, s72;
  uint32_t late = 0;
  int rc;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  api->tune(FS_HZ, 1);
  s58 = api->fd_read(0x58);
  s59 = api->fd_read(0x59);
  s5a = api->fd_read(0x5A);
  s5b = api->fd_read(0x5B);
  s5c = api->fd_read(0x5C);
  s5d = api->fd_read(0x5D);
  s70 = api->fd_read(0x70);
  s71 = api->fd_read(0x71);
  s72 = api->fd_read(0x72);
  p = mm_put(ln, "fms start hz=");
  p = mm_int(p, (int32_t)FS_HZ);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)FS_PA);
  p = mm_put(p, " bat=");
  p = mm_int(p, (int32_t)api->batt());
  p = mm_put(p, " n=");
  p = mm_int(p, (int32_t)FS_N);
  p = mm_put(p, " rate=");
  p = mm_int(p, (int32_t)FS_RATE);
  p = mm_put(p, " dial=");
  p = mm_int(p, (int32_t)FS_DIAL_HZ);
  p = mm_put(p, " env=");
  p = mm_int(p, (int32_t)FS_ENV_DIV);
  p = mm_put(p, " text=");
  mm_put(p, FS_TEXT);
  api->say(ln);
  api->lines(l, 4);
#ifdef FS_CPU_MHZ
  if (api->level < 6 || cpu_clk_set(api, FS_CPU_MHZ) != (int)FS_CPU_MHZ) {
    api->say("fms cpu refused");
    return -1;
  }
#endif
  {
    /* what one REG_70 write costs at this clock (unkeyed: the register only, nothing sent) */
    uint32_t i, b0 = api->ticks();
    for (i = 0; i < FS_BUS_N; i++) api->fd_write(0x70, s70);
    p = mm_put(ln, "fms bus us=");
    p = mm_int(p, (int32_t)((api->ticks() - b0) * 100u / FS_BUS_N));
    p = mm_put(p, " mhz=");
#ifdef FS_CPU_MHZ
    mm_int(p, (int32_t)cpu_clk_mhz());
#else
    mm_int(p, 48);
#endif
    api->say_q(ln);
  }
#ifdef FS_FAST
  fast_check();
#endif
#ifdef FS_LIVE
  if (!fast_ok || !lv_check(fast_us10)) {           /* no other way to send it: not keyed */
    api->tune(FS_HZ, 1);
#ifdef FS_CPU_MHZ
    cpu_clk_restore(api);
#endif
    api->say("fms live no");
    return -3;
  }
#endif

  pa_on = api->tx_pa_max();
  if (pa_on > FS_PA) pa_on = FS_PA;
  rc = api->tx_on(OVER_MS, FS_PA);
  p = mm_put(ln, "fms key rc=");
  p = mm_int(p, rc);
  p = mm_put(p, " r40=");
  mm_hex(p, api->fd_read(0x40), 4);
  api->say_q(ln);
  t0 = t_next = api->ticks();
#ifdef FS_FAST
  key_t = t0;
#endif
  if (rc) stopped = 1;
#if FS_CW_SSB
  if (!stopped) {
    api->fd_write(0x36, (uint16_t)((CW_MUTE < pa_on ? CW_MUTE : 0u) << 8 | 0xD7u));
    fsk_start(0);                        /* the lead parked at g 0, the amplifier off */
    if (!wait_ticks(FS_LEAD_MS * 10u) && !cw_ssb() && !wait_ticks(3000u)) {
#else
  if (!stopped && !cw_id()) {
    fsk_start(SEQ_AT(0));
    env_set(0);
    if (!wait_ticks(FS_LEAD_MS * 10u)) {
#endif
#if FS_CW_SSB
      api->fd_write(0x70, (uint16_t)(0x80u | SEQ_AT(0)));   /* slot 0's gain, as fsk_start sets it */
#endif
      p = mm_put(ln, "fms play t=");
      mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
      api->say_q(ln);
      late = play(0, FS_SPLIT ? FS_SPLIT : FS_N);
    }
#if !(FS_CW_SSB && !FS_SPLIT)
    env_full();
    fsk_stop();
#endif
#if FS_SPLIT
    api->tx_off();                       /* the image's 10 s cap: key up again for the rest */
    if (!stopped) {
      rc = api->tx_on(OVER_MS, FS_PA);
      t_next = api->ticks();
#ifdef FS_FAST
      key_t = t_next;
#endif
      p = mm_put(ln, "fms rekey rc=");
      p = mm_int(p, rc);
      p = mm_put(p, " t=");
      mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
      api->say_q(ln);
      if (rc) stopped = 1;
    }
    if (!stopped) {
      fsk_start(SEQ_AT(FS_SPLIT));
      env_set(FS_SPLIT);
      if (!wait_ticks(FS_LEAD_MS * 10u)) late += play(FS_SPLIT, FS_N);
#if !FS_CW_SSB
      env_full();
      fsk_stop();
#endif
    }
#endif
#if FS_CW_SSB
    /* the modulator still runs: mute, a gap, AG7EW as CW */
    api->fd_write(0x36, (uint16_t)((CW_MUTE < pa_on ? CW_MUTE : 0u) << 8 | 0xD7u));
    if (!stopped && !wait_ticks(3000u)) cw_ssb();
#else
    if (!stopped && !wait_ticks(2000u)) cw_id();
#endif
  }
  fsk_stop();
  api->tx_off();
  api->fd_write(0x58, s58);
  api->fd_write(0x59, s59);
  api->fd_write(0x5A, s5a);
  api->fd_write(0x5B, s5b);
  api->fd_write(0x5C, s5c);
  api->fd_write(0x5D, s5d);
  api->fd_write(0x70, s70);
  api->fd_write(0x71, s71);
  api->fd_write(0x72, s72);
  api->tune(FS_HZ, 1);
#ifdef FS_CPU_MHZ
  cpu_clk_restore(api);
#endif
  p = mm_put(ln, "fms end rc=");
  p = mm_int(p, stopped ? -2 : 0);
  p = mm_put(p, " late=");
  p = mm_int(p, (int32_t)late);
  p = mm_put(p, " ms=");
  mm_int(p, (int32_t)((api->ticks() - t0) / 10u));
  api->say(ln);
  l[2] = stopped ? "STOPPED" : "DONE";
  api->lines(l, 4);
  return stopped ? -2 : 0;
}
