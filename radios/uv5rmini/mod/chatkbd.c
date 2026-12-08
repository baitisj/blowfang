/* chatkbd.c: the keyboard chat module (docs/uv5rmini-chat.md) with the shared Bluetooth layer's
 * keyboard host (docs/uv5rmini-bluetooth.md, mod/bt/bt_kbd.c): a Bluetooth LE keyboard types the
 * chat's lines. ble.c owns mm_main and the loop (its controller runs as a task that never
 * returns) and calls chat.c's three hooks (bt/bt.h: bt_app_start, bt_app_poll, bt_app_end).
 *
 *   python3 tools/mini_mod.py build mod/chatkbd.c --level 4 -D CHAT_TIME0=$(date +%s) \
 *     --jl-lib btctrler.a --jl-lib cpu.a:p33.c.o -o chatkbd.m5u
 *
 * Size: 60,760 B of code on 2026-12-08 (main 864293a: chat.c with gears + the layer), against the image's
 * 64 KB limit for a module's code (65,536 B: 4.7 KB to spare; CI fails the build past
 * 63,488 B, 2 KB short of it, as a warning in time). The fix past that is step B of
 * docs/uv5rmini-bluetooth.md, the controller moving into the base image, not trimming the
 * layer or the chat.
 *
 * One translation unit: a file-scope name in both halves is ONE variable (C merges tentative
 * definitions), so chat.c's own carry a chat_ / CH_ prefix and CI runs tools/unity_clash.py
 * (the shared t_start ended the first run on the radio at once, job mini-chatkbd-8e7e9a6-a).
 * The chat keeps the image's clock (api->ms) and leaves the layer's own to the layer.
 * SPDX-License-Identifier: MIT */
#define BT_APP
#define BT_KBD
#define CHAT_BT
#include "ble.c"
#include "chat.c"
