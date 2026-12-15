/* chirpcap: the K6's first chirp-modem test, chirp1 (2026-11-30, docs/k6-chirp.md). Receive
   only: the Pluto sends LoRa-style audio chirp packets (modem/chirp.py) on a grid of slots at a
   ladder of levels, and this records the start of every slot from PA11 (the beep pin as a one-pin
   converter on the FD6818's audio output, pa11adc.h, as micrec does) and dumps it on the serial
   line for `python3 -m modem.chirp report` to decode. It answers one question: does the chip's
   own receiver keep a chirp alive below the FM threshold, as our model says?

   -D CAP_HZ=hz listens there instead of the pager's frequency (wide filter) for as long as it runs:
   pigcap (docs/pigfsk.md) records modem/pigfsk.py's 16-FSK on 145.750 MHz the same way, the Pluto
   playing a cross-band repeater's 2 m output (Jeff 2026-12-15).

   SEL 1: the FM receiver's audio (chirpcap). LIN 1 (chirpcap_lin.c): AF select 4 with the mic ADC
   and TX DSP on while receiving (micadc.h), the channel's baseband before the FM demodulator.

   The run: once the upload's tail has gone (the channel quiet for a second), "chirp ready"; then
   the cue, the Pluto's opening MCW ID (a carrier CUE_OVER dB over the floor's highest reading in
   FLOOR_MS, and over CUE_DBM, rising, held CUE_HOLD_MS to CUE_MAX_MS), and its end;
   slot k starts LEAD_MS + k * SLOT_MS after that end. A slot: PRE samples to settle the
   converter (and set the gain: the slot's start is the Pluto silent, so its noise sets it), then
   the capture, about 8 kHz (200 turns a sample) for CAP_BYTES of 4-bit IMA ADPCM, the RSSI read
   once at the middle; then the lines:
     chirp start sel=1 30=bff1 43=3028 47=6040 48=82df
     chirp ready / chirp cue t=3a7c fl=69 th=61 / chirp no cue
     chirp w fl=69 th=61 hi=5e   (every 10 s of the cue's wait: the floor, the threshold and the
                                  highest reading in those 10 s, all -dBm in hex)
                                  t: the cue's end (ms, low 16 bits); the floor's highest
                                  reading and the cue's threshold (dBm, negated, hex)
     chirp s 05 g=03 n=3e70 t=4e6a rs=7e rm=5c over=0000 at=0012
                                  slot 05: gain shift, samples, their time in 100 us ticks, RSSI
                                  before and at the middle (dBm, negated, hex), clipped samples,
                                  how late the capture started (ms)
     c 05 0000 0123...            the capture from that byte, 24 bytes a line (a byte's low four
                                  bits are the earlier sample)
     chirp done n=30
   Writes, all put back: REG_30 (LIN: bits 2, 1 by micadc.h's rule), REG_47 (the select),
   REG_48 (AF gain at its most), PA11's mode, speed and output bit, PB2 (the speaker's amplifier,
   off: the pin's pulses reach it). Nothing is transmitted. Returns the slots recorded, or -8
   (scratch under 2 KB), -6 (a key), -5 (LIN: REG_30 would not take the bits), -4 (no cue). Level 4.
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 4
#endif
#define K6_MODULE_OPT s
#include "../k6_mod.h"
#include "micadc.h"
#include "pa11adc.h"

#define AMP (1u << 2)
#ifndef LIN
#define LIN 0
#endif
#if LIN
#define SEL 4u
#define TARGET 200u /* the baseband's noise this many counts: room for 40 dB of signal over it */
#else
#define SEL 1u
#define TARGET 1500u /* the FM receiver's hiss: as loud as the chirp gets */
#endif
/* the grid: modem/chirp.py's SLOT_S, LEAD_S, ROUNDS x steps (tests/test_k6_chirpcap.py checks) */
#ifndef SLOTS
#define SLOTS 48u
#endif
#ifndef SLOT_MS
#define SLOT_MS 6000u
#endif
#ifndef LEAD_MS
#define LEAD_MS 2000u
#endif
#ifndef CAP_BYTES
#define CAP_BYTES 8016u /* 16,032 samples, about 2.0 s */
#endif
#ifndef PRE
#define PRE 1100u /* samples before the ones kept: the 1 uF coupling capacitor settles */
#endif
#ifndef QUIET_WAIT_MS
#define QUIET_WAIT_MS 60000u
#endif
#ifndef CUE_WAIT_MS
#define CUE_WAIT_MS 240000u
#endif
#ifndef CUE_HOLD_MS
#define CUE_HOLD_MS 1000u
#endif
#ifndef CUE_DBM
#define CUE_DBM -112 /* the cue's threshold at the least */
#endif
#define CUE_OVER 8    /* and this many dB over the floor's highest reading (chirp1fm, 11-30: the
                         floor read -101 to -111 dBm, over -112, and the grid started on noise) */
