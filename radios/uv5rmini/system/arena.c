/* SPDX-License-Identifier: MIT
 * The RAM arena: a signed module comes over the cable into RAM, runs once, and is dropped.
 * Nothing is written to either flash, so a test costs seconds instead of a flash.
 *
 * The module is c/common/mod_core.h's image (16-byte header with the magic M5M, the code,
 * an 8-byte SipHash-2-4 tag under the radio's module key), built for the arena's address
 * (mod/mini_mod.h, tools/mini_mod.py). An image without a key (the placeholder still in it)
 * refuses every module; the key goes in when the image is staged for a flash.
 *
 * The cable, one line each, the next one sent when the answer is in:
 *   BFML llll            a module of llll bytes (hex) follows      -> BFSY n ml lllll ok
 *   BFMD oooo hh.. cccc  bytes for offset oooo, their CRC16        -> BFSY n md ooooo ok
 *                        (ooooo: how far the module is in now; the offsets go up in order,
 *                        the last line sent again is taken as said twice)
 *   BFMR                 check it and run it                       -> BFSY n mod run ssssssss
 *                        then the module's own lines, then            BFSY n mod end rrrrrrrr
 *                        or, refused:                                 BFSY n mod no -4
 *                        (-1 not all there, -3 header, -4 tag, -5 no key in this image,
 *                        -6 its serial is not newer than the last one run)
 *   BFMX                 ask the running module to stop (its poll says so); one that goes on
 *                        for two more seconds is left to the watchdog
 * "no" in place of "ok" when a line is not taken.
 *
 * A module that hangs: before one runs, the watchdog is set to 4 s (as JieLi's wdt_init sets
 * it: P3_WDT_CON written 0, then the time, 0x0C; bit 4 switches it on, bit 6 feeds it) and a
 * record is left where the update core looks (UPDATA_AGAIN, core/jl.h) with the module's
 * serial and what the watchdog's register held before. A restart that finds it starts this
 * image again, once, and the image says "BFSY n mod hung ssssssss". The record is taken away
 * when the module returns, and either way the watchdog is put back as it was found. */
#include "arena.h"
#include "rf.h"
#include "tick.h"
#include "enc.h"
#include "../mod/mini_mod.h"
#include "../../../c/common/mod_core.h"

#define ARENA ((u8 *)MM_ARENA)
#define IMAGE_MAX (MC_HDR + 0xFFFFu + MC_TAG)
#define LINE_MAX 300u              /* a BFMD line carries up to 128 bytes */
#define DATA_MAX 128u
#define STOP_GRACE_MS 2000u
/* (image 9) while the module is keyed the grace waits for the over to end (an ID in Morse at a
 * stop takes about 4 s), but never past one more transmit cap: the over is cut at RF_TX_MAX_MS */
#define STOP_GRACE_MAX_MS (STOP_GRACE_MS + RF_TX_MAX_MS)

enum { IDLE, LOADING, RUNNING };
static u8 state, last = '0';       /* last: what the report's mod= says */
static u32 want_len, got_len;
static volatile u8 want_run, stop_asked;
static u32 stop_ms, back_hz, hung_serial;
/* the answer the cable is owed: 1 "ml", 2 "md" */
static volatile u8 ans_kind, ans_ok;
static volatile u32 ans_val;

static u8 line[LINE_MAX];
static u32 line_n;
static u8 line_over;

static int hexv(u32 c)
{
    if (c >= '0' && c <= '9')
        return (int)(c - '0');
    c |= 0x20u;
    if (c >= 'a' && c <= 'f')
        return (int)(c - 'a' + 10u);
    return -1;
}

/* a hex number of 1 to 8 digits at *p; -1 when there is none */
static int hexnum(const u8 **p, const u8 *end, u32 *out)
{
    const u8 *q = *p;
    u32 v = 0, n = 0;

    while (q < end && hexv(*q) >= 0 && n < 8u) {
        v = v << 4 | (u32)hexv(*q++);
        n++;
    }
    if (!n || (q < end && hexv(*q) >= 0))
        return -1;
    *p = q;
    *out = v;
    return 0;
}

