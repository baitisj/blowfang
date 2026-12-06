/* Baofeng UV-32 board pins for the bring-up image.
 *
 * Every pin the image drives is listed here, and nothing else is driven. Source of every line:
 * the WaveX project's hardware notes (github.com/uv32-wavex/wavex-uv32, docs/HARDWARE.md), which
 * its authors confirmed on real radios. None is confirmed on ours yet: "run" will mark a pin once
 * an image of ours has proven it. Facts only; no WaveX code is here.
 *
 * SPDX-License-Identifier: MIT */
#ifndef UV32_BOARD_H
#define UV32_BOARD_H

#define PORT_A 0
#define PORT_B 1
#define PORT_C 2
#define PORT_D 3
#define PORT_F 5
#define PIN(port, bit) ((port) << 4 | (bit))
#define BOARD_NAME "uv32"

/* The K-plug serial port, USART1 (AF1), as the bootloader leaves it. RX is also PTT, active low:
 * a press reads as a break. */
#define UART_TX PIN(PORT_A, 9)
#define UART_RX PIN(PORT_A, 10)
#define UART_AF 1

/* RF chip (BK4819 or BK4829 by batch): 3-wire bus, select low frames a transaction, 8-bit address
 * (bit 7 = read), 16-bit data, MSB first. The image has no write path. */
#define RF_SCN PIN(PORT_C, 15)
#define RF_SCK PIN(PORT_C, 13)
#define RF_SDA PIN(PORT_C, 14)

/* SPI flash on the SPI1 pins, bit-banged here in mode 3 for a JEDEC ID read. It lives in deep
 * power-down and goes back there (B9) after the read: left awake it is said to stop the power
 * switch from working. The stock firmware raises PA15 while it talks to the chip; nobody has said
 * why, so PA15 is raised only if the chip gives no ID without it, and released after. */
#define NOR_CS PIN(PORT_A, 8)
#define NOR_SCK PIN(PORT_A, 5)
#define NOR_MISO PIN(PORT_A, 6)
#define NOR_MOSI PIN(PORT_A, 7)
#define NOR_AUX PIN(PORT_A, 15)

/* LCD: 240 x 320, ST7789-type, 8-bit parallel write bus on PB8-PB15. No read strobe is known, so
 * nothing is read from the panel. */
#define LCD_DATA_PORT PORT_B
#define LCD_DATA_SHIFT 8
#define LCD_CS PIN(PORT_C, 10)
#define LCD_DC PIN(PORT_C, 11)              /* low = command */
#define LCD_WR PIN(PORT_C, 12)              /* the bus is latched on the rising edge */
#define LCD_RST PIN(PORT_F, 6)
#define LCD_BL PIN(PORT_A, 4)               /* high = on */
#define LCD_W 240
#define LCD_H 320
#define LCD_MADCTL 0xC0                     /* both axes mirrored, as this panel is mounted */
#define LCD_INVERT 1                        /* the panel wants display inversion on */

/* Keys: rows driven low one at a time, columns read with pull-ups. The rows are the LCD's D4-D7,
 * so the matrix is scanned only while the LCD is deselected, and a row not being scanned floats.
 * A press prints as matrix bit (row * 4 + column). OK and Back ground a column on their own:
 * they read with no row driven and print as direct bits. */
#define KEY_ROWS PIN(PORT_B, 12), PIN(PORT_B, 13), PIN(PORT_B, 14), PIN(PORT_B, 15)
#define KEY_COLS PIN(PORT_B, 2), PIN(PORT_B, 3), PIN(PORT_B, 4), PIN(PORT_B, 5)
/* side keys (upper, lower) and the knob's two contacts: inputs with pull-ups, printed as read */
#define KEY_SIDE PIN(PORT_D, 2), PIN(PORT_F, 7)
#define KNOB PIN(PORT_C, 8), PIN(PORT_C, 9)

/* The receive lamp: lit while the image runs, so a radio with a dark screen still shows life. */
#define LAMP_RX PIN(PORT_C, 7)

/* Battery divider on ADC channel 1 (PA1). */
#define ADC_BATT 1

/* Not driven by this image, whatever happens: PC0/PC3 (receive paths), PC1/PC2 (the transmit
 * paths), PC4 (speaker amplifier), PC6 (transmit lamp), PA13 (audio select), PB0 (GPS power),
 * PC5 (Bluetooth power), PB6/PB7 (Bluetooth serial), PA2/PA3 (GPS serial), PF4/PF5 (FM chip). */

#endif