#ifndef CUE_MAX_MS
#define CUE_MAX_MS 15000u /* a longer carrier is not the Pluto's ID: wait for the next */
#endif
#define FLOOR_MS 1000u
#define QUIET_DBM -85 /* the upload's tail: the Pluto sends it at -40 dB, about -68 dBm here */
#define HOLD 3u
#define W 200u
#define LINE 24u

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

/* IMA ADPCM, the standard coder: 4 bits a sample (as micrec) */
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

/* wait until ms() reaches t (a key: -6) */
static int until(const k6_api_t *api, uint32_t t) {
  while ((int32_t)(api->ms() - t) < 0) {
    if (api->key_poll()) return -6;
    api->delay_us(2000);
  }
  return 0;
}

/* one slot: settle, set the gain, record; -> the line's fields in *info */
typedef struct {
  uint32_t g, ticks, over;
  int rs, rm;
} slot_t;

static void capture(const k6_api_t *api, uint32_t m_in, uint8_t *rec, uint32_t n, slot_t *s) {
  pa11_t c = {0, 0, 0, 0};
  ima_t ima = {0, 0};
  int32_t mean = 0;
  uint32_t i, j, t0 = 0, acc = 0, g = 0;
  s->over = 0;
  s->rs = rssi(api);
  for (i = 0; i < PRE + n; i++) {
    int32_t y = (int32_t)pa11_sample(m_in, HOLD, W, &c) << 5, d, x;
    uint32_t code;
    if (i < 3) mean = y; /* (the first two samples are not yet differences) */
    mean += (y - mean) >> 5;
    d = (y - mean) >> 5; /* the sample's distance from its running mean, in the converter's counts */
    if (i < PRE) {
      if (i >= PRE - 512u) acc += (uint32_t)(d < 0 ? -d : d);
      if (i == PRE - 1u) {
        acc >>= 9; /* the noise's mean size */
        while (g < 8u && (acc << g) < TARGET) g++;
        t0 = api->ticks();
      }
      continue;
    }
    j = i - PRE;
    if (j == n >> 1) s->rm = rssi(api); /* one bus read mid-capture: a few us, under a sample */
    x = d << g;
    if (x > 32767 || x < -32768) {
      x = x < 0 ? -32768 : 32767;
      s->over++;
    }
    code = ima_code(&ima, x);
    if (j & 1u) {
      rec[j >> 1] |= (uint8_t)(code << 4);
    } else {
      rec[j >> 1] = (uint8_t)code;
    }
  }
  s->ticks = (api->ticks() - t0) & 0xFFFFu;
  s->g = g;
}

