/* Baofeng UV-32 bring-up image: the first blowfang code meant to run as this radio's app.
 *
 * What it is for: to learn the board from the radio itself before anything bigger goes on it.
 * Every pin it uses comes from public notes (board.h), so its first job is to say which of them
 * are right. It reports over the K-plug serial line (text lines, at the speed the bootloader left)
 * and on the screen:
 *   - how the bootloader left the clocks and the serial port;
 *   - the RF chip's ID and, on request, its 128 registers (reads only); the SPI flash's JEDEC ID;
 *   - the battery divider and the internal reference, as raw ADC values;
 *   - every key press: the matrix, the keys that ground a column, the side keys, the knob, and on
 *     request a census of every input pin, so a key on a pin nobody has mapped still shows up;
 *   - PTT, which shares the serial receive pin: a press reads as a break.
 *
 * What it never does: transmit (the RF bus code has no register write: every transaction's
 * address byte has the read bit set, and the transmit path pins are never driven), touch a FLASH
 * register, send the SPI flash anything but release (AB), JEDEC ID (9F) and deep power-down (B9),
 * read from addresses outside RAM, flash and the peripherals it names (on a Cortex-M0 behind this
 * bootloader a bad address ends in the bootloader's fault handler), or enable an interrupt (the
 * vectors are the bootloader's; they stay masked). The clocks stay as the bootloader left them.
 *
 * Console, one byte each: ? help, i report, r RF registers, l redraw the screen, p pin census
 * on/off, b backlight, R reset. The bootloader's command 42 frame (AA 42 ...) also resets, so
 * `tools/uv21_kdh.py probe --wait-boot-s` reaches flash mode from this image with no hands.
 *
 * SPDX-License-Identifier: MIT */
#include <stdint.h>

#include "board.h"

#define BANNER "blowfang uv32 bringup 1"
#ifndef BUILD_ID
#define BUILD_ID "local"
#endif

#define REG(a) (*(volatile uint32_t *)(a))
#define RCC_CR REG(0x40021000)
#define RCC_CFGR REG(0x40021004)
#define RCC_AHBENR REG(0x40021014)
#define RCC_APB2ENR REG(0x40021018)
#define RCC_CFGR2 REG(0x4002102C)
#define RCC_CFGR3 REG(0x40021030)
#define GPIO_BASE(port) (0x48000000u + (uint32_t)(port) * 0x400u)
#define G_MODER 0x00
#define G_PUPDR 0x0C
#define G_IDR 0x10
#define G_ODR 0x14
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
#define ADC_CCR REG(0x40012708)
#define IWDG_KR REG(0x40003000)
#define SYST_CSR REG(0xE000E010)
#define SYST_RVR REG(0xE000E014)
#define SYST_CVR REG(0xE000E018)
#define SCB_AIRCR REG(0xE000ED0C)

#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

/* a Cortex-M0 has no divide instruction and this image links no library */
static uint32_t udiv(uint32_t n, uint32_t d) {
    uint32_t q = 0;
    for (int i = 31; i >= 0; i--)
        if ((n >> i) >= d) {
            n -= d << i;
            q |= 1u << i;
        }
    return q;
}

/* ---- pins ---- */

static inline uint32_t gbase(uint32_t pin) { return GPIO_BASE(pin >> 4); }

static void gset(uint32_t pin, uint32_t high) {
    REG(gbase(pin) + (high ? G_BSRR : G_BRR)) = 1u << (pin & 15);
}

static uint32_t gget(uint32_t pin) { return (REG(gbase(pin) + G_IDR) >> (pin & 15)) & 1u; }

static void gfield(uint32_t pin, uint32_t off, uint32_t v) {   /* the pin's 2-bit field */
    uint32_t s = (pin & 15) * 2;
    REG(gbase(pin) + off) = (REG(gbase(pin) + off) & ~(3u << s)) | (v << s);
}

enum { IN = 0, OUT = 1, AF = 2, ANALOG = 3 };
enum { FLOAT = 0, UP = 1 };

