/* The UV-32 base in C, stage 1: SURF on the shared receive core, receive only. It is built and
 * run in the emulator (tests/test_uv32_base.py); nothing here has run on a radio, and every pin
 * is the bring-up image's or a fact from the WaveX notes (hw.h), to be confirmed by the bring-up
 * image on the radio first (../README.md).
 *
 * It keeps the clocks and the serial port as the bootloader left them, enables no interrupt (the
 * vectors are the bootloader's), never writes a flash register, and never drives the transmit
 * paths (PC1, PC2) or the transmit lamp (PC6). The RF chip is reached only through the
 * receive-only gate (c/common/bk4829.c).
 *
 * The power switch cuts the battery itself, so there is no latch to hold and no power-off to do.
 * The SPI flash is left asleep, as stock keeps it: the calibration (the crystal trim) is not read
 * yet, and the base says so.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

static void out(uint32_t pin, uint32_t high) {   /* level first, then drive */
  gpio_set(pin, high);
  gpio_mode(pin, MODE_OUT);
}

int main(void) {
  RCC_AHBENR |= AHB_GPIOA | AHB_GPIOB | AHB_GPIOC | AHB_GPIOD | AHB_GPIOF;
  uint32_t hz = con_init();
  time_init(hz);
  con_banner();
  con_puts("clock");
  con_kv_dec("mhz", (hz + 500000u) / 1000000u);
  con_puts(" rx_only=1 interrupts=0 nor=asleep");
  con_nl();

  out(SPEAKER_AMP, 0);
  out(LAMP_RX, 0);
  out(AUDIO_SEL, 1);                        /* the RF chip's audio on the amplifier */
  bk_pins_init();
  keys_init();
  adc_init();
  panel_init();
  panel_fill(0, 0, LCD_W, LCD_H, 0);
  panel_end();
  out(LCD_BL, 1);

  uint32_t id = bk_init();
  con_puts("rf");
  con_kv_hex("id", id, 4);
  con_puts(id == 0x4829u ? " start=4829" : " start=none");
  con_kv_dec("xtal", 8);
  con_nl();
  con_puts("boot done");
  con_nl();

  uint32_t start = 439500000u;              /* SURF starts again where it was if it ever returns */
  for (;;) {
    uint32_t cen = surf_run(start);
    if (cen) start = cen;
  }
}
