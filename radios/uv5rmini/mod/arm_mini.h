/* arm_mini.h: c/common/arm.h on the UV-5R Mini (docs/armed-tests.md). A module includes this
 * after mini_mod.h and calls, before its test does anything:
 *
 *   arm_t a;
 *   arm_cfg_t c = {"FSTV", 0, 440850000u, 1, 0, 1, 1};  (name, wait_s, hz, dtmf, clear_dbm, cue, cable_out)
 *   arm_init(&a, api);
 *   if (arm_go(&a, &c) == ARM_NO) return -3;
 *
 * The go is UP, pressed and let go, or DTMF "1" on the bench channel. Never MENU: held a second
 * it is image 10's launcher, which stops the module (the 12-14 FSTV run). EXIT says no. The
 * screen is the image's text screen (api->lines: four lines of ten characters, the whole glass
 * drawn), the light the backlight (PB7) flashing, put back as found. The cue keys with tx_on at
 * pa ARM_MINI_CUE_PA (level 3 on: build with --level 3 or more; below it there is no cue).
 * SPDX-License-Identifier: MIT */
#ifndef ARM_MINI_H
#define ARM_MINI_H
#ifndef MINI_MOD_H
#error "include mini_mod.h first"
#endif

#define ARM_API mm_api_t
#define ARM_KEY_TEXT "UP"
/* the BK4829's DTMF coefficients, as its stock set-up writes them (radios/uv21/base/bk.c) */
#define ARM_DTMF_COEF_INIT {0x6F, 0x6B, 0x67, 0x62, 0x50, 0x47, 0x3A, 0x2C, \
                            0x41, 0x37, 0x25, 0x17, 0xE4, 0xCB, 0xB5, 0x9F}
#include "../../../c/common/arm.h"

#ifndef ARM_MINI_CUE_PA
#define ARM_MINI_CUE_PA 1u               /* the amplifier's lowest step that switches it in */
#endif
#define ARM_MINI_PB (*(volatile uint32_t *)0x1E5040u)   /* port B's output: PB7 the backlight */
#define ARM_MINI_BL (1u << 7)
#define ARM_MINI_SAVED 0x100u            /* a.saved: bit 8 set, the backlight as found in bit 7 */

static int arm_hw_key(arm_t *a) {
  uint32_t k = a->api->keys() & 0xFFu;
  return k == MM_KEY_NONE ? ARM_K_NONE : k == MM_KEY_UP ? ARM_K_GO : k == MM_KEY_EXIT ? ARM_K_CANCEL
                                                                                        : ARM_K_OTHER;
}

static void arm_hw_show(arm_t *a, const char *const *l, int n) {
  a->api->lines(l, (uint32_t)n);
}

static void arm_hw_light(arm_t *a, int on) {
  if (!(a->saved & ARM_MINI_SAVED)) a->saved = ARM_MINI_SAVED | (ARM_MINI_PB & ARM_MINI_BL);
  if (on < 0) {
    ARM_MINI_PB = (ARM_MINI_PB & ~ARM_MINI_BL) | (a->saved & ARM_MINI_BL);
    a->saved = 0;
  } else {
    ARM_MINI_PB = on ? ARM_MINI_PB | ARM_MINI_BL : ARM_MINI_PB & ~ARM_MINI_BL;
  }
}

static int arm_hw_stop(arm_t *a) {
  return a->api->poll();                 /* the cable's stop, MENU held (the launcher) */
}

static int arm_hw_tx_on(arm_t *a, uint32_t max_ms) {
#if MM_NEED_LEVEL >= 3
  return a->api->level >= 3 ? a->api->tx_on(max_ms, ARM_MINI_CUE_PA) : -1;
#else
  (void)a;
  (void)max_ms;
  return -1;
#endif
}

static void arm_hw_tx_off(arm_t *a) {
#if MM_NEED_LEVEL >= 3
  if (a->api->level >= 3) a->api->tx_off();
#else
  (void)a;
#endif
}

#endif
