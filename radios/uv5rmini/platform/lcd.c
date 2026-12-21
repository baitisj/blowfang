/* SPDX-License-Identifier: MIT
 * The Mini's display, enough to say what the radio is doing: white text on black.
 *
 * Facts used, no code: the panel is an ST7735S on SPI1 (clock PB0, data PB1), select PB5,
 * reset PB4, data/command on PR1 (a pin of the RTC part of P33, so it is set through P33), and
 * the panel's set-up values, memory window (128 x 128 at column 32) and orientation, all as the
 * public GPL firmware for this board uses them (radios/uv5rmini/fw/src/mini_app.c); SPI1's
 * registers and pin map from JieLi's SDK (br23.h, cpu/br23/spi.c). The settings flash shares
 * the bus: its select (PA3) is driven high before the first clock.
 *
 * Nothing here can hang: a byte the SPI does not finish sets lcd_fault and every later call
 * returns at once. The CPU clock is not known (48 to 120 MHz), so the waits are counted for
 * the fastest and the SPI clock is the SPI's source clock / 8. */
#include "ac695n.h"
#include "platform.h"

/* the watchdog: fed here in the core; in the system image (built with -DSYS_DOG, image 13)
 * only its supervisor feeds it, which looks at every clock read */
#ifdef SYS_DOG
uint32_t tick_count(void);
#define LCD_FEED() tick_count()
#else
#define LCD_FEED() wdt_clear()
#endif

volatile uint32_t lcd_fault;       /* 1: the SPI did not finish a byte; the display is left alone */
static uint32_t lcd_ready;

/* about 0.1 ms each at 120 MHz, longer on a slower clock */
__attribute__((noinline)) void lcd_wait(uint32_t tenths_ms)
{
    while (tenths_ms--) {
        for (volatile uint32_t i = 0; i < 2500u; i++)
            ;
        LCD_FEED();
    }
}

static void spi_out(uint32_t b)
{
    if (lcd_fault)
        return;
    SPI1_BUF = b;
    for (uint32_t k = 0; !(SPI1_CON & SPI_CON_PND); k++) {
        if (k > 20000u) {
            lcd_fault = 1;
            return;
        }
    }
    SPI1_CON |= SPI_CON_CLRPND;
}

static void command(uint32_t c, const uint8_t *d, uint32_t n)
{
    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    spi_out(c);
    p33_or(R3_PR_OUT, PR_LCD_DC);
    while (n--)
        spi_out(*d++);
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
}

static void port_plain(uint32_t port, uint32_t pin)
{
    uint32_t m = 1u << pin;
    PORT_PU(port) &= ~m;
    PORT_PD(port) &= ~m;
    PORT_DIE(port) |= m;
}