static void gmode(uint32_t pin, uint32_t mode) { gfield(pin, G_MODER, mode); }
static void gpull(uint32_t pin, uint32_t pull) { gfield(pin, G_PUPDR, pull); }

static void gout(uint32_t pin, uint32_t high) {               /* level first, then drive */
    gset(pin, high);
    gmode(pin, OUT);
}

static void gin_up(uint32_t pin) {
    gpull(pin, UP);
    gmode(pin, IN);
}

static void gaf(uint32_t pin, uint32_t n) {
    uint32_t b = pin & 15, off = b < 8 ? G_AFRL : G_AFRH, s = (b & 7) * 4;
    REG(gbase(pin) + off) = (REG(gbase(pin) + off) & ~(15u << s)) | (n << s);
    gmode(pin, AF);
}

/* ---- time: SysTick free-running, extended in software (poll at least every 150 ms) ---- */

static uint32_t last_cvr, cycles, hz, per_us;

static void kick(void) { IWDG_KR = 0xAAAA; }   /* reload, in case the bootloader started it */

static uint32_t now(void) {
    uint32_t v = SYST_CVR;
    cycles += (last_cvr - v) & 0xFFFFFFu;
    last_cvr = v;
    return cycles;
}

static void delay_us(uint32_t us) {
    uint32_t t = now();
    while (now() - t < us * per_us) kick();
}

static void delay_ms(uint32_t ms) {
    while (ms--) delay_us(1000);
}

/* ---- serial ---- */

static uint32_t breaks, rx_errors, tx_dead;

static void putch(char c) {
    if (tx_dead) return;
    for (uint32_t n = 0; !(U_ISR & (1u << 7)); n++) {   /* TXE */
        kick();
        if (n > 2000000u) {               /* no serial port after all: the screen still has to run */
            tx_dead = 1;
            return;
        }
    }
    U_TDR = (uint8_t)c;
}

static void puts_(const char *s) {
    while (*s) putch(*s++);
}

static void nl(void) { puts_("\r\n"); }

static void hex(uint32_t v, int digits) {
    while (digits--) putch("0123456789abcdef"[(v >> (digits * 4)) & 15]);
}

static uint32_t digits10(uint32_t v, char *b) {   /* decimal digits, lowest first */
    uint32_t n = 0;
    do {
        uint32_t q = udiv(v, 10);
        b[n++] = (char)('0' + (v - q * 10));
        v = q;
    } while (v);
    return n;
}

static void dec(uint32_t v) {
    char b[10];
    uint32_t n = digits10(v, b);
    while (n) putch(b[--n]);
}

static void kv_hex(const char *k, uint32_t v, int digits) {
    putch(' ');
    puts_(k);
    putch('=');
    hex(v, digits);
}

static void kv_dec(const char *k, uint32_t v) {
    putch(' ');
    puts_(k);
    putch('=');
    dec(v);
}

static int getch(void) {                  /* a byte, -1 for none, -2 for a break (PTT) */
    uint32_t s = U_ISR;
    if (s & 0xFu) {                       /* parity, framing, noise or overrun */
        uint32_t d = U_RDR & 0xFFu;
        U_ICR = 0xFu;
        if ((s & 2u) && d == 0) {
            breaks++;
            return -2;
        }
        rx_errors++;
        return -1;
    }
    if (s & (1u << 5)) return (int)(U_RDR & 0xFFu);
    return -1;
}

static void tx_drain(void) {
    for (uint32_t n = 0; !tx_dead && !(U_ISR & (1u << 6)) && n < 2000000u; n++) kick();   /* TC */
}

/* ---- RF chip: reads only ---- */

static void rf_byte(uint32_t b) {
    for (int i = 7; i >= 0; i--) {
        gset(RF_SCK, 0);
        gset(RF_SDA, (b >> i) & 1);
        delay_us(2);
        gset(RF_SCK, 1);
        delay_us(2);
    }
}

