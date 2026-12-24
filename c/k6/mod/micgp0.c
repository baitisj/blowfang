/* micgp0: the K6's own mic read as the chip's raw converter stream on GP0, keyed with the PA
   off, cable out (2026-12-23, docs/k6-mic-probe.md "GP0 mic stream"), beside the beep-pin route
   mickrec uses, so one take compares the two.

   Why: mic sotto (micsotto) was parked over its sound, and the measured gap was the beep-pin
   converter's own noise (about 24 dB quiet SNR, k6-micsotto). Tyler Carr's flux_radio PR 46
   reads the FD6818's mic converter before any of the chip's audio path: REG_34 code 12 puts its
   1-bit stream on GP0 (PB1), a comparator gates TIM3 with it (gp0gate.h), and he measured
   45.5 dB. This records that route, then (MG_AB 1) the PA11 route of mickrec for as long again,
   in the same keyed state and the same sound, for tools/k6_micprobe.py to set side by side.

   The run, as mickrec's (whose cue and screens it keeps): PULL CABLE / THEN ANY KEY; a quiet
   second on the bench frequency; the K6 calls AG7EW in CW there; the job's Pluto hears it and
   sends the sound on SOUND_HZ (the bench radio plays it at the mic); once that carrier has
   stayed HOLD_MS the K6 keys up with the PA OFF (tx_on, tx_pa(0): the core's guards), sets the
   mic converter (REG_30 bit 2, and bit 9 for the AF DAC the PA11 half reads), the mic gains
   (REG_18 bits 15-11 = MG_PGA, bits 2-0 = MG_18LO; REG_7D = MIC_SENS), REG_50 bit 15 (the
   transmit audio muted, as Tyler's recipe), GP0 = the converter stream (REG_34 = 12, REG_33
   bit 8 clear), AF select SEL, and records:
     GP0: a sample every STEP clocks of TIM15 (12,000 at 96 MHz = 8 kHz), the stream's sum over
     it (+-STEP at all ones or zeros); a late read (an interrupt, the PA check) is scaled back to
     STEP, and one later than 1.5 STEP fills the slots it covered with its mean.
     PA11: mickrec's one-pin converter (pa11adc.h), W 200 turns a sample (about 8 kHz).
   Each sample less a running mean, kept as 16-bit samples (MG_RAW 1: for measuring; the scratch
   holds about a second of the two) or as IMA ADPCM (MG_RAW 0: four times as long, for
   listening; the coder adds its own noise, about 25 dB). Key-down; the clip's carrier gone, a
   last CW ID. Then PLUG CABLE IN / THEN ANY KEY, and the lines:
     micgp0 start 30=bff1 18=f80d 34=000d 33=9100 rx=1a46d650
     micgp0 keyed 30=c1fa now=c3fe 36=007f 18=fe0f 7d=e95f
     p 0000 0123...                          (the samples: 26 bytes a line, GP0's first)
     micgp0 g n=0e10 t=0fa0 f=2ee0 r=ffd2 o=000 l=0002 x=001 m=1
     micgp0 a n=0e10 t=0fa8 f=9c40 r=6a30 o=000 l=0000 x=000 m=1
     micgp0 done
   g = GP0, a = PA11: n samples, t their 100 us ticks (the whole half's, settling included, times
   their share), f full scale (STEP; W * W), r the rest
   level (the running mean at the start, 16 bits), o samples clipped (to fff), l the latest read
   in clocks (GP0), x reads later than 1.5 STEP (to fff), m 1 raw / 0 ADPCM.

   MG_KEYGO 1 (2026-12-24, the IC-7100 taken): the sound is the operator's, a phone playing the
   tone file at the mic, and the take is an armed test (c/common/arm.h, docs/armed-tests.md):
   START TONE / ARMED / PULL CABLE / THEN HOLD * 3S, KEY (the keypad's auto-lock: it is off
   for the run once unlocked, and put back) with the backlight held on and the LED
   flashing, "ARM ready" said while the cable is still in, and one key press the go; then the
   quiet second, the call, the recording at once (no carrier to wait for), and the last call. The
   rest as above.

   The mic is never on the air: its bit is set only while REG_36 says the PA is off, and that is
   read again every 512 samples. Writes, all put back: REG_18, REG_30, REG_33, REG_34, REG_47,
   REG_48, REG_50, REG_7D, the tuning, PA11's mode, speed and output bit, PB1's mode and pull,
   PB2, the comparator, TIM3 and TIM15 and their clocks. Returns the samples kept, or -11 (GP0
   would not drive: REG_33 bit 8 or REG_34 refused), -10 (TIM3 or TIM15 in use), -9 (no sound), -8 (scratch under 1 KB), -7 (no key), -6 (a key mid-run), -5
   (the PA would not go off, or REG_30 did not take the bits), -4 (the bench frequency busy),
   -3 (tx_on refused), -2 (not on the bench frequency), -1 (no screen or transmitter). Level 13.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 13
#endif
#define K6_MODULE_OPT s
#include "../k6_mod.h"
#include "micadc.h"
#include "pa11adc.h"
#include "cableout.h"
#include "gp0gate.h"
#if MG_KEYGO
/* the level-18 keypad locks itself 10 s after the last key, under a module too, and a locked
   keypad reads as no key (a module can't tell before level 19): the screen says how to unlock */
