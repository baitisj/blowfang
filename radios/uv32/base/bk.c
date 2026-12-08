/* The UV-32 base in C: the RF chip's pins, its start-up and a tune. Receive only.
 * SPDX-License-Identifier: MIT
 *
 * The transactions and the receive-only gate are shared (c/common/bk4829.c); this file gives
 * them the board's pins (../bringup/board.h: select PC15, clock PC13, data PC14). The chip is a
 * BK4819 or a BK4829 by production batch, so the start-up words are chosen by its ID
 * (c/common/bk_start.inc); for a 4819 there are none yet, and bk_init says so by the ID it
 * returns and leaves the chip as it woke.
 *
 * The receive paths (hw.h): PC0 high below 300 MHz, PC3 high from there up; both low first, as a
 * tune never has both on. The transmit paths, PC1 and PC2, are never touched. */
#include "base.h"
#include "hw.h"

#define BK_H int
#define BK_RD(h, c, reg) bk_read_reg(reg)
#define BK_WR(h, c, reg, v) bk_write_reg(reg, v)
#include "../../../c/common/bk_rx.inc"
#include "../../../c/common/bk_start.inc"

void bk_scn(int high) { gpio_set(RF_SCN, (uint32_t)high); }
void bk_sck(int high) { gpio_set(RF_SCK, (uint32_t)high); }
void bk_sda(int high) { gpio_set(RF_SDA, (uint32_t)high); }
int bk_sda_read(void) { return (int)gpio_get(RF_SDA); }

void bk_sda_input(void) {
  gpio_pull(RF_SDA, PULL_UP);
  gpio_mode(RF_SDA, MODE_IN);
}

void bk_sda_output(void) {
  gpio_mode(RF_SDA, MODE_OUT);
  gpio_pull(RF_SDA, PULL_NONE);
}

static void out(uint32_t pin, uint32_t high) {   /* level first, then drive */
  gpio_set(pin, high);
  gpio_mode(pin, MODE_OUT);
}

void bk_pins_init(void) {
  out(RF_SCN, 1);
  out(RF_SCK, 0);
  out(RF_SDA, 0);
  out(RX_VHF, 0);
  out(RX_UHF, 0);
}

static uint32_t started;

uint32_t bk_init(void) {
  uint32_t id = bk_read_reg(0x00);
  started = (uint32_t)bk_start(0, 0, id);
  return id;
}

static uint32_t xtal_index = 8;

void bk_xtal(uint32_t index) { xtal_index = index; }

/* receive on hz: the path, the frequency word, the filter (the factory's 25 kHz, or 12.5 kHz as
   the WaveX notes give it for this radio), the receiver on */
void bk_tune(uint32_t hz, int wide) {
  uint32_t uhf = hz >= 300000000u;
  gpio_set(uhf ? RX_VHF : RX_UHF, 0);
  gpio_set(uhf ? RX_UHF : RX_VHF, 1);
  bk_rx_freq(0, 0, bk_rx_word(hz, xtal_index));
  bk_write_reg(0x43, wide ? BK_BW_WIDE : BK_BW_NARROW_K6);
  bk_rx_arm(0, 0, BK_RX_ARM);
}