static u32 crc16(const u8 *b, u32 n)
{
    u32 crc = 0;

    while (n--) {
        crc ^= (u32)*b++ << 8;
        for (u32 i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x1021u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
    }
    return crc;
}

static void answer(u32 kind, u32 ok, u32 val)
{
    ans_val = val;
    ans_ok = (u8)ok;
    ans_kind = (u8)kind;
}

static void take_data(const u8 *p, const u8 *end)
{
    static u8 data[DATA_MAX];
    u32 off, crc, n = 0;

    if (state != LOADING || hexnum(&p, end, &off) || p >= end || *p++ != ' ')
        goto no;
    while (p + 1 < end && hexv(p[0]) >= 0 && hexv(p[1]) >= 0) {
        if (n >= DATA_MAX)
            goto no;
        data[n++] = (u8)(hexv(p[0]) << 4 | hexv(p[1]));
        p += 2;
    }
    if (!n || p >= end || *p++ != ' ' || hexnum(&p, end, &crc) || crc != crc16(data, n))
        goto no;
    if (off + n == got_len) {                    /* the line before, said again */
        answer(2, 1, got_len);
        return;
    }
    if (off != got_len || off + n > want_len)
        goto no;
    for (u32 i = 0; i < n; i++)
        ARENA[off + i] = data[i];
    got_len += n;
    answer(2, 1, got_len);
    return;
no:
    answer(2, 0, got_len);
}

static void take_line(const u8 *p, const u8 *end)
{
    u32 len;

    for (;; p++) {                               /* "BFM" anywhere in the line */
        if (p + 4 > end)
            return;
        if (p[0] == 'B' && p[1] == 'F' && p[2] == 'M')
            break;
    }
    p += 4;
    switch (p[-1]) {
    case 'L':
        if (state == RUNNING || p >= end || *p++ != ' ' || hexnum(&p, end, &len)
            || len < MC_HDR + 2u + MC_TAG || len > IMAGE_MAX || len > MM_ARENA_SIZE) {
            answer(1, 0, 0);
            break;
        }
        state = LOADING;
        want_len = len;
        got_len = 0;
        answer(1, 1, len);
        break;
    case 'D':
        if (p < end && *p == ' ')
            take_data(p + 1, end);
        else
            answer(2, 0, got_len);
        break;
    case 'R':
        if (state != RUNNING)
            want_run = 1;
        break;
    case 'X':
        if (state == RUNNING && !stop_asked) {
            stop_ms = tick_ms();
            stop_asked = 1;
        }
        break;
    default:
        break;
    }
}

void arena_rx(const u8 *b, u32 len)
{
    for (u32 i = 0; i < len; i++) {
        u32 c = b[i];

        if (c == '\r' || c == '\n') {
            if (line_n && !line_over)
                take_line(line, line + line_n);
            line_n = 0;
            line_over = 0;
        } else if (line_n < LINE_MAX) {
            line[line_n++] = (u8)c;
        } else {
            line_over = 1;
        }
    }
}

/* ---- what a module may call ---- */
/* The watchdog's register: bit 4 lets it run, the low four bits are its time (2^n ms), bit 5
 * its interrupt mode. A module's run sets 4 s; the run's end puts back what the image found,
 * and so does the start after a module was ended by it (the record carries what was found).
 * The update core and the loader behind it then meet the watchdog they always met. */
#define WDT_4S       0x1Cu
#define WDT_KEPT     0xA500u            /* marks the found value in the record */

static void wdt_set(u32 con)
{
    p33_and(P3_WDT_CON, 0xEFu);
    p33_write(P3_WDT_CON, 0);
    p33_write(P3_WDT_CON, con & 0x2Fu);
    if (con & 0x10u)
        p33_or(P3_WDT_CON, 0x10u);
    wdt_clear();
}

static u8 win_open;            /* a module's block of pixels is open on the panel */

/* Everything a module can call looks at the transmitter's time first (rf_tx_poll keys down
 * when it is up), so a keyed module that still calls the image cannot stay keyed. */
static int api_poll(void)
{
    int keyed = rf_tx_poll();
    u32 since = tick_ms() - stop_ms;

    if (stop_asked && (since > STOP_GRACE_MAX_MS || (!keyed && since > STOP_GRACE_MS))) {
        rf_tx_off();
        for (;;)                                 /* it would not stop: the watchdog's */
            ;
    }
    if (sys_q_live)
        sys_pump();
    sys_house();
    sys_cable(!win_open);
    return stop_asked;
}

static void api_say(const char *s)
{
    rf_tx_poll();
    sys_say(s);
    rf_tx_poll();
}

static uint32_t api_ticks(void)
{
    rf_tx_poll();
    if (sys_q_live)
        sys_pump();
    return tick_100us();
}

static uint16_t api_fd_read(uint8_t reg)
{
    rf_tx_poll();
    return (uint16_t)rf_reg(reg);
}

static int api_fd_write(uint8_t reg, uint16_t v)
{
    rf_tx_poll();
    return rf_poke(reg, v);
}

static uint32_t api_rx_hz(void) { return back_hz; }

static uint32_t api_ms(void)
{
    rf_tx_poll();
    if (sys_q_live)
        sys_pump();
    return tick_ms();
}

static uint32_t api_keys(void)
{
    rf_tx_poll();
    return sys_keys();
}

static void api_speaker(int on) { rf_audio(on); }

static void api_lines(const char *const *lines, uint32_t n)
{
    rf_tx_poll();
    lcd_text(lines, n);
    rf_tx_poll();
}

/* keyed, the waits are cut finer: the time limit is then met within 10 ms */
static void api_delay_us(uint32_t us)
{
    while (us) {
        u32 n = rf_tx_poll() ? 10000u : 50000u;

        if (n > us)
            n = us;
        tick_delay_us(n);
        us -= n;
        api_poll();
    }
}

static void api_tune(uint32_t hz, int wide)
{
    (void)wide;
    wdt_clear();
    rf_tx_off();
    if (hz >= RF_MIN_HZ && hz <= RF_MAX_HZ)
        rf_tune(hz);
}

#define HOP_SETTLE_MAX_US 100000u

static void api_hop(uint32_t hz, uint32_t settle_us)
{
    wdt_clear();
    rf_tx_off();
    if (!rf_hop(hz))
        return;
    if (settle_us)
        tick_delay_us(settle_us > HOP_SETTLE_MAX_US ? HOP_SETTLE_MAX_US : settle_us);
}

static int api_tx_on(uint32_t max_ms, uint32_t pa)
{
    wdt_clear();
    return rf_tx_on(max_ms, pa);
}

static void api_tx_off(void)
{
    rf_tx_off();
    wdt_clear();
}

static uint32_t api_tx_pa_max(void) { return rf_tx_pa_max(); }

static uint32_t api_batt(void)
{
    rf_tx_poll();
    return sys_batt();
}

static void api_fill(int x, int y, int w, int h, uint16_t rgb565)
{
    rf_tx_poll();
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (w > 0 && h > 0)
        lcd_fill((u32)x, (u32)y, (u32)w, (u32)h, rgb565);
}

static void api_px_begin(int x, int y, int w, int h)
{
    if (x < 0 || y < 0 || w <= 0 || h <= 0)
        x = 128, y = 128, w = h = 1;             /* nothing: a window is not clipped by halves */
    lcd_window((u32)x, (u32)y, (u32)w, (u32)h);
    win_open = 1;
}

static void api_px_put(const uint16_t *px, int n)
{
    rf_tx_poll();
    if (n > 0)
        lcd_pixels(px, (u32)n);
}

static void api_px_end(void)
{
    lcd_window_end();
    win_open = 0;
}

/* level 6 (image 9): sotto squish (enc.c), and the radio chip's bus timed again (rf.c) */
static const mm_enc_api_t enc_api = {
    .state_bytes = enc_state_bytes,
    .open = enc_open,
    .block = enc_block,
    .flush = enc_flush,
    .pop = enc_pop,
    .close = enc_close,
};

static void api_say_q(const char *s)
{
    rf_tx_poll();
    sys_say_q(s);
}

static uint32_t api_bus_retime(void)
{
    if (rf_tx_poll())
        return 0;
    return rf_bus_retime();
}

extern const mm_bt_api_t bt_api;            /* bt.c */
const mm_api_t mm_image_api = {
    .abi = MM_ABI,
    .level = MM_LEVEL,
    .say = api_say,
    .ticks = api_ticks,
    .fd_read = api_fd_read,
    .fd_write = api_fd_write,
    .delay_us = api_delay_us,
    .tune = api_tune,
    .rx_hz = api_rx_hz,
    .ms = api_ms,
    .arena_end = MM_ARENA + MM_ARENA_SIZE,
    .poll = api_poll,
    .keys = api_keys,
    .speaker = api_speaker,
    .lines = api_lines,
    .fill = api_fill,
    .px_begin = api_px_begin,
    .px_put = api_px_put,
    .px_end = api_px_end,
    .hop = api_hop,
    .tx_on = api_tx_on,
    .tx_off = api_tx_off,
    .tx_pa_max = api_tx_pa_max,
    .batt = api_batt,
    .bt = &bt_api,
    .enc = &enc_api,
    .bus_retime = api_bus_retime,
    .say_q = api_say_q,
};

/* ---- the lines it says ---- */
static char *put(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_hex(char *p, u32 v, u32 digits)
{
    while (digits--) {
        u32 d = (v >> (4u * digits)) & 15u;

        *p++ = (char)(d < 10u ? '0' + d : 'A' + d - 10u);
    }
    return p;
}

static char *head(char *t, const char *what)
{
    char *p = put(t, "BFSY 0 ");

    t[5] = SYS_BUILD;
    return put(p, what);
}

static void refuse(int code)
{
    char t[40], *p = head(t, "mod no -");

    *p++ = (char)('0' + (u32)(-code) % 10u);
    *p = 0;
    last = '3';
    sys_say(t);
}

void arena_start(void)
{
    const UPDATA_PARM *r = UPDATA_FLAG_ADDR;

    if (r->parm_crc == 0 && r->parm_type == 0 && r->parm_result == UPDATA_AGAIN && r->magic == TRIAL_WHY_AGAIN) {
        hung_serial = (u32)r->parm_priv[0] | (u32)r->parm_priv[1] << 8 | (u32)r->parm_priv[2] << 16
                      | (u32)r->parm_priv[3] << 24;
        last = '4';
        if ((r->parm_priv[5] << 8) == WDT_KEPT)
            wdt_set(r->parm_priv[4]);
        sys_record_wipe();
    }
}

u32 arena_hung(void)
{
    u32 s = hung_serial;

    hung_serial = 0;
    return s;
}

char arena_state(void) { return state == LOADING ? '1' : state == RUNNING ? '5' : (char)last; }

int arena_poll(void)
{
    char t[48], *p;
    u32 code, entry, serial, found;
    int r;

    if (ans_kind) {
        u32 kind = ans_kind, ok = ans_ok, val = ans_val;

        ans_kind = 0;
        p = put_hex(head(t, kind == 1u ? "ml " : "md "), val, 5);
        *put(p, ok ? " ok" : " no") = 0;
        sys_say(t);
    }
    if (!want_run)
        return 0;
    want_run = 0;
    if (state != LOADING || got_len != want_len) {
        refuse(-1);
        return 0;
    }
    state = IDLE;
    code = (u32)ARENA[4] | (u32)ARENA[5] << 8;
    entry = (u32)ARENA[6] | (u32)ARENA[7] << 8;
    serial = (u32)ARENA[8] | (u32)ARENA[9] << 8 | (u32)ARENA[10] << 16 | (u32)ARENA[11] << 24;
    wdt_clear();
    r = MC_HDR + code + MC_TAG == want_len ? mc_check(ARENA, want_len, "M5M", MM_LEVEL) : MC_BAD_HDR;
    wdt_clear();
    if (r != MC_READY) {
        refuse(r);
        return 0;
    }
    *put_hex(head(t, "mod run "), serial, 8) = 0;
    sys_say(t);
    back_hz = rf_hz();
    stop_asked = 0;
    found = p33_read(P3_WDT_CON) & 0x3Fu;
    wdt_set(WDT_4S);
    sys_record(UPDATA_AGAIN, serial, WDT_KEPT | found);
    state = RUNNING;
    win_open = 0;
    r = ((int (*)(const mm_api_t *))(ARENA + MC_HDR + entry))(&mm_image_api);
    rf_tx_off();                                 /* keyed down, whatever the module left */
    state = IDLE;
    sys_record_wipe();
    wdt_set(found);
    lcd_window_end();
    last = '2';
    *put_hex(head(t, "mod end "), (u32)r, 8) = 0;
    sys_say(t);
    return 1;
}
