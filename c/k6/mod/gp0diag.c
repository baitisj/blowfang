/* gp0diag: why micgp0's GP0 half read nothing on our K6 (2026-12-24 take k6-micgp0-tones-c: the
   PA11 half heard the chord, the GP0 half's comparator was never once high).

   Receive only, nothing keyed, cable in, no sound and no hands. It checks the route's two parts
   apart:
     1. the stream on the pin ("gd pin"): PB1 a plain input, NS reads of GPIOB's IDR in a loop,
        their edges and ones, with GP0 on the receiver's 1-bit IF stream (REG_34 code 13, which
        gp0rx.h and the K6's IF receivers read from PB1), on code 12 (the mic converter) as the
        receiver leaves REG_30, and on code 12 with REG_30's MICIN bit set (level 14 lets a module
        set it while receiving; it is never on the air), plus PB1 with GP0 held high and low;
     2. the comparator as gp0gate.h sets it up (COMP1 on PB1 against its DAC, out to TIM3 in 1,
        TIM3 gated, TIM15 free) ("gd comp"): CSR, DACCTRL and DAC1DATA read back after the writes
        (a block that isn't there, or whose clock is off, reads 0), TIM3's share of TIM15's time
        ungated (1000 if TIM3 counts at all), then per thousand with GP0 held low, held high, on
        the IF stream and on the mic stream: about 0, 1000, 500 and 500 if the route works, and
        COMP1OUT (CSR bit 14) with GP0 low and high;
     3. the same with each COMP1VIPSEL input 0-7 ("gd sel"), and DAC thresholds 32/64/96/112
        ("gd dac"), in case PB1 is another input on this part or the threshold is off.
   Everything is put back as found (REG_30, REG_33, REG_34, PB1, the comparator, TIM3, TIM15 and
   their clocks) and read back ("gd back"). Returns 0, -10 TIM3 or TIM15 in use, -2 not receiving,
   -3 a REG_33/34 write refused. SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 14
#endif
#define K6_MODULE_OPT s
#include "../k6_mod.h"
#include "gp0gate.h"

#ifndef NS
#define NS 20000u /* IDR reads for the pin's edges */
#endif
#define WIN 40000u /* TIM15 clocks a share is measured over (TIM15 wraps at 65,536) */
#define GPIOB_IDR 0x48000410u
#define GP0_OFF 0x0100u
#define SEL 0x000Fu
#define MICIN 0x0004u
#define COMP1OUT (1u << 14)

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
  int i, started = 0;
  for (i = 0; i < 10; i++) {
    char d = '0';
    while (v >= pw[i]) {
      v -= pw[i];
      d++;
    }
    if (d != '0' || started || i == 9) {
      *p++ = d;
      started = 1;
    }
  }
  return p;
}

/* GP0's source: code c (with level lv when c is 0: REG_33 bit 0), driven; REG_30 with the MICIN
   bit when mic. 0, or -1 if a write was refused */
static int gp0(const k6_api_t *api, uint32_t r30, uint32_t r33, uint32_t r34, uint32_t c, uint32_t lv,
               int mic) {
  int e = api->fd_write(0x34, (uint16_t)((r34 & ~SEL) | c));
  e |= api->fd_write(0x33, (uint16_t)((r33 & ~(GP0_OFF | 1u)) | lv));
  api->fd_write(0x30, (uint16_t)(mic ? r30 | MICIN : r30)); /* (a refusal shows as a flat mic stream) */
  api->delay_us(2000);
  return e ? -1 : 0;
}

/* TIM3's high time as a share of WIN clocks of TIM15, per thousand */
static uint32_t share(void) {
  gg_t a, b;
  uint32_t t, h;
  a = gg_read();
  while ((uint16_t)(gg_now() - a.t) < WIN) {}
  b = gg_read();
  t = (uint16_t)(b.t - a.t);
  h = (uint16_t)(b.h - a.h);
  return t ? gg_udiv(h * 1000u, t) : 0;
}

/* low, high, IF-stream and mic-stream shares, and COMP1OUT low and high, on one line */
static char *four(const k6_api_t *api, char *p, uint32_t r30, uint32_t r33, uint32_t r34) {
  uint32_t ol, oh;
  gp0(api, r30, r33, r34, 0, 0, 0);
  ol = (GG_R(GG_COMP) & COMP1OUT) != 0;
  p = dec(put(p, " l="), share());
  gp0(api, r30, r33, r34, 0, 1, 0);
  oh = (GG_R(GG_COMP) & COMP1OUT) != 0;
  p = dec(put(p, " h="), share());
  gp0(api, r30, r33, r34, 13, 0, 0);
  p = dec(put(p, " i="), share());
  gp0(api, r30, r33, r34, 12, 0, 1);
  p = dec(put(p, " m="), share());
  p = dec(put(p, " o="), ol);
  p = dec(put(p, "/"), oh);
  return p;
}

/* PB1's edges and ones over NS IDR reads */
static char *pin(const k6_api_t *api, char *p, const char *tag) {
  uint32_t i, edges = 0, ones = 0, prev, v, t0 = api->ticks();
  prev = GG_R(GPIOB_IDR) & 2u;
  for (i = 0; i < NS; i++) {
    v = GG_R(GPIOB_IDR) & 2u;
    edges += v != prev;
    ones += v != 0;
    prev = v;
  }
  t0 = api->ticks() - t0;
  p = put(p, tag);
  p = dec(put(p, " edges="), edges);
  p = dec(put(p, " ones="), ones);
  p = dec(put(p, " t100us="), t0 & 0xFFFFu);
  return p;
}

