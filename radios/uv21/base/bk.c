/* The UV-21 Pro base in C: the BK4829 RF chip's pins and its setup at power-on. Receive only.
 * SPDX-License-Identifier: MIT
 *
 * The transactions and the receive-only gate are shared (c/common/bk4829.c); this file gives
 * them the board's pins (bring-up board.h, ours): SCN PB3, SCK PB5, SDA PB6, the SDA line shared
 * with the FM chip, whose clock (PA4) is held low. */
#include "../../../c/common/bk4829.h"
#include "base.h"
#include "hw.h"

/* the shared receiver (c/common/bk_rx.inc), straight onto the bus and its gate */
#define BK_H int
#define BK_RD(h, c, reg) bk_read_reg(reg)
#define BK_WR(h, c, reg, v) bk_write_reg(reg, v)
#include "../../../c/common/bk_rx.inc"

#define REG_GPIO 0x33
#define REG_PA 0x36
#define PA_OFF 0x0022u

void bk_scn(int high) { gpio_set(RF_SCN, (uint32_t)high); }
void bk_sck(int high) { gpio_set(RF_SCK, (uint32_t)high); }
void bk_sda(int high) { gpio_set(RF_SDA, (uint32_t)high); }
int bk_sda_read(void) { return (int)gpio_get(RF_SDA); }

void bk_sda_input(void) {
  gpio_mode(RF_SDA, MODE_IN);
  gpio_pull(RF_SDA, PULL_UP);
}

void bk_sda_output(void) {
  gpio_mode(RF_SDA, MODE_OUT);
  gpio_pull(RF_SDA, PULL_NONE);
}

void bk_pins_init(void) {
  gpio_set(FM_SCL, 0);
  gpio_mode(FM_SCL, MODE_OUT);
  gpio_set(FM_PA3, 1);
  gpio_mode(FM_PA3, MODE_OUT);
  gpio_set(RF_SCN, 1);
  gpio_mode(RF_SCN, MODE_OUT);
  gpio_mode(RF_SCK, MODE_OUT);
  gpio_mode(RF_SDA, MODE_OUT);
  gpio_pull(RF_SCK, PULL_NONE);
  gpio_pull(RF_SDA, PULL_NONE);
}

/* The chip's setup at power-on, in order: the UV-21 stock firmware's own (read from the stock
   image 2026-11-24, docs/uv21-characteristics.md), then the PA held off, the FSK defaults, the
   voice-inversion bit off, every GPIO released. Recorded from the running Rust image
   (FACTS.md "RF chip setup"); tests/test_uv21_base.py checks it write for write. */
static const uint16_t init_a[][2] = {
    {0x00, 0x8000}, {0x00, 0x0000},                   /* soft reset */
    {0x37, 0x9D1F}, {0x10, 0x0318}, {0x11, 0x033A}, {0x12, 0x03DB}, {0x13, 0x03DE},
    {0x14, 0x0210}, {0x49, 0x2A32}, {0x7B, 0x73DC}, {0x17, 0x7829}, {0x1C, 0x0422},
    {0x1D, 0x2AAB}, {0x1E, 0x4C58}, {0x1F, 0x1657}, {0x3E, 0x94C6}, {0x73, 0x6681},
    {0x77, 0x88EF}, {0x28, 0x0B40}, {0x29, 0xAA00}, {0x2A, 0x6600}, {0x2C, 0x0022},
    {0x2F, 0x9890}, {0x53, 0x2028}, {0x7E, 0x303E}, {0x19, 0x1041}, {0x3A, 0x9A7C},
    {0x46, 0x6050}, {0x4D, 0xA015}, {0x4E, 0x5C10}, {0x4F, 0x2A28}, {0x4C, 0xE520},
    {0x25, 0x6DBA},
};
/* REG_48, the receive volume word: stock's init had gain 63 of 63 (0xB3FF), ~10 dB above stock's
   receive (38); Jeff set 55 (2026-12-26) so receive and Sotto-Micro's voice sit closer together */
static const uint16_t init_b[][2] = {
    {0x7D, 0xE912}, {0x48, 0xB37F},
    {0x09, 0x006F}, {0x09, 0x106B}, {0x09, 0x2067}, {0x09, 0x3062},   /* DTMF coefficients */
    {0x09, 0x4050}, {0x09, 0x5047}, {0x09, 0x603A}, {0x09, 0x702C},
    {0x09, 0x8041}, {0x09, 0x9037}, {0x09, 0xA025}, {0x09, 0xB017},
    {0x09, 0xC0E4}, {0x09, 0xD0CB}, {0x09, 0xE0B5}, {0x09, 0xF09F},
    {0x75, 0xFA02}, {0x74, 0xFEF0}, {0x44, 0x8D8F}, {0x45, 0x3359},
    {REG_PA, PA_OFF},
    {0x72, 0x3065}, {0x5C, 0x5665}, {0x5D, 0x0F00},   /* FSK: 1200 baud and its framing */
};

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

void bk_init(void) {
  for (uint32_t i = 0; i < COUNT(init_a); i++) bk_write_reg(init_a[i][0], init_a[i][1]);
  bk_write_reg(0x40, (bk_read_reg(0x40) & 0xF000u) | 0x050Au);   /* keeps REG_40's top nibble */
  for (uint32_t i = 0; i < COUNT(init_b); i++) bk_write_reg(init_b[i][0], init_b[i][1]);
  bk_write_reg(0x31, bk_read_reg(0x31) & ~0x0002u);              /* voice inversion off */
  bk_write_reg(0x07, 0x61CE);
  bk_write_reg(REG_GPIO, 0xFF00);                                /* every GPIO released, low */
  bk_write_reg(0x3F, 0x0000);                                    /* no interrupts */
}

