/* micpb1: does the BK4829's mic converter reach the UV-21 Pro's PB1, and how well does a tight
   read loop take it? (docs/mic.md; radios/uv21/mod/gp0find.c found GP0 on PB1, 2026-12-25)

   On the K6 the chip's mic converter puts a 1-bit stream on GP0 (register 0x34 code 12, Tyler
   Carr's flux_radio PR 46) and a comparator gates a timer on it. The UV-21's AT32F421 has one
   comparator, on PA0/PA1/PA5 only (Artery's at32f421_cmp.h), so on PB1 the stream has to be
   read: here by the CPU, a loop of GPIOB input reads at the port's 120 MHz, ones counted over a
   fixed number of reads a sample.

   Receive-only throughout: the base's gate (c/common/bk4829.c) keeps REG_36 (the PA) off and lets
   REG_30 take its transmit-side bits only with the VCO/PLL bits (0x00F0) off, so the mic converter
   runs here with the synthesizer stopped: nothing can reach the antenna. Cable in, no hands.

     mp found r30= r33= r34= hz=
     mp v=c 30=bf01 e=0 one=0 t=41        each variant: REG_30 as read back, PB1's edges and ones
     mp v=m 30=bf05 e=1834 one=2051 t=41  in NS reads, the reads' time in 100 us ticks
     mp v=d ... (mic + TX DSP bit 1)  mp v=a ... (mic + AF DAC bit 9)
     mp rec v=m n=2000 k=RD t=.. rest=.. dev=.. lo=.. hi=..
     mp p 0000 ....                       (the samples, signed, 16 a line)
     mp back r30= r33= r34= ok
     mp end 0

   The take ("rec") uses the first variant with edges: REC samples of RD reads each, each sample
   the ones count less RD / 2, so a stream at half density reads 0. t gives the sample rate (REC
   samples in t x 100 us). Gains as on the K6: REG_18 |= 0xF807, REG_7D [4:0] = 31, put back.
   Settings (-D): NS (4096), RD reads a sample (2048), REC samples (2000), SETTLE_MS (300), DUMP
   1 prints the samples. Returns 0, -1 not in receive, -2 GP0 would not drive, -3 not put back,
   -4 no room. SPDX-License-Identifier: MIT */
#include "uv21_mod.h"

#ifndef NS
#define NS 4096u
#endif
#ifndef RD
#define RD 2048u
#endif
#ifndef REC
#define REC 2000u
#endif
#ifndef SETTLE_MS
#define SETTLE_MS 300u
#endif
#ifndef DUMP
#define DUMP 1
#endif

#ifndef REG32
#define REG32(a) (*(volatile uint32_t *)(a))
#endif
#define GPIOB 0x48000400u
#define G_CFGR 0x00u
#define G_PULL 0x0Cu
#define G_IDT 0x10u
#define PB1 (1u << 1)
#define GP0_OFF (1u << 8)
#define SEL 0x000Fu
#define TX_BITS 0x000Eu
#define VCO 0x00F0u
#define MICIN 0x0004u

typedef struct {
  const um_api_t *api;
  int16_t s[REC];
  char ln[72];
} mp_t;

static void say(mp_t *m) { m->api->say(m->ln); }

static void wait_ms(const um_api_t *api, uint32_t ms) { um_wait_us(api, ms * 1000u); }