static uint32_t rf_read(uint32_t reg) {
    uint32_t v = 0;
    gset(RF_SCN, 0);
    delay_us(2);
    rf_byte(0x80u | reg);                 /* bit 7: read. There is no write path in this image */
    gset(RF_SCK, 0);
    gmode(RF_SDA, IN);
    delay_us(2);
    for (int i = 0; i < 16; i++) {
        gset(RF_SCK, 1);
        v = v << 1 | gget(RF_SDA);
        delay_us(2);
        gset(RF_SCK, 0);
        delay_us(2);
    }
    gset(RF_SDA, 0);
    gmode(RF_SDA, OUT);
    gset(RF_SCN, 1);
    delay_us(2);
    return v;
}

static void rf_init(void) {
    gout(RF_SCN, 1);
    gout(RF_SCK, 0);
    gout(RF_SDA, 0);
}

static void rf_regs(void) {
    for (uint32_t r = 0; r < 0x80; r += 16) {
        puts_("rf regs ");
        hex(r, 2);
        putch(':');
        for (uint32_t i = 0; i < 16; i++) {
            putch(' ');
            hex(rf_read(r + i), 4);
        }
        nl();
    }
}

/* ---- SPI flash: wake, JEDEC ID, back to sleep ---- */

static uint32_t nor_byte(uint32_t b) {    /* mode 3: the clock idles high */
    uint32_t in = 0;
    for (int i = 7; i >= 0; i--) {
        gset(NOR_SCK, 0);
        gset(NOR_MOSI, (b >> i) & 1);
        delay_us(2);
        gset(NOR_SCK, 1);
        in = in << 1 | gget(NOR_MISO);
        delay_us(2);
    }
    return in;
}

static void nor_cmd(uint32_t c) {
    gset(NOR_CS, 0);
    delay_us(2);
    nor_byte(c);
}

static void nor_end(void) {
    gset(NOR_CS, 1);
    delay_us(100);
}

static uint32_t nor_try(void) {
    nor_cmd(0xAB);                        /* release from deep power-down */
    nor_end();
    nor_cmd(0x9F);                        /* JEDEC ID */
    uint32_t id = nor_byte(0xFF) << 16;
    id |= nor_byte(0xFF) << 8;
    id |= nor_byte(0xFF);
    nor_end();
    nor_cmd(0xB9);                        /* and asleep again, as the stock firmware keeps it */
    nor_end();
    return id;
}

static uint32_t nor_id = 0xFFFFFFFF, nor_aux;

static void nor_probe(void) {
    gout(NOR_CS, 1);
    gout(NOR_SCK, 1);
    gout(NOR_MOSI, 0);
    gin_up(NOR_MISO);
    nor_aux = 0;
    nor_id = nor_try();
    if (nor_id == 0 || nor_id == 0xFFFFFFu) {   /* no chip heard: once more with PA15 raised */
        gout(NOR_AUX, 1);
        delay_us(200);
        nor_id = nor_try();
        nor_aux = 1;
        gmode(NOR_AUX, IN);
    }
}

/* ---- LCD: 8-bit parallel, write only ---- */

static const uint8_t key_rows[] = {KEY_ROWS};
static const uint8_t key_cols[] = {KEY_COLS};
static const uint8_t key_side[] = {KEY_SIDE};
static const uint8_t knob[] = {KNOB};

static const uint16_t font3x5[64] = {     /* ' ' .. '_': rows of 3 bits, top row high */
    0x0000, 0x0000, 0x0000, 0x5f7d, 0x0000, 0x0000, 0x0000, 0x0000,
    0x1491, 0x4494, 0x55d5, 0x05d0, 0x0014, 0x01c0, 0x0002, 0x12a4,
    0x7b6f, 0x2c97, 0x73e7, 0x72cf, 0x5bc9, 0x79cf, 0x79ef, 0x7249,
    0x7bef, 0x7bcf, 0x0410, 0x0000, 0x1511, 0x0e38, 0x4454, 0x72c2,
    0x0000, 0x2bed, 0x6bae, 0x3923, 0x6b6e, 0x79a7, 0x79a4, 0x396b,
    0x5bed, 0x7497, 0x126a, 0x5bad, 0x4927, 0x5fed, 0x6b6d, 0x2b6a,
    0x6ba4, 0x2b73, 0x6bad, 0x388e, 0x7492, 0x5b6f, 0x5b6a, 0x5bfd,
    0x5aad, 0x5a92, 0x72a7, 0x0000, 0x0000, 0x0000, 0x0000, 0x0007,
};

