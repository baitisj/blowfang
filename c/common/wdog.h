/* wdog.h: the permanent watchdog's supervisor, in the base firmware of every blowfang radio
 * (Jeff 2026-12-17: "I prefer the permanent watchdog included in base firmware for all radios",
 * "Coordinator should feed the dog"). docs/watchdog.md has the design and the per-model plan.
 *
 * The radio's hardware watchdog (an IWDG on the STM32-family parts, the P33 one on the Mini) is
 * started once at boot and never stopped. Exactly one thing feeds it: the radio's adapter, and
 * only when wdog_service() returns 0. That happens only while the context running now keeps
 * checking in:
 *   - with no module running: the base image's own loops (its main loop going round, a keypad
 *     scan, a cable frame handled);
 *   - while a RAM module runs: the module calling the base API (any call but the clock reads
 *     and waits: ms, ticks, delay_us). Jeff 2026-12-17: "at some point the base API will be
 *     called every 13 sec and if that doesn't happen it's either a design fault in a greedy
 *     module or a failure".
 * No interrupt, clock read or module feeds the hardware directly. A clock read may *call*
 * wdog_service (that is how a module that only spins on ms() is caught), but the feed still
 * depends on the check-ins, so a loop that reads the clock and does nothing else stops it.
 *
 * Long operations of the base itself (a message playing, a key-up the base keys) say so with
 * wdog_busy(ms): until that much time has passed, the supervisor feeds without check-ins.
 *
 * Once something is late the supervisor stays late (no feed ever again in this boot): the
 * adapter notes who was late (for the next boot's report) and resets the radio, at once or by
 * letting the hardware run out. A fault that stops the CPU (a HardFault into a `b .`, a lock-up)
 * calls nothing at all, so the hardware watchdog resets the radio on its own.
 *
 * Portable C with no clock or hardware of its own: no statics, no function pointers. One
 * wdog_t lives in the base image's RAM.
 * SPDX-License-Identifier: MIT */
#ifndef WDOG_H
#define WDOG_H
#include <stdint.h>

#ifndef WDOG_MAIN_MS
#define WDOG_MAIN_MS 13000u             /* the base's loops: a check-in at least this often */
#endif
#ifndef WDOG_MOD_MS
#define WDOG_MOD_MS 13000u              /* a running module: a base API call this often (Jeff's 13 s) */
#endif

/* who checks in now: the base, or a module the base is running */
#define WDOG_BASE 0u
#define WDOG_MOD 1u

/* wdog_service's results: 0 feed, else who was late (the first time and every time after) */
#define WDOG_FEED 0u
#define WDOG_LATE_BASE 1u               /* the base's loops stopped checking in */
#define WDOG_LATE_MOD 2u                /* a running module stopped calling the base API */
#define WDOG_LATE_BUSY 3u               /* a base operation ran past the time it declared */

typedef struct wdog {
  uint32_t at;                          /* the last check-in the service saw */
  uint32_t busy_until;                  /* while busy: until when */
  uint32_t late_ms;                     /* when late: how long since the last check-in */
  uint16_t win_ms[2];                   /* the window for the base and for a module */
  uint8_t who;                          /* WDOG_BASE or WDOG_MOD */
  uint8_t seen;                         /* 1: a check-in since the last service */
  uint8_t busy;                         /* 1 while a declared base operation runs */
  uint8_t late;                         /* 0, or the WDOG_LATE_* that ended it */
} wdog_t;

/* now_ms: any free-running millisecond count (it may wrap). base_ms / mod_ms 0 take the
 * defaults (each at most 65535). Starts with the base running, checked in at now_ms */
void wdog_init(wdog_t *w, uint32_t now_ms, uint32_t base_ms, uint32_t mod_ms);

/* The context running now made progress. Cheap enough for every base API call: one store,
 * no clock read */
static inline void wdog_seen(wdog_t *w) { w->seen = 1; }

/* A module starts (WDOG_MOD) or the base takes over again (WDOG_BASE). Either counts as a
 * check-in at now_ms */
void wdog_who(wdog_t *w, uint32_t now_ms, unsigned who);

/* The base starts an operation that may take up to ms with no check-ins (a message playing, a
 * key-up). Returns a token for wdog_busy_end; busy calls nest (the latest end wins) */
uint32_t wdog_busy(wdog_t *w, uint32_t now_ms, uint32_t ms);
/* It ended: the token wdog_busy returned. Counts as a check-in at now_ms */
void wdog_busy_end(wdog_t *w, uint32_t now_ms, uint32_t token);

/* The adapter's one question, from wherever the radio looks at its clock (rate-limited by the
 * adapter: every few hundred ms is plenty). WDOG_FEED (0): feed the hardware now. Anything
 * else: who was late; do not feed, note it and reset */
unsigned wdog_service(wdog_t *w, uint32_t now_ms);

#endif