#define ARM_KEY_TEXT "HOLD * 3S, KEY"
#include "arm_k6.h"
#endif

#define AMP (1u << 2)
#ifndef SOUND_HZ
#define SOUND_HZ 445850000u
#endif
#ifndef BENCH_HZ
#define BENCH_HZ 440850000u
#endif
#ifndef MG_AB
#define MG_AB 1 /* 1: the PA11 route after GP0's, as long again */
#endif
#ifndef MG_RAW
#define MG_RAW 1 /* 1: 16-bit samples; 0: IMA ADPCM, four times as long */
#endif
#ifndef STEP
#define STEP 12000u /* CPU clocks a GP0 sample: 8 kHz at 96 MHz */
#endif
#ifndef PRE
#define PRE 1100u /* samples before the ones kept (PA11's coupling capacitor settles) */
#endif
#ifndef MAX_BYTES
#define MAX_BYTES 14560u
#endif
#ifndef MG_KEYGO
#define MG_KEYGO 0 /* 1: the operator's sound, started by a key (no sound carrier) */
#endif
#ifndef MG_EARLYGATE
#define MG_EARLYGATE 0 /* 1 (bench): the comparator and timers set up before keying up */
#endif
#ifndef MG_NOWAIT
#define MG_NOWAIT 0 /* 1 (bench, cable in, no sound): no key, no sound carrier, no replug key */
#endif
#ifndef HOLD_MS
#define HOLD_MS 5000u
#endif
#ifndef WAIT_MS
#define WAIT_MS 300000u
#endif
#ifndef KEY_WAIT_MS
#define KEY_WAIT_MS 1200000u
#endif
#ifndef SETTLE_US
#define SETTLE_US 300000u /* after the chip's set-up, before the first sample (Tyler waited 600 ms) */
#endif
#ifndef SEL
#define SEL 4u
#endif
#ifndef MIC_SENS
#define MIC_SENS 31u /* REG_7D [4:0] */
#endif
#ifndef MG_PGA
#define MG_PGA 31u /* REG_18 [15:11], the mic converter's gain (Tyler: 31) */
#endif
#ifndef MG_18LO
#define MG_18LO 7u /* REG_18 [2:0] (Tyler: 7 over the default 5 is 7.5 dB more, no more noise) */
#endif
#ifndef MG_50
#define MG_50 0x8000u /* REG_50 bits set while recording */
#endif
#ifndef GAIN
#define GAIN 1 /* digital, both routes */
#endif
#ifndef DROP_MS
#define DROP_MS 1000u
#endif
#define RSSI_ON -90 /* dBm: the sound's carrier is sent weak */
#define HOLD 3u
#define W 200u
#define AF_DAC 0x0200u
#define GP0_MIC 12u
#define CW_TEXT "AG7EW"
#define UNIT_US 60000u /* 20 wpm */
#define TX_MS 20000u

