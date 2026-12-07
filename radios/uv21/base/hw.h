/* The UV-21 Pro base in C: the AT32F421's registers it uses and the board's pins.
 *
 * Written from facts: the AT32F421 reference manual's register map, the board pins proven by the
 * bring-up image (../bringup/board.h, ours), and the setup the running Rust image was recorded
 * making in the emulator (sim/uv21/equiv.py). See README.md for what each stage adds.
 *
 * SPDX-License-Identifier: MIT */
#ifndef UV21_BASE_HW_H
#define UV21_BASE_HW_H
#include <stdint.h>

#include "../bringup/board.h"

#define REG(a) (*(volatile uint32_t *)(a))

/* clocks and reset (CRM) */
#define CRM_CTRL REG(0x40021000)
#define CRM_CFG REG(0x40021004)
#define CRM_CLKINT REG(0x40021008)
#define CRM_AHBEN REG(0x40021014)
#define CRM_APB2EN REG(0x40021018)
#define CRM_APB1EN REG(0x4002101C)
#define CRM_PLL REG(0x4002102C)
#define CRM_MISC2 REG(0x40021054)
#define CTRL_HICKEN (1u << 0)
#define CTRL_HICKSTBL (1u << 1)
#define CTRL_PLLEN (1u << 24)
#define CTRL_PLLSTBL (1u << 25)
#define CFG_SCLKSEL_PLL 2u
#define CFG_SCLKSTS(v) (((v) >> 2) & 3u)
#define MISC2_AUTO_STEP (3u << 4)
#define AHB_GPIOA (1u << 17)
#define AHB_GPIOB (1u << 18)
#define AHB_GPIOC (1u << 19)
#define AHB_GPIOF (1u << 22)
#define APB2_ADC (1u << 9)
#define APB2_SPI1 (1u << 12)
#define APB2_USART1 (1u << 14)
#define APB1_TMR14 (1u << 8)
#define APB1_SPI2 (1u << 14)

/* flash wait states (FLASH_PSR): 3 at 120 MHz, prefetch on */
#define FLASH_PSR REG(0x40022000)

/* GPIO: port n at 0x48000000 + n * 0x400 (A 0, B 1, C 2, F 5) */
#define GPIO(port) (0x48000000u + (uint32_t)(port) * 0x400u)
#define G_CFGR 0x00
#define G_OMODE 0x04
#define G_PULL 0x0C
#define G_IDT 0x10
#define G_ODT 0x14
#define G_SCR 0x18
#define G_MUXL 0x20
#define G_MUXH 0x24
#define G_CLR 0x28
#define MODE_IN 0u
#define MODE_OUT 1u
#define MODE_AF 2u
#define MODE_ANALOG 3u
#define PULL_NONE 0u
#define PULL_UP 1u
#define PULL_DOWN 2u

/* USART1: the K-plug cable (TX PA9, RX PA10, AF1; RX is PTT too) */
#define U_STS REG(0x40013800)
#define U_DT REG(0x40013804)
#define U_BAUDR REG(0x40013808)
#define U_CTRL1 REG(0x4001380C)
#define STS_RDBF (1u << 5)
#define STS_TDC (1u << 6)
#define STS_TDBE (1u << 7)
#define STS_ROERR (1u << 3)
#define CTRL1_REN (1u << 2)
#define CTRL1_TEN (1u << 3)
#define CTRL1_RDBFIEN (1u << 5)
#define CTRL1_UEN (1u << 13)

/* TMR14: the uptime, a free-running 100 us tick */
#define T14_CTRL1 REG(0x40002000)
#define T14_SWEVT REG(0x40002014)
#define T14_CVAL REG(0x40002024)
#define T14_DIV REG(0x40002028)
#define T14_PR REG(0x4000202C)

/* the core */
#define SYST_CSR REG(0xE000E010)
#define SYST_RVR REG(0xE000E014)
#define SYST_CVR REG(0xE000E018)
#define SYST_ENABLE (1u << 0)
#define SYST_CORECLK (1u << 2)
#define SYST_COUNTFLAG (1u << 16)

/* SPI1 (the SPI flash) and SPI2 (the panel) */
#define SPI1_BASE 0x40013000u
#define SPI2_BASE 0x40003800u
#define SPI_CTRL1(b) REG((b) + 0x00)
#define SPI_CTRL2(b) REG((b) + 0x04)
#define SPI_STS(b) REG((b) + 0x08)
#define SPI_DT(b) REG((b) + 0x0C)
#define SPI_MSTEN (1u << 2)
#define SPI_MDIV(d) ((uint32_t)(d) << 3)      /* 0 = /2 ... 4 = /32 */
#define SPI_SPIEN (1u << 6)
#define SPI_SWCSIL (1u << 8)
#define SPI_SWCSEN (1u << 9)
#define SPI_RDBF (1u << 0)
#define SPI_TDBE (1u << 1)
#define SPI_BF (1u << 7)

/* ADC */
#define ADC_STS REG(0x40012400)
#define ADC_CTRL2 REG(0x40012408)
#define ADC_SPT2 REG(0x40012410)
#define ADC_OSQ3 REG(0x40012434)
#define ADC_ODT REG(0x4001244C)
#define ADC_ADCEN (1u << 0)
#define ADC_ADCAL (1u << 2)
#define ADC_ADCALINIT (1u << 3)
#define ADC_OCTESEL_SW (7u << 17)
#define ADC_OCTEN (1u << 20)
#define ADC_OCSWTRG (1u << 22)
#define ADC_CCE (1u << 1)

/* pins the Rust image drives that board.h leaves alone (measured: sim/uv21/equiv.py records them;
   FACTS.md) */
#define SPEAKER_AMP PIN(PORT_B, 2)            /* high = speaker on */
#define FM_SCL PIN(PORT_A, 4)                 /* the FM chip's I2C clock, held low */
#define FM_PA3 PIN(PORT_A, 3)                 /* held high, as stock holds it */
#define RX_UHF PIN(PORT_A, 13)                /* the front end's band switch: high on UHF */
#define RX_VHF PIN(PORT_A, 14)                /* high on VHF and 220 */
#define BATT_ADC_CH 1u                        /* PA1 */
#define NVIC_ISER0 REG(0xE000E100)
#define NVIC_ICER0 REG(0xE000E180)
#define NVIC_ICPR0 REG(0xE000E280)
#define SCB_VTOR REG(0xE000ED08)
#define SCB_AIRCR REG(0xE000ED0C)
#define AIRCR_RESET 0x05FA0004u
#define IRQ_USART1 27

#define SCLK_HZ 120000000u
#define APP_BASE 0x08001000u

#endif
