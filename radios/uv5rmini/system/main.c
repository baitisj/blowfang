/* SPDX-License-Identifier: MIT
 * BLOWFANG on the UV-5R Mini, system image 3: our own code running the radio's parts. It shows
 * what it finds and says the same over the cable; it never transmits and it writes nothing to
 * either flash. (Images 0, 1 and 2 ran on a radio on 2026-12-06. Image 1 found that the panel
 * answers a read through SPI1; image 2 asked it for things we had written into it and got them
 * back as written, pixels too: docs/uv5rmini-characteristics.md. Image 3 uses that: "BFSG" on
 * the cable is answered with the whole screen, read back from the panel.)
 *
 *   screen   BLOWFANG 3 / RF 4829 (register 0 of the RF chip) / LCD and what the panel
 *            answered to a read of its ID / PRESS KEYS, or the name of the key or the
 *            PTT that is down
 *   cable    9600 baud on the K-plug. One line at the start, one for every change of the keys,
 *            and one in answer to "BFID": BFSY 3 rf=.... r30=.... lcd1=....... lcd2=.......
 *            id1=.. spi=........ spr=........ bid=........ mad=.... col=.... pm=....
 *            px=...................... loop=.. key=.. ptt=. lcdfault=.
 *            "BFUP" is answered with "BFSY 3 restart" and a restart into the update core
 *            (the request record of core/jl.h), so the next image needs no keys.
 *            "BFSG" is answered with the screen as the panel holds it, in the lines every
 *            BLOWFANG radio says a screen in (c/common/scrgrab.h; tools/screen_grab.py makes
 *            the picture): 128 x 128, about 9,000 characters for a screen of text.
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

#define SYS_BUILD '3'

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

/* ---- the display, read back. The panel has one data line, the one we send on (PB1). What the
 * radio said (2026-12-06, images 0 to 2): a read clocked by hand with SPI1 switched off gets
 * ones (why is not known), and a read through SPI1 itself is answered. The probes, and what
 * each gave on the radio:
 *
 *   loop   with SPI1 off and no clock running, PB0, PB1 and the panel's select PB5 are driven
 *          high and low and read back, two bits a pin (1: reads high when driven high, 2:
 *          reads low when driven low), PB0 lowest. 3F would be every pin following its port
 *          register. The radio: 2A, all three read low always, PB5 too, which SPI1 never
 *          owns: the input register does not show a pin that is an output
 *   hand   SPI1 off, the command with D/C low, PB1 let go while the clock is still high on the
 *          command's last bit, then the clocks, PB1 and PB2 sampled with the clock high:
 *          command 0x04 (25 clocks) and command 0xDA (8). The radio: ones
 *   spi    SPI1 itself: the command sent as the display code sends it, then SPI1 switched to
 *          one data line and to receive (JieLi's spi.c: CON bit 3 clear, bit 12 set, a write
 *          of 0xFF to BUF clocks a byte in); PB1's own driver is off meanwhile. "read ID"
 *          (0x04), four bytes. The radio: 41BB07FF, one bit of 0 and then the ID 83 76 0F
 *   spr    the same read with SPI1 sampling on the clock's other edge. The radio: the same
 *   bid    the same read with SPI1 left on two data lines, so what it clocks in comes from its
 *          input pin PB2. The radio: FFFFFFFF, the panel's line does not reach PB2
 *   mad, col, pm   two bytes each after "read MADCTL" (0x0B: we wrote A8), "read pixel
 *          format" (0x0C: we wrote 05) and "read power mode" (0x0A). The radio: A8FF, 05FF,
 *          9CFF: a read brings back what was written, with no idle bit
 *   px     three pixels written at the glass's first corner, red F800, green 07E0, blue 001F,
 *          then "read memory" (0x2E) and eleven bytes. The radio: 007C0000027E0200007C7C =
 *          nine idle bits, then F8 00 00, 04 FC 04, 00 00 F8: three bytes a pixel, each
 *          colour's six bits in a byte's top bits (red's and blue's sixth bit is green's
 *          lowest), then the first pixel again. The screen is drawn again after the probes
 *
 * A pin nothing drives reads as ones through its pull-up. ---- */