#define BLACK 0x0000
#define WHITE 0xFFFF
#define RED 0xF800
#define GREEN 0x07E0
#define BLUE 0x001F
#define AMBER 0xFD20
#define SCALE 3u                          /* a character cell is 12 x 18: 20 columns, 17 lines */
#define CELL_W (4u * SCALE)
#define CELL_H (6u * SCALE)

static void lcd_put(uint32_t b) {
    REG(GPIO_BASE(LCD_DATA_PORT) + G_BSRR) =
        ((~b & 0xFFu) << (16 + LCD_DATA_SHIFT)) | ((b & 0xFFu) << LCD_DATA_SHIFT);
    gset(LCD_WR, 0);
    gset(LCD_WR, 1);
}

/* The key rows are the bus's top four lines: they are driven only while the LCD is selected. */
static void lcd_begin(void) {
    for (uint32_t i = 0; i < COUNT(key_rows); i++) gmode(key_rows[i], OUT);
    gset(LCD_CS, 0);
}

static void lcd_end(void) {
    gset(LCD_CS, 1);
    for (uint32_t i = 0; i < COUNT(key_rows); i++) gmode(key_rows[i], IN);
}

static void lcd_cmd(uint32_t c) {
    gset(LCD_DC, 0);
    lcd_put(c);
    gset(LCD_DC, 1);
}

static void lcd_window(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {   /* inside lcd_begin */
    lcd_cmd(0x2A);
    lcd_put(x >> 8);
    lcd_put(x);
    lcd_put((x + w - 1) >> 8);
    lcd_put(x + w - 1);
    lcd_cmd(0x2B);
    lcd_put(y >> 8);
    lcd_put(y);
    lcd_put((y + h - 1) >> 8);
    lcd_put(y + h - 1);
    lcd_cmd(0x2C);
}

static void lcd_fill(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t colour) {
    lcd_begin();
    lcd_window(x, y, w, h);
    for (uint32_t n = w * h; n; n--) {
        lcd_put(colour >> 8);
        lcd_put(colour);
        if (!(n & 0xFFFu)) {
            kick();
            now();
        }
    }
    lcd_end();
}

static void lcd_char(uint32_t x, uint32_t y, char ch, uint32_t fg) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 32);
    uint32_t g = (ch >= 0x20 && ch < 0x60) ? font3x5[ch - 0x20] : 0x72c2;   /* unknown: ? */
    lcd_begin();
    lcd_window(x, y, CELL_W, CELL_H);
    for (uint32_t gy = 0; gy < 6; gy++)
        for (uint32_t ry = 0; ry < SCALE; ry++)
            for (uint32_t gx = 0; gx < 4; gx++) {
                uint32_t on = gy < 5 && gx < 3 && ((g >> ((4 - gy) * 3 + (2 - gx))) & 1);
                uint32_t c = on ? fg : BLACK;
                for (uint32_t rx = 0; rx < SCALE; rx++) {
                    lcd_put(c >> 8);
                    lcd_put(c);
                }
            }
    lcd_end();
}

static uint32_t lcd_text(uint32_t col, uint32_t line, const char *s, uint32_t fg) {
    for (; *s && col < LCD_W / CELL_W; s++, col++) lcd_char(col * CELL_W, line * CELL_H, *s, fg);
    return col;
}

static uint32_t lcd_hexat(uint32_t col, uint32_t line, uint32_t v, int digits, uint32_t fg) {
    char b[9];
    int i = 0;
    while (digits--) b[i++] = "0123456789ABCDEF"[(v >> (digits * 4)) & 15];
    b[i] = 0;
    return lcd_text(col, line, b, fg);
}