/* Everything off for a power-off (measured on the Rust port, its power-off script; the volume
   word's make-up, source: drivers/fd6818b.rs): audio out muted (REG_47 = 0x6040), the volume word
   (REG_48 = 0x8000 | wide volume << 4 | DAC gain 15; the wide volume is the calibration's byte 3
   when there is a factory calibration, else 25), the PA off, then GPIO3-6 driven low one at a
   time. */
void bk_rf_off(uint32_t wide_volume) {
  bk_write_reg(0x47, 0x6040);
  bk_write_reg(0x48, 0x8000u | (wide_volume & 0x3Fu) << 4 | 15u);
  bk_write_reg(REG_PA, PA_OFF);
  for (uint32_t g = 3; g <= 6; g++) bk_gpio_out(g, 0);
}

/* ---- receiving (stage C): the front end's band switch and a tune ----
 *
 * The band switch (board/rxpath.rs, ours, port 12): PA13 high on UHF, PA14 on VHF and 220, in
 * mode 1 (stock's way, the default). Mode 0 leaves them as SWD and drives the RF chip's GPIO5/6
 * by band instead, mode 2 inverts the pins, mode 3 is mode 1 with GPIO5/6 too. SURF's 6 key
 * steps the modes. */
static uint32_t rx_mode = 1, rx_uhf = 1, rf_gpio56 = 1, gpio56_driven;

static void rx_path_pins(void) {
  if (rx_mode == 0) return;
  uint32_t on = rx_mode != 2;
  gpio_set(RX_UHF, rx_uhf ? on : !on);
  gpio_set(RX_VHF, rx_uhf ? !on : on);
}

static void select_band(void) {           /* GPIO5 below 300 MHz, GPIO6 above, in modes 0/3 */
  if (!rf_gpio56) return;
  bk_gpio_out(5, !rx_uhf);
  bk_gpio_out(6, rx_uhf);
  gpio56_driven = 1;
}

void rx_path_mode(uint32_t mode) {
  rx_mode = mode & 3u;
  if (rx_mode == 0) {
    gpio_af(RX_UHF, 0);                   /* SWDIO, pull-up as after reset */
    gpio_mode(RX_UHF, MODE_AF);
    gpio_pull(RX_UHF, PULL_UP);
    gpio_af(RX_VHF, 0);                   /* SWCLK, pull-down */
    gpio_mode(RX_VHF, MODE_AF);
    gpio_pull(RX_VHF, PULL_DOWN);
    return;
  }
  rx_path_pins();
  gpio_pull(RX_UHF, PULL_NONE);
  gpio_pull(RX_VHF, PULL_NONE);
  gpio_mode(RX_UHF, MODE_OUT);
  gpio_mode(RX_VHF, MODE_OUT);
}

uint32_t rx_path_get_mode(void) { return rx_mode; }

/* GPIO5/6 by band (on), or GPIO5 driven low once and GPIO6 left off (off: stock's state). Off
   after a mode that drove them, GPIO6 goes low too: the Rust port left it as it was, high after
   UHF, whatever band came next */
void bk_rf_gpio56(uint32_t on) {
  rf_gpio56 = on;
  if (on) {
    select_band();
    return;
  }
  bk_gpio_out(5, 0);
  if (gpio56_driven) bk_gpio_out(6, 0);
  gpio56_driven = 0;
}

/* the crystal correction (FACTS.md "Tune"): the calibration's xtal index, 8 the zero point
   (bk_rx_word: BK_XTAL, 0.5 ppm a step) */
static uint32_t xtal_index = 8;

void bk_xtal(uint32_t index) { xtal_index = index; }

/* receive on hz: band switch, frequency word, bandwidth, receiver on. Narrow arms with REG_30 0,
   not BK_RX_ARM, as the Rust port did (its recorded streams hold the base to it) */
static uint32_t tuned_hz;
static int tuned_wide;

uint32_t bk_tuned_hz(void) { return tuned_hz; }
int bk_tuned_wide(void) { return tuned_wide; }

/* the frequency word for hz, with the crystal correction (tx.c's key-up) */
void bk_freq(uint32_t hz) { bk_rx_freq(0, 0, bk_rx_word(hz, xtal_index)); }

/* both receive switches low, as the stock image keys up (tx.c) */
void bk_rx_pins_off(void) {
  if (rx_mode == 0) return;
  gpio_set(RX_UHF, 0);
  gpio_set(RX_VHF, 0);
}

void bk_tune(uint32_t hz, int wide) {
  tuned_hz = hz;
  tuned_wide = wide;
  rx_uhf = hz >= 300000000u;
  rx_path_pins();
  select_band();
  bk_rx_freq(0, 0, bk_rx_word(hz, xtal_index));
  bk_write_reg(0x43, wide ? BK_BW_WIDE : BK_BW_NARROW);
  bk_rx_arm(0, 0, wide ? BK_RX_ARM : BK_RX_IDLE);
  bk_write_reg(0x2B, 0x0300);
  select_band();
}
