/* SPDX-License-Identifier: MIT
 * Apps in the settings flash (image 10): the launcher's SURF, RAGTIME, SOTTO and the rest are
 * signed RAM modules kept in the upper megabyte of the external SPI NOR (2 MB, on SPI1 with the
 * display, platform/setflash.h), and loaded into the arena as if the cable had sent them.
 *
 * The chip. The GPL firmware for this board keeps its channels, settings and messages under
 * 0x100000 and refuses to read or write above it; the factory's calibration is at 0xF000. This
 * file erases and writes nothing outside STORE_BASE .. STORE_END (every erase and write checks
 * it), and it writes there only after it has read the whole megabyte blank once, when it
 * leaves its mark ("BFST") in the first sector. A megabyte found not blank is never written
 * (ST_NOT_OURS). Commands: 06 write enable, 05 status, 20 erase 4 KB, 02 write a page, the read
 * of setflash.h; the GPL firmware uses the same on this chip.
 *
 * An app's place (STORE_SLOT, 128 KB) begins with its head (struct app_head, a page to
 * itself); the module's image (c/common/mod_core.h, magic M5M, signed) starts at the next page,
 * and for an app that has one, its data follows the module directly:
 *   0  "M5D", 1        (ABI)
 *   4  u32 length      of the data itself
 *   8  u32 serial, u32 0
 *   16 the data, then its SipHash-2-4 tag under the module key (over the 16 + length bytes)
 * They come over the cable one after the other (each up to the arena's size): the module
 * empties the whole place, so the data can go behind it later; data where the flash is not
 * blank behind the module is refused. The head is written last, so an app whose writing was
 * cut off is no app. The data stays in
 * the flash: a module reads it with api->app_data (level 7), which store_data serves after
 * store_load checked its tag right through. A module from the store is checked as one from the
 * cable, but for its serial: an app runs again and again.
 *
 * The key: this file takes c/common/mod_core.c in, so the image has one copy of the key's
 * placeholder (where tools/mini_image.py key writes the key) and the streaming tag below can
 * use it. */
#include "store.h"
#include "tick.h"
#include "../mod/mini_mod.h"
#include "../platform/setflash.h"
#include "../../../c/common/mod_core.c"

#define ROOT_MAGIC 0x54534642u     /* "BFST" */
#define APP_MAGIC  0x50414642u     /* "BFAP" */
#define SECTOR     0x1000u

static u32 crc16_more(u32 crc, const u8 *b, u32 n)
{
    while (n--) {
        crc ^= (u32)*b++ << 8;
        for (u32 i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x1021u) & 0xFFFFu : (crc << 1) & 0xFFFFu;
    }
    return crc;
}

static u32 le32(const u8 *p) { return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24; }

/* ---- the chip: a command with its address, bytes out and bytes in, the display unselected;
 * 0 when SPI1 is not as the display code leaves it or did not finish a byte ---- */
static __attribute__((noinline)) int put1(u32 b) { return sf_put(b); }

static int nor_xfer(u32 cmd, u32 addr, int with_addr, const u8 *out, u32 n_out, u8 *in, u32 n_in)
{
    u32 con = SPI1_CON;
    int ok;

    tick_count();                  /* the clock kept through long scans (the timer turns in 1.4 s) */
    if (!(con & SPI_CON_ON) || !(con & SPI_CON_BIDIR) || (con & (SPI_CON_IN | SPI_CON_SLAVE | SPI_CON_WIDTH)))
        return 0;
    PORT_OUT(PORTB_BASE) |= 1u << PIN_LCD_CS;
    PORT_OUT(PORTA_BASE) &= ~(1u << PIN_NOR_CS);
    ok = put1(cmd);
    if (with_addr)
        ok = ok && put1(addr >> 16) && put1(addr >> 8) && put1(addr);
    while (ok && n_out--)
        ok = put1(*out++);
    if (ok && n_in) {
        SPI1_CON |= SPI_CON_IN;
        for (u32 i = 0; i < n_in; i++) {
            SPI1_BUF = 0xFFu;
            if (!sf_done()) {
                ok = 0;
                break;
            }
            in[i] = (u8)SPI1_BUF;
            SPI1_CON |= SPI_CON_CLRPND;
        }
        SPI1_CON |= SPI_CON_CLRPND;
        SPI1_CON &= ~(SPI_CON_IN | SPI_CON_PND);
    }
    PORT_OUT(PORTA_BASE) |= 1u << PIN_NOR_CS;
    return ok;
}

