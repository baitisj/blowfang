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
     4. (GD_KEYED, default on) the mic stream keyed with the PA off, as micgp0's take had it and as
        Tyler Carr's sotto voice has it on his 0x4819 K6 (flux_radio daa8f70d, 2026-12-23: that
        route sets only REG_30's MICIN bit, leaves REG_47/48 and REG_50 alone, REG_18 |= 0xF807,
        REG_7D [4:0] = 31, then REG_33 bit 8 clear and REG_34 = 12, and waits 800 ms). On 440.850
        only, never onto a busy channel: keyed up, the CW ID (AG7EW) by PA keying, the PA off and
        REG_36 checked, then one line a variant ("gd key"): Tyler's 0x4819 set, plus the AF DAC
        bit (REG_30 bit 9), plus REG_50's TX mute (micgp0 set both), plus REG_47/48 (micgp0's AF
        select 4), and Tyler's set without the MICIN bit (the control). Each: the comparator's
        share on code 12 (m) and PB1's edges and ones as a plain input. Then every register put
        back and keyed down. The mic bit is set only after REG_36 says the PA is off.
   Everything is put back as found (REG_30, REG_33, REG_34, PB1, the comparator, TIM3, TIM15 and
   their clocks) and read back ("gd back"). Returns 0, -10 TIM3 or TIM15 in use, -2 not receiving,
   -3 a REG_33/34 write refused, and from the keyed part -4 busy channel, -5 tx_on refused or the
   PA still on, -6 a key, -7 not on 440.850 (the receive parts have run by then).
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 14
#endif
#define K6_MODULE_OPT s
#ifndef GD_KEYED
#define GD_KEYED 1
#endif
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
#define AF_DAC 0x0200u
#define BENCH_HZ 440850000u
#define RSSI_ON -90 /* dBm */
#define CW_TEXT "AG7EW"
#define UNIT_US 60000u /* 20 wpm */
#define TX_MS 20000u
#define KEY_SETTLE_US 800000u /* Tyler: the mic's bias settles in 800 ms after MICIN */
#define VAR_SETTLE_US 150000u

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

/* PB1's edges and ones over NS IDR reads (and the time they took, when timed) */
static char *pin(const k6_api_t *api, char *p, const char *tag, int timed) {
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
  if (timed) p = dec(put(p, " t100us="), t0 & 0xFFFFu);
  return p;
}

#if GD_KEYED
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

/* PB1 as a plain input a moment (the comparator's mode back after), its edges and ones */
static char *pin_now(const k6_api_t *api, char *p) {
  uint32_t m = GG_R(GG_GPIOB + 0x00u);
  GG_R(GG_GPIOB + 0x00u) = m & ~GG_PB1_MODE;
  p = pin(api, p, "", 0);
  GG_R(GG_GPIOB + 0x00u) = m | GG_PB1_MODE; /* (analog again, for the comparator) */
  return p;
}

/* the variants, cumulative but for the last: REG_30 bits over Tyler's, REG_50 bits, REG_47/48 */
typedef struct {
  char tag[6];
  uint16_t or30, or50;
  uint8_t sel;
} var_t;