static uint32_t lcd_decat(uint32_t col, uint32_t line, uint32_t v, uint32_t fg) {
    char b[10], t[11];
    uint32_t n = digits10(v, b), i = 0;
    while (n) t[i++] = b[--n];
    t[i] = 0;
    return lcd_text(col, line, t, fg);
}

static void lcd_init(void) {
    gout(LCD_CS, 1);
    gout(LCD_DC, 1);
    gout(LCD_WR, 1);
    for (uint32_t i = 0; i < 8; i++) gout(PIN(LCD_DATA_PORT, LCD_DATA_SHIFT + i), 0);
    for (uint32_t i = 0; i < COUNT(key_rows); i++) gmode(key_rows[i], IN);
    gout(LCD_RST, 1);
    delay_ms(5);
    gset(LCD_RST, 0);
    delay_ms(20);
    gset(LCD_RST, 1);
    delay_ms(120);
    lcd_begin();
    lcd_cmd(0x11);                        /* sleep out */
    lcd_end();
    delay_ms(120);
    lcd_begin();
    lcd_cmd(0x3A);                        /* 16 bits a pixel */
    lcd_put(0x55);
    lcd_cmd(0x36);
    lcd_put(LCD_MADCTL);
#if LCD_INVERT
    lcd_cmd(0x21);
#endif
    lcd_cmd(0x29);                        /* display on */
    lcd_end();
}

/* ---- keys and pins ---- */

struct keys {
    uint32_t matrix;                      /* bit row * 4 + column */
    uint32_t direct;                      /* columns low with no row driven */
    uint32_t side;                        /* side keys, bit set = low */
    uint32_t knob;                        /* the knob's contacts, as read */
};

static void keys_init(void) {
    for (uint32_t i = 0; i < COUNT(key_cols); i++) gin_up(key_cols[i]);
    for (uint32_t i = 0; i < COUNT(key_side); i++) gin_up(key_side[i]);
    for (uint32_t i = 0; i < COUNT(knob); i++) gin_up(knob[i]);
}

static uint32_t cols_low(void) {
    uint32_t v = 0;
    for (uint32_t i = 0; i < COUNT(key_cols); i++) v |= (gget(key_cols[i]) ^ 1u) << i;
    return v;
}

static struct keys keys_scan(void) {      /* the LCD is deselected and the rows float on entry */
    struct keys k;
    k.matrix = 0;
    k.side = 0;
    k.knob = 0;
    delay_us(20);
    k.direct = cols_low();
    for (uint32_t r = 0; r < COUNT(key_rows); r++) {
        gset(key_rows[r], 0);
        gmode(key_rows[r], OUT);
        delay_us(20);
        k.matrix |= (cols_low() & ~k.direct) << (r * 4);
        gmode(key_rows[r], IN);
    }
    for (uint32_t i = 0; i < COUNT(key_side); i++) k.side |= (gget(key_side[i]) ^ 1u) << i;
    for (uint32_t i = 0; i < COUNT(knob); i++) k.knob |= gget(knob[i]) << i;
    return k;
}

static int keys_same(const struct keys *a, const struct keys *b) {
    return a->matrix == b->matrix && a->direct == b->direct && a->side == b->side && a->knob == b->knob;
}

static const uint8_t ports[] = {PORT_A, PORT_B, PORT_C, PORT_D, PORT_F};

static uint32_t input_mask(uint32_t port) {   /* pins in input mode (a census of what we don't drive) */
    uint32_t m = REG(GPIO_BASE(port) + G_MODER), mask = 0;
    for (uint32_t b = 0; b < 16; b++)
        if (((m >> (b * 2)) & 3u) == IN) mask |= 1u << b;
    return mask;
}

static void census_read(uint32_t *v) {
    for (uint32_t i = 0; i < COUNT(ports); i++)
        v[i] = REG(GPIO_BASE(ports[i]) + G_IDR) & input_mask(ports[i]);
}

