/* busprobe.c: how fast the K6's FD6818 takes register writes, receive only, nothing keyed.

   Why: polar SSB (docs/k6-usbvfo.md, "Transmit") writes two registers a sample, REG_70 (the
   frequency offset) and REG_36 (the envelope), 8,000 samples a second. Through the API each write
   is the image's bit-banged one (a microsecond's wait every half bit), too slow for that. A base
   player could write them from a timer interrupt with a tighter bit-bang; this measures how tight
   the chip allows, the way radios/uv5rmini/mod/busprobe.c did for the Mini (5 us a write there).

   It writes BP_N words to REG_38 (the frequency's low word, harmless while receiving: the dial
   moves for a moment) with its own bit-bang on PB3 (SCN), PB5 (SCK) and PB6 (SDA), each word with
   interrupts off, and reads every one back the image's way (api->fd_read). For each wait, TIM3
   (free on the pager image: it uses TIM1, TIM6 and TIM14) times BP_T writes at 1 us a tick.
     bp image w_us10=W r_us10=R          the image's own write and read, tenths of a microsecond
     bp wait=K us10=T bad=B/N            T tenths of a microsecond a write, B of N read back wrong
     bp end keep=XXXX back=XXXX
   Everything is put back: REG_38, TIM3 and its clock.
   Returns 0, -10 if TIM3 is in use, -11 if REG_38 doesn't read back as written the image's way.
   -D BP_N=256  -D BP_T=512
   SPDX-License-Identifier: MIT */
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 18
#endif
#include "k6_mod.h"

#ifndef BP_N
#define BP_N 256u
#endif
#ifndef BP_T
#define BP_T 512u
#endif

#define R32(a) (*(volatile uint32_t *)(uintptr_t)(a))
#define RCC 0x40021000u
#define APB1RSTR 0x10u
#define APB1ENR 0x1Cu
#define TIM3 0x40000400u
#define TIM3EN (1u << 1)
#define T_CR1 0x00u
#define T_EGR 0x14u
#define T_CNT 0x24u
#define T_PSC 0x28u
#define T_ARR 0x2Cu
#define GPIOB 0x48000400u
#define BSRR 0x18u
#define BRR 0x28u
#define SCN (1u << 3)
#define SCK (1u << 5)
#define SDA (1u << 6)
#define REG 0x38u

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

static char *hex4(char *p, uint32_t v) {
  int i;
  for (i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[(v >> i) & 15u];
  *p = 0;
  return p;
}

static inline uint32_t irq_off(void) {
  uint32_t m;
  __asm volatile("mrs %0, primask\n cpsid i" : "=r"(m)::"memory");
  return m;
}

static inline void irq_back(uint32_t m) {
  __asm volatile("msr primask, %0" ::"r"(m) : "memory");
}

static inline void spin(uint32_t k) {
  while (k--) __asm volatile("nop");
}

/* one write, as fd6818.rs write_reg does it, with k spins for each wait */
static void fast_write(uint32_t k, uint32_t word) {
  uint32_t m = irq_off(), bit;
  R32(GPIOB + BRR) = SCN;
  spin(k);
  for (bit = 1u << 23; bit; bit >>= 1) {
    R32(GPIOB + BRR) = SCK;
    R32(GPIOB + ((word & bit) ? BSRR : BRR)) = SDA;
    spin(k);
    R32(GPIOB + BSRR) = SCK;
    spin(k);
  }
  R32(GPIOB + BSRR) = SCN;
  spin(k);
  R32(GPIOB + BRR) = SCK;
  irq_back(m);
}

static uint16_t pattern(uint32_t i) {
  return (uint16_t)(0xA55Au ^ (i * 0x1357u));
}

/* TIM3's microseconds since t (16 bits, wraps at 65 ms: BP_T writes stay well under that) */
static uint32_t since(uint32_t t) {
  return (R32(TIM3 + T_CNT) - t) & 0xFFFFu;
}

int k6_main(const k6_api_t *api) {
  static const uint8_t waits[] = {
    24,
    12,
    6,
    3,
    2,
    1,
    0,
  };
  uint32_t en, i, k, t, bad, keep;
  char ln[64], *p;

  if (api->level < 18) return -1;
  en = R32(RCC + APB1ENR);
  if ((en & TIM3EN) && (R32(TIM3 + T_CR1) & 1u)) return -10;
  keep = api->fd_read(REG);
  api->fd_write(REG, pattern(7));
  if (api->fd_read(REG) != pattern(7)) {
    api->fd_write(REG, (uint16_t)keep);
    return -11;
  }
  R32(RCC + APB1ENR) = en | TIM3EN;
  R32(RCC + APB1RSTR) |= TIM3EN;
  R32(RCC + APB1RSTR) &= ~TIM3EN;
  R32(TIM3 + T_PSC) = 95u;                  /* 96 MHz / 96: 1 us a tick */
  R32(TIM3 + T_ARR) = 0xFFFFu;
  R32(TIM3 + T_EGR) = 1u;
  R32(TIM3 + T_CR1) = 1u;

  t = R32(TIM3 + T_CNT);
  for (i = 0; i < 100u; i++) api->fd_write(REG, pattern(i));
  k = since(t);
  t = R32(TIM3 + T_CNT);
  for (i = 0; i < 100u; i++) bad = api->fd_read(REG);
  t = since(t);
  p = put(ln, "bp image w_us10=");
  p = api->dec(p, api->udiv(k, 10u), 0);
  p = put(p, " r_us10=");
  api->dec(p, api->udiv(t, 10u), 0);
  api->say(ln);

  for (k = 0; k < sizeof waits; k++) {
    bad = 0;
    for (i = 0; i < BP_N; i++) {
      fast_write(waits[k], ((uint32_t)REG << 16) | pattern(i + k));
      if (api->fd_read(REG) != pattern(i + k)) bad++;
    }
    t = R32(TIM3 + T_CNT);
    for (i = 0; i < BP_T; i++) fast_write(waits[k], ((uint32_t)REG << 16) | pattern(i));
    t = since(t);
    p = put(ln, "bp wait=");
    p = api->dec(p, waits[k], 0);
    p = put(p, " us10=");
    p = api->dec(p, api->udiv(t * 10u, BP_T), 0);
    p = put(p, " bad=");
    p = api->dec(p, bad, 0);
    p = put(p, "/");
    api->dec(p, BP_N, 0);
    api->say(ln);
  }

  api->fd_write(REG, (uint16_t)keep);
  R32(TIM3 + T_CR1) = 0;
  R32(RCC + APB1RSTR) |= TIM3EN;
  R32(RCC + APB1RSTR) &= ~TIM3EN;
  R32(RCC + APB1ENR) = en;
  p = put(ln, "bp end keep=");
  p = hex4(p, keep);
  p = put(p, " back=");
  hex4(p, api->fd_read(REG));
  api->say(ln);
  return 0;
}