static int nor_read(u32 addr, void *buf, u32 n)
{
    return addr < SF_SIZE && n <= SF_SIZE - addr && nor_xfer(SF_CMD_READ, addr, 1, 0, 0, buf, n);
}

/* the chip's busy bit clear within ms milliseconds (the watchdog fed meanwhile) */
static int nor_idle(u32 ms)
{
    u8 sr = 1;

    for (u32 t = 0; t <= ms * 4u; t++) {
        if (!nor_xfer(0x05u, 0, 0, 0, 0, &sr, 1))
            return 0;
        if (!(sr & 1u))
            return 1;
        tick_delay_us(250u);
    }
    return 0;
}

/* write enable, then a write or an erase inside the store and nowhere else */
static int nor_change(u32 cmd, u32 addr, const u8 *p, u32 n)
{
    u8 sr = 0;

    if (addr < STORE_BASE || addr >= STORE_END || n > STORE_END - addr)
        return 0;
    if (cmd == 0x20u ? (addr & (SECTOR - 1u)) != 0 : (cmd != 0x02u || !n || (addr & 0xFFu) + n > 0x100u))
        return 0;
    if (!nor_xfer(0x06u, 0, 0, 0, 0, 0, 0) || !nor_xfer(0x05u, 0, 0, 0, 0, &sr, 1) || (sr & 3u) != 2u)
        return 0;
    if (!nor_xfer(cmd, addr, 1, p, n, 0, 0))
        return 0;
    return nor_idle(cmd == 0x20u ? 800u : 10u);
}

/* bytes from RAM written from addr on (page by page), then read back */
static int nor_write(u32 addr, const u8 *p, u32 n)
{
    u8 back[64];

    for (u32 done = 0; done < n;) {
        u32 k = 0x100u - ((addr + done) & 0xFFu);

        if (k > n - done)
            k = n - done;
        if (!nor_change(0x02u, addr + done, p + done, k))
            return ST_FLASH;
        done += k;
        wdt_clear();
    }
    for (u32 done = 0; done < n; done += sizeof(back)) {
        u32 k = n - done < sizeof(back) ? n - done : sizeof(back);

        if (!nor_read(addr + done, back, k))
            return ST_FLASH;
        for (u32 i = 0; i < k; i++) {
            if (back[i] != p[done + i])
                return ST_VERIFY;
        }
    }
    return 0;
}

/* the megabyte ours: its mark, or (the first time) every byte blank and then the mark */
static int store_claim(void)
{
    static const u8 mark[4] = {'B', 'F', 'S', 'T'};
    u8 b[64];

    if (!nor_read(STORE_BASE, b, 4))
        return ST_FLASH;
    if (le32(b) == ROOT_MAGIC)
        return 0;
    for (u32 a = STORE_BASE; a < STORE_END; a += sizeof(b)) {
        if (!nor_read(a, b, sizeof(b)))
            return ST_FLASH;
        for (u32 i = 0; i < sizeof(b); i++) {
            if (b[i] != 0xFFu)
                return ST_NOT_OURS;
        }
        if ((a & 0xFFFu) == 0)
            wdt_clear();
    }
    return nor_write(STORE_BASE, mark, 4);
}

static u32 slot_at(u32 n) { return STORE_BASE + n * STORE_SLOT; }

/* ---- the tag, streamed (mod_core.c's SipHash-2-4 rounds), for data that stays in the flash ---- */
typedef struct {
    uint64_t v[4];
    u8 t[8];
    u32 n;
} sip_t;