static void census_print(const uint32_t *v) {
    puts_("pins");
    for (uint32_t i = 0; i < COUNT(ports); i++) {
        putch(' ');
        putch("ABCDEF"[ports[i]]);
        putch('=');
        hex(v[i], 4);
    }
    nl();
}

/* ---- ADC: the internal reference and the battery divider, raw. Every wait has an end: if this
   chip's converter isn't the STM32F0's after all, the report says so and the image carries on ---- */

static uint32_t adc_ok;

static int adc_wait(volatile uint32_t *reg, uint32_t mask, uint32_t want) {
    for (uint32_t n = 0; n < 200000u; n++) {
        if ((*reg & mask) == want) return 1;
        kick();
    }
    return 0;
}

static void adc_init(void) {
    RCC_APB2ENR |= 1u << 9;
    gmode(PIN(PORT_A, ADC_BATT), ANALOG);
    ADC_CFGR2 = 2u << 30;                 /* clocked from the bus clock / 4: no second oscillator */
    ADC_CR = 1u << 31;                    /* calibrate */
    if (!adc_wait(&ADC_CR, 1u << 31, 0)) return;
    ADC_CR |= 1u;                         /* enable */
    if (!adc_wait(&ADC_ISR, 1u, 1u)) return;
    ADC_SMPR = 7;                         /* the longest sample time */
    ADC_CCR |= 1u << 22;                  /* internal reference on */
    delay_ms(1);
    adc_ok = 1;
}

static uint32_t adc_read(uint32_t ch) {   /* 0xFFFF: no answer */
    if (!adc_ok) return 0xFFFF;
    ADC_CHSELR = 1u << ch;
    ADC_ISR = 1u << 2;
    ADC_CR |= 1u << 2;                    /* start */
    if (!adc_wait(&ADC_ISR, 1u << 2, 1u << 2)) return 0xFFFF;
    return ADC_DR & 0xFFFFu;
}

/* ---- the report ---- */

static uint32_t e_cr, e_cfgr, e_cfgr2, e_cfgr3, e_ahb, e_apb2, e_ucr1, e_ubrr, uart_ours;
static uint32_t rf_id = 0xFFFFFFFF, census_on;

static uint32_t clock_from_rcc(void) {    /* the system clock by the STM32F07x reading of RCC */
    if (((e_cfgr >> 2) & 3u) != 2u) return 8000000u;
    uint32_t mul = ((e_cfgr >> 18) & 15u) + 2u, src = (e_cfgr >> 15) & 3u;
    if (mul > 16u) mul = 16u;
    if (src == 0) return 4000000u * mul;
    return udiv(src == 3u ? 48000000u : 8000000u, (e_cfgr2 & 15u) + 1u) * mul;
}

static void report(void) {
    puts_("report board=" BOARD_NAME " build=" BUILD_ID);
    nl();
    puts_("clocks");
    kv_hex("cr", e_cr, 8);
    kv_hex("cfgr", e_cfgr, 8);
    kv_hex("cfgr2", e_cfgr2, 8);
    kv_hex("cfgr3", e_cfgr3, 8);
    kv_hex("ahbenr", e_ahb, 8);
    kv_hex("apb2enr", e_apb2, 8);
    nl();
    puts_("serial");
    kv_hex("cr1", e_ucr1, 8);
    kv_hex("brr", e_ubrr, 4);
    kv_dec("ours", uart_ours);
    kv_dec("hz", hz);
    kv_dec("rcc_hz", clock_from_rcc());
    kv_dec("breaks", breaks);
    kv_dec("errors", rx_errors);
    nl();
    rf_id = rf_read(0);
    puts_("rf");
    kv_hex("id", rf_id, 4);
    nl();
    nor_probe();
    puts_("nor");
    kv_hex("jedec", nor_id, 6);
    kv_dec("pa15", nor_aux);
    nl();
    puts_("adc");
    kv_dec("ok", adc_ok);
    kv_hex("vref", adc_read(17), 4);
    kv_hex("batt", adc_read(ADC_BATT), 4);
    nl();
    struct keys k = keys_scan();
    puts_("keys");
    kv_hex("matrix", k.matrix, 4);
    kv_hex("direct", k.direct, 1);
    kv_hex("side", k.side, 1);
    kv_hex("knob", k.knob, 1);
    nl();
    uint32_t v[COUNT(ports)];
    census_read(v);
    census_print(v);
    puts_("end");
    nl();
}

