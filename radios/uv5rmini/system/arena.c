/* SPDX-License-Identifier: MIT
 * The RAM arena: a signed module comes over the cable into RAM, runs once, and is dropped.
 * Nothing is written to the chip's own flash, so a test costs seconds instead of a flash (the
 * apps below, image 10, are kept in the settings flash's upper megabyte, store.c).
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
 * Image 10 keeps apps in the settings flash (store.c) and the launcher runs them:
 *   BFMS n NAME          what was just loaded (BFML, BFMD; no BFMR) kept as app n (1..7): a
 *                        module empties the place and is its app, under NAME; data (M5D,
 *                        store.c) goes behind the app's module      -> BFSY n ms n ok llllll
 *   BFMZ n               app n taken away                          -> BFSY n mz n ok
 *   BFMQ                 the apps kept                             -> BFSY n apps 1=NAME 2=- ...
 *   BFMA n               app n run, as the launcher runs it        -> BFSY n app n NAME, then as
 *                        BFMR (its serial need not be newer: an app runs again and again)
 *                        "no -c" in place of "ok" (store.h's errors)
 * MENU held for a second while a module runs asks it to stop, as BFMX does, and the launcher
 * comes up when it has returned (or after the watchdog's restart, from the record); MENU
 * pressed for less reaches the module when it is let go.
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
#include "store.h"
#include "../mod/mini_mod.h"
#include "../../../c/common/mod_core.h"

#define ARENA ((u8 *)MM_ARENA)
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

/* a request about the apps from the cable, for arena_poll: 'S' keep, 'Z' take away, 'Q' list,
 * 'A' run */
