/* linkrx: the data link with a K6 (mod/link.h, c/k6/mod/minilink.h) on the cable, without
 * Bluetooth: what the Mini hears on 440.850 is said line by line, and built --level 3 with
 * -D LINK_PING=n it sends n data packets of its own, LINK_PING_S seconds apart, which a K6
 * running minilink answers with an echo. The proof of the radio half of the Bluetooth bridge
 * (mod/ble.c -D BLE_LINK), one piece at a time.
 *
 * Lines (numbers in hex, two digits, as the K6's):
 *   link start level=2 ping=00 pa=00
 *   link rx D q=01 n=0c r=-52 w=1       a packet: type (D data, E echo), sequence, data bytes,
 *                                       level (dBm), 1: in air order, 2: its words' bytes swapped
 *   link d 4b3620424541434f4e203030    its data, up to 20 bytes a line
 *   link tx D q=01 r=0                  an over (link.h link_send's result)
 *   link end rx=03 tx=00 bad=00 sync=0007 spur=0000 idle=0000
 *   lv -118 -71 0c=0142                 with -D LINK_LEVELS=n, every n seconds between packets:
 *                                       the weakest and the strongest level since the last line
 *                                       (dBm) and the chip's status word, to see whether the
 *                                       other radio's carrier arrives at all
 *   reg 58=3f01 59=10f8 ...             with -D LINK_TRY=n: the modem's registers as the chip holds
 *   try 1 2b=0300 74=.. 75=.. 47=.. 73=..   them, then every n seconds the next of six settings of
 *   try end 0 sync=0000 rx=00 bad=00    the receive audio path (try_set below), each with what
 *                                       it heard: to find the one the Mini's chip needs
 * Ends after LINK_SECONDS, on a key, or when the cable says so. Returns the packets heard.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "link.h"

#ifndef LINK_SECONDS
#define LINK_SECONDS 120u
#endif
#ifndef LINK_PING
#define LINK_PING 0
#endif
#ifndef LINK_PING_S
#define LINK_PING_S 15u
#endif
#ifndef LINK_PA
#define LINK_PA 0u
#endif
#ifndef LINK_LEVELS
#define LINK_LEVELS 0u
#endif
#ifndef LINK_TRY
#define LINK_TRY 0u
#endif

static const mm_api_t *A;
static link_t L;

static void show(void) {
  static char rx[11] = "RX 00", tx[11] = "TX 00";
  const char *const text[4] = {"MINI LINK", rx, tx, "KEY ENDS"};
  mm_hex(rx + 3, L.n_rx, 2);
  mm_hex(tx + 3, L.n_tx, 2);
  A->lines(text, 4);
}

static void tell(int way) {
  char t[64], *p = mm_put(t, "link rx ");
  int n = L.pkt[3];
  *p++ = L.pkt[1] == ML_ECHO ? 'E' : L.pkt[1] == ML_DATA ? 'D' : '?';
  p = mm_hex(mm_put(p, " q="), L.pkt[2], 2);
  p = mm_hex(mm_put(p, " n="), (uint32_t)n, 2);
  p = mm_int(mm_put(p, " r="), L.peak2 / 2);
  p = mm_int(mm_put(p, " w="), way);
  A->say(t);
  for (int i = 0; i < n; i += 20) {
    p = mm_put(t, "link d ");
    for (int k = i; k < n && k < i + 20; k++) p = mm_hex(p, L.pkt[4 + k], 2);
    A->say(t);
  }
  L.peak2 = -400;
}

#if LINK_TRY
/* The Mini heard a K6's overs at -53 dBm and its modem never found the sync (2026-12-07). The
 * same receiver works on the UV-21's BK4829, whose setup differs from the Mini image's in the
 * receive audio path: REG_2B 0x0300 there (the 3 kHz low-pass and the de-emphasis off) and 0
 * here, and the audio response words REG_74 and REG_75, which the Mini's image never writes.
 * Each setting adds to the one before; 4 and 5 are guesses beyond that difference. */
#define TRY_N 6
static uint16_t try_was[4];                         /* 2B 74 75 73, put back at the end */
static void try_regs(const char *head, const uint8_t *r, int n) {
  char t[96], *p = mm_put(t, head);
  for (int i = 0; i < n; i++) {
    p = mm_hex(mm_put(p, " "), r[i], 2);
    p = mm_hex(mm_put(p, "="), A->fd_read(r[i]), 4);
  }
  A->say(t);
}
static void try_set(int v) {
  static const uint8_t shown[5] = {0x2B, 0x74, 0x75, 0x47, 0x73};
  char t[16];
  link_arm(A, &L);
  if (v >= 1) A->fd_write(0x2B, 0x0300);
  if (v >= 2) {
    A->fd_write(0x75, 0xFA02);
    A->fd_write(0x74, 0xFEF0);
  }
  if (v == 3) A->fd_write(0x2B, 0x0700);            /* the 300 Hz high-pass off as well */
  if (v == 4) A->fd_write(0x47, 0x6040);            /* the audio output word without its bit 1 */
  if (v == 5) A->fd_write(0x73, (uint16_t)(try_was[3] | 0x0010u));   /* the AFC off */
  if (v != 5) A->fd_write(0x73, try_was[3]);
  mm_hex(mm_put(t, "try "), (uint32_t)v, 1);
  try_regs(t, shown, 5);
}
static void try_end(int v) {
  char t[64], *p = mm_hex(mm_put(t, "try end "), (uint32_t)v, 1);
  p = mm_hex(mm_put(p, " sync="), L.rx.syncs, 4);
  p = mm_hex(mm_put(p, " rx="), L.n_rx, 2);
  p = mm_hex(mm_put(p, " bad="), L.n_bad, 2);
  A->say(t);
}
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[80], *p;
  uint32_t t0, t_poll;