int k6_main(const k6_api_t *api) {
  uint32_t moder = rd(PA11_GPIOA + PA11_MODER), odr = rd(PA11_GPIOA + PA11_ODR) & (1u << PA11_PIN),
           ospeed = rd(PA11_GPIOA + PA11_OSPEEDR), amp = rd(MIC_GPIOB + PA11_ODR) & AMP,
           m_in = moder & ~(3u << (2 * PA11_PIN)), room = 0, t0, t1, up = 0, bytes, n, i, k, at, done = 0;
  uint16_t r47 = api->fd_read(0x47), r48 = api->fd_read(0x48);
  char *line = (char *)(((uint32_t)api->scratch(&room) + 3) & ~3u), *p;
  uint8_t *rec = (uint8_t *)line + 64;
  slot_t s = {0, 0, 0, 0, 0};
  int ret = 0, fl = -160, th = CUE_DBM, hi;
  if (room < 2048) return -8;
#ifdef CAP_HZ
  if (CAP_HZ != api->rx_hz()) api->tune(CAP_HZ, 1); /* another channel (pigcap: a repeater's 2 m output) */
#endif
  bytes = room - 68;
  if (bytes > CAP_BYTES) bytes = CAP_BYTES;
  bytes -= bytes % LINE;
  n = 2 * bytes;
  p = hexn(put(line, "chirp start sel="), SEL, 1);
  p = hexn(put(p, " 30="), api->fd_read(0x30), 4);
  p = hexn(put(p, " 43="), api->fd_read(0x43), 4);
  p = hexn(put(p, " 47="), r47, 4);
  p = hexn(put(p, " 48="), r48, 4);
  *p = 0;
  api->say(line);
  wr(MIC_GPIOB + MIC_BRR, AMP);
  wr(PA11_GPIOA + PA11_OSPEEDR, ospeed | (3u << (2 * PA11_PIN)));
  /* the upload's tail: wait until the channel has been quiet for a second */
  t0 = api->ms();
  t1 = t0;
  while (api->ms() - t0 < QUIET_WAIT_MS && api->ms() - t1 < 1000u) {
    if (rssi(api) >= QUIET_DBM) t1 = api->ms();
    if (api->key_poll()) {
      ret = -6;
      goto out;
    }
    api->delay_us(20000);
  }
  /* the floor: its highest reading over FLOOR_MS sets the cue's threshold */
  t0 = api->ms();
  while (api->ms() - t0 < FLOOR_MS) {
    int r = rssi(api);
    if (r > fl) fl = r;
    if (api->key_poll()) {
      ret = -6;
      goto out;
    }
    api->delay_us(5000);
  }
  if (fl + CUE_OVER > th) th = fl + CUE_OVER;
  api->say("chirp ready");
  /* the cue: the Pluto's opening ID, a carrier that rises over th, holds CUE_HOLD_MS to
     CUE_MAX_MS, and falls; t1 = the moment it ends. A carrier already up when the wait starts
     counts only once it has fallen and risen again */
  t0 = api->ms();
  at = t0;                                  /* the wait's own report: the highest reading every 10 s */
  hi = -160;
  up = 2;
  for (;;) {
    int r = rssi(api);
    if (r > hi) hi = r;
    if (api->ms() - at >= 10000u) {
      p = hexn(put(line, "chirp w fl="), (uint32_t)(-fl) & 0xFFu, 2);
      p = hexn(put(p, " th="), (uint32_t)(-th) & 0xFFu, 2);
      p = hexn(put(p, " hi="), (uint32_t)(-hi) & 0xFFu, 2);
      *p = 0;
      api->say(line);
      at = api->ms();
      hi = -160;
    }
    if (r < th) {
      if (up == 1 && api->ms() - t1 >= CUE_HOLD_MS) break;
      up = 0;
    } else if (up == 0) {
      up = 1;
      t1 = api->ms();
    } else if (up == 1 && api->ms() - t1 > CUE_MAX_MS) {
      up = 2;
    }
    if (api->key_poll()) {
      ret = -6;
      goto out;
    }
    if (api->ms() - t0 >= CUE_WAIT_MS) {
      api->say("chirp no cue");
      ret = -4;
      goto out;
    }
    api->delay_us(5000);
  }
  t1 = api->ms();
#if LIN
  if (mic_state(api, MIC_BITS) < 0) {
    ret = -5;
    goto out;
  }
#endif
  api->fd_write(0x47, (uint16_t)((r47 & ~0x0F00u) | (SEL << 8)));
  api->fd_write(0x48, (uint16_t)(r48 | 0x03F0u));
  p = hexn(put(line, "chirp cue t="), t1 & 0xFFFFu, 4);
  p = hexn(put(p, " fl="), (uint32_t)(-fl) & 0xFFu, 2);
  p = hexn(put(p, " th="), (uint32_t)(-th) & 0xFFu, 2);
  *p = 0;
  api->say(line);
  for (k = 0; k < SLOTS; k++) {
    uint32_t start = t1 + LEAD_MS + k * SLOT_MS;
    /* PRE samples (about 140 ms) before the slot's start */
    if (until(api, start - 140u) < 0) {
      ret = -6;
      goto out;
    }
    at = api->ms();
    capture(api, m_in, rec, n, &s);
    at = (at + 140u) - start; /* how late it began, against the plan (wraps if early: shown as is) */
    p = hexn(put(line, "chirp s "), k, 2);
    p = hexn(put(p, " g="), s.g, 2);
    p = hexn(put(p, " n="), n, 4);
    p = hexn(put(p, " t="), s.ticks, 4);
    p = hexn(put(p, " rs="), (uint32_t)(-s.rs) & 0xFFu, 2);
    p = hexn(put(p, " rm="), (uint32_t)(-s.rm) & 0xFFu, 2);
    p = hexn(put(p, " over="), s.over, 4);
    p = hexn(put(p, " at="), at & 0xFFFFu, 4);
    *p = 0;
    api->say(line);
    for (i = 0; i < bytes; i += LINE) {
      uint32_t j;
      p = hexn(put(line, "c "), k, 2);
      *p++ = ' ';
      p = hexn(p, i, 4);
      *p++ = ' ';
      for (j = i; j < i + LINE; j++) p = hexn(p, rec[j], 2);
      *p = 0;
      api->say(line);
    }
    done++;
  }
  ret = (int)done;
out:
#if LIN
  mic_state(api, 0);
#endif
  api->fd_write(0x47, r47);
  api->fd_write(0x48, r48);
  wr(PA11_GPIOA + PA11_MODER, moder);
  wr(PA11_GPIOA + PA11_OSPEEDR, ospeed);
  wr(PA11_GPIOA + PA11_BSRR, odr ? 1u << PA11_PIN : 1u << (PA11_PIN + 16));
  if (amp) wr(MIC_GPIOB + MIC_BSRR, AMP);
  p = hexn(put(line, "chirp done n="), done, 2);
  *p = 0;
  api->say(line);
  return ret;
}
