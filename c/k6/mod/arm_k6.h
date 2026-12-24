/* arm_k6.h: c/common/arm.h on the K6 (docs/armed-tests.md). A module includes this after
 * k6_mod.h and calls, first thing:
 *
 *   arm_t a;
 *   arm_cfg_t c = {"C4FM SEND", 0, 0, 1, -90, 0, 0};   (name, wait_s, hz, dtmf, clear_dbm, cue, cable_out)
 *   arm_init(&a, api);
 *   if (arm_go(&a, &c) == ARM_NO) return -7;
 *
 * The go is any key, pressed and let go (the K6's key_poll can't tell one key from another), or
 * DTMF "1" on the bench channel. A module sent over the air gives clear_dbm (-90), so it arms once
 * the upload's carrier is gone. The screen is the module's own six lines (level 6 on; below it the
 * lines alone say what happens): line 0, the title bar, the module's name, lines 1-3 what to do.
 * The light: the backlight held on while it waits (setting KM_SET_LIGHT 0 for this power-on only,
 * level 10 on, put back after) and the green LED flashing (level 7 on). The cue keys with
 * tx_on (level 3: the K6's low power on its own frequency, rx_hz; cfg.hz is not used for it).
 * SPDX-License-Identifier: MIT */
#ifndef ARM_K6_H
#define ARM_K6_H
#ifndef K6_MOD_H
#error "include k6_mod.h first"
#endif

#define ARM_API k6_api_t
#ifndef ARM_KEY_TEXT                     /* a module may say more (micgp0: the keypad lock) */
#define ARM_KEY_TEXT "ANY KEY"
#endif
#define ARM_KEY_NAME "any"
#include "../../common/arm.h"

#define ARM_K6_LIGHT_SAVED 0x100u        /* a.saved: bit 8 set, the backlight setting in bits 0-7 */

static int arm_hw_key(arm_t *a) {
  return a->api->level >= 4 ? (a->api->key_poll() ? ARM_K_GO : ARM_K_NONE)
                            : (a->api->key_down() ? ARM_K_GO : ARM_K_NONE);
}

static void arm_hw_show(arm_t *a, const char *const *l, int n) {
  const k6_api_t *api = a->api;
  int i;
  if (api->level < 6) return;
  for (i = 0; i < 6; i++) api->lcd_text(i, i < n ? l[i] : "");
  api->lcd_flush();
}

static void arm_hw_light(arm_t *a, int on) {
  const k6_api_t *api = a->api;
  if (on >= 0 && api->level >= 10 && !(a->saved & ARM_K6_LIGHT_SAVED)) {
    int v = api->setting(KM_SET_LIGHT, -1, 0);
    if (v >= 0) {
      a->saved = ARM_K6_LIGHT_SAVED | (uint32_t)v;
      api->setting(KM_SET_LIGHT, 0, 0);  /* always on, for this power-on only */
    }
  }
  if (on < 0 && (a->saved & ARM_K6_LIGHT_SAVED)) {
    api->setting(KM_SET_LIGHT, (int)(a->saved & 0xFFu), 0);
    a->saved = 0;
  }
  if (api->level >= 7) api->led(on > 0);
}

static int arm_hw_stop(arm_t *a) {
  (void)a;
  return 0;                              /* the K6's image has no stop for a module */
}

static int arm_hw_tx_on(arm_t *a, uint32_t max_ms) {
  return a->api->level >= 3 ? a->api->tx_on(max_ms) : -1;
}

static void arm_hw_tx_off(arm_t *a) {
  if (a->api->level >= 3) a->api->tx_off();
}

#endif
