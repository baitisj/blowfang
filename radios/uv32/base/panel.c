/* The UV-32 base in C: the 240 x 320 ST7789-type panel on its 8-bit parallel write bus, as the
 * bring-up image drives it (../bringup/board.h has the pins and where they come from). Nothing is
 * read from the panel: no read strobe is known.
 *
 * The bus's top four lines (PB12-PB15) are also the key matrix's rows. They are outputs only
 * while a window is open; panel_end deselects the panel and floats them, and the keys are scanned
 * only then (keys.c asks panel_busy).
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

static const uint8_t rows[] = {KEY_ROWS};
static int open;

static void put(uint32_t b) {
  REG(GPIO_BASE(LCD_DATA_PORT) + G_BSRR) =
      ((~b & 0xFFu) << (16 + LCD_DATA_SHIFT)) | ((b & 0xFFu) << LCD_DATA_SHIFT);
  REG(GPIO_BASE(PORT_C) + G_BRR) = 1u << (LCD_WR & 15);
  REG(GPIO_BASE(PORT_C) + G_BSRR) = 1u << (LCD_WR & 15);
}

static void begin(void) {
  for (uint32_t i = 0; i < sizeof rows; i++) gpio_mode(rows[i], MODE_OUT);
  gpio_set(LCD_CS, 0);
  open = 1;
}

void panel_end(void) {
  gpio_set(LCD_CS, 1);
  for (uint32_t i = 0; i < sizeof rows; i++) gpio_mode(rows[i], MODE_IN);
  open = 0;
}

int panel_busy(void) { return open; }

static void cmd(uint32_t c) {
  gpio_set(LCD_DC, 0);
  put(c);
  gpio_set(LCD_DC, 1);
}

static void out(uint32_t pin, uint32_t high) {   /* level first, then drive */
  gpio_set(pin, high);
  gpio_mode(pin, MODE_OUT);
}

void panel_init(void) {
  out(LCD_CS, 1);
  out(LCD_DC, 1);
  out(LCD_WR, 1);
  for (uint32_t i = 0; i < 8; i++) out(PIN(LCD_DATA_PORT, LCD_DATA_SHIFT + i), 0);
  for (uint32_t i = 0; i < sizeof rows; i++) gpio_mode(rows[i], MODE_IN);
  out(LCD_RST, 1);
  delay_ms(5);
  gpio_set(LCD_RST, 0);
  delay_ms(20);
  gpio_set(LCD_RST, 1);
  delay_ms(120);
  begin();
  cmd(0x11);                                /* sleep out */
  panel_end();
  delay_ms(120);
  begin();
  cmd(0x3A);                                /* 16 bits a pixel */
  put(0x55);
  cmd(0x36);
  put(LCD_MADCTL);
#if LCD_INVERT
  cmd(0x21);
#endif
  cmd(0x29);                                /* display on */
  panel_end();
}

/* a window inside the screen (the callers clip); pixels then go left to right, top down */
void panel_window(int x, int y, int w, int h) {
  uint32_t x1 = (uint32_t)(x + w - 1), y1 = (uint32_t)(y + h - 1);
  begin();
  cmd(0x2A);
  put((uint32_t)x >> 8);
  put((uint32_t)x);
  put(x1 >> 8);
  put(x1);
  cmd(0x2B);
  put((uint32_t)y >> 8);
  put((uint32_t)y);
  put(y1 >> 8);
  put(y1);
  cmd(0x2C);
}

void panel_put(const uint16_t *px, int n) {
  for (int i = 0; i < n; i++) {
    put(px[i] >> 8);
    put(px[i]);
  }
}

void panel_fill(int x, int y, int w, int h, uint16_t c) {
  panel_window(x, y, w, h);
  for (uint32_t n = (uint32_t)w * (uint32_t)h; n; n--) {
    put(c >> 8);
    put(c);
    if (!(n & 0xFFFu)) {                    /* a whole screen takes a while: the watchdog, the clock */
      wdt_kick();
      (void)uptime_ticks();
    }
  }
  panel_end();
}