static uint32_t rd(uint32_t a) { return *(volatile uint32_t *)a; }
static void wr(uint32_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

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

static int rssi(const k6_api_t *api) { return KM_RSSI_DBM(api->fd_read(0x67)); }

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

/* the call: the CW ID at full power on the bench frequency, keyed down after. 0 or a negative error */
static int call(const k6_api_t *api) {
  const char *s;
  int e;
  if (rssi(api) >= RSSI_ON) return -4; /* never onto a busy channel */
  if (api->tx_on(TX_MS) != 0) return -3;
  e = hold(api, 0, 5);
  for (s = CW_TEXT; *s && !e; s++) {
    int cd = code_of(*s), b;
    for (b = 31; !(cd >> b); b--) {}
    while (b-- && !e) {
      e = hold(api, 1, (cd >> b) & 1 ? 3 : 1);
      if (!e) e = hold(api, 0, b ? 1 : 3);
    }
  }
  api->tx_off();
  return e;
}

#if !MG_RAW
/* IMA ADPCM, the standard coder: 4 bits a sample */
typedef struct {
  int32_t pred, index;
} ima_t;

static uint32_t ima_step(int32_t index) {
  static const uint16_t STEPS[89] = {
      7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
      31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
      130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
      544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
      2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
      9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
  return STEPS[index];
}

static uint32_t ima_code(ima_t *s, int32_t x) {
  int32_t step = (int32_t)ima_step(s->index), d = x - s->pred, q = step >> 3;
  uint32_t c = 0;
  if (d < 0) {
    c = 8;
    d = -d;
  }
  if (d >= step) {
    c |= 4;
    d -= step;
    q += step;
  }
  if (d >= step >> 1) {
    c |= 2;
    d -= step >> 1;
    q += step >> 1;
  }
  if (d >= step >> 2) {
    c |= 1;
    q += step >> 2;
  }
  s->pred += c & 8 ? -q : q;
  if (s->pred > 32767) s->pred = 32767;
  if (s->pred < -32768) s->pred = -32768;
  s->index += (c & 4) ? (int32_t)(2 * (c & 3)) + 2 : -1;
  if (s->index < 0) s->index = 0;
  if (s->index > 88) s->index = 88;
  return c;
}
#endif

/* where the samples go: 16 bits each, or 4-bit ADPCM codes */
typedef struct {
  uint8_t *buf;
  uint32_t at; /* samples kept so far, both routes */
#if !MG_RAW
  ima_t ima;
#endif
} sink_t;

static void keep(sink_t *k, int32_t x) {
#if MG_RAW
  k->buf[2 * k->at] = (uint8_t)x;
  k->buf[2 * k->at + 1] = (uint8_t)((uint32_t)x >> 8);
#else
  uint32_t code = ima_code(&k->ima, x);
  if (k->at & 1u) {
    k->buf[k->at >> 1] |= (uint8_t)(code << 4);
  } else {
    k->buf[k->at >> 1] = (uint8_t)code;
  }
#endif
  k->at++;
}

typedef struct {
  uint32_t n, ticks, full, over, late, lates;
  int32_t rest;
} half_t;

/* x less the running mean, times GAIN, clipped and counted */
static int32_t clip(int32_t x, half_t *h) {
  x *= GAIN;
  if (x > 32767 || x < -32768) {
    x = x < 0 ? -32768 : 32767;
    h->over++;
  }
  return x;
}

/* the GP0 half: n samples (after PRE), 0 or -5 (the PA came on) */
static int rec_gp0(const k6_api_t *api, sink_t *k, half_t *h) {
  gg_t was, now;
  uint32_t i = 0, t0 = 0, reads = 0;
  uint16_t due;
  int32_t mean = 0, x = 0;
  t0 = api->ticks(); /* (before the first read: no API call but the PA check inside the timed loop) */
  was = gg_read();
  due = (uint16_t)(was.t + STEP);
  while (i < PRE + h->n) {
    uint32_t dt, slots;
    int32_t s;
    while ((int16_t)(due - gg_now()) > 0) {}
    now = gg_read();
    dt = (uint16_t)(now.t - was.t);
    s = gg_sum(was, now);
    was = now;
    if (dt > STEP + 64u || dt + 64u < STEP) { /* scaled back to STEP clocks */
      uint32_t m = gg_udiv((uint32_t)(s < 0 ? -s : s) * (STEP >> 4) + (dt >> 5), dt >> 4);
      s = s < 0 ? -(int32_t)m : (int32_t)m;
    }
    if (dt > STEP && dt - STEP > h->late) h->late = dt - STEP;
    slots = gg_udiv(dt + STEP / 2u, STEP); /* the slots this read covered */
    if (!slots) slots = 1;
    if (slots > 1) h->lates++;
    due = (uint16_t)(due + slots * STEP);
    while (slots-- && i < PRE + h->n) {
      if (i < 3) mean = s << 6;
      mean += ((s << 6) - mean) >> (i < 64 ? 4 : 8); /* (quick at first: sample 0 may sit on a peak) */
      if (i == PRE) h->rest = mean >> 6;
      if (i >= PRE) {
        x = clip(s - (mean >> 6), h);
        keep(k, x);
      }
      i++;
    }
    if (!(++reads & 511u) && (api->fd_read(0x36) & 0x0080u)) return -5;
  }
  h->ticks = gg_udiv(((api->ticks() - t0) & 0xFFFFu) * h->n, PRE + h->n); /* the kept samples' share */
  return 0;
}

/* the PA11 half (mickrec's converter): n samples (after PRE), 0 or -5 (the PA came on) */
static int rec_pa11(const k6_api_t *api, uint32_t m_in, sink_t *k, half_t *h) {
  pa11_t c = {0, 0, 0, 0};
  uint32_t i, t0 = api->ticks();
  int32_t mean = 0;
  for (i = 0; i < PRE + h->n; i++) {
    int32_t y = (int32_t)pa11_sample(m_in, HOLD, W, &c) << 5;
    if (!(i & 511u) && (api->fd_read(0x36) & 0x0080u)) return -5;
    if (i < 3) mean = y; /* (the first two samples are not yet differences) */
    mean += (y - mean) >> 5;
    if (i < PRE) continue;
    if (i == PRE) h->rest = mean >> 5;
    keep(k, clip((y - mean) >> 5, h));
  }
  h->ticks = gg_udiv(((api->ticks() - t0) & 0xFFFFu) * h->n, PRE + h->n);
  return 0;
}

typedef struct {
  uint32_t s30, now, s36, r18;
  uint32_t csr, cr1, smcr, moder, ht; /* the gate as the GP0 half starts: COMP CSR, TIM3 CR1/SMCR, GPIOB
                                         MODER, and TIM3's and TIM15's counts over about 1 ms (h << 16 | t) */
} keyed_t;

/* keyed with the PA off: both halves. 0 or a negative error; keyed down and every register put back */
static int record(const k6_api_t *api, uint32_t m_in, sink_t *k, half_t *g, half_t *a, keyed_t *o) {
  uint16_t r18 = api->fd_read(0x18), r33 = api->fd_read(0x33), r34 = api->fd_read(0x34), r47 = api->fd_read(0x47),
           r48 = api->fd_read(0x48), r50 = api->fd_read(0x50), r7d = api->fd_read(0x7D);
  gg_saved_t gs;
  uint32_t want;
  int e = 0, gate = 0;
  if (MG_EARLYGATE) { /* (bench: the gate set up before keying, as gp0diag does) */
    if (gg_start(&gs) < 0) return -10;
    gate = 1;
  }
  if (rssi(api) >= RSSI_ON || api->tx_on(TX_MS) != 0) { /* never onto a busy channel */
#if MG_EARLYGATE
    gg_stop(&gs);
#endif
    return rssi(api) >= RSSI_ON ? -4 : -3;
  }
  if (api->tx_pa(0) < 0) e = -5;
  if (!e) {
    o->s30 = api->fd_read(0x30);
    if ((o->s36 = api->fd_read(0x36)) & 0x0080u) e = -5; /* the PA is still on: no mic bit */
  }
  want = (o->s30 | MIC_ADC | (MG_AB ? AF_DAC : 0u)) & 0xFFFFu;
  if (!e && api->fd_read(0x30) != want && api->fd_write(0x30, (uint16_t)want) != 0) mic_bus_write(api, 0x30, want);
  if (!e && (o->now = api->fd_read(0x30)) != want) e = -5;
  if (!e) {
    o->r18 = (r18 & 0x07F8u) | (MG_PGA << 11) | MG_18LO;
    api->fd_write(0x18, (uint16_t)o->r18);
    api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | MIC_SENS));
    api->fd_write(0x50, (uint16_t)(r50 | MG_50));
    /* GP0 driven, from REG_33 as it reads now: keying lit the red TX LED (bit 5), and the core
       refuses a write that changes any bit but 8 and 0 (2026-12-24: the first takes wrote the
       value read before tx_on, so the write was refused and GP0 never drove PB1) */
    api->fd_write(0x34, (uint16_t)((r34 & ~0x000Fu) | GP0_MIC));
    if (api->fd_write(0x33, (uint16_t)(api->fd_read(0x33) & ~0x0100u)) != 0 || (api->fd_read(0x33) & 0x0100u) ||
        (api->fd_read(0x34) & 0x000Fu) != GP0_MIC)
      e = -11;
  }
  if (!e) {
    if (MG_AB) {
      api->fd_write(0x47, (uint16_t)((r47 & ~0x0F00u) | (SEL << 8)));
      api->fd_write(0x48, (uint16_t)(r48 | 0x03F0u));
    }
    if (!gate && gg_start(&gs) < 0) {
      e = -10;
    } else {
      gg_t g0, g1;
      gate = 1;
      api->delay_us(SETTLE_US);
      o->csr = GG_R(GG_COMP);
      o->cr1 = GG_R(GG_TIM3 + GG_CR1);
      o->smcr = GG_R(GG_TIM3 + GG_SMCR);
      o->moder = GG_R(GG_GPIOB + 0x00u);
      g0 = gg_read();
      while ((uint16_t)(gg_now() - g0.t) < 48000u) {}
      g1 = gg_read();
      o->ht = (uint32_t)(uint16_t)(g1.h - g0.h) << 16 | (uint16_t)(g1.t - g0.t);
    }
  }
  if (!e) e = rec_gp0(api, k, g);
  if (gate) gg_stop(&gs);
  if (!e && MG_AB) e = rec_pa11(api, m_in, k, a);
  if (o->s30 && api->fd_read(0x30) != o->s30 && api->fd_write(0x30, (uint16_t)o->s30) != 0)
    mic_bus_write(api, 0x30, o->s30);
  api->fd_write(0x33, (uint16_t)((api->fd_read(0x33) & ~0x0101u) | (r33 & 0x0101u))); /* GP0's bits only */
  api->fd_write(0x34, r34);
  api->fd_write(0x50, r50);
  api->fd_write(0x18, r18);
  api->fd_write(0x47, r47);
  api->fd_write(0x48, r48);
  api->fd_write(0x7D, r7d);
  api->tx_off();
  return e;
}

