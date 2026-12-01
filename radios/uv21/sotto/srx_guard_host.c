/* srx_guard_host: [S12] the UV-21 receiver's FIFO reads (radios/uv21/mod/sottorx_core.h) on this machine
   against a model of the BK4829's 8-word FIFO that, as on the radio, gives a spurious second almost-full
   1 ms after a real one, and hands back old words when read empty. Prints "good" if the packet came out
   as sent, else "bad". SPDX-License-Identifier: MIT */
#include <stdio.h>
#include "../mod/sottorx_core.h"

static uint32_t now, rd, wr_n, words_sent;     /* ms; FIFO reads; words written */
static uint16_t flags, fifo[8];
static uint16_t word(uint32_t i) { return (uint16_t)(0x1234u + i * 0x0101u); }
static uint16_t fd_read(uint8_t r) {
  if (r == SRX_REG_STATUS) return flags ? 1 : 0;
  if (r == SRX_REG_IRQ_FLAGS) { uint16_t f = flags; flags = 0; return f; }
  if (r == SRX_REG_FIFO) return fifo[rd++ & 7];
  return 0;
}
static int fd_write(uint8_t r, uint16_t v) { (void)r, (void)v; return 0; }
static uint32_t ms(void) { return now; }
static void tune(uint32_t hz, int w) { (void)hz, (void)w; }

int main(void) {
  um_api_t api = {0};
  srx_t s;
  api.fd_read = fd_read, api.fd_write = fd_write, api.ms = ms, api.tune = tune;
  srx_arm(&api, &s, 440850000u);
  flags = SRX_IRQ_RX_SYNC;
  uint32_t t_word = SRX_WORD_US, us = 0, last_full = 0, spurred = 0;
  for (; now < 2000; now++) {
    for (; us + 1000 > t_word && words_sent < SR_LEN / 2; t_word += SRX_WORD_US) {   /* the air */
      uint16_t w = word(words_sent++);
      fifo[wr_n++ & 7] = SR_SWAP ? (uint16_t)(w << 8 | w >> 8) : w;
    }
    us += 1000;
    if (wr_n - rd == SR_THR && last_full != wr_n) flags |= SRX_IRQ_RX_FULL, last_full = wr_n;
    if (words_sent == SR_LEN / 2) flags |= SRX_IRQ_RX_DONE;
    int full = (flags & SRX_IRQ_RX_FULL) != 0;
    if (srx_poll(&api, &s)) {
      int bad = s.got != SR_LEN;
      for (int i = 0; i < SR_LEN / 2 && !bad; i++) bad = (s.raw[2 * i] << 8 | s.raw[2 * i + 1]) != word((uint32_t)i);
      puts(bad ? "bad" : "good");
      return 0;
    }
    if (full && last_full != spurred) flags |= SRX_IRQ_RX_FULL, spurred = last_full;   /* once, 1 ms on */
  }
  puts("nothing");
  return 0;
}