static void help(void) {
    puts_(BANNER " build " BUILD_ID ": ? help, i report, r RF registers, l redraw, p pin census, "
          "b backlight, R reset");
    nl();
}

/* ---- the screen ---- */

static void screen_static(void) {
    lcd_fill(0, 0, LCD_W, LCD_H, BLACK);
    lcd_fill(0, 0, 12, 12, RED);          /* the corner markers say which way up the panel is */
    lcd_fill(LCD_W - 12, 0, 12, 12, GREEN);
    lcd_fill(0, LCD_H - 12, 12, 12, BLUE);
    lcd_fill(LCD_W - 12, LCD_H - 12, 12, 12, WHITE);
    lcd_text(2, 1, "BLOWFANG UV-32", WHITE);
    lcd_text(2, 2, "BRINGUP 1", AMBER);
    lcd_text(2, 3, BUILD_ID, AMBER);
    uint32_t c = lcd_text(2, 5, "RF ", WHITE);
    lcd_hexat(c, 5, rf_id, 4, GREEN);
    c = lcd_text(2, 6, "FLASH ", WHITE);
    lcd_hexat(c, 6, nor_id, 6, GREEN);
    c = lcd_text(2, 7, "CLOCK ", WHITE);
    c = lcd_decat(c, 7, udiv(hz + 500000u, 1000000u), GREEN);
    lcd_text(c, 7, " MHZ", WHITE);
    lcd_text(2, 9, "PRESS EACH KEY", WHITE);
    lcd_text(2, 10, "ONE AT A TIME", WHITE);
    lcd_text(2, 15, "NO TRANSMIT", RED);
}

static void screen_live(const struct keys *k, uint32_t secs) {
    uint32_t c = lcd_text(2, 12, "KEY ", WHITE);
    c = lcd_hexat(c, 12, k->matrix, 4, GREEN);
    c = lcd_text(c, 12, " ", WHITE);
    c = lcd_hexat(c, 12, k->direct, 1, GREEN);
    c = lcd_hexat(c, 12, k->side, 1, AMBER);
    lcd_hexat(c, 12, k->knob, 1, WHITE);
    c = lcd_text(2, 13, "UP ", WHITE);
    c = lcd_decat(c, 13, secs, WHITE);
    lcd_text(c, 13, " S", WHITE);
}

/* ---- start-up and the loop ---- */

static void reset_mcu(void) {
    tx_drain();
    SCB_AIRCR = 0x05FA0004u;              /* SYSRESETREQ: the bootloader runs again */
    for (;;) {}
}

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss;

