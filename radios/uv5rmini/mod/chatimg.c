/* chatimg.c: the keyboard chat module (docs/uv5rmini-chat.md) on image 8's own Bluetooth
 * controller (level 5, mod/kbdimg.c): the twin of mod/chatkbd.c without JieLi's controller in
 * the module. kbdimg.c owns mm_main and hands the image its host; the image calls the host's
 * poll, which calls chat.c's three hooks (bt/bt.h: bt_app_start, bt_app_poll, bt_app_end).
 * Secure Connections is on (the Logitech K250 pairs no other way); its P-256 is the image's.
 *
 *   python3 tools/mini_mod.py build mod/chatimg.c --level 5 -D CHAT_TIME0=$(date +%s) -o chatimg.m5u
 *
 * Size: chatkbd.c was 63,488 B of code (at CI's line, 2 KB under the image's 64 KB limit) with
 * legacy pairing only; Secure Connections added about 6.4 KB there and did not fit. Here the
 * controller is the image's, the keyboard host is about 14.6 KB, and the controller's heap is
 * the image's own, so the chat keeps its full scrollback and queue.
 *
 * One translation unit, as chatkbd.c: CI runs tools/unity_clash.py on the two halves. Both
 * use the image's clock (api->ms), never the Bluetooth clock the image hands poll.
 * SPDX-License-Identifier: MIT */
#define BT_APP
#define BT_KBD
#define BT_SC
#define CHAT_BT
#include "kbdimg.c"
#include "chat.c"