static int sip_init(sip_t *s)
{
    const volatile uint8_t *kp = key_store;
    u8 key[16];
    int same = 1;
    uint64_t k0, k1;

    for (int i = 0; i < 16; i++)
        key[i] = kp[i], same &= key[i] == (uint8_t)~placeholder_inv[i];
    if (same)
        return MC_NO_KEY;
    k0 = le64(key);
    k1 = le64(key + 8);
    s->v[0] = k0 ^ 0x736f6d6570736575ULL;
    s->v[1] = k1 ^ 0x646f72616e646f6dULL;
    s->v[2] = k0 ^ 0x6c7967656e657261ULL;
    s->v[3] = k1 ^ 0x7465646279746573ULL;
    s->n = 0;
    return 0;
}

static void sip_feed(sip_t *s, const u8 *m, u32 n)
{
    while (n--) {
        s->t[s->n++ & 7u] = *m++;
        if (!(s->n & 7u)) {
            uint64_t mi = le64(s->t);

            s->v[3] ^= mi;
            rounds(s->v, 2);
            s->v[0] ^= mi;
        }
    }
}

static uint64_t sip_end(sip_t *s)
{
    uint64_t b = (uint64_t)s->n << 56;

    for (u32 j = 0; j < (s->n & 7u); j++)
        b |= (uint64_t)s->t[j] << (8 * j);
    s->v[3] ^= b;
    rounds(s->v, 2);
    s->v[0] ^= b;
    s->v[2] ^= 0xff;
    rounds(s->v, 4);
    return s->v[0] ^ s->v[1] ^ s->v[2] ^ s->v[3];
}

/* ---- checks ---- */
int store_mod_check(const u8 *a, u32 n, u32 *mod_len)
{
    u32 code, entry;
    int t;

    if (n < MC_HDR + 2u + MC_TAG)
        return MC_BAD_HDR;
    code = a[4] | (u32)a[5] << 8;
    entry = a[6] | (u32)a[7] << 8;
    if (a[0] != 'M' || a[1] != '5' || a[2] != 'M' || a[3] != MC_ABI || a[12] > MM_LEVEL || a[13] != 0
        || MC_HDR + code + MC_TAG > n || entry >= code || (entry & 1u))
        return MC_BAD_HDR;
    t = tag_check(a, code);
    if (t)
        return t;
    *mod_len = MC_HDR + code + MC_TAG;
    return MC_READY;
}

/* the data's head at h (16 bytes) for data of total bytes (head, data, tag) */
static int data_head_ok(const u8 *h, u32 total)
{
    return h[0] == 'M' && h[1] == '5' && h[2] == 'D' && h[3] == MC_ABI && total >= 24u && le32(h + 4) == total - 24u;
}

/* the data in RAM (d, len) or in the flash (at, len): its tag right */
static int data_check(const u8 *d, u32 at, u32 len)
{
    sip_t s;
    u8 b[64];
    int r = sip_init(&s);

    if (r)
        return r;
    for (u32 done = 0; done < len - 8u; done += sizeof(b)) {
        u32 k = len - 8u - done < sizeof(b) ? len - 8u - done : sizeof(b);

        if (d)
            sip_feed(&s, d + done, k);
        else if (nor_read(at + done, b, k))
            sip_feed(&s, b, k);
        else
            return ST_FLASH;
        if (!(done & 0xFFFu)) {
            wdt_clear();
            tick_count();
        }
    }
    if (d)
        return sip_end(&s) == le64(d + len - 8u) ? 0 : MC_BAD_TAG;
    if (!nor_read(at + len - 8u, b, 8))
        return ST_FLASH;
    return sip_end(&s) == le64(b) ? 0 : MC_BAD_TAG;
}

