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
#define P33_OP_AND  0x40u          /* P33_AND (0b010) */
#define P3_WDT_CON  0x80u          /* p33.h */
#define WDT_CLEAR   0x40u

/* The RTC part of P33 (p33.h R3_ registers, RTC_SFR_BEGIN 0x8000): the PR pins and the 32 kHz
 * oscillator that shares their pads */
#define R3_PR_OUT   0x8099u
#define R3_PR_DIR   0x809Au        /* 1 = input */
#define R3_PR_DIE   0x809Bu
#define R3_OSL_CON  0x80A5u

/* SPI1 (br23.h JL_SPI_TypeDef; the bits as JieLi's cpu/br23/spi.c names them) and its pin map
 * (JL_IOMAP CON1 bit 4: 0 = "port A", clock PB0, data out PB1, data in PB2) */
#define SPI1_CON    REG32(0x1E1D00u)
#define SPI1_BAUD   REG32(0x1E1D04u)
#define SPI1_BUF    REG32(0x1E1D08u)
#define SPI_CON_ON      0x0001u
#define SPI_CON_SLAVE   0x0002u
#define SPI_CON_CS      0x0004u
#define SPI_CON_BIDIR   0x0008u    /* data in on its own pin */
#define SPI_CON_SMP_FALL 0x0010u
#define SPI_CON_UD_FALL 0x0020u
#define SPI_CON_CLK_HIGH 0x0040u
#define SPI_CON_CS_HIGH 0x0080u
#define SPI_CON_WIDTH   0x0C00u
#define SPI_CON_IN      0x1000u
#define SPI_CON_IE      0x2000u
#define SPI_CON_CLRPND  0x4000u
#define SPI_CON_PND     0x8000u
#define IOMAP_CON1  REG32(0x1E511Cu)
#define IOMAP1_SPI1_B 0x10u

/* Mini board pins (Mini RE notes, board init table) */
#define PIN_PTTA    4u   /* PA4, input with pull-up, low = pressed */
#define PIN_KEYCOL0 2u   /* PC2, the "=" column, input with pull-up */
#define PIN_BL      7u   /* PB7 backlight, high = on */
/* the display (ST7735S) on SPI1, as the public GPL firmware drives it on this board; its
 * data/command line is PR1, a pin of the RTC part. The settings flash shares the bus. */
#define PIN_LCD_CLK 0u   /* PB0 */
#define PIN_LCD_DO  1u   /* PB1 */
#define PIN_LCD_DI  2u   /* PB2 */
#define PIN_LCD_RST 4u   /* PB4, low = reset */
#define PIN_LCD_CS  5u   /* PB5, low = selected */
#define PR_LCD_DC   0x02u /* PR1: low = command */
#define PIN_NOR_CS  3u   /* PA3, the settings flash's select, low = selected */
#define PIN_PWRHOLD 10u  /* PB10 power-hold latch, high = stay on */
#define PIN_PWROFF  11u  /* PB11 reads high when the power switch is off */

#endif
