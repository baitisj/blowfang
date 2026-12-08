/* bk_rx_host.c: c/common/bk_rx.inc on the host. Built under the address and undefined-behaviour
   sanitizers by tests/test_bk_rx.py, which compares what it prints with a model in Python.
   SPDX-License-Identifier: MIT

   "word HZ IDX" lines: bk_rx_word's frequency word for every trim index at a spread of
   frequencies across (and past) the chip's range. Then each register function once or more on a
   recording chip, one "w RR VVVV" or "r RR VVVV" line per access, so the test sees the order. */
#include <stdint.h>
#include <stdio.h>

static uint16_t regs[128];
static int chip_seen = -1;

static uint16_t rd(int c, uint8_t reg) {
  chip_seen = c;
  printf("r %02x %04x\n", reg, regs[reg & 0x7F]);
  return regs[reg & 0x7F];
}

static void wr(int c, uint8_t reg, uint16_t v) {
  chip_seen = c;
  regs[reg & 0x7F] = v;
  printf("w %02x %04x\n", reg, v);
}

#define BK_H int
#define BK_RD(h, c, reg) rd(c, reg)
#define BK_WR(h, c, reg, v) wr(c, reg, v)
#include "bk_rx.inc"

int main(void) {
  static const uint32_t hz[] = {
      0u,           9u,           10u,          18000000u,    136000000u,   144390000u,
      299999990u,   300000000u,   440850000u,   462562500u,   629999990u,   630000000u,
      1073741823u,  1073741830u,  1300000000u,  4294967290u};
  uint32_t i, k;
  uint16_t sq[4];
  uint8_t zif = 0;
  uint16_t af;

  for (i = 0; i < sizeof(hz) / sizeof(hz[0]); i++)
    for (k = 0; k <= 17; k++) printf("word %u %u %u\n", hz[i], k, bk_rx_word(hz[i], k));

  puts("freq");
  bk_rx_freq(0, 1, bk_rx_word(440850000u, 8));
  puts("arm");
  bk_rx_arm(0, 1, BK_RX_ARM);
  bk_rx_arm(0, 1, BK_RX_IDLE);
  bk_rx_arm(0, 1, 0x02FEu);      /* (transmit bits asked for: dropped) */
  /* the squelch: as the chip has it, open all the way, back */
  regs[0x4D] = 0xA012;
  regs[0x4E] = 0x5A21;
  regs[0x4F] = 0x2B2C;
  regs[0x78] = 0x3D3E;
  puts("squelch");
  bk_rx_squelch(0, 1, 1, sq);
  bk_rx_squelch(0, 1, 0, sq);
  puts("gain");
  bk_rx_gain(0, 1, 3, 0x0123, 0x5432);
  bk_rx_gain(0, 1, 0, 0x0123, 0x5432);
  /* the demodulator: FM (no REG_3D yet), DSB (REG_3D 0, from now on written), AM, FM */
  puts("demod");
  af = bk_rx_demod(0, 1, 0, 0, &zif, 0x2AAA, 0xFFFF);
  printf("af %04x zif %u\n", af, zif);
  af = bk_rx_demod(0, 1, 0, 1, &zif, 0x2AAA, 0x0000);
  printf("af %04x zif %u\n", af, zif);
  af = bk_rx_demod(0, 1, 1, 0, &zif, 0x2AAA, 0x0000);
  printf("af %04x zif %u\n", af, zif);
  af = bk_rx_demod(0, 1, 0, 0, &zif, 0x2AAA, 0x0010);
  printf("af %04x zif %u\n", af, zif);
  printf("chip %d\n", chip_seen);
  return 0;
}
