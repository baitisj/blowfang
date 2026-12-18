/* pig16alarm_stub: a stand-in for PigAlarm's alarm (PigAlarm's K6 notes, 2026-12-17), to prove
   the receiver's hand-off (pig16hook.h) on the radio: kept in a library slot, named PIGALARM, run
   by pig16alrx.c inside its own RAM on each good packet. It says what it was handed, shows it,
   lights the LED, and returns after STUB_S seconds or a key (EXIT: 1, which stops the receiver;
   any other key: 0, listen again):
     pigalarm calls=1 copies=2            (the calls so far: its keep area, pig16hook.h v2;
                                          the packet's copies heard)
     pigalarm got snr=9 rssi=-97 room=2508
     pigalarm pay=AG7EW PIG TEST
     pigalarm back ret=0
   On the receiver's tick (no packet) it says "pigalarm tick calls=N rssi=-120" and returns 0.
   It sets PH_KEEP_SCREEN (-D STUB_KEEP_SCREEN=0: not).
   Run on its own (from the library or the cable) it says "pigalarm alone room=N" and returns 0.
   PigAlarm's real alarm takes its place in the same slot under the same name. Nothing is
   transmitted, the speaker isn't touched. SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 5
#include "../k6_mod.h"
#include "k6ui.h"
#include "pig16hook.h"
K6_MODULE_NAME(PIG_ALARM_NAME);

#ifndef STUB_S
#define STUB_S 5u
#endif
#ifndef STUB_KEEP_SCREEN
#define STUB_KEEP_SCREEN 1      /* ask the receiver to leave this screen up (PH_KEEP_SCREEN) */
#endif

int k6_main(const k6_api_t *api) {
  uint8_t *work;
  uint32_t room, t0, i;
  ph_t *h = ph_get(api, &work, &room);
  uint8_t *keep;
  char line[80], *p;
  int key = 0, ret = 0;
  ui_t u;
  if (!h) {
    ui_dec(ui_put(line, "pigalarm alone room="), room, 0);
    api->say(line);
    return 0;
  }
  keep = ph_keep(h);
  keep[0]++;                                     /* the calls this receiver run: kept for us */
  if (STUB_KEEP_SCREEN) h->flags = PH_KEEP_SCREEN;
  if (h->why == PH_WHY_TICK) {
    p = ui_dec(ui_put(line, "pigalarm tick calls="), keep[0], 0);
    ui_sdec(ui_put(p, " rssi="), h->rssi_dbm);
    api->say(line);
    return 0;
  }
  p = ui_dec(ui_put(line, "pigalarm calls="), keep[0], 0);
  p = ui_dec(ui_put(p, " copies="), h->copies, 0);
  api->say(line);
  p = ui_sdec(ui_put(line, "pigalarm got snr="), h->snr);
  p = ui_sdec(ui_put(p, " rssi="), h->rssi_dbm);
  ui_dec(ui_put(p, " room="), room, 0);
  api->say(line);
  p = ui_put(line, "pigalarm pay=");             /* (the payload up to its first NUL) */
  for (i = 0; i < h->len && i < PH_PAYLOAD && h->pay[i]; i++) *p++ = h->pay[i] >= 32 && h->pay[i] < 127 ? (char)h->pay[i] : '.';
  *p = 0;
  api->say(line);
  for (i = 0; i < room && i < 64u; i++) work[i] = 0xA5;   /* its work space is its own */
  ui_begin(&u, api, "PIGALARM", "ALARM");
  for (i = 0; i < 21u; i++) line[i] = h->pay[i] >= 32 && h->pay[i] < 127 ? (char)h->pay[i] : '.';
  line[21] = 0;
  ui_log(&u, line);
  for (i = 21; i < PH_PAYLOAD; i++) line[i - 21] = h->pay[i] >= 32 && h->pay[i] < 127 ? (char)h->pay[i] : '.';
  line[PH_PAYLOAD - 21] = 0;
  ui_log(&u, line);
  ui_text(&u, 5, "KEY: BACK  EXIT: STOP");
  ui_now(&u);
  t0 = api->ms();
  while (api->ms() - t0 < STUB_S * 1000u) {
    if (api->level >= 7) api->led(((api->ms() - t0) >> 8) & 1u);
    if (u.on) {
      key = ui_key(&u);
      if (key) break;
    } else if (api->key_poll()) {
      key = 'K';
      break;
    }
  }
  if (api->level >= 7) api->led(0);
  if (key == 'X') ret = 1;
  if (u.on) ui_release(&u);
  ui_dec(ui_put(line, "pigalarm back ret="), (uint32_t)ret, 0);
  api->say(line);
  return ret;
}