static void lcd_start(void)
{
    /* command, count, values: the panel set-up (frame rate, power, gamma, orientation 0xA8,
     * 16-bit pixels) */
    static const uint8_t setup[] = {
        0xB1, 3, 0x05, 0x3A, 0x3A,
        0xB2, 3, 0x05, 0x3A, 0x3A,
        0xB3, 6, 0x05, 0x3A, 0x3A, 0x05, 0x3A, 0x3A,
        0xB4, 1, 0x03,
        0xC0, 3, 0x62, 0x02, 0x04,
        0xC1, 1, 0xC0,
        0xC2, 2, 0x0D, 0x00,
        0xC3, 2, 0x8D, 0x6A,
        0xC4, 2, 0x8D, 0xEE,
        0xC5, 1, 0x12,
        0xE0, 16, 0x03, 0x1B, 0x12, 0x11, 0x3F, 0x3A, 0x32, 0x34, 0x2F, 0x2B, 0x30, 0x3A, 0x00, 0x01, 0x02, 0x05,
        0xE1, 16, 0x03, 0x1B, 0x12, 0x11, 0x32, 0x2F, 0x2A, 0x2F, 0x2E, 0x2C, 0x35, 0x3F, 0x00, 0x00, 0x01, 0x05,
        0xFC, 1, 0x8C,
        0x36, 1, 0xA8,
        0x3A, 1, 0x05,
    };

    /* the bus: the settings flash off it, the panel unselected, the pins plain outputs */
    port_plain(PORTA_BASE, PIN_NOR_CS);
    pin_out(PORTA_BASE, PIN_NOR_CS, 1);
    port_plain(PORTB_BASE, PIN_LCD_CS);
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    port_plain(PORTB_BASE, PIN_LCD_RST);
    pin_out(PORTB_BASE, PIN_LCD_RST, 1);
    port_plain(PORTB_BASE, PIN_LCD_CLK);
    pin_out(PORTB_BASE, PIN_LCD_CLK, 0);
    port_plain(PORTB_BASE, PIN_LCD_DO);
    pin_out(PORTB_BASE, PIN_LCD_DO, 0);
    port_plain(PORTB_BASE, PIN_LCD_DI);
    PORT_DIR(PORTB_BASE) |= 1u << PIN_LCD_DI;
    /* PR1 as an output, high (data): the 32 kHz oscillator gives its pad up first */
    p33_write(R3_OSL_CON, 0);
    p33_or(R3_PR_DIE, PR_LCD_DC);
    p33_or(R3_PR_OUT, PR_LCD_DC);
    p33_and(R3_PR_DIR, ~PR_LCD_DC & 0xFFu);
    /* SPI1 on PB0/PB1/PB2, master, as JieLi's spi_open sets it; source clock / 8 */
    IOMAP_CON1 &= ~IOMAP1_SPI1_B;
    SPI1_CON = SPI_CON_BIDIR | SPI_CON_SMP_FALL | SPI_CON_UD_FALL | SPI_CON_CS_HIGH;
    SPI1_CON |= SPI_CON_CLRPND;
    SPI1_BAUD = 7;
    SPI1_BUF = 0;
    SPI1_CON |= SPI_CON_ON;

    lcd_wait(10);
    pin_out(PORTB_BASE, PIN_LCD_RST, 0);
    lcd_wait(20);
    pin_out(PORTB_BASE, PIN_LCD_RST, 1);
    lcd_wait(1200);
    /* whatever switching the SPI on clocked out is long over (the panel was not selected) */
    SPI1_CON |= SPI_CON_CLRPND;
    command(0x11, 0, 0);                         /* sleep out */
    lcd_wait(1200);
    for (uint32_t i = 0; i < sizeof(setup); i += 2u + setup[i + 1])
        command(setup[i], setup + i + 2, setup[i + 1]);
}

