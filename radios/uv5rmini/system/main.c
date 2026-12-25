/* SPDX-License-Identifier: MIT
 * BLOWFANG on the UV-5R Mini, system image 7: the receiver and the RAM arena. The RF chip is
 * set up and tuned (rf.c: it receives; the only way to key the chip is the gate a RAM module
 * asks, 70 cm only and for seconds, and nothing in this file does), the screen shows the
 * frequency and the signal level, the speaker opens with the squelch, and the cable can tune
 * it and read the level, so a signal generator and a script measure the receiver with nobody
 * at the radio. Signed modules come over the cable into RAM and run there (arena.c), so the
 * next test needs no flash. It writes nothing to either flash. (Images
 * 0 to 2 ran on a radio on 2026-12-06: docs/uv5rmini-characteristics.md. Image 3 added the
 * screen over the cable. Image 7 reads the radio's own numbers, cal.c: the battery, in every
 * report, and the factory's calibration from the settings flash, whose low-power bias is the
 * most a module's transmission may ask of the amplifier.)
 *
 *   screen   BLOWFANG 7 / the frequency in MHz, 440.8500 at the start (RF and register 0
 *            when the chip is not a BK4829) / the level in dBm and SHUT, OPEN (the squelch)
 *            or MON / UP DN MENU, or the name of the key or the PTT that is down
 *   keys     UP and DOWN: 25 kHz up or down, again and again while held. MENU: monitor (the
 *            speaker on whatever the squelch says) on and off. EXIT: back to 440.8500
 *   cable    9600 baud on the K-plug. One line at the start, one for every change of the keys,
 *            and one in answer to "BFID": BFSY 7 rf=4829 r30=BFF1 spi=41BB07FF hz=440850000
 *            lv=... sq=. mon=. tune=. tkf=. ms=...... wd=.. mod=. key=.. ptt=. lcdfault=.
 *            bat=... mv=.... cal=. nor=...... pam=.. icrc=....
 *            (hz and ms in decimal: where it listens, and the image's clock; lv register
 *            0x67's nine bits, half a dB a step; sq the chip's squelch bit; tune 1 when the
 *            chip read the frequency back and says it receives; tkf 1 when the timer did not
 *            count; wd the watchdog's register, read back; mod the arena: 0 nothing yet, 1 a
 *            module is being loaded, 2 the last one ran and returned, 3 it was refused, 4
 *            the watchdog ended it, 5 one is running: the line is then the answer to "BFID"
 *            from inside the module's poll, with the frequency the module is on; bat the
 *            battery's divider through the converter, ten bits, decimal, read for this line,
 *            or the last one read while a module runs; cal 1 when the factory's bias tables
 *            were read from the settings flash and can be believed, nor that flash's ID; pam
 *            the most a module's transmission may ask of the amplifier where the receiver is
 *            tuned, hex: the factory's low-power bias there, 20 without the calibration;
 *            icrc the CRC-16 of this image's body from its own head in the flash, bytes 12
 *            and 13 of system.img, so the line tells which build runs when the number does not)
 *            "BFRS" is answered with a short line for measuring: BFSY 7 rx hz=... lv=...
 *            no=.. gl=.. sq=. ms=...... (no and gl: the chip's noise and glitch readings)
 *            "BFTU", the frequency in Hz and a line end ("BFTU162550000") tunes, then the BFID line
 *            "BFMO1" and "BFMO0": monitor on and off, then the BFID line
 *            "BFSG" is answered with the screen as the panel holds it, in the lines every
 *            BLOWFANG radio says a screen in (c/common/scrgrab.h; tools/screen_grab.py makes
 *            the picture): 128 x 128, about 9,000 characters for a screen of text.
 *            "BFML", "BFMD", "BFMR", "BFMX": a RAM module (arena.c). After one ran, the BFID
 *            line; after the watchdog ended one, "BFSY 7 mod hung" and its serial at the start.
 *            While a module runs, "BFID", "BFRS" and "BFSG" are answered at its polls (the
 *            screen is then the module's); a tune, monitor and "BFUP" wait for its end.
 *            "BFUP" is answered with "BFSY 7 restart" and a restart into the update core
 *            (the request record of core/jl.h), so the next image needs no keys.
 *   knob     off lets the power hold go, as in the core.
 *
 * Facts used, no code, from the public GPL firmware for this board (fw/src/mini_app.c): the
 * key matrix (columns PA6..PA9 driven low one at a time, rows PC2..PC5 read low; with every
 * column high the rows read the four direct keys) and the two PTT inputs; rf.c names its own.
 * The cable UART is the core's (core/uart_poll.c, Apache-2.0) with JieLi's pin routines. */
#include "sys.h"
#include "rf.h"
#include "cal.h"
#include "tick.h"
#include "arena.h"
#include "store.h"
#include "../../../c/common/keylock.h"
#include "../../../c/common/prefs.h"
#include "../../../c/common/wdog.h"