/* PB1's edges and ones in NS reads; t their time */
static void count(uint32_t *e, uint32_t *one, uint32_t *t, const um_api_t *api) {
  uint32_t prev = REG32(GPIOB + G_IDT) & PB1, n1 = 0, ne = 0, t0 = api->ticks();
  for (uint32_t i = 0; i < NS; i++) {
    uint32_t b = REG32(GPIOB + G_IDT) & PB1;
    ne += (b ^ prev) >> 1;
    n1 += b >> 1;
    prev = b;
  }
  *t = api->ticks() - t0;
  *e = ne;
  *one = n1;
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char TAG[4] = {
      'c',
      'm',
      'd',
      'a',
  };
  mp_t *m = (mp_t *)ram;
  uint32_t r30, r33, r34, r18, r7d, cfgr, pull, w30[4], pick = 4, t;
  int rc = 0;
  char *p;

  if (ram_len < sizeof(mp_t)) return -4;
  m->api = api;
  r30 = api->fd_read(0x30);
  r33 = api->fd_read(0x33);
  r34 = api->fd_read(0x34);
  r18 = api->fd_read(0x18);
  r7d = api->fd_read(0x7D);
  p = um_hex(um_put(m->ln, "mp found r30="), r30, 4);
  p = um_hex(um_put(p, " r33="), r33, 4);
  p = um_hex(um_put(p, " r34="), r34, 4);
  um_int(um_put(p, " hz="), (int32_t)api->rx_hz());
  say(m);
  if (r30 & TX_BITS) {
    api->say("mp not in receive: nothing written");
    api->say("mp end -1");
    return -1;
  }
  w30[0] = r30 & ~VCO;                          /* the control: no mic */
  w30[1] = (r30 & ~VCO) | MICIN;
  w30[2] = (r30 & ~VCO) | MICIN | 0x0002u;      /* + the TX DSP */
  w30[3] = (r30 & ~VCO) | MICIN | 0x0200u;      /* + the AF DAC */

  /* PB1 a plain input, no pull, for the run */
  cfgr = REG32(GPIOB + G_CFGR);
  pull = REG32(GPIOB + G_PULL);
  REG32(GPIOB + G_CFGR) = cfgr & ~(3u << 2);
  REG32(GPIOB + G_PULL) = pull & ~(3u << 2);

  api->fd_write(0x18, (uint16_t)(r18 | 0xF807u));
  api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | 31u));
  api->fd_write(0x34, (uint16_t)((r34 & ~SEL) | 12u));
  api->fd_write(0x33, (uint16_t)(r33 & ~GP0_OFF));
  if (api->fd_read(0x33) & GP0_OFF) rc = -2;

  for (uint32_t v = 0; v < 4u && !rc; v++) {
    uint32_t e, one;
    api->fd_write(0x30, (uint16_t)w30[v]);
    wait_ms(api, SETTLE_MS);
    count(&e, &one, &t, api);
    p = um_put(m->ln, "mp v=");
    *p++ = TAG[v];
    p = um_hex(um_put(p, " 30="), api->fd_read(0x30), 4);
    p = um_int(um_put(p, " e="), (int32_t)e);
    p = um_int(um_put(p, " one="), (int32_t)one);
    um_int(um_put(p, " t="), (int32_t)t);
    say(m);
    if (v && pick == 4u && e >= NS / 16u) pick = v;
  }

  if (!rc && pick < 4u) {
    int32_t sum = 0, rest, lo = 32767, hi = -32768;
    uint32_t dev = 0;
    api->fd_write(0x30, (uint16_t)w30[pick]);
    wait_ms(api, SETTLE_MS);
    t = api->ticks();
    for (uint32_t k = 0; k < REC; k++) {
      uint32_t n1 = 0;
      for (uint32_t i = 0; i < RD; i++) n1 += (REG32(GPIOB + G_IDT) & PB1) >> 1;
      m->s[k] = (int16_t)((int32_t)n1 - (int32_t)(RD / 2u));
    }
    t = api->ticks() - t;
    for (uint32_t k = 0; k < REC; k++) sum += m->s[k];
    rest = sum / (int32_t)REC;
    for (uint32_t k = 0; k < REC; k++) {
      int32_t x = m->s[k];
      dev += (uint32_t)(x > rest ? x - rest : rest - x);
      if (x < lo) lo = x;
      if (x > hi) hi = x;
    }
    p = um_put(m->ln, "mp rec v=");
    *p++ = TAG[pick];
    p = um_int(um_put(p, " n="), (int32_t)REC);
    p = um_int(um_put(p, " k="), (int32_t)RD);
    p = um_int(um_put(p, " t="), (int32_t)t);
    p = um_int(um_put(p, " rest="), rest);
    p = um_int(um_put(p, " dev="), (int32_t)(dev / REC));
    p = um_int(um_put(p, " lo="), lo);
    um_int(um_put(p, " hi="), hi);
    say(m);
#if DUMP
    for (uint32_t k = 0; k < REC; k += 12u) {
      p = um_hex(um_put(m->ln, "mp p "), k, 4);
      *p++ = ' ';
      for (uint32_t j = k; j < k + 12u && j < REC; j++) p = um_hex(p, (uint16_t)m->s[j], 4);
      *p = 0;
      say(m);
    }
#endif
  }

  api->fd_write(0x30, (uint16_t)r30);
  api->fd_write(0x34, (uint16_t)r34);
  api->fd_write(0x33, (uint16_t)r33);
  api->fd_write(0x18, (uint16_t)r18);
  api->fd_write(0x7D, (uint16_t)r7d);
  REG32(GPIOB + G_CFGR) = cfgr;
  REG32(GPIOB + G_PULL) = pull;
  {
    uint32_t n30 = api->fd_read(0x30), n33 = api->fd_read(0x33), n34 = api->fd_read(0x34);
    int same = n30 == r30 && n33 == r33 && n34 == r34 && REG32(GPIOB + G_CFGR) == cfgr;
    p = um_hex(um_put(m->ln, "mp back r30="), n30, 4);
    p = um_hex(um_put(p, " r33="), n33, 4);
    p = um_hex(um_put(p, " r34="), n34, 4);
    um_put(p, same ? " ok" : " DIFFERS");
    say(m);
    if (!same && !rc) rc = -3;
  }
  p = um_int(um_put(m->ln, "mp end "), rc);
  say(m);
  return rc;
}
