/* bt_nus.h: Nordic UART Service (NUS) peripheral API for UV-5R Mini Level-5 RAM modules.
 *
 * Drop nusimg.c and bt_nus.h into blowfang/radios/uv5rmini/mod/ (and nus_host.c into mod/host/).
 *
 * Standalone mode (default):
 *   tools/mini_mod.py build --level 5 mod/nusimg.c
 *   Advertises as "BLOWFANG NUS" with NUS UUID 6E400001-B5A3-F393-E0A9-E50E24DCCA9E,
 *   reassembles newline-terminated ASCII commands written to RX (...0002), logs them via
 *   api->say_q / LCD, and notifies "OK <line>\n" back on TX (...0003).
 *
 * App-hosted mode (-D BT_APP, e.g. PigAlarm slow-FSK transmitter module):
 *   #define BT_APP 1
 *   #include "bt_nus.h"
 *   #include "nusimg.c"
 *   Define bt_app_start(api), bt_app_poll(now_ms), bt_app_end() (per mod/bt/bt.h).
 *   Inside bt_app_poll(), call bt_nus_pop_line() to dequeue complete MKS command lines
 *   ("ALERT TEMP=1.20 THRESH=2.00", "FAULT BME280_LOST", "CLEAR TEMP=3.40", "TEST TEMP=21.50")
 *   and bt_nus_send() to push status lines back to the ESP32-P4 over NUS TX notifications.
 *
 * SPDX-License-Identifier: MIT */
#ifndef BT_NUS_H
#define BT_NUS_H

#include <stdint.h>

#define BT_NUS_LINE_MAX 96u

/* Returns 1 if a BLE central (e.g. ESP32-P4 PigAlarm) is currently connected. */
static int bt_nus_connected(void);

/* Pop the next complete '\n'-terminated command line (trailing '\r'/'\n' stripped).
 * Copies a NUL-terminated string into out (up to max bytes) and returns its length,
 * or 0 if no complete line is queued. */
static int bt_nus_pop_line(char *out, int max);

/* Queue a NUL-terminated string to be sent over NUS TX (handle 5) in <= 20-byte
 * ATT notifications (if a central is connected and has enabled CCCD notifications).
 * Returns bytes queued, or 0 if disconnected / notifications disabled. */
static int bt_nus_send(const char *s);

#endif