/* ---- the places ---- */
int store_put(u32 n, const u8 *a, u32 len, const char *name)
{
    struct app_head h;
    u32 at, mod_len;
    u8 b[16];
    int r;

    if (n < 1u || n > STORE_APPS)
        return ST_SLOT;
    at = slot_at(n);
    if (a[2] == 'D') {                           /* data, behind the app's module */
        if (!data_head_ok(a, len))
            return MC_BAD_HDR;
        if (!store_head(n, &h))
            return ST_EMPTY;
        at += STORE_PAGE + h.mod_len;
        if (STORE_PAGE + h.mod_len + len > STORE_SLOT)
            return ST_SIZE;
        r = data_check(a, 0, len);
        if (r)
            return r;
        if (!nor_read(at, b, sizeof(b)))
            return ST_FLASH;
        for (u32 i = 0; i < sizeof(b); i++) {
            if (b[i] != 0xFFu)
                return ST_SLOT;                  /* data there already: the module again first */
        }
        return nor_write(at, a, len);
    }
    r = store_mod_check(a, len, &mod_len);
    if (r != MC_READY)
        return r;
    if (mod_len != len)
        return MC_BAD_HDR;
    r = store_claim();
    if (r)
        return r;
    for (u32 s = at; s < at + STORE_SLOT; s += SECTOR) {
        if (!nor_change(0x20u, s, 0, 0))
            return ST_FLASH;
    }
    r = nor_write(at + STORE_PAGE, a, len);
    if (r)
        return r;
    for (u32 i = 0; i < sizeof(h); i++)
        ((u8 *)&h)[i] = 0;
    h.magic = APP_MAGIC;
    h.mod_len = mod_len;
    for (u32 i = 0; i < STORE_NAME && name[i] > ' '; i++)
        h.name[i] = name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i];
    h.head_crc = (u16)crc16_more(0, (const u8 *)&h, 22);
    return nor_write(at, (const u8 *)&h, sizeof(h));
}

int store_wipe(u32 n)
{
    u8 b[4];

    if (n < 1u || n > STORE_APPS)
        return ST_SLOT;
    if (!nor_read(STORE_BASE, b, 4))
        return ST_FLASH;
    if (le32(b) != ROOT_MAGIC)
        return ST_NOT_OURS;
    return nor_change(0x20u, slot_at(n), 0, 0) ? 0 : ST_FLASH;
}

int store_head(u32 n, struct app_head *h)
{
    u8 b[4];

    if (n < 1u || n > STORE_APPS || !nor_read(STORE_BASE, b, 4) || le32(b) != ROOT_MAGIC
        || !nor_read(slot_at(n), h, sizeof(*h)))
        return 0;
    return h->magic == APP_MAGIC && h->head_crc == crc16_more(0, (const u8 *)h, 22)
           && h->mod_len >= MC_HDR + 2u + MC_TAG && h->mod_len <= MM_ARENA_SIZE;
}

static u32 data_at, data_n;        /* the open app's data in the flash, and its length */

int store_load(u32 n, u8 *to, u32 room, struct app_head *hp)
{
    struct app_head h;
    u32 mod_len, at;
    u8 b[16];
    int r;

    store_close();
    if (!store_head(n, &h))
        return ST_EMPTY;
    if (h.mod_len > room)
        return ST_SIZE;
    at = slot_at(n) + STORE_PAGE;
    for (u32 done = 0; done < h.mod_len; done += 0x400u) {
        if (!nor_read(at + done, to + done, h.mod_len - done < 0x400u ? h.mod_len - done : 0x400u))
            return ST_FLASH;
        wdt_clear();
    }
    r = store_mod_check(to, h.mod_len, &mod_len);
    if (r != MC_READY)
        return r;
    if (mod_len != h.mod_len)
        return MC_BAD_HDR;
    at += mod_len;
    if (!nor_read(at, b, 16))
        return ST_FLASH;
    if (b[0] != 0xFFu) {                         /* data behind it */
        u32 len = le32(b + 4) + 24u;

        if (len > STORE_SLOT - STORE_PAGE - mod_len || !data_head_ok(b, len))
            return MC_BAD_HDR;
        r = data_check(0, at, len);
        if (r)
            return r;
        data_at = at + 16u;
        data_n = len - 24u;
    }
    *hp = h;
    return (int)mod_len;
}

u32 store_data(u32 off, void *buf, u32 n)
{
    if (!n)
        return data_n;
    if (off >= data_n)
        return 0;
    if (n > data_n - off)
        n = data_n - off;
    return nor_read(data_at + off, buf, n) ? n : 0;
}

void store_close(void) { data_n = 0; }