#define START_HZ 440850000u            /* the bench channel */
#define STEP_HZ 25000u

/* JieLi's UART clock after the bootloader, as the core takes it (core/jl_shim.c) */
int clk_get(const char *name) { (void)name; return 48000000; }

/* ---- the display, read back. The panel has one data line, the one we send on (PB1), and it
 * answers a read through SPI1 itself (what the radio said to images 1 and 2, 2026-12-06):
 * the command sent as the display code sends it, then SPI1 switched to one data line and to
 * receive (JieLi's spi.c: CON bit 3 clear, bit 12 set, a write of 0xFF to BUF clocks a byte
 * in), PB1's own driver off meanwhile. "Read ID" (0x04) gives 41BB07FF: one bit of 0, then
 * the ID 83 76 0F. "Read memory" (0x2E) gives nine idle bits, then three bytes a pixel. A
 * read clocked by hand with SPI1 off gets nothing, so there is none here. ---- */
#define SPI_READ_STUCK 0xEEu           /* SPI1 did not finish a byte: the read gave up */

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

/* a command, then n bytes clocked in while the panel stays selected; every byte SPI_READ_STUCK
 * when SPI1 hung */
static void spi_get(u32 cmd, u8 *out, u32 n)
{
    u32 was = SPI1_CON & SPI_CON_BIDIR;
    int ok;

    pin_out(PORTB_BASE, PIN_LCD_CS, 0);
    p33_and(R3_PR_OUT, ~PR_LCD_DC & 0xFFu);
    ok = spi_put(cmd);
    p33_or(R3_PR_OUT, PR_LCD_DC);
    if (ok) {
        pin_in_pullup(PORTB_BASE, PIN_LCD_DO);
        SPI1_CON &= ~SPI_CON_BIDIR;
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
        SPI1_CON = (SPI1_CON & ~(SPI_CON_IN | SPI_CON_BIDIR | SPI_CON_PND)) | was;
    }
    pin_out(PORTB_BASE, PIN_LCD_CS, 1);
    out_plain(PORTB_BASE, PIN_LCD_DO, 0);
    if (!ok) {
        for (u32 i = 0; i < n; i++)
            out[i] = SPI_READ_STUCK;
    }
}

static u32 rf_id, rf_tuned, lcd_spi;

