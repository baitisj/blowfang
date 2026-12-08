/* The UV-32 base in C: the keys, as SURF's key codes (../../uv21/surf/uv21_surf.h).
 *
 * The matrix (facts from the WaveX project's notes and source, github.com/uv32-wavex/wavex-uv32,
 * facts only; not confirmed on our radio, the bring-up image prints every position to check):
 * rows PB12-PB15 driven low one at a time, columns PB2-PB5 read with pull-ups. Back and OK ground
 * a column on their own (PB2, PB3), so they read with no row driven. By row, columns 0-3:
 *     PB12:  3  6  9  #        PB14:  1  4  7  *
 *     PB13:  2  5  8  0        PB15:  UP  DOWN  P2  P1
 * The two side keys are pins of their own: PD2 the upper, PF7 the lower.
 *
 * What each does in SURF (the UV-21's list, uv21_surf.c): digits, * and # as printed; UP and DOWN
 * tune; OK is MENU ('M'), Back is EXIT ('X'); the upper and lower side keys jump to the next peak
 * up ('A') and down ('B'); P1 is the next band ('N', the UV-21's middle side key) and P2 types a
 * custom range ('V', its VFO/MR). A held #, P1 or OK gives the long code instead; UP and DOWN
 * repeat while held. Two keys at once are nothing.
 *
 * The rows are the panel's top data lines: a scan happens only while no window is open, each row
 * driven only for its own look and floated after.
 *
 * SPDX-License-Identifier: MIT */
#include "../../uv21/surf/uv21_surf.h"
#include "base.h"
#include "hw.h"

#define SCAN_GAP 80u                        /* 8 ms in 100 us ticks: two scans alike are a state */
#define LONG_T 10000u                       /* 1 s */
#define REPEAT_FIRST_T 4000u
#define REPEAT_T 1000u

static const uint8_t rows[] = {KEY_ROWS}, cols[] = {KEY_COLS};
static const char matrix[16] = {'3', '6', '9', '#', '2', '5', '8', '0', '1', '4', '7', '*', 'U', 'D', 'V', 'N'};

static uint32_t cols_low(void) {
  uint32_t v = 0;
  for (uint32_t i = 0; i < sizeof cols; i++) v |= (gpio_get(cols[i]) ^ 1u) << i;
  return v;
}

void keys_init(void) {
  for (uint32_t i = 0; i < sizeof cols; i++) {
    gpio_pull(cols[i], PULL_UP);
    gpio_mode(cols[i], MODE_IN);
  }
  gpio_pull(PIN(PORT_D, 2), PULL_UP);
  gpio_mode(PIN(PORT_D, 2), MODE_IN);
  gpio_pull(PIN(PORT_F, 7), PULL_UP);
  gpio_mode(PIN(PORT_F, 7), MODE_IN);
}

/* the one key down as its code, 0 for none, -1 for more than one */
static int scan(void) {
  int found = 0, count = 0;
  delay_us(20);
  uint32_t direct = cols_low();
  if (direct & 1u) found = 'X', count++;
  if (direct & 2u) found = 'M', count++;
  if (direct & ~3u) count += 2;             /* (no key is wired there) */
  for (uint32_t r = 0; r < sizeof rows; r++) {
    gpio_set(rows[r], 0);
    gpio_mode(rows[r], MODE_OUT);
    delay_us(20);
    uint32_t v = cols_low() & ~direct;
    gpio_mode(rows[r], MODE_IN);
    for (uint32_t c = 0; c < 4; c++) {
      if (v >> c & 1u) found = matrix[r * 4 + c], count++;
    }
  }
  if (!gpio_get(PIN(PORT_D, 2))) found = 'A', count++;
  if (!gpio_get(PIN(PORT_F, 7))) found = 'B', count++;
  return count > 1 ? -1 : found;
}

static int has_long(int k) { return k == '#' || k == 'N' || k == 'M'; }

int keys_next(void) {
  static uint32_t t_scan, t_down, t_rep;
  static int last, down, fired, lock;       /* the last scan; the key held; its code already given;
                                               two keys were down, and not all are up yet */
  uint32_t now = uptime_ticks();
  if (panel_busy() || now - t_scan < SCAN_GAP) return 0;
  t_scan = now;
  int k = scan(), was = last;
  last = k;
  if (k != was) return 0;                   /* not the same twice yet */
  if (k < 0) lock = 1;                      /* two keys: nothing, and nothing from either of them */
  if (lock) {                               /* until every key is up */
    if (k == 0) lock = down = fired = 0;
    return 0;
  }
  if (k != down) {                          /* a change of state */
    int up = down, short_press = up > 0 && has_long(up) && !fired;
    down = k;
    t_down = now;
    fired = 0;
    if (short_press) {                      /* a key with a long press gives its short one at release */
      down = 0;                             /* (and if another key is down already, the next scan
                                               takes it as a new press) */
      return up;
    }
    if (k > 0 && !has_long(k)) {
      fired = 1;
      t_rep = now + REPEAT_FIRST_T;
      return k;
    }
    return 0;
  }
  if (k <= 0) return 0;
  if (has_long(k) && !fired && now - t_down >= LONG_T) {
    fired = 1;
    return k | UV_LONG;
  }
  if ((k == 'U' || k == 'D') && (int32_t)(now - t_rep) >= 0) {
    t_rep = now + REPEAT_T;
    return k;
  }
  return 0;
}
