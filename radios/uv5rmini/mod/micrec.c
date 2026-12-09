/* micrec.c: a raw recording of the AC695N's microphone pin PC6 with the K-plug cable pulled
 * (2026-12-09: micprobe found PC6, JieLi's MIC_HW_IO, pinned at the top rail with the cable in and
 * at about 924 of 1023 with live noise with the cable out: the pin is on the jack's mic line).
 *
 * The screen says PULL CABLE / THEN MENU. After MENU it says TALK NOW and records REC_MS of PC6
 * through the chip's 10-bit converter, as fast as it converts (about 3,780 a second, measured
 * and said), into RAM. Then PLUG CABLE / THEN MENU; after MENU the samples go out on the cable,
 * 64 to a line as three hex digits each ("mc NNNN xxx..."), with the measured rate first
 * ("mc rate ... n=") and "mc done" last. PC6 is read as the image leaves it (an input, no pulls);
 * nothing else is touched and nothing transmits.
 * Level 1. Returns the number of samples.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef REC_MS
#define REC_MS 6000u
#endif
#ifndef WAIT_MS
#define WAIT_MS 1200000u                /* 20 minutes: inside the job's 1600 s */
#endif
#define CH 0xBu                         /* PC6 */
#define REG32(a) (*(volatile uint32_t *)(a))
#define ADC_CON REG32(0x1E3100u)
#define ADC_RES REG32(0x1E3104u)

static const mm_api_t *A;
static uint32_t lost;

static uint32_t adc_next(void) {
  uint32_t k = 0, v;
  while (!(ADC_CON & (1u << 7))) {
    if (++k > 20000u) {
      lost++;
      ADC_CON |= 1u << 6;
      return 0;
    }
  }
  v = ADC_RES & 0x3FFu;
  ADC_CON |= 1u << 6;
  return v;
}

static void show(const char *a, const char *b) {
  const char *l[4] = {"MIC REC", a, b, ""};
  A->lines(l, 3);
}

static int menu(void) {
  uint32_t t0 = A->ms();
  int down = 0;
  while (A->ms() - t0 < WAIT_MS) {
    uint32_t k = A->keys() & 0xFFu;
    if (k == MM_KEY_MENU) down = 1;
    else if (down && k == MM_KEY_NONE) return 1;
    if (A->poll()) return 0;
    A->delay_us(20000);
  }
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  uint16_t *s = (uint16_t *)ram;
  uint32_t cap = ram_len / 2u - 64u, n = 0, was, t0, t1, ms0;
  char t[240], *p;

  A = api;
  show("PULL CABLE", "THEN MENU");
  api->say("mc armed: pull the cable, then MENU");
  if (!menu()) return -3;
  show("TALK NOW", "");
  was = ADC_CON;
  ADC_CON = 6u | 15u << 12 | CH << 8 | 1u << 3 | 1u << 6;
  ADC_CON |= 1u << 4;
  ADC_CON |= 1u << 6;
  adc_next();
  adc_next();
  t0 = api->ticks();
  ms0 = api->ms();
  while (n < cap && api->ms() - ms0 < REC_MS && lost < 8u) {
    s[n++] = (uint16_t)adc_next();
    if ((n & 255u) == 0) api->delay_us(1);   /* feeds the watchdog */
  }
  t1 = api->ticks();
  ADC_CON = was;
  show("PLUG CABLE", "THEN MENU");
  if (!menu()) return -4;
  show("SENDING", "");
  p = mm_int(mm_put(t, "mc rate ticks="), (int32_t)(t1 - t0));
  p = mm_int(mm_put(p, " n="), (int32_t)n);
  p = mm_int(mm_put(p, " lost="), (int32_t)lost);
  p = mm_int(mm_put(p, " fs="), (int32_t)(t1 != t0 ? n * 10000u / (t1 - t0) : 0));
  api->say(t);
  for (uint32_t i = 0; i < n; i += 64u) {
    p = mm_hex(mm_put(t, "mc "), i, 5);
    *p++ = ' ';
    for (uint32_t k = i; k < i + 64u && k < n; k++) p = mm_hex(p, s[k], 3);
    api->say(t);
    if (api->poll()) return -5;
  }
  api->say("mc done");
  return (int)n;
}
