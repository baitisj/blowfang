/* The UV-21 Pro base in C: pins by number (board.h's PIN(port, bit)). SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

static inline uint32_t base_of(uint32_t pin) { return GPIO(pin >> 4); }

static void field2(uint32_t pin, uint32_t off, uint32_t v) {
  uint32_t sh = (pin & 15u) * 2u;
  REG(base_of(pin) + off) = (REG(base_of(pin) + off) & ~(3u << sh)) | (v & 3u) << sh;
}

void gpio_mode(uint32_t pin, uint32_t mode) { field2(pin, G_CFGR, mode); }
void gpio_pull(uint32_t pin, uint32_t pull) { field2(pin, G_PULL, pull); }

void gpio_af(uint32_t pin, uint32_t af) {
  uint32_t b = pin & 15u, off = b < 8 ? G_MUXL : G_MUXH, sh = (b & 7u) * 4u;
  REG(base_of(pin) + off) = (REG(base_of(pin) + off) & ~(15u << sh)) | (af & 15u) << sh;
}

void gpio_set(uint32_t pin, uint32_t high) {
  uint32_t bit = 1u << (pin & 15u);
  if (high)
    REG(base_of(pin) + G_SCR) = bit;
  else
    REG(base_of(pin) + G_CLR) = bit;
}

uint32_t gpio_get(uint32_t pin) { return (REG(base_of(pin) + G_IDT) >> (pin & 15u)) & 1u; }
