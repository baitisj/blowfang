/* The UV-21 Pro base in C: the keypad. SPDX-License-Identifier: MIT
 *
 * The matrix (bring-up board.h, ours, mapped key by key on the radio 2026-11-23): five columns
 * (PB0 PB4 PB9 PB10 PB11) driven low one at a time, four rows (PC13 PC14 PF6 PB14) read with
 * pull-ups. The three side keys ground a row themselves, so they read with no column driven.
 *
 * How keys behave (FACTS.md "Keys", as the Rust image was measured to do it): a scan reads the
 * side keys first, then each column, 5 us after driving it, and stops at the first key found.
 * A key counts once two scans in a row agree. Events:
 *   press      when it counts (and "key id=NN" on the console, NN the key's number below)
 *   single     on release, unless its long press fired
 *   long       after 1 s held, for the keys that have one
 *   repeat     UP / DOWN only: at 1.5 s held, then every 100 ms
 *   release    on release
 * Eight events wait at most; a ninth pushes out the oldest. */
#include "base.h"
#include "hw.h"

static const uint32_t cols[] = {PIN(PORT_B, 0), PIN(PORT_B, 4), PIN(PORT_B, 9), PIN(PORT_B, 10),
                                PIN(PORT_B, 11)};
static const uint32_t rows[] = {PIN(PORT_C, 13), PIN(PORT_C, 14), PIN(PORT_F, 6), PIN(PORT_B, 14)};

#define NONE 0xFF
/* [phase][row]: phase 0 the side keys, then one column each */
static const uint8_t table[6][4] = {
    {NONE, K_SIDE_TOP, K_SIDE_BOT, K_SIDE_MID},
    {K_VM, K_MENU, NONE, K_AB},                   /* PB0: VFO/MR, the ring's centre, -, A/B */
    {K_1, K_4, K_UP, K_7},                        /* PB4 */
    {K_STAR, K_0, K_EXIT, K_POUND},               /* PB9 */
    {K_2, K_5, K_DOWN, K_8},                      /* PB10 */
    {K_3, K_6, K_MENU, K_9},                      /* PB11 */
};

#define LONG_TICKS 10000u                         /* 1 s in 100 us ticks */
#define REPEAT_AT 15000u                          /* 1.5 s */
#define REPEAT_BACK 14000u                        /* then every 100 ms */
#define QCAP 8u

static struct {
  uint8_t raw_prev, stable, long_fired, head, len;
  uint32_t hold, last;
  key_event_t q[QCAP];
} k = {NONE, NONE, 0, 0, 0, 0, 0, {{0, 0}}};

static int has_long(uint32_t key) {
  switch (key) {
  case K_UP: case K_DOWN: case K_VM: case K_SIDE_BOT: case K_STAR: case K_POUND: case K_0:
  case K_EXIT: case K_SIDE_TOP: case K_SIDE_MID:
    return 1;
  default:
    return 0;
  }
}

static int has_repeat(uint32_t key) { return key == K_UP || key == K_DOWN; }

static void push(uint32_t key, uint32_t kind) {
  if (k.len == QCAP) {
    k.head = (uint8_t)((k.head + 1u) % QCAP);
    k.len--;
  }
  k.q[(k.head + k.len) % QCAP] = (key_event_t){(uint8_t)key, (uint8_t)kind};
  k.len++;
}

static void cols_idle(void) {
  for (int i = 0; i < 5; i++) gpio_set(cols[i], 1);
}

void keys_init(void) {
  for (int i = 0; i < 5; i++) {
    gpio_set(cols[i], 1);
    gpio_mode(cols[i], MODE_OUT);
  }
  for (int i = 0; i < 4; i++) {
    gpio_mode(rows[i], MODE_IN);
    gpio_pull(rows[i], PULL_UP);
  }
  k.last = uptime_ticks();
}

static uint32_t scan(void) {
  for (int phase = 0; phase < 6; phase++) {
    cols_idle();
    if (phase) gpio_set(cols[phase - 1], 0);
    delay_us(5);
    for (int r = 0; r < 4; r++) {
      if (!gpio_get(rows[r])) {
        uint32_t key = table[phase][r];
        if (key != NONE) {
          cols_idle();
          return key;
        }
        break;                                   /* only the first row reading low counts */
      }
    }
  }
  cols_idle();
  return NONE;
}

void keys_poll(void) {
  uint32_t now = uptime_ticks(), elapsed = now - k.last;
  k.last = now;
  uint32_t raw = scan();
  if (raw != k.raw_prev) {
    k.raw_prev = (uint8_t)raw;
    return;
  }
  if (raw == k.stable) {
    if (raw == NONE) return;
    k.hold += elapsed;
    if (!k.long_fired && has_long(raw) && k.hold >= LONG_TICKS) {
      k.long_fired = 1;
      push(raw, KEV_LONG);
    }
    if (has_repeat(raw) && k.hold >= REPEAT_AT) {
      k.hold = REPEAT_BACK;
      push(raw, KEV_REPEAT);
    }
    return;
  }
  if (k.stable != NONE) {
    if (!k.long_fired) push(k.stable, KEV_SINGLE);
    push(k.stable, KEV_RELEASE);
  }
  k.stable = (uint8_t)raw;
  k.hold = 0;
  k.long_fired = 0;
  if (raw != NONE) {
    con_puts("key");
    con_kv_hex("id", raw, 2);
    con_nl();
    push(raw, KEV_PRESS);
  }
}

int keys_pop(key_event_t *e) {
  if (!k.len) return 0;
  *e = k.q[k.head];
  k.head = (uint8_t)((k.head + 1u) % QCAP);
  k.len--;
  return 1;
}

/* SURF's key code for an event (uv21_surf.h), 0 for an event SURF doesn't take: UP / DOWN on the
   press and each repeat, the others on release (single) or their long press (| 0x80) */
int keys_surf_code(key_event_t e) {
  static const char code[K_COUNT] = {'0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '#',
                                     'M', 'X', 'U', 'D', 'V', 'W', 'B', 'A', 'N'};
  int ud = e.key == K_UP || e.key == K_DOWN;
  if (ud) return e.kind == KEV_PRESS || e.kind == KEV_REPEAT ? code[e.key] : 0;
  if (e.kind == KEV_SINGLE) return code[e.key];
  if (e.kind == KEV_LONG) return code[e.key] | 0x80;
  return 0;
}
