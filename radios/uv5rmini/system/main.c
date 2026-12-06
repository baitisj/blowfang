/* SPDX-License-Identifier: MIT
 * BLOWFANG on the UV-5R Mini, system image 1: the first of our own code to run the radio's
 * parts. It shows what it finds and says the same over the cable; it never transmits and it
 * writes nothing to either flash. (Image 0 ran on a radio on 2026-12-06; image 1 adds the
 * display probes "loop", "id1" and "spi".)
 *
 *   screen   BLOWFANG 1 / RF 4829 (register 0 of the RF chip) / LCD and what the panel
 *            answered to a read of its ID / PRESS KEYS, or the key or PTT that is down
 *   cable    9600 baud on the K-plug. One line at the start, one for every change of the keys,
 *            and one in answer to "BFID": BFSY 1 rf=.... r30=.... lcd1=....... lcd2=.......
 *            id1=.. spi=........ loop=. key=.. ptt=. lcdfault=.
 *            "BFUP" is answered with "BFSY 1 restart" and a restart into the update core
 *            (the request record of core/jl.h), so the next image needs no keys.
 *   knob     off lets the power hold go, as in the core.
 *
 * Facts used, no code, from the public GPL firmware for this board (fw/src/mini_app.c): the
 * RF chip's three bus pins and its bit order, the key matrix (columns PA6..PA9 driven low one
 * at a time, rows PC2..PC5 read low; with every column high the rows read the four direct
 * keys), the two PTT inputs, the audio power and speaker pins it drives low at its start.
 * The cable UART is the core's (core/uart_poll.c, Apache-2.0) with JieLi's pin routines. */
#include "../core/jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

#define SYS_BUILD '1'

/* JieLi's UART clock after the bootloader, as the core takes it (core/jl_shim.c) */
int clk_get(const char *name) { (void)name; return 48000000; }

static void wait(u32 n)
{
    for (volatile u32 i = 0; i < n; i++)
        ;
}

static void out_plain(u32 port, u32 pin, int level)
{
    u32 m = 1u << pin;
    PORT_PU(port) &= ~m;
    PORT_PD(port) &= ~m;
    PORT_DIE(port) |= m;
    pin_out(port, pin, level);
}

/* ---- the RF chip: chip select PC1, clock PA10, one data line PC0, most significant bit
 * first; the address byte with bit 7 set reads, then 16 clocks bring the value ---- */
#define RF_CS   1u                 /* PC1 */
#define RF_CLK  10u                /* PA10 */
#define RF_DATA 0u                 /* PC0 */
#define BUS_WAIT 60u

static void rf_byte(u32 b)
{
    for (u32 i = 0; i < 8; i++) {
        pin_out(PORTA_BASE, RF_CLK, 0);
        pin_out(PORTC_BASE, RF_DATA, (b >> 7) & 1u);
        wait(BUS_WAIT);
        pin_out(PORTA_BASE, RF_CLK, 1);
        wait(BUS_WAIT);
        b <<= 1;
    }
}

static u32 rf_read(u32 reg)
{
    u32 v = 0;

    pin_out(PORTC_BASE, RF_CS, 0);
    wait(BUS_WAIT);
    rf_byte(reg | 0x80u);
    pin_out(PORTA_BASE, RF_CLK, 0);
    pin_in_pullup(PORTC_BASE, RF_DATA);
    wait(BUS_WAIT);
    for (u32 i = 0; i < 16; i++) {
        pin_out(PORTA_BASE, RF_CLK, 1);
        wait(BUS_WAIT);
        v = (v << 1) | (u32)pin_get(PORTC_BASE, RF_DATA);
        pin_out(PORTA_BASE, RF_CLK, 0);
        wait(BUS_WAIT);
    }
    pin_out(PORTC_BASE, RF_CS, 1);
    out_plain(PORTC_BASE, RF_DATA, 0);
    return v;
}

static void rf_pins(void)
{
    out_plain(PORTC_BASE, RF_CS, 1);
    out_plain(PORTA_BASE, RF_CLK, 0);
    out_plain(PORTC_BASE, RF_DATA, 0);
}