int k6_main(const k6_api_t *api) {
  uint32_t r30 = api->fd_read(0x30), r33 = api->fd_read(0x33), r34 = api->fd_read(0x34), moder, pupdr, k;
  gg_saved_t s;
  char line[64], *p;
  static const uint8_t DACS[4] = {
      32,
      64,
      96,
      112,
  };

  if (api->level < 14) return -1;
  api->lcd_text(0, "GP0 DIAG");
  api->lcd_text(2, "RECEIVE ONLY");
  api->lcd_text(3, "NO KEYS NEEDED");
  api->lcd_flush();
  p = hexn(put(line, "gd start 30="), r30, 4);
  p = hexn(put(p, " 33="), r33, 4);
  p = hexn(put(p, " 34="), r34, 4);
  *p = 0;
  api->say(line);
  p = hexn(put(line, "gd mcu apb2="), GG_R(GG_RCC + GG_APB2ENR), 8);
  p = hexn(put(p, " csr="), GG_R(GG_COMP), 8);
  p = hexn(put(p, " moder="), GG_R(GG_GPIOB + 0x00u), 8);
  *p = 0;
  api->say(line);
  if (r30 != 0xBFF1u) {
    api->say("gd not receiving");
    return -2;
  }

  /* 1. the streams on PB1, read as a plain input */
  moder = GG_R(GG_GPIOB + 0x00u);
  pupdr = GG_R(GG_GPIOB + 0x0Cu);
  GG_R(GG_GPIOB + 0x00u) = moder & ~GG_PB1_MODE;
  if (gp0(api, r30, r33, r34, 13, 0, 0) < 0) {
    api->fd_write(0x34, (uint16_t)r34);
    api->fd_write(0x33, (uint16_t)r33);
    GG_R(GG_GPIOB + 0x00u) = moder;
    api->say("gd refused 33/34");
    return -3;
  }
  p = pin(api, line, "gd pin if");
  *p = 0;
  api->say(line);
  gp0(api, r30, r33, r34, 12, 0, 0);
  p = pin(api, line, "gd pin mic0");
  *p = 0;
  api->say(line);
  gp0(api, r30, r33, r34, 12, 0, 1);
  p = pin(api, line, "gd pin mic");
  *p = 0;
  api->say(line);
  p = hexn(put(line, "gd pin 30="), api->fd_read(0x30), 4);
  gp0(api, r30, r33, r34, 0, 1, 0);
  p = dec(put(p, " hi="), (GG_R(GPIOB_IDR) >> 1) & 1u);
  gp0(api, r30, r33, r34, 0, 0, 0);
  p = dec(put(p, " lo="), (GG_R(GPIOB_IDR) >> 1) & 1u);
  *p = 0;
  api->say(line);
  GG_R(GG_GPIOB + 0x00u) = moder;
  GG_R(GG_GPIOB + 0x0Cu) = pupdr;

  /* 2. the comparator as gp0gate.h sets it */
  if (gg_start(&s) < 0) {
    api->fd_write(0x34, (uint16_t)r34);
    api->fd_write(0x33, (uint16_t)r33);
    api->say("gd TIM3 or TIM15 in use");
    return -10;
  }
  p = hexn(put(line, "gd comp csr="), GG_R(GG_COMP), 8);
  p = hexn(put(p, " dacctrl="), GG_R(GG_COMP + 4u), 8);
  p = hexn(put(p, " dac="), GG_R(GG_COMP + 8u), 8);
  GG_R(GG_TIM3 + GG_SMCR) = 0; /* TIM3 ungated a moment: does it count at all? */
  *p = 0;
  api->say(line);
  p = dec(put(line, "gd comp free="), share());
  GG_R(GG_TIM3 + GG_SMCR) = 5u << 4 | 5u;
  p = four(api, p, r30, r33, r34);
  *p = 0;
  api->say(line);

  /* 3. the other inputs, then the thresholds */
  for (k = 0; k < 8; k++) {
    GG_R(GG_COMP) = 1u | k << 1 | 3u << 9;
    p = dec(put(line, "gd sel "), k);
    p = four(api, p, r30, r33, r34);
    *p = 0;
    api->say(line);
  }
  GG_R(GG_COMP) = 1u | 4u << 1 | 3u << 9;
  for (k = 0; k < sizeof DACS; k++) {
    GG_R(GG_COMP + 8u) = DACS[k];
    p = dec(put(line, "gd dac="), DACS[k]);
    p = four(api, p, r30, r33, r34);
    *p = 0;
    api->say(line);
  }

  gg_stop(&s);
  api->fd_write(0x30, (uint16_t)r30);
  api->fd_write(0x34, (uint16_t)r34);
  api->fd_write(0x33, (uint16_t)r33);
  p = hexn(put(line, "gd back 30="), api->fd_read(0x30), 4);
  p = hexn(put(p, " 33="), api->fd_read(0x33), 4);
  p = hexn(put(p, " 34="), api->fd_read(0x34), 4);
  p = hexn(put(p, " csr="), GG_R(GG_COMP), 8);
  *p = 0;
  api->say(line);
  p = hexn(put(line, "gd back apb2="), GG_R(GG_RCC + GG_APB2ENR), 8);
  p = hexn(put(p, " moder="), GG_R(GG_GPIOB + 0x00u), 8);
  *p = 0;
  api->say(line);
  api->say("gd done");
  return 0;
}
