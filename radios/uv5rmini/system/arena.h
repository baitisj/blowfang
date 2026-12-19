/* SPDX-License-Identifier: MIT
 * The RAM arena of the system image: signed modules over the cable (arena.c). */
#ifndef MINI_ARENA_H
#define MINI_ARENA_H
#include "sys.h"

void arena_start(void);                 /* once, early: was a module running when a restart came? */
void arena_rx(const u8 *b, u32 len);    /* what arrived on the cable, from the receive call */
/* From the main loop: says what the cable is owed and, when asked, checks and runs the module
 * that was loaded. 1 when a module ran: the receiver and the screen are the caller's to put
 * back. */
int arena_poll(void);
void arena_stop(void);
/* image 10: app n (1..7) from the settings flash, run as a module (1), or store.h's error */
int arena_launch(u32 n);
void arena_app_name(u32 n, char *out);  /* its name (up to 10 characters), "-" for none */
extern u8 arena_menu;                   /* the launcher is wanted: MENU held while a module ran */
char arena_state(void);                 /* for the report's mod=: 0 nothing yet, 1 one is being
                                           loaded, 2 the last one ran and returned, 3 it was
                                           refused, 4 the watchdog ended it, 5 one is running */
/* the serial of a module the watchdog ended before this start; 0 for none. Read once. */
u32 arena_hung(void);
void bt_crumb_say(void);                /* bt.c: where a Bluetooth run the watchdog ended was */

/* main.c, for arena.c */
void sys_say(const char *s);
void sys_say_q(const char *s);          /* image 9: queued, sent by DMA meanwhile (main.c) */
void sys_pump(void);                    /* starts the next queued line when the last is out */
extern u32 sys_q_live;                  /* nonzero while queued lines wait: the module calls pump only then */
void sys_house(void);                   /* the watchdog, the knob, the cable, the clock */
/* what the cable asked of the image while a module runs: the report, the measuring line and,
   when the panel is free (no block of pixels open), the screen */
void sys_cable(int panel_free);
u32 sys_batt(void);                     /* the battery now (cal.h batt_read), kept for the reports */
u32 sys_keys(void);                     /* a scan now: the key, the PTTs in bits 8 and 9 */
int sys_setting(int id, int value, int save);   /* image 14: mm_api_t setting (c/common/prefs.h) */
/* leave a hand-over record (core/jl.h) with this result; note and more go into its private bytes */
void sys_record(u32 result, u32 note, u32 more);
void sys_record_wipe(void);

#endif