/* ---- the display, read back. The panel has one data line, the one we send on (PB1); whether
 * the board also brings it to PB2 (SPI1's input) is not known. Image 0 read its ID by hand and
 * got ones on both pins (2026-12-06), which says either "nothing answers there" or "the command
 * never left the pins". Three probes tell these apart:
 *
 *   loop   with SPI1 off and the panel unselected, PB0 and PB1 are driven high and low and read
 *          back: F when both pins follow the port registers, so a command clocked by hand does
 *          leave the chip
 *   hand   SPI1 off, the command with D/C low, PB1 let go while the clock is still high on the
 *          command's last bit (the panel answers from the falling edge on), then the clocks,
 *          PB1 and PB2 sampled with the clock high: command 0x04 (one idle bit and 24 bits of
 *          ID) and command 0xDA (8 bits, no idle bit)
 *   spi    SPI1 itself: the command sent as the display code sends it, then SPI1 switched to
 *          one data line and to receive (JieLi's spi.c: CON bit 3 clear, bit 12 set, a write
 *          of 0xFF to BUF clocks a byte in), four bytes; PB1's own driver is off meanwhile
 *
 * A pin nothing drives reads as ones through its pull-up. ---- */
static u32 pins_follow(void)
{
    u32 ok = 0;

    for (u32 k = 0; k < 2; k++) {
        u32 pin = k ? PIN_LCD_DO : PIN_LCD_CLK;
        pin_out(PORTB_BASE, pin, 1);
        wait(BUS_WAIT);
        ok |= (u32)(pin_get(PORTB_BASE, pin) ? 1u : 0u) << (2u * k);
        pin_out(PORTB_BASE, pin, 0);
        wait(BUS_WAIT);
        ok |= (u32)(pin_get(PORTB_BASE, pin) ? 0u : 2u) << (2u * k);
    }
    return ok;
}

static void hand_read(u32 cmd, u32 clocks, u32 *on_pb1, u32 *on_pb2)
{
    u32 a = 0, b = 0;

    pin_out(PORTB_BASE, PIN_LCD_CLK, 0);
    pin_in_pullup(PORTB_BASE, PIN_LCD_DI);
    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    for (u32 i = 0; i < 8; i++) {
        pin_out(PORTB_BASE, PIN_LCD_DO, (cmd >> 7) & 1u);
        wait(BUS_WAIT);
        pin_out(PORTB_BASE, PIN_LCD_CLK, 1);
        wait(BUS_WAIT);
        if (i == 7u)
            pin_in_pullup(PORTB_BASE, PIN_LCD_DO);
        pin_out(PORTB_BASE, PIN_LCD_CLK, 0);
        cmd <<= 1;
    }
    p33_or(R3_PR_OUT, PR_LCD_DC);
    wait(BUS_WAIT);
    for (u32 i = 0; i < clocks; i++) {
        pin_out(PORTB_BASE, PIN_LCD_CLK, 1);
        wait(BUS_WAIT);
        a = (a << 1) | (u32)pin_get(PORTB_BASE, PIN_LCD_DO);
        b = (b << 1) | (u32)pin_get(PORTB_BASE, PIN_LCD_DI);
        pin_out(PORTB_BASE, PIN_LCD_CLK, 0);
        wait(BUS_WAIT);
    }
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    /* the pins as the display code left them: PB1 a plain output, PB2 an input without a pull */
    out_plain(PORTB_BASE, PIN_LCD_DO, 0);
    PORT_PU(PORTB_BASE) &= ~(1u << PIN_LCD_DI);
    *on_pb1 = a;
    if (on_pb2)
        *on_pb2 = b;
}

#define SPI_READ_STUCK 0xEEEEEEEEu     /* SPI1 did not finish a byte: the probe gave up */

static int spi1_done(void)
{
    for (u32 k = 0; !(SPI1_CON & SPI_CON_PND); k++) {
        if (k > 20000u)
            return 0;
    }
    return 1;
}

static u32 spi_read(u32 cmd)
{
    u32 v = 0;

    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    SPI1_BUF = cmd;
    if (!spi1_done())
        v = SPI_READ_STUCK;
    SPI1_CON |= SPI_CON_CLRPND;
    p33_or(R3_PR_OUT, PR_LCD_DC);
    if (v != SPI_READ_STUCK) {
        pin_in_pullup(PORTB_BASE, PIN_LCD_DO);
        SPI1_CON &= ~SPI_CON_BIDIR;
        SPI1_CON |= SPI_CON_IN;
        for (u32 i = 0; i < 4; i++) {
            SPI1_BUF = 0xFFu;
            if (!spi1_done()) {
                v = SPI_READ_STUCK;
                break;
            }
            v = (v << 8) | (SPI1_BUF & 0xFFu);
            SPI1_CON |= SPI_CON_CLRPND;
        }
        SPI1_CON |= SPI_CON_CLRPND;
        SPI1_CON &= ~SPI_CON_IN;
        SPI1_CON |= SPI_CON_BIDIR;
    }
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    out_plain(PORTB_BASE, PIN_LCD_DO, 0);
    return v;
}

static u32 rf_id, rf_30, lcd_1, lcd_2, lcd_id1, lcd_spi, lcd_loop;