#if LINK_LEVELS
  uint32_t t_lv, t_said;
  int lo = 0, hi = -400;
#endif
#if LINK_TRY
  uint32_t t_try;
  int v = 0;
#endif
#if LINK_PING
  uint32_t t_ping, pings = 0;
#endif
  (void)ram;
  (void)ram_len;
  A = api;
  p = mm_int(mm_put(t, "link start level="), api->level);
  p = mm_hex(mm_put(p, " ping="), LINK_PING, 2);
  p = mm_hex(mm_put(p, " pa="), LINK_PA, 2);
  api->say(t);
  link_arm(api, &L);
#if LINK_TRY
  {
    static const uint8_t a[9] = {0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x72, 0x3F};
    static const uint8_t b[9] = {0x30, 0x31, 0x24, 0x43, 0x47, 0x7E, 0x2B, 0x74, 0x75};
    try_regs("reg", a, 9);
    try_regs("reg", b, 9);
    try_was[0] = api->fd_read(0x2B);
    try_was[1] = api->fd_read(0x74);
    try_was[2] = api->fd_read(0x75);
    try_was[3] = api->fd_read(0x73);
    try_set(0);
  }
#endif
  show();
  t0 = t_poll = api->ms();
#if LINK_TRY
  t_try = t0;
#endif
#if LINK_LEVELS
  t_lv = t_said = t0;
#endif
#if LINK_PING
  t_ping = t0 + 3000u;
#endif
  for (;;) {
    uint32_t now = api->ms();
    int way = link_poll(api, &L);
    if (way) {
      tell(way);
      show();
    }
#if LINK_LEVELS
    if (now - t_lv >= 5u && !L.rx.in_pkt) {          /* a level every 5 ms, a short line of them */
      int lv = mm_rssi2(api);
      t_lv = now;
      if (lv < lo) lo = lv;
      if (lv > hi) hi = lv;
      if (now - t_said >= LINK_LEVELS * 1000u) {
        t_said = now;
        p = mm_int(mm_put(t, "lv "), lo / 2);
        p = mm_int(mm_put(p, " "), hi / 2);
        p = mm_hex(mm_put(p, " 0c="), api->fd_read(0x0C), 4);
        api->say(t);
        lo = 0, hi = -400;
      }
    }
#endif
#if LINK_TRY
    if (now - t_try >= LINK_TRY * 1000u && !L.rx.in_pkt && v < TRY_N - 1) {
      t_try = now;
      try_end(v);
      try_set(++v);
    }
#endif
    if (now - t_poll >= 20u && !L.rx.in_pkt) {
      t_poll = now;
      if (api->poll() || (api->keys() & 0x3FFu) != MM_KEY_NONE || now - t0 >= LINK_SECONDS * 1000u) break;
    }
#if LINK_PING
    if (pings < LINK_PING && !L.rx.in_pkt && (int32_t)(now - t_ping) >= 0) {
      static uint8_t d[12] = "MINI PING ";
      int r;
      pings++;
      mm_hex((char *)d + 10, pings, 2);
      r = link_send(api, &L, ML_DATA, (int)pings, d, 12, LINK_PA);
      p = mm_hex(mm_put(t, "link tx D q="), pings, 2);
      p = mm_int(mm_put(p, " r="), r);
      api->say(t);
      show();
      if (r == -4) break;
      t_ping = api->ms() + LINK_PING_S * 1000u;
    } else
#endif
      api->delay_us(500);
  }
  link_off(api);
#if LINK_TRY
  try_end(v);
  api->fd_write(0x2B, try_was[0]);                  /* the chip as the image set it up */
  api->fd_write(0x74, try_was[1]);
  api->fd_write(0x75, try_was[2]);
  api->fd_write(0x73, try_was[3]);
#endif
  p = mm_hex(mm_put(t, "link end rx="), L.n_rx, 2);
  p = mm_hex(mm_put(p, " tx="), L.n_tx, 2);
  p = mm_hex(mm_put(p, " bad="), L.n_bad, 2);
  p = mm_hex(mm_put(p, " sync="), L.rx.syncs, 4);
  p = mm_hex(mm_put(p, " spur="), L.rx.spur, 4);
  p = mm_hex(mm_put(p, " idle="), L.rx.idle_done, 4);
  api->say(t);
  return (int)L.n_rx;
}
