/* mm_dark.h: a module darkens the Mini's screen and lights it again: the backlight (PB7) and the
 * ST7735S panel's own sleep (display off 0x28, sleep in 0x10; its memory keeps the picture).
 * The facts are platform/ac695n.h and platform/lcd.c. Shared by mod/saver.c (the screensaver
 * app) and mod/pignus.c (PIGALARM, which owns the screen while it relays and goes dark itself,
 * Jeff 2026-12-19).
 *
 * Include it after the module's `static const mm_api_t *A;`.
 *   dark(panel)    backlight off; panel 1 also puts the panel to sleep
 *   panel_wake()   the panel awake again (waits up to 250 ms: the ST7735S's 120 ms rules)
 *   light()        panel_wake, then the backlight on if it was on when bl_was was read
 *   lcd_command(c) one command with no data (lcd_bad set if the bus never finished)
 * SPDX-License-Identifier: MIT */
#ifndef MM_DARK_H
#define MM_DARK_H

#include <stdint.h>

#define REG32(a) (*(volatile uint32_t *)(a))

#define PORTB_OUT REG32(0x1E5040u)
#define BL_BIT (1u << 7)                /* PB7, high = on */
#define LCD_CS_BIT (1u << 5)            /* PB5, low = selected */
#define SPI1_CON REG32(0x1E1D00u)
#define SPI1_BUF REG32(0x1E1D08u)
#define SPI_PND 0x8000u
#define SPI_CLRPND 0x4000u
#define P33_SPI_CON REG32(0x1E3E08u)
#define P33_SPI_DAT REG32(0x1E3E0Cu)
#define R3_PR_OUT 0x8099u
#define PR_LCD_DC 0x02u                 /* PR1, low = command */
#define LCD_WAKE_MS 125u                /* the ST7735S: 120 ms after sleep in, and after sleep out */

/* one P33 operation on the RTC part (platform/p33.c; the image runs with interrupts off) */
static void p33_byte(uint32_t b) {
  P33_SPI_DAT = b & 0xFFu;
  P33_SPI_CON |= 0x10u;
  for (uint32_t k = 0; (P33_SPI_CON & 0x02u) && k < 100000u; k++) {}
}
static void pr_out(uint32_t op, uint32_t val) {   /* op 0x20 OR, 0x40 AND */
  P33_SPI_CON |= 0x101u;
  p33_byte(op | ((R3_PR_OUT >> 8) & 3u));
  p33_byte(R3_PR_OUT);
  p33_byte(val);
  P33_SPI_CON &= ~0x101u;
}

static uint32_t lcd_bad;
static void lcd_command(uint32_t c) {   /* a command with no data, as lcd.c's command() */
  uint32_t k;
  PORTB_OUT &= ~LCD_CS_BIT;
  pr_out(0x40u, ~PR_LCD_DC & 0xFFu);
  SPI1_BUF = c;
  for (k = 0; !(SPI1_CON & SPI_PND); k++) {
    if (k > 20000u) {                   /* the bus never finished: leave the panel alone */
      lcd_bad = 1;
      break;
    }
  }
  SPI1_CON |= SPI_CLRPND;
  pr_out(0x20u, PR_LCD_DC);
  PORTB_OUT |= LCD_CS_BIT;
}

static uint32_t bl_was, asleep, slept_at;
static void dark(int panel) {
  PORTB_OUT &= ~BL_BIT;
  if (panel && !asleep && !lcd_bad) {
    lcd_command(0x28);                  /* display off */
    lcd_command(0x10);                  /* sleep in */
    slept_at = A->ms();
    asleep = 1;
  }
}
/* the panel awake again: the ST7735S wants 120 ms from sleep in to sleep out, and 120 ms from
   sleep out to the next command */
static void panel_wake(void) {
  uint32_t since = A->ms() - slept_at;
  if (!asleep) return;
  if (since < LCD_WAKE_MS) A->delay_us((LCD_WAKE_MS - since) * 1000u);
  lcd_command(0x11);                    /* sleep out */
  A->delay_us(LCD_WAKE_MS * 1000u);
  lcd_command(0x29);                    /* display on: the picture it kept */
  asleep = 0;
}
static void light(void) {
  panel_wake();
  if (bl_was) PORTB_OUT |= BL_BIT;
}

#endif