static void lcd_probe(void)
{
    SPI1_CON &= ~SPI_CON_ON;
    lcd_loop = pins_follow();
    hand_read(0x04u, 25, &lcd_1, &lcd_2);
    hand_read(0xDAu, 8, &lcd_id1, 0);
    SPI1_CON |= SPI_CON_CLRPND;
    SPI1_CON |= SPI_CON_ON;
    lcd_spi = spi_read(0x04u);
}

/* ---- keys: 0xFF none, 0xFE more than one, 0xD0 + row a direct key, column << 4 | row a key
 * of the matrix ---- */
#define KEY_NONE 0xFFu
#define KEY_MANY 0xFEu
#define KEY_SETTLE 300u

static u32 rows(void)
{
    return ~(PORT_IN(PORTC_BASE) >> 2) & 0xFu;
}

static void key_pins(void)
{
    for (u32 c = 0; c < 4; c++)
        out_plain(PORTA_BASE, 6u + c, 1);
    for (u32 r = 0; r < 4; r++)
        pin_in_pullup(PORTC_BASE, 2u + r);
    pin_in_pullup(PORTA_BASE, PIN_PTTA);
    pin_in_pullup(PORTA_BASE, 12u);
}

static u32 key_scan(void)
{
    u32 found = KEY_NONE, n = 0, got;

    wait(KEY_SETTLE);
    got = rows();
    for (u32 r = 0; r < 4; r++) {
        if (got & (1u << r)) {
            found = 0xD0u | r;
            n++;
        }
    }
    if (n)
        return n == 1 ? found : KEY_MANY;
    for (u32 c = 0; c < 4; c++) {
        pin_out(PORTA_BASE, 6u + c, 0);
        wait(KEY_SETTLE);
        got = rows();
        pin_out(PORTA_BASE, 6u + c, 1);
        for (u32 r = 0; r < 4; r++) {
            if (got & (1u << r)) {
                found = (c << 4) | r;
                n++;
            }
        }
    }
    return n <= 1 ? found : KEY_MANY;
}

static u32 ptt_read(void)
{
    return (pin_get(PORTA_BASE, PIN_PTTA) ? 0u : 1u) | (pin_get(PORTA_BASE, 12u) ? 0u : 2u);
}

/* ---- what is shown and said ---- */
static u32 key = KEY_NONE, ptt;
static u8 probed;

static char hex(u32 v) { v &= 15u; return (char)(v < 10 ? '0' + v : 'A' + v - 10); }

static char *put_hex(char *p, u32 v, u32 digits)
{
    while (digits--)
        *p++ = hex(v >> (4u * digits));
    return p;
}

static char *put_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

/* the ID for the screen: the hand read's, or SPI1's (a byte early: one idle bit, then the ID)
 * when the hand read got nothing */
static u32 lcd_shown(void)
{
    u32 a = lcd_1 & 0xFFFFFFu, b = (lcd_spi >> 7) & 0xFFFFFFu;

    return (a == 0xFFFFFFu || a == 0u) && lcd_spi != SPI_READ_STUCK ? b : a;
}

static void screen(void)
{
    static char l0[] = "BLOWFANG 0", l1[11], l2[11], l3[11];
    const char *lines[4] = {l0, l1, l2, l3};
    char *p;

    l0[9] = SYS_BUILD;
    *put_hex(put_str(l1, "RF "), rf_id, 4) = 0;
    if (probed)
        *put_hex(put_str(l2, "LCD "), lcd_shown(), 6) = 0;
    else
        *put_str(l2, "LCD PROBE") = 0;
    p = l3;
    if (key == KEY_NONE && ptt) {
        p = put_str(p, ptt == 3u ? "PTT AB" : ptt == 1u ? "PTT A" : "PTT B");
    } else {
        /* nothing down: say what to do (a test that waits for a person shows it on the radio) */
        p = put_str(p, key == KEY_NONE ? "PRESS KEYS" : "KEY ");
        if (key == KEY_NONE) {
            ;
        } else if (key == KEY_MANY) {
            p = put_str(p, "MANY");
        } else if ((key & 0xF0u) == 0xD0u) {
            *p++ = 'D';
            *p++ = hex(key);
        } else {
            *p++ = 'C';
            *p++ = hex(key >> 4);
            *p++ = 'R';
            *p++ = hex(key);
        }
    }
    *p = 0;
    lcd_text(lines, 4);
}

static void say(const char *s)
{
    static u8 line[128] __attribute__((aligned(4)));
    u32 n = 0;

    while (s[n] && n < sizeof(line) - 2u) {
        line[n] = (u8)s[n];
        n++;
    }
    line[n++] = '\r';
    line[n++] = '\n';
    uart_update_write(line, n);
}

