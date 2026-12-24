/* SPDX-License-Identifier: MIT
 * Apps in the settings flash (image 10, store.c): signed RAM modules kept in the upper
 * megabyte of the external SPI NOR, so the launcher can run them with no cable. */
#ifndef MINI_STORE_H
#define MINI_STORE_H
#include "sys.h"

#define STORE_BASE  0x100000u      /* the upper megabyte: the GPL firmware keeps under 0x100000 */
#define STORE_END   0x200000u
#define STORE_SLOT  0x20000u       /* 128 KB an app; app n (1..7) at STORE_BASE + n * STORE_SLOT */
#define STORE_APPS  7u
#define STORE_PAGE  0x100u         /* the app's head; its package follows */
#define STORE_NAME  10u            /* a name on the launcher: A-Z 0-9 space, up to 10 characters */

struct app_head {
    u32 magic;                     /* "BFAP" */
    u32 mod_len;                   /* the module's image (M5M) at the next page */
    char name[STORE_NAME + 2];     /* zero-padded */
    u16 pad;                       /* 0 */
    u16 head_crc;                  /* CRC16 of the 22 bytes before it */
};

/* errors (with mod_core's -3 header, -4 tag, -5 no key) */
#define ST_NOT_OURS  (-7)          /* the upper megabyte was not blank the first time: never written */
#define ST_FLASH     (-8)          /* the chip did not take an erase or a write */
#define ST_VERIFY    (-9)          /* what was read back is not what was written */
#define ST_EMPTY     (-10)         /* no app in that place */
#define ST_SIZE      (-11)         /* too large for a place, or a module too large for the arena */
#define ST_SLOT      (-12)         /* not a place 1 to 7 */

/* the module image at a[0..n-1]: its head and its tag, but not its serial (an app runs again
 * and again); MC_READY (3) and its length (head + code + tag), or an error */
int store_mod_check(const u8 *a, u32 n, u32 *mod_len);
/* What the cable loaded (a[0..len-1]) into app place n, checked first: a module image (M5M)
 * empties the place and becomes its app, under name; data (M5D) goes behind the app's module,
 * into a place that has an app and no data yet. 0 or an error. */
int store_put(u32 n, const u8 *a, u32 len, const char *name);
int store_wipe(u32 n);
int store_head(u32 n, struct app_head *h);       /* 1: an app is there */
/* CRC-16/XMODEM (poly 0x1021) carried on from crc; arena.c's cable data too */
u32 crc16_more(u32 crc, const u8 *b, u32 n);
/* app n's module into to[] (checked), and its data checked in the flash and opened for
 * store_data; the module's length, or an error */
int store_load(u32 n, u8 *to, u32 room, struct app_head *h);
/* the open app's data (behind its M5D head): n bytes from off, the bytes given (0 past the end
 * or none open); n 0 gives the data's length */
u32 store_data(u32 off, void *buf, u32 n);
void store_close(void);
/* the preferences record, 4 bytes (store.c): read, or with save stored; 0 or an error */
#define PREFS_LEN 6u               /* lock s, saver min (image 14), 'P', 'F', saver 10 s (image 15),
                                      transmit timeout 15 s (image 16) */
int store_prefs(u8 *p, int save);
/* a read of the chip: its ID (SF_CMD_ID) or bytes (SF_CMD_READ, anywhere in it); cal.c's reads */
int store_nor_in(u32 cmd, u32 addr, u8 *in, u32 n);

#endif