static volatile u8 op_kind, op_slot;
static char op_name[STORE_NAME + 1];
u8 arena_menu;                     /* main.c: the launcher is wanted */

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
            || len < MC_HDR + 2u + MC_TAG || len > MM_ARENA_SIZE) {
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
    case 'S':
    case 'Z':
    case 'A':
        len = p[-1];
        if (state == RUNNING || op_kind || p + 1 >= end || *p != ' ' || p[1] < '1' || p[1] > '0' + STORE_APPS)
            break;
        op_slot = (u8)(p[1] - '0');
        op_kind = (u8)len;
        len = 0;
        if (p + 2 < end && p[2] == ' ')
            for (p += 3; p < end && len < STORE_NAME; p++)
                op_name[len++] = (char)*p;
        op_name[len] = 0;
        break;
    case 'Q':
        if (state != RUNNING && !op_kind)
            op_kind = 'Q';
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
static u32 run_serial, run_found;  /* the running module's serial, the watchdog as found */

/* MENU while a module runs (image 10): held MENU_LONG_MS it stops the module and the launcher
 * comes up; let go sooner, the module sees it then, for MENU_PASS_MS. A module that has not
 * asked for the keys for KEYS_IDLE_MS gets them looked at in its poll. */
#define MENU_LONG_MS 1000u
#define MENU_PASS_MS 120u
#define KEYS_IDLE_MS 100u
static u8 menu_st;                 /* 0 up, 1 down (kept from the module), 2 let go short, 3 acted on */
static u32 menu_t, keys_t;

static u32 keys_seen(u32 k)
{
    u32 now = tick_ms();

    keys_t = now;
    if ((k & 0xFFu) == MM_KEY_MENU) {
        if (menu_st == 0 || menu_st == 2) {
            menu_st = 1;
            menu_t = now;
        } else if (menu_st == 1 && now - menu_t >= MENU_LONG_MS) {
            menu_st = 3;
            arena_menu = 1;
            if (!stop_asked) {
                stop_ms = now;
                stop_asked = 1;
            }
            /* a module that only the watchdog ends: the launcher after the restart too */
            sys_record(UPDATA_AGAIN, run_serial, WDT_KEPT | 0x80u | run_found);
        }
        return k | 0xFFu;
    }
    if (menu_st == 1) {
        menu_st = 2;
        menu_t = now;
    }
    if (menu_st == 2 && now - menu_t < MENU_PASS_MS)
        return (k & ~0xFFu) | MM_KEY_MENU;
    menu_st = 0;
    return k;
}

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
    if (tick_ms() - keys_t >= KEYS_IDLE_MS)
        keys_seen(sys_keys());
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
    return keys_seen(sys_keys());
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

/* level 7 (image 10): the data an app keeps beside it in the settings flash (store.c), which
 * shares SPI1 with the panel: nothing while a block of pixels is open */
static uint32_t api_app_data(uint32_t off, void *buf, uint32_t n)
{
    rf_tx_poll();
    return n && win_open ? 0 : store_data(off, buf, n);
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
    .app_data = api_app_data,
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
    return put(put(t, SYS_PFX), what);
}

static char *put_err(char *p, int code)
{
    u32 c = (u32)(-code);

    p = put(p, "no -");
    if (c >= 10u)
        *p++ = (char)('0' + c / 10u % 10u);
    *p++ = (char)('0' + c % 10u);
    *p = 0;
    return p;
}

static void refuse(int code)
{
    char t[40];

    put_err(head(t, "mod "), code);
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
        if ((r->parm_priv[5] << 8) == WDT_KEPT) {
            wdt_set(r->parm_priv[4] & 0x3Fu);
            arena_menu = r->parm_priv[4] >> 7;    /* MENU held had stopped it: the launcher */
        }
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

/* the module checked in the arena: run it once */
static void run_it(void)
{
    char t[48];
    u32 entry = (u32)ARENA[6] | (u32)ARENA[7] << 8;
    int r;

    run_serial = (u32)ARENA[8] | (u32)ARENA[9] << 8 | (u32)ARENA[10] << 16 | (u32)ARENA[11] << 24;
    *put_hex(head(t, "mod run "), run_serial, 8) = 0;
    sys_say(t);
    back_hz = rf_hz();
    stop_asked = 0;
    menu_st = 0;
    keys_t = tick_ms();
    run_found = p33_read(P3_WDT_CON) & 0x3Fu;
    wdt_set(WDT_4S);
    sys_record(UPDATA_AGAIN, run_serial, WDT_KEPT | run_found);
    state = RUNNING;
    win_open = 0;
    r = ((int (*)(const mm_api_t *))(ARENA + MC_HDR + entry))(&mm_image_api);
    rf_tx_off();                                 /* keyed down, whatever the module left */
    state = IDLE;
    store_close();
    sys_record_wipe();
    wdt_set(run_found);
    lcd_window_end();
    last = '2';
    *put_hex(head(t, "mod end "), (u32)r, 8) = 0;
    sys_say(t);
}

int arena_launch(u32 n)
{
    struct app_head h;
    char t[48], *p = head(t, "app ");
    int r;

    if (state == RUNNING)
        return 0;
    state = IDLE;                                /* a module half sent on the cable is dropped */
    *p++ = (char)('0' + n);
    *p++ = ' ';
    *p = 0;
    wdt_clear();
    r = store_load(n, ARENA, MM_ARENA_SIZE, &h);
    if (r < 0) {
        put_err(p, r);
        last = '3';
        sys_say(t);
        return r;
    }
    *put(p, h.name) = 0;
    sys_say(t);
    run_it();
    return 1;
}

/* the apps' names, for the launcher (main.c) and the cable: "-" for none */
void arena_app_name(u32 n, char *out)
{
    struct app_head h;

    *put(out, store_head(n, &h) ? h.name : "-") = 0;
}

static void apps_op(u32 kind, u32 n)
{
    char t[160], *p = t;
    int r;

    if (kind == 'Q') {
        p = head(t, "apps");
        for (u32 i = 1; i <= STORE_APPS; i++) {
            *p++ = ' ';
            *p++ = (char)('0' + i);
            *p++ = '=';
            arena_app_name(i, p);
            while (*p)
                p++;
        }
        sys_say(t);
        return;
    }
    if (kind == 'S')
        r = state != LOADING || got_len != want_len ? -1 : store_put(n, ARENA, got_len, op_name);
    else
        r = store_wipe(n);
    p = head(t, kind == 'S' ? "ms " : "mz ");
    *p++ = (char)('0' + n);
    *p++ = ' ';
    if (r < 0) {
        put_err(p, r);
    } else {
        p = put(p, "ok");
        if (kind == 'S')
            p = put_hex(put(p, " "), got_len, 6);
        *p = 0;
    }
    sys_say(t);
}

int arena_poll(void)
{
    char t[48], *p;
    u32 code, kind;
    int r;

    if (ans_kind) {
        u32 ok = ans_ok, val = ans_val;

        kind = ans_kind;
        ans_kind = 0;
        p = put_hex(head(t, kind == 1u ? "ml " : "md "), val, 5);
        *put(p, ok ? " ok" : " no") = 0;
        sys_say(t);
    }
    kind = op_kind;
    if (kind) {
        u32 n = op_slot;

        op_kind = 0;
        if (kind == 'A')
            return arena_launch(n) == 1;
        apps_op(kind, n);
        return 0;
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
    wdt_clear();
    r = MC_HDR + code + MC_TAG == want_len ? mc_check(ARENA, want_len, "M5M", MM_LEVEL) : MC_BAD_HDR;
    wdt_clear();
    if (r != MC_READY) {
        refuse(r);
        return 0;
    }
    run_it();
    return 1;
}
