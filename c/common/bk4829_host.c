/* bk4829_host.c: c/common/bk4829.c on the host, against a model of the chip's side of the bus.
   Built under the address and undefined-behaviour sanitizers by tests/test_uv21_base.py.
   Prints one line per transaction ("w RR VVVV" or "r RR VVVV") and the time the waits add up to.
   SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>

#include "bk4829.h"

static int scn = 1, sck = 0, sda = 0, sda_in = 0;
static uint32_t bits, nbits, us;
static uint16_t regs[128];

void delay_us(uint32_t n) { us += n; }

static void frame_end(void) {
  if (nbits >= 8) {
    uint32_t addr = bits >> (nbits - 8) & 0xFFu;
    if (addr & 0x80u) {
      printf("r %02x %04x\n", addr & 0x7Fu, regs[addr & 0x7Fu]);
    } else if (nbits == 24) {
      regs[addr] = (uint16_t)(bits & 0xFFFFu);
      printf("w %02x %04x\n", addr, bits & 0xFFFFu);
    } else {
      printf("odd %02x %u\n", addr, nbits);
    }
  }
  bits = nbits = 0;
}

void bk_scn(int high) {
  if (high && !scn) frame_end();
  if (!high && scn) bits = nbits = 0;
  scn = high;
}

void bk_sck(int high) {
  if (high && !sck && !scn) {
    if (!sda_in) {                          /* the chip takes SDA at the rise */
      bits = bits << 1 | (uint32_t)sda;
      nbits++;
    } else {                                /* and drives the read's data bits */
      uint32_t addr = bits >> (nbits - 8) & 0x7Fu, n = nbits - 8;
      sda = regs[addr] >> (15 - n) & 1;
      bits = bits << 1 | (uint32_t)sda;
      nbits++;
    }
  }
  sck = high;
}

void bk_sda(int high) { if (!sda_in) sda = high != 0; }
void bk_sda_input(void) { sda_in = 1; }
void bk_sda_output(void) { sda_in = 0; }
int bk_sda_read(void) { return sda; }

int main(int argc, char **argv) {
  regs[0x00] = 0x4829;
  regs[0x33] = 0xFFFF;
  for (int i = 1; i + 1 < argc; i += 2)
    bk_write_reg((uint32_t)strtoul(argv[i], 0, 16), (uint32_t)strtoul(argv[i + 1], 0, 16));
  us = 0;
  uint16_t id = bk_read_reg(0x00);
  printf("id %04x us %u\n", id, us);
  us = 0;
  bk_write_reg(0x37, 0x1234);
  printf("write us %u\n", us);
  bk_gpio_out(5, 0);
  bk_gpio_out(6, 1);
  bk_gpio_out(3, 1);                         /* a transmit switch: the gate keeps it low */
  return 0;
}
