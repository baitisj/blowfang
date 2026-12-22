/* bus_fast.h: a module's own writes to the BK4829 over its three wires, faster than the image's
 * (fd_write: 184 to 226 us a write at 120 MHz, half of it the image's 3 us half bits and the
 * rest its careful pin calls). No flash: the same pins and the same frame, from the arena.
 *
 *   int bf_ok(api, wait)           a check, not keyed: 32 words written fast to 0x38 and read back
 *                                  the image's way, the register put back; 1 good, 0 not
 *   void bf_write(reg, v, wait)    one write; wait: passes of the wait loop a half bit
 *
 * THE IMAGE'S GATE DOES NOT SEE THESE WRITES. A module may use bf_write while keyed only for
 * registers fd_write would take then, with values it would take (0x36: the low byte's gains at
 * or under D7's, the bias at or under tx_pa_max()), and only inside its own over: past its end
 * the image has keyed down, and 0x36 must not be raised again. mod/fmssb.c keeps to 0x70 and
 * 0x36 and checks the time before every write.
 *
 * The image leaves the pins as this needs them after any fd_read or fd_write: select (PC1) high,
 * clock (PA10) low, data (PC0) a plain output. The chip takes a bit on the clock's rising edge.
 * Not for a module that runs the Bluetooth controller (its interrupts may move other pins of
 * the same ports between a read and a write here). SPDX-License-Identifier: MIT */
#ifndef BUS_FAST_H
#define BUS_FAST_H
#include <stdint.h>

#include "mini_mod.h"

#define BF_PA (*(volatile uint32_t *)0x1E5000u)    /* port A's output latch */
#define BF_PC (*(volatile uint32_t *)0x1E5080u)    /* port C's */
#define BF_CLK (1u << 10)
#define BF_DATA (1u << 0)
#define BF_CS (1u << 1)

static inline __attribute__((always_inline)) void bf_wait(uint32_t n) {
  while (n--) __asm__ volatile("nop");
}

static __attribute__((noinline)) void bf_write(uint32_t reg, uint32_t v, uint32_t wait) {
  uint32_t a0 = BF_PA & ~BF_CLK, a1 = a0 | BF_CLK, c0 = BF_PC & ~(BF_CS | BF_DATA);
  uint32_t w = (reg & 0x7Fu) << 24 | (v & 0xFFFFu) << 8, i;
  BF_PC = c0;                                       /* selected, the data line low */
  bf_wait(wait);
  for (i = 0; i < 24u; i++) {
    BF_PA = a0;
    BF_PC = c0 | w >> 31;
    w <<= 1;
    bf_wait(wait);
    BF_PA = a1;
    bf_wait(wait);
  }
  BF_PC = (BF_PC & ~BF_DATA) | BF_CS;               /* let go on the last high clock, as the image */
  bf_wait(wait);
  BF_PA = a0;
}

/* wrong words of n, written fast and read back slowly; 0x38 is only taken by the chip when 0x30
   is cycled, so the receiver stays where it is, and the register is put back */
static uint32_t bf_bad(const mm_api_t *api, uint32_t wait, uint32_t n) {
  uint32_t keep = api->fd_read(0x38), r = 0xACE1u, bad = 0, i, v;
  for (i = 0; i < n; i++) {
    r = (r >> 1) ^ ((0u - (r & 1u)) & 0xB400u);     /* 16-bit noise, then the plain worst cases */
    v = (i & 7u) == 6u ? 0xAAAAu : (i & 7u) == 7u ? 0x5555u : r;
    bf_write(0x38u, v, wait);
    if (api->fd_read(0x38) != v) bad++;
  }
  api->fd_write(0x38, (uint16_t)keep);
  if (api->fd_read(0x38) != keep) bad++;
  return bad;
}

static inline int bf_ok(const mm_api_t *api, uint32_t wait) { return bf_bad(api, wait, 32u) == 0; }
#endif