static u32 pins_follow(void)
{
    static const u8 pins[3] = {PIN_LCD_CLK, PIN_LCD_DO, PIN_LCD_CS};
    static const u8 rest[3] = {0, 0, 1};
    u32 ok = 0;

    for (u32 k = 0; k < 3; k++) {
        u32 pin = pins[k];
        PORT_DIE(PORTB_BASE) |= 1u << pin;
        pin_out(PORTB_BASE, pin, 1);
        wait(BUS_WAIT);
        ok |= (u32)(pin_get(PORTB_BASE, pin) ? 1u : 0u) << (2u * k);
        pin_out(PORTB_BASE, pin, 0);
        wait(BUS_WAIT);
        ok |= (u32)(pin_get(PORTB_BASE, pin) ? 0u : 2u) << (2u * k);
        pin_out(PORTB_BASE, pin, rest[k]);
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

#define SPI_READ_STUCK 0xEEu           /* SPI1 did not finish a byte: the probe gave up */

static int spi1_done(void)
{
    for (u32 k = 0; !(SPI1_CON & SPI_CON_PND); k++) {
        if (k > 20000u)
            return 0;
    }
    return 1;
}

/* one byte out through SPI1, as the display code sends it; 0 when SPI1 hung */
static int spi_put(u32 b)
{
    int ok;

    SPI1_BUF = b;
    ok = spi1_done();
    SPI1_CON |= SPI_CON_CLRPND;
    return ok;
}

/* a command and its values, the display code's way */
static int spi_cmd(u32 cmd, const u8 *d, u32 n)
{
    int ok;

    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    ok = spi_put(cmd);
    p33_or(R3_PR_OUT, PR_LCD_DC);
    while (ok && n--)
        ok = spi_put(*d++);
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    return ok;
}

#define GET_ONE_LINE 0u            /* SPI1 on its one data line, PB1 */
#define GET_OTHER_EDGE 1u          /* the same, sampled on the clock's other edge */
#define GET_TWO_LINES 2u           /* SPI1 on two lines: what it clocks in comes from PB2 */

/* a command, then n bytes clocked in while the panel stays selected; every byte SPI_READ_STUCK
 * when SPI1 hung */
static void spi_get(u32 cmd, u8 *out, u32 n, u32 how)
{
    u32 was = SPI1_CON & (SPI_CON_BIDIR | SPI_CON_SMP_FALL);
    int ok;

    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    ok = spi_put(cmd);
    p33_or(R3_PR_OUT, PR_LCD_DC);
    if (ok) {
        pin_in_pullup(PORTB_BASE, PIN_LCD_DO);
        if (how == GET_TWO_LINES)
            pin_in_pullup(PORTB_BASE, PIN_LCD_DI);
        else
            SPI1_CON &= ~SPI_CON_BIDIR;
        if (how == GET_OTHER_EDGE)
            SPI1_CON ^= SPI_CON_SMP_FALL;
        SPI1_CON |= SPI_CON_IN;
        for (u32 i = 0; i < n; i++) {
            SPI1_BUF = 0xFFu;
            if (!spi1_done()) {
                ok = 0;
                break;
            }
            out[i] = (u8)SPI1_BUF;
            SPI1_CON |= SPI_CON_CLRPND;
        }
        SPI1_CON |= SPI_CON_CLRPND;
        SPI1_CON = (SPI1_CON & ~(SPI_CON_IN | SPI_CON_BIDIR | SPI_CON_SMP_FALL | SPI_CON_PND)) | was;
    }
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    out_plain(PORTB_BASE, PIN_LCD_DO, 0);
    PORT_PU(PORTB_BASE) &= ~(1u << PIN_LCD_DI);
    if (!ok) {
        for (u32 i = 0; i < n; i++)
            out[i] = SPI_READ_STUCK;
    }
}

static u32 word(const u8 *b, u32 n)
{
    u32 v = 0;

    while (n--)
        v = (v << 8) | *b++;
    return v;
}

#define PX_BYTES 11u
static u32 rf_id, rf_30, lcd_1, lcd_2, lcd_id1, lcd_spi, lcd_spr, lcd_bid, lcd_mad, lcd_col, lcd_pm, lcd_loop;
static u8 lcd_px[PX_BYTES];

static void lcd_probe(void)
{
    static const u8 cols[4] = {0, 32, 0, 34}, rows[4] = {0, 0, 0, 0};
    static const u8 rgb[6] = {0xF8, 0x00, 0x07, 0xE0, 0x00, 0x1F};
    u8 b[4];

    wdt_clear();
    SPI1_CON &= ~SPI_CON_ON;
    lcd_loop = pins_follow();
    hand_read(0x04u, 25, &lcd_1, &lcd_2);
    hand_read(0xDAu, 8, &lcd_id1, 0);
    SPI1_CON |= SPI_CON_CLRPND;
    SPI1_CON |= SPI_CON_ON;
    spi_get(0x04u, b, 4, GET_ONE_LINE);
    lcd_spi = word(b, 4);
    spi_get(0x04u, b, 4, GET_OTHER_EDGE);
    lcd_spr = word(b, 4);
    spi_get(0x04u, b, 4, GET_TWO_LINES);
    lcd_bid = word(b, 4);
    spi_get(0x0Bu, b, 2, GET_ONE_LINE);
    lcd_mad = word(b, 2);
    spi_get(0x0Cu, b, 2, GET_ONE_LINE);
    lcd_col = word(b, 2);
    spi_get(0x0Au, b, 2, GET_ONE_LINE);
    lcd_pm = word(b, 2);
    if (spi_cmd(0x2Au, cols, 4) && spi_cmd(0x2Bu, rows, 4) && spi_cmd(0x2Cu, rgb, 6)
            && spi_cmd(0x2Au, cols, 4) && spi_cmd(0x2Bu, rows, 4)) {
        spi_get(0x2Eu, lcd_px, PX_BYTES, GET_ONE_LINE);
    } else {
        for (u32 i = 0; i < PX_BYTES; i++)
            lcd_px[i] = SPI_READ_STUCK;
    }
    wdt_clear();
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

/* The keys by name, as a person pressed them in order on a radio (2026-12-06, image 1's key
 * watch), which is also what the public firmware's key table says: the top row are three of
 * the direct keys, the fourth is the side key; column 0 is the row of MENU, column 3 the row
 * of 1, column 2 the row of 4, column 1 the row of 7, each from row 3 on the left to row 0. */
static const char *key_name(u32 k)
{
    static const char *const direct[4] = {"SIDE", "AB", "MINUS", "VFO"};
    static const char *const matrix[4][4] = {
        {"EXIT", "DOWN", "UP", "MENU"},
        {"HASH", "9", "8", "7"},
        {"0", "6", "5", "4"},
        {"STAR", "3", "2", "1"},
    };

    if (k == KEY_MANY)
        return "MANY";
    if ((k & 0xFCu) == 0xD0u)
        return direct[k & 3u];
    if ((k >> 4) < 4u && (k & 15u) < 4u)
        return matrix[k >> 4][k & 15u];
    return "ODD";
}

/* the ID for the screen: the hand read's, or SPI1's (a byte early: one idle bit, then the ID)
 * when the hand read got nothing */
static u32 lcd_shown(void)
{
    u32 a = lcd_1 & 0xFFFFFFu, b = (lcd_spi >> 7) & 0xFFFFFFu;

    return (a == 0xFFFFFFu || a == 0u) && lcd_spi != 0xEEEEEEEEu ? b : a;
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
    } else if (key == KEY_NONE) {
        /* nothing down: say what to do (a test that waits for a person shows it on the radio) */
        p = put_str(p, "PRESS KEYS");
    } else {
        p = put_str(put_str(p, "KEY "), key_name(key));
    }
    *p = 0;
    lcd_text(lines, 4);
}

static void say(const char *s)
{
    static u8 line[208] __attribute__((aligned(4)));
    u32 n = 0;

    while (s[n] && n < sizeof(line) - 2u) {
        line[n] = (u8)s[n];
        n++;
    }
    line[n++] = '\r';
    line[n++] = '\n';
    uart_update_write(line, n);              /* waits until the line is out, feeding the watchdog */
}

/* ---- the screen as the panel holds it, said in the shared screen-grab lines. Row by row:
 * the window set to one row of the glass, "read memory", and what the radio showed image 2:
 * nine idle bits, then three bytes a pixel, red, green, blue in each byte's top bits. No copy
 * of the screen is kept anywhere; the keys and the knob are not looked at meanwhile (about
 * ten seconds for a screen of text at 9600 baud). ---- */
#define SCR_HEX_LINE 64
#include "../../../c/common/scrgrab.c"

#define GRAB_W 128u
#define GRAB_H 128u
#define GRAB_BAND 8u               /* rows a packed block */

static void grab(void)
{
    static u8 band[GRAB_BAND * GRAB_W * 2u], pack[GRAB_BAND * GRAB_W * 2u];
    static uint16_t tab[LZ4C_TAB];
    static u8 raw[2u + GRAB_W * 3u], row[GRAB_W * 2u];
    static u8 cols[4] = {0, 32, 0, 32u + GRAB_W - 1u}, rows[4];
    scr_t s;

    s.say = say;
    s.band = band;
    s.pack = pack;
    s.tab = tab;
    scr_begin(&s, (int)GRAB_W, (int)GRAB_H, SCR_RGB565, GRAB_W * 2u, GRAB_BAND);
    for (u32 y = 0; y < GRAB_H; y++) {
        rows[1] = rows[3] = (u8)y;
        if (spi_cmd(0x2Au, cols, 4) && spi_cmd(0x2Bu, rows, 4)) {
            spi_get(0x2Eu, raw, sizeof(raw), GET_ONE_LINE);
        } else {
            for (u32 i = 0; i < sizeof(raw); i++)
                raw[i] = SPI_READ_STUCK;
        }
        for (u32 x = 0; x < GRAB_W; x++) {
            const u8 *b = raw + 1u + 3u * x;          /* nine bits in: a byte and a bit */
            u32 r = ((u32)b[0] << 1 | b[1] >> 7) & 0xFFu;
            u32 g = ((u32)b[1] << 1 | b[2] >> 7) & 0xFFu;
            u32 bl = ((u32)b[2] << 1 | b[3] >> 7) & 0xFFu;
            u32 px = (r & 0xF8u) << 8 | (g & 0xFCu) << 3 | bl >> 3;

            row[2u * x] = (u8)(px >> 8);
            row[2u * x + 1u] = (u8)px;
        }
        scr_row(&s, row);
        wdt_clear();
    }
    scr_end(&s);
}

static void report(void)
{
    char t[200], *p = t;

    p = put_str(p, "BFSY 0 rf=");
    t[5] = SYS_BUILD;
    p = put_hex(p, rf_id, 4);
    p = put_hex(put_str(p, " r30="), rf_30, 4);
    p = put_hex(put_str(p, " lcd1="), lcd_1, 7);
    p = put_hex(put_str(p, " lcd2="), lcd_2, 7);
    p = put_hex(put_str(p, " id1="), lcd_id1, 2);
    p = put_hex(put_str(p, " spi="), lcd_spi, 8);
    p = put_hex(put_str(p, " spr="), lcd_spr, 8);
    p = put_hex(put_str(p, " bid="), lcd_bid, 8);
    p = put_hex(put_str(p, " mad="), lcd_mad, 4);
    p = put_hex(put_str(p, " col="), lcd_col, 4);
    p = put_hex(put_str(p, " pm="), lcd_pm, 4);
    p = put_str(p, " px=");
    for (u32 i = 0; i < PX_BYTES; i++)
        p = put_hex(p, lcd_px[i], 2);
    p = put_hex(put_str(p, " loop="), lcd_loop, 2);
    p = put_hex(put_str(p, " key="), key, 2);
    p = put_hex(put_str(p, " ptt="), ptt, 1);
    p = put_hex(put_str(p, " lcdfault="), lcd_fault, 1);
    *p = 0;
    say(t);
}

/* ---- the cable: "BFID", "BFUP" and "BFSG" anywhere in what arrived ---- */
static volatile u8 want_id, want_update, want_grab;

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
        if (b[i + 2] == 'S' && b[i + 3] == 'G')
            want_grab = 1;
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
    wdt_clear();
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
                wdt_clear();
                report();
            }
            last_key = k;
            last_ptt = t;
        }
        if (want_id) {
            want_id = 0;
            report();
        }
        if (want_grab) {
            want_grab = 0;
            grab();
        }
        if (want_update) {
            want_update = 0;
            say(restart);
            lcd_wait(30);                    /* 3 ms: the last byte leaves the pin before the reset */
            update_please();
        }
    }
}
