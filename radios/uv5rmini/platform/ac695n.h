/* SPDX-License-Identifier: MIT
 * AC695N (JieLi BR23) registers the Mini platform layer uses.
 * Addresses: JieLi fw-AC63_BT_SDK include_lib/driver/cpu/br23/asm/br23.h (Apache-2.0, facts only)
 * and the public Mini reverse-engineering notes (facts only). No code copied. */
#ifndef AC695N_H
#define AC695N_H
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(a))

/* GPIO ports: OUT, IN, DIR (1 = input), DIE, PU, PD (br23.h JL_PORT_FLASH_TypeDef) */
#define PORTA_BASE 0x1E5000u
#define PORTB_BASE 0x1E5040u
#define PORTC_BASE 0x1E5080u
#define PORT_OUT(b) REG32((b) + 0x00)
#define PORT_IN(b)  REG32((b) + 0x04)
#define PORT_DIR(b) REG32((b) + 0x08)
#define PORT_DIE(b) REG32((b) + 0x0C)
#define PORT_PU(b)  REG32((b) + 0x10)
#define PORT_PD(b)  REG32((b) + 0x14)

/* P33 power-domain serial interface (br23.h JL_P33 SPI_CON / SPI_DAT) */
#define P33_SPI_CON REG32(0x1E3E08u)
#define P33_SPI_DAT REG32(0x1E3E0Cu)
#define P33_OP_OR   0x20u          /* P33_OR (0b001) in the top bits of the first byte */
#define P3_WDT_CON  0x80u          /* p33.h */
#define WDT_CLEAR   0x40u

/* Mini board pins (Mini RE notes, board init table) */
#define PIN_PTTA    4u   /* PA4, input with pull-up, low = pressed */
#define PIN_KEYCOL0 2u   /* PC2, the "=" column, input with pull-up */
#define PIN_BL      7u   /* PB7 backlight, high = on */
#define PIN_PWRHOLD 10u  /* PB10 power-hold latch, high = stay on */
#define PIN_PWROFF  11u  /* PB11 reads high when the power switch is off */

#endif
