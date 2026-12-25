/* bk4829.h: the BK4829 / BK4819 RF chip's 3-wire register bus, receive only. Shared by the radios
   that carry the chip on GPIO pins (the UV-21 Pro first; radios/uv21/base). The board supplies the
   pin operations and a microsecond wait; this file supplies the transactions and the gate.
   SPDX-License-Identifier: MIT */
#ifndef BK4829_H
#define BK4829_H
#include <stdint.h>

/* from the board */
void bk_scn(int high);            /* chip select, low frames a transaction */
void bk_sck(int high);
void bk_sda(int high);            /* (an output) */
void bk_sda_input(void);          /* SDA an input with a pull-up */
void bk_sda_output(void);         /* SDA an output again, no pull */
int bk_sda_read(void);
void delay_us(uint32_t us);

/* 8 bits into an open transaction, MSB first (named for the emulator's fast bus, as are
   bk_read_reg and delay_us: sim/uv21/board.py) */
void bk_write_bits(uint32_t byte);
uint16_t bk_read_reg(uint32_t reg);
/* what a write of v to reg becomes under the receive-only gate */
uint16_t bk_rx_only(uint32_t reg, uint32_t v);
#ifdef BK_TX
/* from a radio built with BK_TX: what a write of v to reg becomes (bk_rx_only's word while not
   keyed), or -1 to refuse it */
int32_t bk_tx_gate(uint32_t reg, uint32_t v);
#endif
/* every register write: through bk_rx_only (bk_tx_gate with BK_TX) */
void bk_write_reg(uint32_t reg, uint32_t v);
/* the chip's GPIO pin gpio (0-7) an output, high or low (REG_33 read, changed, written) */
void bk_gpio_out(uint32_t gpio, uint32_t high);

#endif