__attribute__((noreturn)) void reset(void);
void reset(void) {
    __asm__ volatile("cpsid i");          /* the vectors are the bootloader's: take no interrupt */
    for (uint32_t *s = &_sidata, *d = &_sdata; d < &_edata;) *d++ = *s++;
    for (uint32_t *d = &_sbss; d < &_ebss;) *d++ = 0;
    e_cr = RCC_CR;                        /* how the bootloader left things */
    e_cfgr = RCC_CFGR;
    e_cfgr2 = RCC_CFGR2;
    e_cfgr3 = RCC_CFGR3;
    e_ahb = RCC_AHBENR;
    e_apb2 = RCC_APB2ENR;
    e_ucr1 = (e_apb2 & (1u << 14)) ? U_CR1 : 0;
    e_ubrr = (e_apb2 & (1u << 14)) ? U_BRR : 0;

    RCC_AHBENR |= (1u << 17) | (1u << 18) | (1u << 19) | (1u << 20) | (1u << 22);   /* GPIO A B C D F */
    hz = e_ubrr * 115200u;                /* the serial port's own clock, if it is running */
    if (!(e_ucr1 & 1u) || hz < 1000000u || hz > 200000000u) {
        hz = clock_from_rcc();            /* it isn't: set it up from what RCC says */
        RCC_APB2ENR |= 1u << 14;
        gaf(UART_TX, UART_AF);
        gpull(UART_RX, UP);
        gaf(UART_RX, UART_AF);
        U_CR1 = 0;
        U_BRR = udiv(hz, 115200u);
        U_CR1 = (1u << 3) | (1u << 2) | 1u;
        uart_ours = 1;
    }
    per_us = udiv(hz + 999999u, 1000000u);
    SYST_CSR = 0;
    SYST_RVR = 0xFFFFFF;
    SYST_CVR = 0;
    SYST_CSR = 5;                         /* processor clock, on, no interrupt */
    last_cvr = SYST_CVR;

    puts_(BANNER);
    nl();
    gout(LAMP_RX, 1);
    rf_init();
    keys_init();
    adc_init();
    rf_id = rf_read(0);
    nor_probe();
    lcd_init();
    screen_static();
    gout(LCD_BL, 1);
    report();

    uint32_t last_tick = now(), ticks = 0, prev = 0, same = 0;
    uint32_t seen[COUNT(ports)], shown[COUNT(ports)];
    struct keys keys = keys_scan(), keys_shown = keys;
    census_read(shown);
    screen_live(&keys_shown, 0);
    for (;;) {
        kick();
        int c = getch();
        if (c == -2) {
            puts_("ptt break");
            kv_dec("n", breaks);
            nl();
        } else if (c >= 0) {
            if (prev == 0xAA && c == 0x42) {
                puts_("bootloader: command 42 seen, resetting");
                nl();
                reset_mcu();
            }
            prev = (uint32_t)c;
            switch (c) {
            case '?': help(); break;
            case 'i': report(); break;
            case 'r': rf_regs(); break;
            case 'l':
                lcd_init();
                screen_static();
                screen_live(&keys_shown, udiv(ticks, 50));
                break;
            case 'b': gset(LCD_BL, !((REG(gbase(LCD_BL) + G_ODR) >> (LCD_BL & 15)) & 1)); break;
            case 'p':
                census_on ^= 1;
                puts_("census");
                kv_dec("on", census_on);
                nl();
                break;
            case 'R':
                puts_("reset");
                nl();
                reset_mcu();
                break;
            default: break;
            }
        }
        if (now() - last_tick < udiv(hz, 50)) continue;   /* the rest every 20 ms */
        last_tick = now();
        ticks++;
        struct keys k = keys_scan();
        if (keys_same(&k, &keys) && !keys_same(&k, &keys_shown)) {   /* two scans alike */
            puts_("keys");
            kv_hex("matrix", k.matrix, 4);
            kv_hex("direct", k.direct, 1);
            kv_hex("side", k.side, 1);
            kv_hex("knob", k.knob, 1);
            nl();
            keys_shown = k;
            screen_live(&keys_shown, udiv(ticks, 50));
        }
        keys = k;
        census_read(seen);
        int diff = 0;
        for (uint32_t i = 0; i < COUNT(ports); i++) diff |= seen[i] != shown[i];
        same = diff ? same + 1 : 0;
        if (same >= 3) {                  /* steady for 60 ms: a level, not noise */
            if (census_on) census_print(seen);
            for (uint32_t i = 0; i < COUNT(ports); i++) shown[i] = seen[i];
            same = 0;
        }
        if (udiv(ticks, 50) * 50 == ticks) screen_live(&keys_shown, udiv(ticks, 50));
    }
}

/* The bootloader reads the stack top and the reset address from here; every other vector is its
   own (a Cortex-M0 has no vector table register), so this table needs no more. */
__attribute__((section(".vectors"), used)) static const void *const vectors[] = {
    (void *)0x20002000,
    (void *)reset,
};
