/* bk4829.c: the BK4829 / BK4819 register bus, receive only. SPDX-License-Identifier: MIT
 *
 * The bus: SCN low frames a transaction; 8 address bits (bit 7 set to read) then 16 data bits,
 * MSB first; the chip takes SDA at each SCK rise, and drives it after a read's address. Every
 * half bit is a 1 us wait, as the UV-21's Rust port was measured to run (radios/uv21/base/
 * FACTS.md): a write costs 50 us, a read 52 us.
 *
 * The receive-only gate is in one place, bk_write_reg, which every register write goes through:
 *   REG_30 with any of the VCO/PLL bits (0x00F0) on loses its transmit bits (0x000E), so a local
 *          beep (tone generator, VCO off) still works and the transmitter never starts;
 *   REG_36 (the PA bias) is always 0x0022, off;
 *   REG_33 never drives GPIO2-4 (0x001C), the transmit switches on the boards that use it.
 * bk_write_bits is external only so the emulator can find it by name; nothing outside this file
 * should call it, since a write framed by hand would skip the gate.
 * A radio cleared to transmit (the Mini's image 6 gate) keeps its own driver for now. A radio
 * built with BK_TX (the UV-21 Pro, from 2026-12-25) gates every write with its own bk_tx_gate
 * instead: bk_rx_only while it isn't keyed, its transmitter's rules while it is. */
#include "bk4829.h"

#define REG_30 0x30u
#define REG_GPIO 0x33u
#define REG_PA 0x36u
#define PA_OFF 0x0022u

void bk_write_bits(uint32_t byte) {
  for (uint32_t m = 0x80u; m; m >>= 1) {
    bk_sck(0);
    bk_sda((byte & m) != 0);
    delay_us(1);
    bk_sck(1);
    delay_us(1);
  }
}

uint16_t bk_read_reg(uint32_t reg) {
  bk_scn(0);
  delay_us(1);
  bk_write_bits((reg & 0x7Fu) | 0x80u);
  bk_sck(0);
  delay_us(1);
  bk_sda_input();
  delay_us(1);
  uint32_t v = 0;
  for (int i = 0; i < 16; i++) {
    bk_sck(1);
    v = v << 1 | (uint32_t)(bk_sda_read() != 0);
    delay_us(1);
    bk_sck(0);
    delay_us(1);
  }
  bk_sda_output();
  bk_scn(1);
  delay_us(1);
  bk_sda(0);
  bk_sck(0);
  return (uint16_t)v;
}

uint16_t bk_rx_only(uint32_t reg, uint32_t v) {
  reg &= 0x7Fu;
  v &= 0xFFFFu;
  if (reg == REG_30 && (v & 0x00F0u)) return (uint16_t)(v & ~0x000Eu);
  if (reg == REG_PA) return PA_OFF;
  if (reg == REG_GPIO) return (uint16_t)(v & ~0x001Cu);
  return (uint16_t)v;
}

void bk_write_reg(uint32_t reg, uint32_t v) {
  reg &= 0x7Fu;                    /* (the gate sees the register the chip will: 0xB0 is REG_30) */
#ifdef BK_TX
  int32_t g = bk_tx_gate(reg, v & 0xFFFFu);
  if (g < 0) return;               /* refused: nothing goes on the bus */
  uint32_t w = (uint32_t)g;
#else
  uint32_t w = bk_rx_only(reg, v);
#endif
  bk_scn(0);
  delay_us(1);
  bk_write_bits(reg);
  bk_write_bits(w >> 8);
  bk_write_bits(w & 0xFFu);
  bk_scn(1);
  delay_us(1);
  bk_sck(0);
}

void bk_gpio_out(uint32_t gpio, uint32_t high) {
  uint32_t bit = 1u << (gpio & 7u);
  uint32_t v = bk_read_reg(REG_GPIO) & ~(bit << 8);    /* bits 15-8: output disables */
  v = high ? v | bit : v & ~bit;
  bk_write_reg(REG_GPIO, v);
}