static void report(void)
{
    char t[120], *p = t;

    p = put_str(p, "BFSY 0 rf=");
    t[5] = SYS_BUILD;
    p = put_hex(p, rf_id, 4);
    p = put_hex(put_str(p, " r30="), rf_30, 4);
    p = put_hex(put_str(p, " lcd1="), lcd_1, 7);
    p = put_hex(put_str(p, " lcd2="), lcd_2, 7);
    p = put_hex(put_str(p, " id1="), lcd_id1, 2);
    p = put_hex(put_str(p, " spi="), lcd_spi, 8);
    p = put_hex(put_str(p, " loop="), lcd_loop, 1);
    p = put_hex(put_str(p, " key="), key, 2);
    p = put_hex(put_str(p, " ptt="), ptt, 1);
    p = put_hex(put_str(p, " lcdfault="), lcd_fault, 1);
    *p = 0;
    say(t);
}

/* ---- the cable: "BFID" and "BFUP" anywhere in what arrived ---- */
static volatile u8 want_id, want_update;

static void cable_rx(void *buf, u32 len)
{
    const u8 *b = buf;

    for (u32 i = 0; i + 4u <= len; i++) {
        if (b[i] != 'B' || b[i + 1] != 'F')
            continue;
        if (b[i + 2] == 'I' && b[i + 3] == 'D')
            want_id = 1;
        if (b[i + 2] == 'U' && b[i + 3] == 'P')
            want_update = 1;
    }
}

/* Back to the update core without the keys: the request record (core/jl.h), written as the
 * cable loader writes its result, then the chip's soft reset. RAM lives through it. */
static void update_please(void)
{
    volatile u16 *rec = (volatile u16 *)((u32)&UPDATA_BEG + 8u);
    const volatile u8 *b = (const volatile u8 *)rec + 2;
    u16 crc = 0;

    for (u32 i = 0; i < sizeof(UPDATA_PARM) / 2u; i++)
        rec[i] = 0;
    rec[2] = UPDATA_REQUEST;
    rec[3] = UART_UPDATA;
    for (u32 n = 0; n < sizeof(UPDATA_PARM) - 2u; n++) {
        crc ^= (u16)(b[n] << 8);
        for (u32 i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (u16)((crc << 1) ^ 0x1021u) : (u16)(crc << 1);
    }
    rec[0] = crc;
    p33_or(0xA0u, 0x10u);
    for (;;)
        ;
}

/* ---- the power knob, as in the core: PB11 reads high while it is off ---- */
static void knob_poll(void)
{
    static u32 off;
    static u8 released;

    if (!pin_get(PORTB_BASE, PIN_PWROFF)) {
        if (released || off) {
            off = 0;
            released = 0;
            pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
        }
        return;
    }
    if (released || ++off < 64u)
        return;
    released = 1;
    pin_out(PORTB_BASE, PIN_PWRHOLD, 0);
}

int main(void)
{
    static const uart_update_cfg cable = { 62, 61, 0, 0x11 };   /* DM in, DP out, as the core */
    static char restart[] = "BFSY 0 restart";
    u32 last_key = KEY_NONE, last_ptt = 0;

    restart[5] = SYS_BUILD;

    wdt_clear();
    pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
    pin_in_pullup(PORTB_BASE, PIN_PWROFF);
    out_plain(PORTB_BASE, 8u, 0);            /* audio power and the speaker amplifier: off */
    out_plain(PORTB_BASE, 9u, 0);
    rf_pins();
    key_pins();
    rf_id = rf_read(0x00u);
    rf_30 = rf_read(0x30u);
    uart_hw_init(&cable, cable_rx);
    screen();
    pin_out(PORTB_BASE, PIN_BL, 1);
    lcd_probe();
    probed = 1;
    key = key_scan();
    ptt = ptt_read();
    last_key = key;
    last_ptt = ptt;
    screen();
    report();

    for (u32 i = 1;; i++) {
        uart_poll();
        if ((i & 0xFFu) == 0) {
            wdt_clear();
            knob_poll();
        }
        if ((i & 0xFFFu) == 0) {
            u32 k = key_scan(), t = ptt_read();

            /* two scans alike before a change counts */
            if ((k != key || t != ptt) && k == last_key && t == last_ptt) {
                key = k;
                ptt = t;
                screen();
                report();
            }
            last_key = k;
            last_ptt = t;
        }
        if (want_id) {
            want_id = 0;
            report();
        }
        if (want_update) {
            want_update = 0;
            say(restart);
            lcd_wait(30);                    /* 3 ms: the last byte leaves the pin before the reset */
            update_please();
        }
    }
}
