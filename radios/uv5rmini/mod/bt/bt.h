/* bt/bt.h: what a module that carries the shared Bluetooth layer (mod/ble.c and mod/bt/) gives
 * it, when it is built with -D BT_APP. JieLi's controller runs as a task that never returns,
 * and the module's own work runs inside that task's wait (bt_os.c, os_taskq_pend), on the same
 * stack: so the layer owns mm_main and the loop, and calls these three, which the module
 * defines (after #include "ble.c"):
 *
 *   bt_app_start  once, the controller up; nonzero ends the module at once (rc = value - 1)
 *   bt_app_poll   every pass of the loop (1 to 20 ms apart); nonzero ends the module, rc =
 *                 the value - 1 (so 1 ends it with rc 0)
 *   bt_app_end    once, before the controller is shut down
 *
 * The layer calls api->poll (watchdog, the cable's stop) itself; the hooks must not. While a
 * Bluetooth link is up a pass must not block for more than about 0.2 s: no long cable lines,
 * no whole-screen redraw at once (the controller has 7 receive buffers; not handed back, the
 * link ends in a supervision timeout: docs/uv5rmini-bluetooth.md).
 *
 * What the module carries is chosen when it is built: -D BT_KBD the keyboard host (bt_kbd.h),
 * -D BT_SERIAL the BLE-KISS service and its advertising (on by itself when BT_KBD is not
 * given, as mod/ble.c always was).
 * SPDX-License-Identifier: MIT */
#ifndef BT_H
#define BT_H
#include <stdint.h>
#include "../mini_mod.h"
int bt_app_start(const mm_api_t *api);
int bt_app_poll(uint32_t now_ms);
void bt_app_end(void);
#endif
