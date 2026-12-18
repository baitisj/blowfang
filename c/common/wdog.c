/* wdog.c: the permanent watchdog's supervisor (wdog.h, docs/watchdog.md).
 * SPDX-License-Identifier: MIT */
#include "wdog.h"

static uint16_t win(uint32_t ms, uint32_t dflt) {
  if (ms == 0) ms = dflt;
  return (uint16_t)(ms > 0xFFFFu ? 0xFFFFu : ms);
}

void wdog_init(wdog_t *w, uint32_t now_ms, uint32_t base_ms, uint32_t mod_ms) {
  w->at = now_ms;
  w->busy_until = 0;
  w->late_ms = 0;
  w->win_ms[WDOG_BASE] = win(base_ms, WDOG_MAIN_MS);
  w->win_ms[WDOG_MOD] = win(mod_ms, WDOG_MOD_MS);
  w->who = WDOG_BASE;
  w->seen = 0;
  w->busy = 0;
  w->late = 0;
}

void wdog_who(wdog_t *w, uint32_t now_ms, unsigned who) {
  w->who = (uint8_t)(who == WDOG_MOD ? WDOG_MOD : WDOG_BASE);
  w->at = now_ms;
  w->seen = 0;
}

/* busy_until keeps bit 0 set while busy, so a token of 0 always means "not busy before" */
uint32_t wdog_busy(wdog_t *w, uint32_t now_ms, uint32_t ms) {
  uint32_t token = w->busy ? w->busy_until : 0u;
  uint32_t until = (now_ms + ms) | 1u;
  if (!w->busy || (int32_t)(until - w->busy_until) > 0) w->busy_until = until;
  w->busy = 1;
  return token;
}

void wdog_busy_end(wdog_t *w, uint32_t now_ms, uint32_t token) {
  w->busy = token != 0u;
  w->busy_until = token;
  w->at = now_ms;
  w->seen = 0;
}

unsigned wdog_service(wdog_t *w, uint32_t now_ms) {
  if (w->late) return w->late;
  if (w->seen) {
    w->seen = 0;
    w->at = now_ms;
  }
  if (w->busy) {
    int32_t left = (int32_t)(w->busy_until - now_ms);
    if (left >= 0) return WDOG_FEED;
    w->late_ms = (uint32_t)-left;
    w->late = WDOG_LATE_BUSY;
    return w->late;
  }
  uint32_t quiet = now_ms - w->at;
  if (quiet <= w->win_ms[w->who]) return WDOG_FEED;
  w->late_ms = quiet;
  w->late = (uint8_t)(w->who == WDOG_MOD ? WDOG_LATE_MOD : WDOG_LATE_BASE);
  return w->late;
}