/* the panel's ID, the read the screen grab stands on: 41BB07FF on the radio */
static void panel_id(void)
{
    u8 b[4];

    spi_get(0x04u, b, 4);
    lcd_spi = (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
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

static u32 key_raw(void)
{
    u32 found = KEY_NONE, n = 0, got;

    sys_wait(KEY_SETTLE);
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
        sys_wait(KEY_SETTLE);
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

/* The global keypad lock (image 11, Jeff 2026-12-15; c/common/keylock.c, docs/keylock.md): hold
 * STAR alone 3 s to lock or unlock, on every screen and inside a running module. While locked
 * every keypad key reads as none (the PTTs are no keypad keys and always pass), in the base
 * image and in a module's key calls alike (every scan goes through key_scan); the keys of the
 * gesture are dropped until all are up */
#define KEY_STAR 0x30u
static keylock_t klock;
static u8 klock_said;              /* the flip still to show: 1 also said on the cable, 2 the
                                      auto-lock's, shown only (no line in a bench job's talk) */
static u8 saver_on;                /* the SAVER app runs, started by the idle clock */
static u8 klock_down;              /* a key is down that the lock dropped (sys_keys' bit 10) */

static u32 key_scan(void)
{
    u32 k = key_raw();
    unsigned b = keylock_poll(&klock, tick_ms(), k == KEY_STAR, k != KEY_NONE && k != KEY_STAR);

    if (b & KEYLOCK_FLIP)
        klock_said = b & KEYLOCK_AUTO ? 2 : 1;
    klock_down = k != KEY_NONE && (b & KEYLOCK_DROP);
    if (klock_down && saver_on)
        arena_stop();                  /* a locked key wakes the SAVER app too, which can't see it
                                          (Jeff 2026-12-19): the lock stays, the screen shows */
    return b & KEYLOCK_DROP ? KEY_NONE : k;
}

/* The preferences (image 14, c/common/prefs.h; Jeff 2026-12-19: the K6's level 18 base on the
 * Mini too): the auto-lock's seconds and the screensaver's minutes, kept in the settings flash
 * (store_prefs) and set by the SETTINGS app through the module call setting(). With no record
 * (or a bad one) the defaults: lock again 10 s after the last key, the saver after 10 min.
 * Image 15 (Jeff 2026-12-19): the saver in tens of seconds instead (PREF_SAVER_10S: 10 S to
 * 10 MIN, 0 never; default 30 s), the record's fifth byte (an image 14 record has none: 0xFF,
 * the default); its minutes (PREF_SAVER) are no longer offered.
 * Image 16 (Jeff 2026-12-24): the transmit timeout (PREF_TOT, default 30 s), the sixth byte,
 * which rf_tx_on holds every key-up to. */
static u8 pref_v[4] = {
    PREF_LOCK_DEFAULT,
    PREF_SAVER_DEFAULT,
    PREF_SAVER_10S_DEFAULT,
    PREF_TOT_DEFAULT,
};
static u8 pref_saves;                  /* stores this power-on: a module in a loop can't wear the flash */
static u32 t_idle;                     /* the last key, PTT, cable word or module */

static void prefs_load(void)
{
    u8 p[PREFS_LEN];

    if (!store_prefs(p, 0) && p[2] == 'P' && p[3] == 'F' && pref_ok(PREF_LOCK, p[0]) && pref_ok(PREF_SAVER, p[1])) {
        pref_v[0] = p[0];
        pref_v[1] = p[1];
        if (pref_ok(PREF_SAVER_10S, p[4]))
            pref_v[2] = p[4];
        if (pref_ok(PREF_TOT, p[5]))
            pref_v[3] = p[5];
    }
}

/* mm_api_t's setting (arena.c): -1 reads, 0 or more sets; save stores both; the value or -1 */
int sys_setting(int id, int value, int save)
{
    u32 i = (u32)id - PREF_LOCK;
    u8 p[PREFS_LEN];

    if (i > 3u || i == 1u || (value >= 0 && !pref_ok((u32)id, (u32)value)))
        return -1;
    if (value >= 0)
        pref_v[i] = (u8)value;
    keylock_auto(&klock, tick_ms(), pref_v[0] * 1000u);
    rf_tx_limit(pref_v[3] * (PREF_TOT_UNIT_S * 1000u));
    if (save) {
        p[0] = pref_v[0];
        p[1] = pref_v[1];
        p[2] = 'P';
        p[3] = 'F';
        p[4] = pref_v[2];
        p[5] = pref_v[3];
        if (++pref_saves > 8u || store_prefs(p, 1))
            return -1;
    }
    return pref_v[i];
}

/* the place of the app named SAVER, 0 for none */
static u32 saver_app(void)
{
    char name[STORE_NAME + 1u];

    for (u32 i = 1; i <= STORE_APPS; i++) {
        arena_app_name(i, name);
        if (name[0] == 'S' && name[1] == 'A' && name[2] == 'V' && name[3] == 'E' && name[4] == 'R' && !name[5])
            return i;
    }
    return 0;
}

/* ---- what is shown and said ---- */
static u32 key = KEY_NONE, ptt;
static u32 level, shown_level;
static u8 sq_open, monitor, audio_on;

static char hex(u32 v) { v &= 15u; return (char)(v < 10 ? '0' + v : 'A' + v - 10); }

char *put_hex(char *p, u32 v, u32 digits)
{
    while (digits--)
        *p++ = hex(v >> (4u * digits));
    return p;
}

char *put_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}


/* " name=" and a value: one call a field (the report's two dozen fields fit image 11's room) */
static __attribute__((noinline)) char *put_kh(char *p, const char *k, u32 v, u32 digits)
{
    return put_hex(put_str(p, k), v, digits);
}

static __attribute__((noinline)) char *put_kd(char *p, const char *k, u32 v)
{
    return put_dec(put_str(p, k), v);
}

char *put_dec(char *p, u32 v)
{
    char d[10];
    u32 n = 0;

    do {
        d[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n)
        *p++ = d[--n];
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

/* the level in dBm for the screen: the chip's half-dB steps from -174 dBm (as this project
 * reads a BK4829; not yet checked against a signal generator on this radio) */
static int level_dbm(u32 lv) { return (int)(lv >> 1) - 174; }

/* ---- the launcher (image 10): MENU held a second, here or in a module, brings it up. It lists
 * 0 ARENA (this screen: modules over the cable) and the apps kept in the settings flash
 * (store.c), four at a time, the chosen one marked by a green bar. UP and DOWN choose, MENU
 * let go runs the chosen one, a digit let go runs that one, EXIT or 0 goes back to ARENA. An
 * app that returns comes back here. ---- */
#define APP_ROWS 4u
#define APP_LINE 10u
static u8 launcher;                            /* the launcher is on the screen */
static u8 app_n, app_sel, app_num[1u + STORE_APPS];
static char app_line[1u + STORE_APPS][APP_LINE + 1u];

static void launcher_open(void)
{
    char name[STORE_NAME + 1u];

    app_n = 0;
    for (u32 i = 0; i <= STORE_APPS; i++) {
        char *p = app_line[app_n];

        if (i)
            arena_app_name(i, name);
        else
            put_str(name, "ARENA")[0] = 0;
        if (name[0] == '-')
            continue;
        name[APP_LINE - 2u] = 0;
        *p++ = (char)('0' + i);
        *p++ = ' ';
        *put_str(p, name) = 0;
        app_num[app_n++] = (u8)i;
    }
    app_sel = app_n > 1u ? 1u : 0u;              /* the first app, when there is one */
    launcher = 1;
}

static void launcher_draw(void)
{
    const char *lines[APP_ROWS];
    u32 top = app_sel >= APP_ROWS ? app_sel + 1u - APP_ROWS : 0u, n = 0;

    while (n < APP_ROWS && top + n < app_n) {
        lines[n] = app_line[top + n];
        n++;
    }
    lcd_text(lines, n);
    lcd_fill(2, 14u + 30u * (app_sel - top), 6, 14, 0xFFFFu);   /* the pick: a white bar */
}

static void screen(void)
{
    static char l1[11], l2[11], l3[11];
    const char *lines[4] = {"0 ARENA", l1, l2, l3};
    char *p;

    if (launcher) {
        launcher_draw();
        return;
    }
    if (rf_id != RF_ID) {
        *put_kh(l1, "RF ", rf_id, 4) = 0;
        l2[0] = 0;
    } else {
        u32 hz = rf_hz(), frac = hz % 1000000u / 100u;
        int dbm = level_dbm(level);

        p = put_dec(l1, hz / 1000000u);
        *p++ = '.';
        for (u32 d = 1000u; d; d /= 10u)
            *p++ = (char)('0' + frac / d % 10u);
        *p = 0;
        p = l2;
        if (dbm < 0) {
            *p++ = '-';
            dbm = -dbm;
        }
        p = put_dec(p, (u32)dbm);
        *put_str(p, monitor ? " MON" : sq_open ? " OPEN" : " SHUT") = 0;
        shown_level = level;
    }
    p = l3;
    if (key == KEY_NONE && ptt) {
        p = put_str(p, ptt == 3u ? "PTT AB" : ptt == 1u ? "PTT A" : "PTT B");
    } else if (key == KEY_NONE) {
        /* nothing down: say what the keys do (a test that waits for a person shows it) */
        p = put_str(p, keylock_locked(&klock) ? "LOCKED *3S" : rf_id == RF_ID ? "HOLD MENU" : "PRESS KEYS");
    } else {
        p = put_str(put_str(p, "KEY "), key_name(key));
    }
    *p = 0;
    lcd_text(lines, 4);
}

/* Queued lines (image 9, a module's say_q): SAYQ_N slots, each sent by DMA while the caller
 * goes on; sys_pump starts the next when the last is out (called from say_q, and from the
 * module calls poll, delay_us, ticks and ms). A full queue waits for its oldest line, so no
 * line is lost; sys_say sends the queue out first, so lines keep their order. A module that
 * ends by the watchdog loses what still waits: say its last line with say. */
#define SAYQ_N 8u
#define SAYQ_LINE 208u
static struct {
    u8 b[SAYQ_LINE];
    u32 n;
} sayq[SAYQ_N] __attribute__((aligned(4)));
static u32 sayq_rd, sayq_wr, sayq_sending;        /* rd..wr waiting; sending: rd is on the wire */
u32 sys_q_live;                                   /* nonzero while a line waits or is on the wire */

void sys_pump(void)
{
    if (sayq_sending) {
        if (!uart_tx_idle())
            return;
        sayq_sending = 0;
        sayq_rd++;
    }
    if (sayq_rd != sayq_wr && uart_tx_start(sayq[sayq_rd % SAYQ_N].b, sayq[sayq_rd % SAYQ_N].n) == 0)
        sayq_sending = 1;
    sys_q_live = sayq_sending | (sayq_rd != sayq_wr);
}

static void sayq_drain(void)
{
    for (u32 i = 0; i < 40000000u && (sayq_sending || sayq_rd != sayq_wr); i++) {
        sys_pump();
        if ((i & 0x3FFu) == 0)
            tick_count();
    }
    sayq_rd = sayq_wr;                            /* (a transmitter that never finished) */
    sayq_sending = 0;
    sys_q_live = 0;
}

void sys_say_q(const char *s)
{
    u32 n = 0, i;

    while (sayq_wr - sayq_rd >= SAYQ_N) {         /* full: the oldest goes first */
        sys_pump();
        tick_count();
    }
    i = sayq_wr % SAYQ_N;
    while (s[n] && n < SAYQ_LINE - 2u) {
        sayq[i].b[n] = (u8)s[n];
        n++;
    }
    sayq[i].b[n++] = '\r';
    sayq[i].b[n++] = '\n';
    sayq[i].n = n;
    sayq_wr++;
    sys_pump();
}

void sys_say(const char *s)
{
    static u8 line[208] __attribute__((aligned(4)));
    u32 n = 0;

    sayq_drain();
    while (s[n] && n < sizeof(line) - 2u) {
        line[n] = (u8)s[n];
        n++;
    }
    line[n++] = '\r';
    line[n++] = '\n';
    uart_update_write(line, n);              /* waits until the line is out, feeding the watchdog */
    tick_count();                            /* a line is up to a fifth of a second: keep the clock */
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

    s.say = sys_say;
    s.band = band;
    s.pack = pack;
    s.tab = tab;
    scr_begin(&s, (int)GRAB_W, (int)GRAB_H, SCR_RGB565, GRAB_W * 2u, GRAB_BAND);
    for (u32 y = 0; y < GRAB_H; y++) {
        rows[1] = rows[3] = (u8)y;
        if (spi_cmd(0x2Au, cols, 4) && spi_cmd(0x2Bu, rows, 4)) {
            spi_get(0x2Eu, raw, sizeof(raw));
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
        dog_seen();                          /* a row out: the grab goes on */
    }
    scr_end(&s);
}

static char *put_rx(char *p)
{
    p = put_kd(p, " hz=", rf_hz());
    p = put_kh(p, " lv=", level, 3);
    return p;
}

static u32 batt_last;                   /* the battery as the last report read it */

extern const u8 sys_head[16];           /* sys.ld: the head the core checked, in the flash */

static void report(void)
{
    char t[240], *p = t;

    if (arena_state() != '5')                /* (a module's converter is its own while it runs) */
        batt_last = batt_read();
    p = put_str(p, SYS_PFX "rf=");
    p = put_hex(p, rf_id, 4);
    p = put_kh(p, " r30=", rf_reg(0x30u), 4);
    p = put_kh(p, " spi=", lcd_spi, 8);
    p = put_rx(p);
    p = put_kh(p, " sq=", sq_open, 1);
    p = put_kh(p, " mon=", monitor, 1);
    p = put_kh(p, " tune=", rf_tuned, 1);
    p = put_kh(p, " tkf=", tick_fault, 1);
    p = put_kh(p, " bus=", rf_bus() >> 16, 2);
    p = put_kd(p, " bop=", rf_bus() & 0xFFFFu);
    p = put_kd(p, " ms=", tick_ms());
    p = put_kh(p, " wd=", p33_read(P3_WDT_CON), 2);
    p = put_str(p, " mod=");
    *p++ = arena_state();
    p = put_kh(p, " key=", key, 2);
    p = put_kh(p, " ptt=", ptt, 1);
    p = put_kh(p, " lcdfault=", lcd_fault, 1);
    p = put_kd(p, " bat=", batt_last);
    p = put_kd(p, " mv=", BATT_MV(batt_last));
    p = put_kh(p, " cal=", (u32)cal_ok(), 1);
    p = put_kh(p, " nor=", cal_id(), 6);
    p = put_kh(p, " pam=", rf_tx_pa_max(), 2);
    p = put_kh(p, " icrc=", sys_head[12] | (u32)sys_head[13] << 8, 4);
    *p = 0;
    sys_say(t);
}

u32 sys_batt(void)
{
    batt_last = batt_read();
    return batt_last;
}

/* ---- the receiver: the level and the squelch bit read ten times a second, the speaker on
 * while the squelch is open or monitor is on ---- */
static void rx_read(void)
{
    level = rf_level();
    sq_open = (u8)rf_squelch_open();
}

static void rx_poll(void)
{
    u32 want;

    if (!rf_tuned)
        return;
    rx_read();
    want = monitor || sq_open;
    if (want != audio_on) {
        audio_on = (u8)want;
        rf_audio((int)want);
    }
}

static u32 listen_hz = START_HZ;        /* where the image itself listens (a module may tune away) */

static void rx_tune(u32 hz)
{
    listen_hz = hz;
    if (rf_id != RF_ID)
        return;
    audio_on = 0;
    rf_tuned = (u32)rf_tune(hz);
    rx_poll();
}

/* the short line for measuring: the level again, the chip's noise and glitch readings */
static void rx_say(void)
{
    char t[96], *p = t;

    if (arena_state() == '5')
        rx_read();                           /* a module runs: the audio is its own */
    else
        rx_poll();
    p = put_str(p, SYS_PFX "rx");
    p = put_rx(p);
    p = put_kh(p, " no=", rf_reg(0x65u) & 0x7Fu, 2);
    p = put_kh(p, " gl=", rf_reg(0x63u) & 0xFFu, 2);
    p = put_kh(p, " sq=", sq_open, 1);
    p = put_kd(p, " ms=", tick_ms());
    *p = 0;
    sys_say(t);
}

/* ---- the cable: "BFID", "BFUP", "BFSG", "BFRS", "BFTU" and a frequency in Hz, "BFMO" and 0
 * or 1, anywhere in what arrived ---- */
static volatile u8 want_id, want_update, want_grab, want_rx, want_mon;
static volatile u32 want_hz;

static void cable_rx(void *buf, u32 len)
{
    const u8 *b = buf;

    t_idle = tick_ms();                      /* the cable is busy: no saver under a bench job */
    klock.seen = t_idle;                     /* nor an auto-lock */
    arena_rx(b, len);                        /* the module lines ("BFM..."), whole lines only */
    for (u32 i = 0; i + 4u <= len; i++) {
        if (b[i] != 'B' || b[i + 1] != 'F')
            continue;
        if (b[i + 2] == 'I' && b[i + 3] == 'D')
            want_id = 1;
        if (b[i + 2] == 'U' && b[i + 3] == 'P')
            want_update = 1;
        if (b[i + 2] == 'S' && b[i + 3] == 'G')
            want_grab = 1;
        if (b[i + 2] == 'R' && b[i + 3] == 'S')
            want_rx = 1;
        if (b[i + 2] == 'M' && b[i + 3] == 'O' && i + 4u < len && (b[i + 4] == '0' || b[i + 4] == '1'))
            want_mon = (u8)(2u + b[i + 4] - '0');
        if (b[i + 2] == 'T' && b[i + 3] == 'U') {
            u32 hz = 0, n = 0, k = i + 4u;

            for (; k < len && n < 10u && b[k] >= '0' && b[k] <= '9'; k++, n++)
                hz = hz * 10u + (u32)(b[k] - '0');
            /* the number must end inside what arrived (a line end, say): a frequency cut in
             * two by the cable's timing is not taken for a shorter one */
            if (k < len && n >= 8u && n <= 9u && hz >= RF_MIN_HZ && hz <= RF_MAX_HZ)
                want_hz = hz;
        }
    }
}

/* A hand-over record (core/jl.h), written as the cable loader writes its result: type 0, the
 * result, UART_UPDATA as the kind, a note of ours in the private bytes, the CRC16. RAM lives
 * through a restart of the chip. */
void sys_record(u32 result, u32 note, u32 more)
{
    volatile u16 *rec = (volatile u16 *)((u32)&UPDATA_BEG + 8u);
    const volatile u8 *b = (const volatile u8 *)rec + 2;
    u16 crc = 0;

    for (u32 i = 0; i < sizeof(UPDATA_PARM) / 2u; i++)
        rec[i] = 0;
    rec[2] = (u16)result;
    rec[3] = UART_UPDATA;
    rec[20] = (u16)note;                     /* parm_priv */
    rec[21] = (u16)(note >> 16);
    rec[22] = (u16)more;
    for (u32 n = 0; n < sizeof(UPDATA_PARM) - 2u; n++) {
        crc ^= (u16)(b[n] << 8);
        for (u32 i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (u16)((crc << 1) ^ 0x1021u) : (u16)(crc << 1);
    }
    rec[0] = crc;
}

void sys_record_wipe(void)
{
    volatile u16 *rec = (volatile u16 *)((u32)&UPDATA_BEG + 8u);

    for (u32 i = 0; i < sizeof(UPDATA_PARM) / 2u; i++)
        rec[i] = 0;
}

/* Back to the update core without the keys: the request record, then the chip's soft reset. */
static void update_please(void)
{
    sys_record(UPDATA_REQUEST, 0, 0);
    dog_back();                              /* the update core meets the watchdog it knows */
    p33_or(0xA0u, 0x10u);
    for (;;)
        ;
}

/* the watchdog's supervisor found the base or a module late (tick.c): say so, restart at once.
 * A module's run left its record, so the next boot says "mod hung" and its serial. */
void dog_late(u32 who, u32 quiet_ms)
{
    static u8 dying;
    char t[40], *p;

    if (dying)
        return;
    dying = 1;
    p = put_str(t, SYS_PFX "wdog late ");
    *put_dec(put_str(p, who == WDOG_LATE_MOD ? "mod " : who == WDOG_LATE_BUSY ? "busy " : "base "), quiet_ms) = 0;
    sys_say(t);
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
    sys_record_wipe();                       /* nothing of ours acts at the next power-on */
    pin_out(PORTB_BASE, PIN_PWRHOLD, 0);
}

/* for a RAM module (arena.c) */
void sys_house(void)
{
    knob_poll();
    uart_poll();
    tick_count();
}

u32 sys_keys(void)
{
    u32 k = key_scan();

    return k | ptt_read() << 8 | (u32)klock_down << 10;   /* MM_KEY_LOCKED (image 15) */
}

/* a module runs and polls: what the cable asked that does not disturb it. The report has the
 * frequency the module is on, the level there and the keys as they are now; a tune, monitor
 * and the restart wait until the module has returned. */
void sys_cable(int panel_free)
{
    if (want_id) {
        want_id = 0;
        if (rf_id == RF_ID)
            rx_read();
        key = key_scan();
        ptt = ptt_read();
        report();
    }
    if (want_rx) {
        want_rx = 0;
        rx_say();
    }
    if (want_grab && panel_free) {
        want_grab = 0;
        grab();
    }
}

/* MENU (image 10): held MENU_LONG_MS it opens the launcher (or closes it); let go sooner it
 * acts then: monitor here, run the chosen app in the launcher */
#define MENU_LONG_MS 1000u
static u8 menu_st;                 /* 0 up, 1 down and timed, 2 acted on (or not seen coming down) */
static u32 menu_t;
static u8 want_app;                /* 1 + the app to run, for the main loop */

/* a key that came down: what it does */
static void key_down(u32 k, u32 now)
{
    if (k == 0x03u) {                        /* MENU: when it is let go, or held */
        menu_st = 1;
        menu_t = now;
        return;
    }
    if (launcher) {
        if (k == 0x02u && app_sel)               /* UP */
            app_sel--;
        else if (k == 0x01u && app_sel + 1u < app_n)
            app_sel++;
        return;
    }
    if (rf_id != RF_ID)
        return;
    if (k == 0x02u || k == 0x01u) {          /* UP, DOWN */
        u32 hz = rf_hz() + (k == 0x02u ? STEP_HZ : 0u - STEP_HZ);

        if (hz >= RF_MIN_HZ && hz <= RF_MAX_HZ)
            rx_tune(hz);
    } else if (k == 0x00u) {                 /* EXIT */
        rx_tune(START_HZ);
    }
}

/* a key that was let go: MENU's short press, the launcher's digits and EXIT */
static void key_up(u32 k)
{
    if (k == 0x03u) {
        if (menu_st == 1) {
            if (launcher) {
                want_app = (u8)(1u + app_num[app_sel]);
                if (want_app == 1u)
                    launcher = 0;            /* 0 ARENA: this screen, drawn before the report */
            } else if (rf_id == RF_ID) {
                monitor = !monitor;
                rx_poll();
            }
        }
        menu_st = 0;
        return;
    }
    if (!launcher)
        return;
    if (k == 0x00u || k == 0x20u)            /* EXIT, 0: this screen */
        launcher = 0;
    else if (k == 0x33u || k == 0x32u || k == 0x31u)   /* 1 2 3 */
        want_app = (u8)(1u + 1u + (0x33u - k));
    else if (k == 0x23u || k == 0x22u || k == 0x21u)   /* 4 5 6 */
        want_app = (u8)(1u + 4u + (0x23u - k));
    else if (k == 0x13u)                     /* 7 */
        want_app = 1u + 7u;
}

/* the BOOTING record (core/jl.h) the trial core left when it started this image at power-on:
 * the image has run BOOT_OK_MS, so a restart from now on starts it again */
#define BOOT_OK_MS 3000u
static void boot_ok(void)
{
    const UPDATA_PARM *r = UPDATA_FLAG_ADDR;

    if (r->parm_result == UPDATA_BOOTING)
        sys_record_wipe();
}

#define HOUSE_MS 5u                /* the watchdog and the knob */
#define KEYS_MS 10u                /* a scan of the keys; two alike before a change counts */
#define RX_MS 100u                 /* the level and the squelch */
#define DRAW_MS 500u               /* the level on the screen follows no faster than this */
#define REPEAT_FIRST_MS 400u       /* UP or DOWN held: the first repeat, then one every */
#define REPEAT_MS 100u

/* a module ran (from the cable or the launcher): the receiver as it was before it, the
 * launcher when MENU held stopped it (the caller reads the keys, then draws and reports) */
static void after_module(void)
{
    if (rf_id == RF_ID)
        rf_audio(0);
    rx_tune(listen_hz);
    if (arena_menu) {
        arena_menu = 0;
        menu_st = 2;                         /* MENU is still down: its letting go does nothing */
        launcher_open();
    }
}

int main(void)
{
    static const uart_update_cfg cable = { 62, 61, 0, 0x11 };   /* DM in, DP out, as the core */
    static const char restart[] = SYS_PFX "restart";
    u32 last_key = KEY_NONE, last_ptt = 0;
    u32 t_house = 0, t_keys = 0, t_rx = 0, t_draw = 0, t_repeat = 0;
    u8 booted = 0;

    pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
    pin_in_pullup(PORTB_BASE, PIN_PWROFF);
    tick_init();
    dog_start();                             /* from here only the supervisor feeds it */
    keylock_init(&klock, 0);                 /* before any key scan */
    arena_start();
    rf_pins();
    key_pins();
    rf_id = rf_init();                       /* the speaker pins low first, then the chip */
    uart_hw_init(&cable, cable_rx);
    rx_tune(START_HZ);
    if (arena_menu) {                        /* the watchdog ended a module MENU had stopped */
        arena_menu = 0;
        launcher_open();
    }
    screen();
    pin_out(PORTB_BASE, PIN_BL, 1);
    panel_id();
    cal_load();                              /* (the display is up: SPI1 is set, and the flash is on it) */
    prefs_load();
    sys_setting(PREF_LOCK, -1, 0);           /* the auto-lock and the timeout from them */
    key = key_scan();
    ptt = ptt_read();
    last_key = key;
    last_ptt = ptt;
    report();
    {
        u32 hung = arena_hung();

        if (hung) {                          /* the watchdog ended a module: say which */
            char t[40], *p = put_str(t, SYS_PFX "mod hung ");

            *put_hex(p, hung, 8) = 0;
            sys_say(t);
        }
        bt_crumb_say();                      /* and where its Bluetooth run was, if it had one */
    }

    for (;;) {
        u32 now;

        dog_seen();                          /* the main loop goes round */
        uart_poll();
        now = tick_ms();
        if (now - t_house >= HOUSE_MS) {
            t_house = now;
            knob_poll();
        }
        if (!booted && now >= BOOT_OK_MS) {
            booted = 1;
            boot_ok();
        }
        if (now - t_keys >= KEYS_MS) {
            u32 k = key_scan(), t = ptt_read();

            t_keys = now;
            if (k != KEY_NONE || t)
                t_idle = now;
            else if (pref_v[2] && now - t_idle >= pref_v[2] * 10000u && now - klock.seen >= pref_v[2] * 10000u) {
                u32 n = saver_app();         /* idle (locked keys count too): the stored SAVER app */

                t_idle = now;
                if (n) {
                    want_app = (u8)(1u + n);
                    saver_on = 1;
                }
            }
            if (klock_said) {
                char ln[28];

                if (klock_said == 1) {       /* "locked" is the tail of "unlocked" */
                    *put_str(put_str(ln, SYS_PFX "keylock "), &"unlocked"[keylock_locked(&klock) ? 2 : 0]) = 0;
                    sys_say(ln);
                }
                klock_said = 0;
                screen();
                t_draw = now;
            }
            if ((k != key || t != ptt) && k == last_key && t == last_ptt) {
                if (k != key && key != KEY_NONE && key != KEY_MANY)
                    key_up(key);
                if (k != key && k != KEY_NONE && k != KEY_MANY && !t)
                    key_down(k, now);
                key = k;
                ptt = t;
                t_repeat = now + REPEAT_FIRST_MS;
                screen();
                t_draw = now;
                report();
            } else if ((key == 0x02u || key == 0x01u) && !ptt && k == key && (int)(now - t_repeat) >= 0) {
                key_down(key, now);
                t_repeat = now + REPEAT_MS;
                screen();
                t_draw = now;
            }
            last_key = k;
            last_ptt = t;
            if (key == 0x03u && menu_st == 1 && now - menu_t >= MENU_LONG_MS) {
                menu_st = 2;                 /* MENU held: the launcher, or out of it */
                if (launcher)
                    launcher = 0;
                else
                    launcher_open();
                screen();
                t_draw = now;
                report();                    /* drawn: a line to say so */
            }
        }
        if (want_app) {
            u32 n = want_app - 1u, ran = 0;

            want_app = 0;
            saver_on = 0;                    /* (cleared before the next scan sees it) */
            if (n == 0) {
                launcher = 0;                /* 0 ARENA: this screen */
            } else if (arena_launch(n) == 1) {
                after_module();
                now = tick_ms();
                key = last_key = key_scan();
                ptt = last_ptt = ptt_read();
                t_keys = t_rx = t_house = t_idle = now;
                ran = 1;
            }
            screen();
            t_draw = now;
            if (ran)
                report();
        }
        if (now - t_rx >= RX_MS) {
            u32 was_open = sq_open;

            t_rx = now;
            rx_poll();
            if (!launcher && rf_tuned && (sq_open != was_open || ((level >> 1) != (shown_level >> 1) && now - t_draw >= DRAW_MS))) {
                screen();
                t_draw = now;
            }
        }
        if (want_hz) {
            u32 hz = want_hz;

            want_hz = 0;
            rx_tune(hz);
            screen();
            t_draw = now;
            report();
        }
        if (want_mon) {
            monitor = (u8)(want_mon & 1u);
            want_mon = 0;
            rx_poll();
            screen();
            t_draw = now;
            report();
        }
        if (want_rx) {
            want_rx = 0;
            rx_say();
        }
        if (arena_poll()) {
            after_module();
            now = tick_ms();
            key = last_key = key_scan();
            ptt = last_ptt = ptt_read();
            screen();
            t_draw = t_keys = t_rx = t_house = t_idle = now;
            report();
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
            rf_audio(0);                     /* the core does not know the speaker */
            sys_say(restart);
            lcd_wait(30);                    /* 3 ms: the last byte leaves the pin before the reset */
            update_please();
        }
    }
}