/* 5 x 7, one row a byte, the left dot is bit 4: A-Z then 0-9 */
static const uint8_t font[36][7] = {
    {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},   /* A */
    {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
    {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},
    {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
    {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
    {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},
    {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
    {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C},
    {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
    {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},
    {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11},
    {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
    {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
    {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},
    {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
    {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},
    {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
    {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
    {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11},
    {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
    {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},   /* Z */
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},   /* 0 */
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},   /* 9 */
};

static uint32_t glyph_row(uint32_t c, uint32_t row)
{
    if (c >= 'A' && c <= 'Z')
        return font[c - 'A'][row];
    if (c >= '0' && c <= '9')
        return font[26u + c - '0'][row];
    if (c == '*') {
        static const uint8_t star[7] = {0x00, 0x04, 0x15, 0x0E, 0x15, 0x04, 0x00};
        return star[row];
    }
    if (c == '.')
        return row >= 5u ? 0x0Cu : 0u;
    if (c == '-')
        return row == 3u ? 0x1Fu : 0u;
    return 0;
}

/* n pixels of one colour: both bytes of a white or a black pixel are the same */
static void run(uint32_t n, uint32_t white)
{
    uint32_t b = white ? 0xFFu : 0x00u;
    for (n *= 2u; n; n--)
        spi_out(b);
}

#define LCD_W 128u
#define LCD_H 128u
#define LINE_TOP 14u               /* the first line's top row */
#define LINE_STEP 30u              /* from one line's top to the next */
#define LINE_MAX 4u
#define CHAR_STEP 12u              /* a 5-dot glyph at twice its size, and a gap of two */

static void lcd_begin(void)
{
    if (!lcd_ready) {
        lcd_start();
        lcd_ready = 1;
    }
}

/* ---- blocks of pixels, for a system image (the core draws text only) ---- */
static uint32_t window_left;       /* pixels the open window still takes */

uint32_t lcd_window(uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    uint8_t cols[4], rows[4];

    lcd_begin();
    window_left = 0;
    if (x >= LCD_W || y >= LCD_H || !w || !h)
        return 0;
    if (w > LCD_W - x)
        w = LCD_W - x;
    if (h > LCD_H - y)
        h = LCD_H - y;
    cols[0] = 0;
    cols[1] = (uint8_t)(32u + x);
    cols[2] = 0;
    cols[3] = (uint8_t)(32u + x + w - 1u);
    rows[0] = 0;
    rows[1] = (uint8_t)y;
    rows[2] = 0;
    rows[3] = (uint8_t)(y + h - 1u);
    command(0x2A, cols, 4);
    command(0x2B, rows, 4);
    command(0x2C, 0, 0);
    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    window_left = w * h;
    return window_left;
}

void lcd_pixels(const uint16_t *px, uint32_t n)
{
    if (n > window_left)
        n = window_left;
    window_left -= n;
    for (uint32_t i = 0; i < n; i++) {
        spi_out(px[i] >> 8);
        spi_out(px[i] & 0xFFu);
        if ((i & 0x3FFu) == 0x3FFu)
            LCD_FEED();
    }
}

void lcd_window_end(void)
{
    window_left = 0;
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
}

void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb565)
{
    uint32_t n = lcd_window(x, y, w, h);

    for (uint32_t i = 0; i < n; i++) {
        spi_out((rgb565 >> 8) & 0xFFu);
        spi_out(rgb565 & 0xFFu);
        if ((i & 0x3FFu) == 0x3FFu)
            LCD_FEED();
    }
    lcd_window_end();
}

/* The whole screen in one pass, row by row: black, with the lines centred, each dot 2 x 2. */
void lcd_text(const char *const *lines, uint32_t n)
{
    static const uint8_t cols[4] = {0, 32, 0, 32 + LCD_W - 1};
    static const uint8_t rows[4] = {0, 0, 0, LCD_H - 1};

    lcd_begin();
    if (n > LINE_MAX)
        n = LINE_MAX;
    command(0x2A, cols, 4);
    command(0x2B, rows, 4);
    command(0x2C, 0, 0);
    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    for (uint32_t y = 0; y < LCD_H; y++) {
        const char *s = 0;
        uint32_t row = 0, len = 0, x;

        for (uint32_t k = 0; k < n; k++) {
            uint32_t top = LINE_TOP + k * LINE_STEP;
            if (y >= top && y < top + 14u) {
                s = lines[k];
                row = (y - top) >> 1;
            }
        }
        while (s && s[len] && len < LCD_W / CHAR_STEP)
            len++;
        if (!len) {
            run(LCD_W, 0);
        } else {
            x = ((LCD_W - (len * CHAR_STEP - 2u)) / 2u) & ~1u;
            run(x, 0);
            for (uint32_t i = 0; i < len; i++) {
                uint32_t bits = glyph_row((uint8_t)s[i], row);
                for (uint32_t m = 0x10u; m; m >>= 1)
                    run(2, bits & m);
                if (i + 1 < len)
                    run(2, 0);
            }
            run(LCD_W - x - (len * CHAR_STEP - 2u), 0);
        }
        if ((y & 7u) == 7u)
            LCD_FEED();
    }
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    command(0x29, 0, 0);                         /* display on */
}