static void say_half(const k6_api_t *api, char *line, char tag, const half_t *h) {
  char *p = put(line, "micgp0 ");
  *p++ = tag;
  p = hexn(put(p, " n="), h->n, 4);
  p = hexn(put(p, " t="), h->ticks, 4);
  p = hexn(put(p, " f="), h->full, 4);
  p = hexn(put(p, " r="), (uint32_t)h->rest, 4);
  p = hexn(put(p, " o="), h->over > 0xFFFu ? 0xFFFu : h->over, 3);
  p = hexn(put(p, " l="), h->late, 4);
  p = hexn(put(p, " x="), h->lates > 0xFFFu ? 0xFFFu : h->lates, 3);
  p = hexn(put(p, " m="), MG_RAW, 1);
  *p = 0;
  api->say(line);
}

int k6_main(const k6_api_t *api) {
  uint32_t moder = rd(PA11_GPIOA + PA11_MODER), odr = rd(PA11_GPIOA + PA11_ODR) & (1u << PA11_PIN),
           ospeed = rd(PA11_GPIOA + PA11_OSPEEDR), amp = rd(MIC_GPIOB + PA11_ODR) & AMP, home = api->rx_hz(),
           m_in = moder & ~(3u << (2 * PA11_PIN)), room = 0, t0, t1 = 0, bytes, total, i, j;
  int wide = api->fd_read(0x43) == 0x3028; /* (as gp0cap.c tells the filter) */
  char *line = (char *)(((uint32_t)api->scratch(&room) + 3) & ~3u), *p;
  sink_t k;
  half_t g, a;
  keyed_t o;
  int ret = 0, e = 0;
#if MG_KEYGO
  arm_t arm;
  arm_cfg_t ac;
  int lock = -1;
#else
#if !MG_NOWAIT
  uint32_t up = 0;
#endif
#endif
  if (api->level < 6) return -1;
  g.n = g.ticks = g.over = g.late = g.lates = 0; /* (no memset or struct copies: no runtime library) */
  a.n = a.ticks = a.over = a.late = a.lates = 0;
  g.rest = a.rest = 0;
  o.s30 = o.now = o.s36 = o.r18 = 0;
  o.csr = o.cr1 = o.smcr = o.moder = o.ht = 0;
  g.full = STEP;
  a.full = W * W;
  if (room < 1024) return -8;
  bytes = room - 68;
  if (bytes > MAX_BYTES) bytes = MAX_BYTES;
  bytes -= bytes % 26u;
  total = MG_RAW ? bytes / 2u : 2u * bytes;
  g.n = MG_AB ? total / 2u : total;
  a.n = MG_AB ? total - g.n : 0;
  k.buf = (uint8_t *)line + 64;
  k.at = 0;
#if !MG_RAW
  k.ima.pred = k.ima.index = 0;
#endif
  p = hexn(put(line, "micgp0 start 30="), api->fd_read(0x30), 4);
  p = hexn(put(p, " 18="), api->fd_read(0x18), 4);
  p = hexn(put(p, " 34="), api->fd_read(0x34), 4);
  p = hexn(put(p, " 33="), api->fd_read(0x33), 4);
  p = hexn(put(p, " rx="), home, 8);
  *p = 0;
  api->say(line);
  if (home != BENCH_HZ) return -2;
  wr(MIC_GPIOB + MIC_BRR, AMP);
  wr(PA11_GPIOA + PA11_OSPEEDR, ospeed | (3u << (2 * PA11_PIN)));
#if MG_KEYGO
  /* the shared armed test (c/common/arm.h): START TONE / ARMED / PULL CABLE / THEN ANY
     KEY, the backlight held on and the LED flashing; "ARM ready" while the cable is still in */
  ac.name = "START TONE"; /* the sound first (the screen keeps to ten characters a line) */
  ac.wait_s = KEY_WAIT_MS / 1000u;
  ac.hz = 0;
  ac.dtmf = -1;
  ac.clear_dbm = 0;
  ac.cue = 0;
  ac.cable_out = 1;
  if (api->level >= 18) { /* no auto-lock for the run (once unlocked, the keys stay live), put back */
    lock = api->setting(KM_SET_LOCK, -1, 0);
    if (lock > 0) api->setting(KM_SET_LOCK, 0, 0);
  }
  arm_init(&arm, api);
  if (arm_go(&arm, &ac) == ARM_NO) {
#else
  co_show(api, "MICGP0 CABLE OUT", "PULL CABLE", "THEN ANY KEY");
  if (!MG_NOWAIT && co_key(api, KEY_WAIT_MS) < 0) {
#endif
    ret = -7;
    goto out;
  }
  co_show(api, "MICGP0 CABLE OUT", MG_KEYGO ? "TONES PLAYING" : "QUIET PLEASE", "CALLING");
  /* a quiet second on the bench frequency, then the call */
  for (t0 = t1 = api->ms(); api->ms() - t0 < 30000u && api->ms() - t1 < 1000u;) {
    if (rssi(api) >= RSSI_ON) t1 = api->ms();
    api->delay_us(20000);
  }
  e = call(api);
  if (e) {
    ret = e;
    goto out;
  }
#if !MG_KEYGO && !MG_NOWAIT
  co_show(api, "MICGP0 CABLE OUT", "QUIET PLEASE", "WAITING");
  /* the sound: a carrier on SOUND_HZ that stays HOLD_MS (its ID over, the sound on) */
  api->tune(SOUND_HZ, wide);
  t0 = api->ms();
  for (;;) {
    if (rssi(api) < RSSI_ON) {
      up = 0;
    } else if (!up) {
      up = 1;
      t1 = api->ms();
    } else if (api->ms() - t1 >= HOLD_MS) {
      break;
    }
    if (api->key_poll()) e = -6;
    else if (api->ms() - t0 >= WAIT_MS) e = -9;
    if (e) break;
    api->delay_us(20000);
  }
  api->tune(home, wide);
  api->delay_us(300000);
#endif
  if (!e) {
    co_show(api, "MICGP0 CABLE OUT", MG_KEYGO ? "TONES PLAYING" : "QUIET PLEASE", "RECORDING");
    e = record(api, m_in, &k, &g, &a, &o);
  }
  if (!e) { /* the clip's carrier gone DROP_MS, then the last ID */
#if !MG_KEYGO && !MG_NOWAIT
    api->tune(SOUND_HZ, wide);
    for (t0 = t1 = api->ms(); api->ms() - t0 < WAIT_MS && api->ms() - t1 < DROP_MS;) {
      if (rssi(api) >= RSSI_ON) t1 = api->ms();
      api->delay_us(20000);
    }
    api->tune(home, wide);
    api->delay_us(300000);
#endif
    call(api);
  }
  ret = e ? e : (int)k.at;
out:
  api->tx_off();
#if MG_KEYGO
  arm_hw_light(&arm, -1); /* the backlight's setting as found (arm_go held it on) */
  if (lock > 0) api->setting(KM_SET_LOCK, lock, 0);
#endif
  api->tune(home, wide); /* (REG_30 whole again: the core's receive word) */
  wr(PA11_GPIOA + PA11_MODER, moder);
  wr(PA11_GPIOA + PA11_OSPEEDR, ospeed);
  wr(PA11_GPIOA + PA11_BSRR, odr ? 1u << PA11_PIN : 1u << (PA11_PIN + 16));
  if (amp) wr(MIC_GPIOB + MIC_BSRR, AMP);
  if (ret != -7) {
    co_show(api, "MICGP0 CABLE OUT", "PLUG CABLE IN", "THEN ANY KEY");
    if (!MG_NOWAIT) co_key(api, KEY_WAIT_MS);
    co_show(api, "MICGP0 CABLE OUT", "SENDING", "");
    api->delay_us(1000000);
    p = hexn(put(line, "micgp0 keyed 30="), o.s30, 4);
    p = hexn(put(p, " now="), o.now, 4);
    p = hexn(put(p, " 36="), o.s36, 4);
    p = hexn(put(p, " 18="), o.r18, 4);
    p = hexn(put(p, " 7d="), MIC_SENS, 2);
    *p = 0;
    api->say(line);
    p = hexn(put(line, "micgp0 gate csr="), o.csr, 8);
    p = hexn(put(p, " cr1="), o.cr1, 4);
    p = hexn(put(p, " smcr="), o.smcr, 4);
    p = hexn(put(p, " ht="), o.ht, 8);
    *p = 0;
    api->say(line);
    p = hexn(put(line, "micgp0 gate moder="), o.moder, 8);
    *p = 0;
    api->say(line);
  }
  if (ret > 0) {
    uint32_t used = MG_RAW ? 2u * k.at : (k.at + 1u) / 2u;
    for (i = 0; i < used; i += 26) {
      p = hexn(put(line, "p "), i, 4);
      *p++ = ' ';
      for (j = i; j < i + 26 && j < used; j++) p = hexn(p, k.buf[j], 2);
      *p = 0;
      api->say(line);
      api->delay_us(15000); /* the serial port drains */
    }
    say_half(api, line, 'g', &g);
    if (MG_AB) say_half(api, line, 'a', &a);
  }
  api->say("micgp0 done");
  return ret;
}
