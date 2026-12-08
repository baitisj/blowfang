/* The UV-32 base in C: the FT32F072's registers (STM32F0-style, as the bring-up image found its
 * way with them in the emulator; none is confirmed on the radio yet) and the board's pins.
 * The pins the bring-up image drives are in ../bringup/board.h; the receive paths, the speaker
 * amplifier and the audio select are added here. Facts from the WaveX project's hardware notes and
 * its source (github.com/uv32-wavex/wavex-uv32, GPL-3: facts only, no code): PC0 is the VHF receive
 * path and PC3 the UHF one, high selects; PC4 high switches the speaker amplifier on; PA13 high
 * puts the RF chip's audio on it (low: the FM broadcast chip's).
 * SPDX-License-Identifier: MIT */
#ifndef UV32_HW_H
#define UV32_HW_H
#include <stdint.h>
#include "../bringup/board.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define RCC_CFGR REG(0x40021004)
#define RCC_AHBENR REG(0x40021014)
#define RCC_APB2ENR REG(0x40021018)
#define AHB_GPIOA (1u << 17)
#define AHB_GPIOB (1u << 18)
#define AHB_GPIOC (1u << 19)
#define AHB_GPIOD (1u << 20)
#define AHB_GPIOF (1u << 22)
#define APB2_ADC (1u << 9)
#define APB2_USART1 (1u << 14)
#define GPIO_BASE(port) (0x48000000u + (uint32_t)(port) * 0x400u)
#define G_MODER 0x00
#define G_PUPDR 0x0C
#define G_IDR 0x10
#define G_BSRR 0x18
#define G_AFRL 0x20
#define G_AFRH 0x24
#define G_BRR 0x28
#define U_CR1 REG(0x40013800)
#define U_BRR REG(0x4001380C)
#define U_ISR REG(0x4001381C)
#define U_ICR REG(0x40013820)
#define U_RDR REG(0x40013824)
#define U_TDR REG(0x40013828)
#define ADC_ISR REG(0x40012400)
#define ADC_CR REG(0x40012408)
#define ADC_CFGR2 REG(0x40012410)
#define ADC_SMPR REG(0x40012414)
#define ADC_CHSELR REG(0x40012428)
#define ADC_DR REG(0x40012440)
#define IWDG_KR REG(0x40003000)
#define SYST_CSR REG(0xE000E010)
#define SYST_RVR REG(0xE000E014)
#define SYST_CVR REG(0xE000E018)
#define SCB_AIRCR REG(0xE000ED0C)
#define AIRCR_RESET 0x05FA0004u

enum { MODE_IN = 0, MODE_OUT = 1, MODE_AF = 2, MODE_ANALOG = 3 };
enum { PULL_NONE = 0, PULL_UP = 1, PULL_DOWN = 2 };

#define RX_VHF PIN(PORT_C, 0)               /* the receive path below 300 MHz, high = on */
#define RX_UHF PIN(PORT_C, 3)
#define SPEAKER_AMP PIN(PORT_C, 4)          /* high = on */
#define AUDIO_SEL PIN(PORT_A, 13)           /* high = the RF chip (SWDIO until the base takes it) */

/* Never driven by the base, whatever happens: PC1 and PC2 (the transmit paths) and PC6 (the
 * transmit lamp); nor PB0 (GPS power), PC5 (Bluetooth power), PF4/PF5 (the FM chip's bus). */

#endif
