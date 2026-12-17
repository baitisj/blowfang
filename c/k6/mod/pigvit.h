/* pigvit.h: the decoder of PigAlarm's packet code (modem/pigfsk.py): 30 bytes + CRC-16 (CCITT,
   init FFFF) = 256 bits, tail-biting K=7 rate 1/3 (133 171 165 octal), 768 coded bits
   interleaved (coded bit i in slot i x 467 mod 768). Shared by the 16-FSK receiver
   (pig16rx_core.h) and PIGAFSK2 in afsoft_core.h (modem/pigafsk2.py), which carry the same slots.

   pv_tab(tab)                       the encoder's outputs for each 7-bit register (once)
   pv_decode(llr, dec, tab, info)    llr: 768 soft values by slot (+ = a 0 bit), dec: the caller's
                                     PV_DEC x 2 words of decisions; info: 32 bytes out.
                                     1 when the CRC holds (the payload is info[0..29])
   The Viterbi runs around the circle: step i decodes info bit (i - PV_WRAP) mod 256; from step
   PV_TB on each step traces back PV_TB steps from the best state and keeps that step's bit.
   SPDX-License-Identifier: MIT */
#ifndef PIGVIT_H
#define PIGVIT_H
#include <stdint.h>

#define PV_INFO 256
#define PV_CODED 768
#define PV_PAYLOAD 30
#define PV_WRAP 40
#define PV_STEPS (PV_INFO + 2 * PV_WRAP)
#define PV_TB 40
#define PV_DEC 64

static void pv_tab(uint8_t *tab) {
  uint32_t r;
  for (r = 0; r < 128; r++) {
    static const uint8_t G[3] = {0133, 0171, 0165};
    uint32_t j, o = 0;
    for (j = 0; j < 3; j++) {
      uint32_t v = r & G[j];               /* parity by folding (a bit loop can become __popcountsi2) */
      v ^= v >> 4;
      v ^= v >> 2;
      v ^= v >> 1;
      o |= (v & 1u) << j;
    }
    tab[r] = (uint8_t)o;
  }
}

static uint16_t pv_crc16(const uint8_t *d, int n) {
  uint32_t c = 0xFFFF;
  int i, b;
  for (i = 0; i < n; i++) {
    c ^= (uint32_t)d[i] << 8;
    for (b = 0; b < 8; b++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
  }
  return (uint16_t)c;
}

static int pv_decode(const int8_t *llr, uint32_t (*dec)[2], const uint8_t *tab, uint8_t *info) {
  int32_t pm[2][64];
  int k, i, st, cur = 0;
  for (k = 0; k < PV_INFO / 8; k++) info[k] = 0;
  for (st = 0; st < 64; st++) pm[0][st] = 0;
  for (i = 0; i < PV_STEPS; i++) {
    int n = (i + PV_INFO - PV_WRAP) & (PV_INFO - 1), j, best = 0;
    int32_t l[3];
    uint32_t d0 = 0, d1 = 0;
    for (j = 0; j < 3; j++) {              /* slot (3n + j) x 467 mod 768 (under 768 x 512), */
      uint32_t c = (uint32_t)(n * 3 + j) * 467u;  /* by shifted subtractions: the M0 has no divide */
      int b;
      for (b = 9; b >= 0; b--)
        if (c >= (768u << b)) c -= 768u << b;
      l[j] = llr[c];
    }
    for (st = 0; st < 64; st++) {
      int p0 = st >> 1, p1 = (st >> 1) | 32;
      uint32_t o0 = tab[((p0 << 1) | (st & 1)) & 127], o1 = tab[((p1 << 1) | (st & 1)) & 127];
      int32_t c0 = pm[cur][p0], c1 = pm[cur][p1];
      for (j = 0; j < 3; j++) {
        c0 += (o0 >> j) & 1u ? -l[j] : l[j];
        c1 += (o1 >> j) & 1u ? -l[j] : l[j];
      }
      if (c1 > c0) {
        pm[cur ^ 1][st] = c1;
        if (st < 32) d0 |= 1u << st;
        else d1 |= 1u << (st - 32);
      } else {
        pm[cur ^ 1][st] = c0;
      }
      if (pm[cur ^ 1][st] > pm[cur ^ 1][best]) best = st;
    }
    dec[i & (PV_DEC - 1)][0] = d0;
    dec[i & (PV_DEC - 1)][1] = d1;
    cur ^= 1;
    if (i >= PV_TB) {
      int t = i, jb = i - PV_TB;
      st = best;
      for (; t > jb; t--) {
        const uint32_t *dd = dec[t & (PV_DEC - 1)];
        int ch = (int)((st < 32 ? dd[0] >> st : dd[1] >> (st - 32)) & 1u);
        st = ch ? (st >> 1) | 32 : st >> 1;
      }
      if (jb >= PV_WRAP && jb < PV_WRAP + PV_INFO) {
        int nb = jb - PV_WRAP;
        info[nb >> 3] |= (uint8_t)((st & 1) << (7 - (nb & 7)));
      }
    }
  }
  return pv_crc16(info, PV_PAYLOAD) == (uint16_t)((info[30] << 8) | info[31]);
}
#endif
