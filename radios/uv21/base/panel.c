/* The UV-21 Pro base in C: the ST7735S panel on SPI2, 128 x 160 portrait, RGB565. Write only.
 * SPDX-License-Identifier: MIT
 *
 * Its setup is the one the running Rust image was recorded sending (FACTS.md "Panel setup"),
 * timed the same: reset pulse, sleep out after 120 ms, the stock power, frame-rate and gamma
 * values 120 ms later, then display on and the screen cleared to black. The backlight (PF7)
 * stays off until main turns it on. */
#include "base.h"
#include "hw.h"

#define SPI2 SPI2_BASE

static void spi_idle(void) {
  while (!(SPI_STS(SPI2) & SPI_TDBE)) {
  }
  while (SPI_STS(SPI2) & SPI_BF) {
  }
}

static void spi_byte(uint32_t b) {
  while (!(SPI_STS(SPI2) & SPI_TDBE)) {
  }
  SPI_DT(SPI2) = b & 0xFFu;
}

static void cmd(uint32_t c, const uint8_t *arg, uint32_t n) {
  gpio_set(LCD_DC, 0);
  gpio_set(LCD_CS, 0);
  spi_byte(c);
  spi_idle();
  gpio_set(LCD_CS, 1);
  if (!n) return;
  gpio_set(LCD_DC, 1);
  gpio_set(LCD_CS, 0);
  for (uint32_t i = 0; i < n; i++) spi_byte(arg[i]);
  spi_idle();
  gpio_set(LCD_CS, 1);
}

void panel_pins_init(void) {
  gpio_set(LCD_CS, 1);
  gpio_set(LCD_RST, 1);
  gpio_mode(LCD_CS, MODE_OUT);
  gpio_mode(LCD_RST, MODE_OUT);
  gpio_mode(LCD_DC, MODE_OUT);
  gpio_af(LCD_SCK, 0);
  gpio_mode(LCD_SCK, MODE_AF);
  gpio_af(LCD_SDA, 0);
  gpio_mode(LCD_SDA, MODE_AF);
  gpio_set(LCD_BL, 0);
  gpio_mode(LCD_BL, MODE_OUT);
  SPI_CTRL1(SPI2) = SPI_MSTEN | SPI_MDIV(2) | SPI_SWCSEN | SPI_SWCSIL;   /* 15 MHz, mode 0 */
  SPI_CTRL1(SPI2) |= SPI_SPIEN;
}

/* the setup after sleep out: command, count, arguments */
static const uint8_t setup[] = {
    0xB1, 3, 0x05, 0x3A, 0x3A,                   /* frame rate: normal */
    0xB2, 3, 0x05, 0x3A, 0x3A,                   /* idle */
    0xB3, 6, 0x05, 0x3A, 0x3A, 0x05, 0x3A, 0x3A, /* partial */
    0xB4, 1, 0x03,                               /* inversion */
    0xC0, 3, 0x62, 0x02, 0x04,                   /* power 1-5 */
    0xC1, 1, 0xC0,
    0xC2, 2, 0x0D, 0x00,
    0xC3, 2, 0x8D, 0x6A,
    0xC4, 2, 0x8D, 0xEE,
    0xC5, 1, 0x12,                               /* VCOM */
    0xE0, 16, 0x03, 0x1B, 0x12, 0x11, 0x3F, 0x3A, 0x32, 0x34, 0x2F, 0x2B, 0x30, 0x3A, 0x00, 0x00,
    0x01, 0x05,                                  /* gamma + */
    0xE1, 16, 0x03, 0x1B, 0x12, 0x11, 0x32, 0x2F, 0x2A, 0x2F, 0x2E, 0x2C, 0x35, 0x3F, 0x00, 0x00,
    0x01, 0x05,                                  /* gamma - */
    0xFC, 1, 0x8C,
    0x36, 1, LCD_MADCTL,                         /* portrait, stock's orientation */
    0x3A, 1, 0x05,                               /* 16 bits a pixel */
};

void panel_window(int x, int y, int w, int h) {
  uint8_t a[4] = {0, (uint8_t)x, 0, (uint8_t)(x + w - 1)};
  cmd(0x2A, a, 4);
  a[1] = (uint8_t)y;
  a[3] = (uint8_t)(y + h - 1);
  cmd(0x2B, a, 4);
  cmd(0x2C, 0, 0);
  gpio_set(LCD_DC, 1);
  gpio_set(LCD_CS, 0);
}

void panel_put(const uint16_t *px, int n) {
  for (int i = 0; i < n; i++) {
    spi_byte(px[i] >> 8);
    spi_byte(px[i]);
  }
}

void panel_end(void) {
  spi_idle();
  gpio_set(LCD_CS, 1);
}

void panel_fill(int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0) return;
  panel_window(x, y, w, h);
  for (int n = w * h; n > 0; n--) {
    spi_byte(c >> 8);
    spi_byte(c);
  }
  panel_end();
}

void panel_init(void) {
  delay_ms(10);
  gpio_set(LCD_RST, 0);
  delay_ms(10);
  gpio_set(LCD_RST, 1);
  delay_ms(120);
  cmd(0x11, 0, 0);                             /* sleep out */
  delay_ms(120);
  for (uint32_t i = 0; i < sizeof setup; i += 2u + setup[i + 1]) cmd(setup[i], &setup[i + 2], setup[i + 1]);
  delay_ms(10);
  cmd(0x29, 0, 0);                             /* display on */
  panel_fill(0, 0, LCD_W, LCD_H, 0);
}