/* keyed with the PA off: the mic stream per variant. 0 or a negative error; keyed down after */
static int keyed(const k6_api_t *api, char *line, uint32_t r33, uint32_t r34) {
  static const var_t V[5] = {
      {"t", 0x0004u, 0, 0},
      {"+dac", 0x0204u, 0, 0},
      {"+mute", 0x0204u, 0x8000u, 0},
      {"+sel", 0x0204u, 0x8000u, 1},
      {"-mic", 0x0000u, 0, 0},
  };
  uint16_t r18 = api->fd_read(0x18), r47 = api->fd_read(0x47), r48 = api->fd_read(0x48), r50 = api->fd_read(0x50),
           r7d = api->fd_read(0x7D);
  uint32_t s30 = 0, k;
  const char *t;
  char *p;
  int e;
  if (api->rx_hz() != BENCH_HZ) return -7;
  if (KM_RSSI_DBM(api->fd_read(0x67)) >= RSSI_ON) return -4;
  if (api->tx_on(TX_MS) != 0) return -5;
  e = hold(api, 0, 5);
  for (t = CW_TEXT; *t && !e; t++) {
    int cd = code_of(*t), b;
    for (b = 31; !(cd >> b); b--) {}
    while (b-- && !e) {
      e = hold(api, 1, (cd >> b) & 1 ? 3 : 1);
      if (!e) e = hold(api, 0, b ? 1 : 3);
    }
  }
  if (!e && (api->tx_pa(0) < 0 || (api->fd_read(0x36) & 0x0080u))) e = -5; /* the PA off, or no mic */
  if (!e) {
    s30 = api->fd_read(0x30);
    p = hexn(put(line, "gd key 30="), s30, 4);
    p = hexn(put(p, " 36="), api->fd_read(0x36), 4);
    p = hexn(put(p, " 18="), r18, 4);
    p = hexn(put(p, " 50="), r50, 4);
    *p = 0;
    api->say(line);
    api->fd_write(0x18, (uint16_t)(r18 | 0xF807u));
    api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | 31u));
  }
  for (k = 0; k < 5 && !e; k++) {
    if (api->fd_read(0x36) & 0x0080u) { /* never the mic with the PA on */
      e = -5;
      break;
    }
    api->fd_write(0x30, (uint16_t)(s30 | V[k].or30));
    api->fd_write(0x50, (uint16_t)(r50 | V[k].or50));
    if (V[k].sel) {
      api->fd_write(0x47, (uint16_t)((r47 & ~0x0F00u) | (4u << 8)));
      api->fd_write(0x48, (uint16_t)(r48 | 0x03F0u));
    } else {
      api->fd_write(0x47, r47);
      api->fd_write(0x48, r48);
    }
    api->fd_write(0x33, (uint16_t)(api->fd_read(0x33) & ~GP0_OFF)); /* (as it reads keyed: the TX LED) */
    api->fd_write(0x34, (uint16_t)((r34 & ~SEL) | 12u));
    api->delay_us(k ? VAR_SETTLE_US : KEY_SETTLE_US);
    if (api->key_poll()) e = -6;
    p = put(put(line, "gd key "), V[k].tag);
    p = dec(put(p, " m="), share());
    p = pin_now(api, p);
    p = hexn(put(p, " 30="), api->fd_read(0x30), 4);
    *p = 0;
    api->say(line);
  }
  api->fd_write(0x30, (uint16_t)(s30 ? s30 : api->fd_read(0x30) & ~(MICIN | AF_DAC)));
  api->fd_write(0x34, (uint16_t)r34);
  api->fd_write(0x33, (uint16_t)((api->fd_read(0x33) & ~(GP0_OFF | 1u)) | (r33 & (GP0_OFF | 1u))));
  api->fd_write(0x47, r47);
  api->fd_write(0x48, r48);
  api->fd_write(0x50, r50);
  api->fd_write(0x18, r18);
  api->fd_write(0x7D, r7d);
  api->tx_off();
  return e;
}
#endif

int k6_main(const k6_api_t *api) {
  uint32_t r30 = api->fd_read(0x30), r33 = api->fd_read(0x33), r34 = api->fd_read(0x34), moder, pupdr, k;
  gg_saved_t s;
  char line[64], *p;
  int ret = 0;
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
  p = pin(api, line, "gd pin if", 1);
  *p = 0;
  api->say(line);
  gp0(api, r30, r33, r34, 12, 0, 0);
  p = pin(api, line, "gd pin mic0", 1);
  *p = 0;
  api->say(line);
  gp0(api, r30, r33, r34, 12, 0, 1);
  p = pin(api, line, "gd pin mic", 1);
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

  /* TIM3 as it was found, its clock on a moment (gp0gate.h resets it before use) */
  k = GG_R(GG_RCC + GG_APB1ENR);
  if (!(k & GG_TIM3EN)) {
    GG_R(GG_RCC + GG_APB1ENR) = k | GG_TIM3EN;
    p = hexn(put(line, "gd t3 cr1="), GG_R(GG_TIM3 + GG_CR1), 4);
    p = hexn(put(p, " smcr="), GG_R(GG_TIM3 + GG_SMCR), 4);
    p = hexn(put(p, " ccer="), GG_R(GG_TIM3 + 0x20u), 4);
    p = hexn(put(p, " psc="), GG_R(GG_TIM3 + 0x28u), 4);
    p = hexn(put(p, " arr="), GG_R(GG_TIM3 + GG_ARR), 4);
    *p = 0;
    GG_R(GG_RCC + GG_APB1ENR) = k;
    api->say(line);
  }
  k = GG_R(GG_RCC + GG_APB2ENR);
  if (!(k & GG_TIM15EN)) {
    GG_R(GG_RCC + GG_APB2ENR) = k | GG_TIM15EN;
    p = hexn(put(line, "gd t15 cr1="), GG_R(GG_TIM15 + GG_CR1), 4);
    p = hexn(put(p, " smcr="), GG_R(GG_TIM15 + GG_SMCR), 4);
    p = hexn(put(p, " psc="), GG_R(GG_TIM15 + 0x28u), 4);
    p = hexn(put(p, " arr="), GG_R(GG_TIM15 + GG_ARR), 4);
    *p = 0;
    GG_R(GG_RCC + GG_APB2ENR) = k;
    api->say(line);
  }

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

#if GD_KEYED
  ret = keyed(api, line, r33, r34);
  if (ret) {
    p = put(line, "gd key ret=");
    if (ret < 0) {
      *p++ = '-';
      p = dec(p, (uint32_t)-ret);
    }
    *p = 0;
    api->say(line);
  }
#endif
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
  return ret;
}
