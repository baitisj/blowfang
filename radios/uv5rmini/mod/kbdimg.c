/* kbdimg.c: the Bluetooth LE keyboard on image 8's own controller (level 5, api->bt). The same
 * keyboard host as mod/ble.c -D BT_KBD (bt/bt_kbd.c: scan, connect, legacy or -D BT_SC Secure
 * Connections passkey pairing, HID over GATT, keys), but JieLi's controller is the image's: no
 * btctrler.a in the module, no interrupts, timers or task queue of its own, and the P-256 of
 * Secure Connections is the image's micro-ecc too (its table names uECC_*). So the module is
 * the host only, a fraction of ble.c's size, and the heap is the image's.
 *
 * With -D BT_APP it carries a module of its own on top, as ble.c does (bt/bt.h: bt_app_start,
 * bt_app_poll, bt_app_end): the keyboard chat (mod/chatkbd.c's twin, mod/chatimg.c).
 *
 * Runs KBDIMG_SECONDS (0: until the cable's stop or the module ends it), or until a radio key
 * without BT_APP. Says "kbdimg syms n=N/M", then the keyboard's own lines ("kbd st=..."), and
 * at the end "kbdimg end rc=..." with the image's bt end line before it, then kbd_say's.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"
#ifndef BT_KBD
#define BT_KBD 1
#endif
#ifdef BT_SERIAL
#error "kbdimg.c is the keyboard alone: the BLE-KISS service stays in ble.c for now"
#endif
#ifdef BT_APP
#include "bt/bt.h"
#endif
#ifndef KBDIMG_SECONDS
#ifdef BT_APP
#define KBDIMG_SECONDS 0
#else
#define KBDIMG_SECONDS 300
#endif
#endif
#ifndef KBDIMG_TX
#define KBDIMG_TX 7                     /* JieLi's power step (LE takes at most 4), as ble.c */
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static const mm_api_t *A;
static const mm_bt_api_t *B;

static u32 now_ms(void) { return A->ms(); }
static void line(const char *t) { A->say(t); }
#define T2_CNT (*(volatile u32 *)0x1E0604u)   /* the image's timer 2, read only: a little randomness */

/* ---- the controller's calls, by name from the image's table ---- */
enum {
  F_INIT,
  F_LE_MASK,
  F_DEV_MASK,
  F_SCAN_PAR,
  F_SCAN_EN,
  F_CONN,
  F_CONN_CANCEL,
  F_DISC,
  F_ENC,
  F_RAND,
  F_UPD,
  F_DLE,
  F_FREE,
#ifdef BT_SC
  F_ECC_MAKE,
  F_ECC_SHARED,
  F_ECC_VALID,
  F_ECC_CURVE,
  F_ECC_RNG,
#endif
  F_N
};
static const char *const fn_name[F_N] = {
  "ll_hci_init",
  "ll_hci_set_event_mask",
  "dev_hci_set_event_mask",
  "ll_hci_scan_set_params",
  "ll_hci_scan_enable",
  "ll_hci_create_conn_ext",
  "ll_hci_create_conn_cancel",
  "ll_hci_disconnect",
  "ll_hci_start_encryption",
  "ll_hci_get_le_rand",
  "ll_hci_connection_update",
  "ll_hci_set_data_length",
  "ll_hci_private_free_dma_rx",
#ifdef BT_SC
  "uECC_make_key",
  "uECC_shared_secret",
  "uECC_valid_public_key",
  "uECC_secp256r1",
  "uECC_set_rng",
#endif
};
static void *fn[F_N];
#define FN(i, type) ((type)fn[i])

void ll_hci_set_event_mask(const u8 *m) { FN(F_LE_MASK, void (*)(const u8 *))(m); }
void dev_hci_set_event_mask(const u8 *m) { FN(F_DEV_MASK, void (*)(const u8 *))(m); }
void ll_hci_scan_set_params(u8 type, u16 interval, u16 window) {
  FN(F_SCAN_PAR, void (*)(u8, u16, u16))(type, interval, window);
}
int ll_hci_scan_enable(u8 enable, u8 dup) { return FN(F_SCAN_EN, int (*)(u8, u8))(enable, dup); }
int ll_hci_create_conn_ext(const u8 *param) { return FN(F_CONN, int (*)(const u8 *))(param); }
int ll_hci_create_conn_cancel(void) { return FN(F_CONN_CANCEL, int (*)(void))(); }
int ll_hci_disconnect(u16 h, u8 why) { return FN(F_DISC, int (*)(u16, u8))(h, why); }
int ll_hci_start_encryption(u16 h, u32 lo, u32 hi, u16 ediv, const u8 *ltk) {
  return FN(F_ENC, int (*)(u16, u32, u32, u16, const u8 *))(h, lo, hi, ediv, ltk);
}
int ll_hci_get_le_rand(void) { return FN(F_RAND, int (*)(void))(); }
int ll_hci_connection_update(u16 h, u16 a, u16 b, u16 lat, u16 to, u16 c, u16 d) {
  return FN(F_UPD, int (*)(u16, u16, u16, u16, u16, u16, u16))(h, a, b, lat, to, c, d);
}
void ll_hci_set_data_length(u16 h, u16 octets, u16 us) { FN(F_DLE, void (*)(u16, u16, u16))(h, octets, us); }
#ifdef BT_SC
typedef const void *uecc_curve_t;
int uECC_make_key(u8 *pub, u8 *priv, uecc_curve_t c) {
  return FN(F_ECC_MAKE, int (*)(u8 *, u8 *, uecc_curve_t))(pub, priv, c);
}
int uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *s, uecc_curve_t c) {
  return FN(F_ECC_SHARED, int (*)(const u8 *, const u8 *, u8 *, uecc_curve_t))(pub, priv, s, c);
}
int uECC_valid_public_key(const u8 *pub, uecc_curve_t c) {
  return FN(F_ECC_VALID, int (*)(const u8 *, uecc_curve_t))(pub, c);
}
uecc_curve_t uECC_secp256r1(void) { return FN(F_ECC_CURVE, uecc_curve_t (*)(void))(); }
void uECC_set_rng(int (*rng)(u8 *, unsigned)) { FN(F_ECC_RNG, void (*)(int (*)(u8 *, unsigned)))(rng); }
#endif

/* ---- what bt_kbd.c takes from ble.c's other parts: the packet list to the controller, the
 * screen's pace ---- */
#define HCI_ACL 2
#define HCI_EVT 4
static void (*ble_to_controller)(int type, const u8 *packet, int size);
static u16 kbd_h = 0xFFFFu;                        /* the keyboard's link, this side the central */
#define KBD_UP (kbd_h != 0xFFFFu)
static int tx_k, tx_out;                           /* packets with the controller (all the keyboard's) */
static u32 in_drop, n_tx;
#define OQ_N 24u
#define TX_ROOM 4
static struct { u8 n, b[8 + 23]; } oq[OQ_N];
static u32 oq_head, oq_tail, oq_lost;
static void tx_pump(void) {
  while (oq_tail != oq_head && tx_out < TX_ROOM) {
    u32 i = oq_tail;
    u16 h = (u16)(oq[i].b[0] | (oq[i].b[1] & 0x0Fu) << 8);
    oq_tail = (oq_tail + 1u) % OQ_N;
    if (h != kbd_h) continue;                      /* (a link gone since) */
    tx_out++;
    tx_k++;
    n_tx++;
    ble_to_controller(HCI_ACL, oq[i].b, oq[i].n);
  }
}
static int show_due;
static u32 show_t;
static void show_soon(void) { if (!show_due) show_due = 1; }
static void show_key(void) { show_due = 2; }       /* a key typed: within a tenth of a second */

#include "bt/bt_kbd.c"

/* ---- the host: what the controller sends up, and the module's own work between ---- */
static u32 n_ev, n_acl, rx_freed;
static void host_in(int type, const u8 *b, int n) {
  if (type == HCI_EVT) {
    n_ev++;
    if (n >= 2) (void)kbd_event(b, n);            /* (the keyboard's link, scan, rand; the rest is nobody's) */
    return;
  }
  if (type != HCI_ACL) return;
  n_acl++;
  if (n >= 4 && kbd_h != 0xFFFFu && (u16)(b[0] | (b[1] & 0x0F) << 8) == kbd_h) {
    u16 len = n >= 6 ? (u16)(b[4] | b[5] << 8) : 0;
    if ((b[1] & 0x30) == 0x10 || n < 8 || len + 8 > n) kbd_frag(b, n);   /* in pieces */
    else kbd_acl((u16)(b[6] | b[7] << 8), b + 8, len);
  }
  FN(F_FREE, void (*)(u8 *))((u8 *)(uintptr_t)b);  /* the controller's buffer back to it */
  rx_freed++;
}

static u32 t_start, t_poll, bye_t;
static int started, ending, bye_asked, end_rc;
#ifdef BT_APP
static int app_ended;
static void app_end(void) {
  if (app_ended) return;
  app_ended = 1;
  bt_app_end();
}
#endif
static void ask_end(int rc) {
  if (ending || bye_asked) return;
#ifdef BT_APP
  app_end();
#endif
  bye_asked = 1;
  end_rc = rc;
  bye_t = now_ms();
  bt_kbd_close();                                  /* its Disconnect, if a link is up */
}

static void host_poll(u32 bt_now) {
  /* One clock: bt_kbd.c stamps with now_ms() (the image's tick, from boot), but the image hands
   * poll its Bluetooth clock (from bt_run). Mixing them made every kbd_past() late by the time
   * from boot to the run (bench 12-08: the DH key step 3 minutes late, BlueZ gave up at 30 s). */
  u32 now = now_ms();
  (void)bt_now;
  if (ending) return;
  if (!started) {
    started = 1;
    t_start = t_poll = now;
    FN(F_INIT, void (*)(void))();
    show();
#ifdef BT_APP
    {
      int r = bt_app_start(A);
      if (r) {
        ask_end(r - 1);
        return;
      }
    }
#else
    bt_kbd_open(0);                                /* the keyboard test: scan, pair, show what is typed */
#endif
    return;
  }
  kbd_run(now);
#ifndef BT_APP
  {                                                /* no module to take them: kept as the typed line only */
    bt_key_t k;
    while (bt_kbd_poll(&k)) {}
  }
#endif
  if (bye_asked) {
    if (!KBD_UP || now - bye_t > 1000u) {
      ending = 1;
      B->end(end_rc);
    }
    return;
  }
  if (now - t_poll >= 20u) {
    t_poll = now;
    if (A->poll()) ask_end(0);
#ifndef BT_APP                                     /* (with BT_APP the keys are the module's) */
    else if ((A->keys() & 0x3FFu) != MM_KEY_NONE) ask_end(0);
#endif
    else if (KBDIMG_SECONDS && now - t_start >= KBDIMG_SECONDS * 1000u) ask_end(0);
    if (bye_asked) return;
  }
#ifdef BT_APP
  {
    int r = bt_app_poll(now);
    if (r) {
      ask_end(r - 1);
      return;
    }
  }
#endif
  if (show_due && now - show_t >= (show_due == 2 ? 100u : 1000u)) {
    show_due = 0;
    show_t = now;
    show();
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  /* an address of our own making: static random (top bits 11), "BFMINI" in spirit */
  static const u8 mac[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  static const mm_bt_host_t host = {mac, KBDIMG_TX, host_in, host_poll};
  char t[96], *p;
  u32 found = 0;
  int rc;
  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 5 || !api->bt) {
    mm_int(mm_put(t, "kbdimg level "), (int32_t)api->level);
    api->say(t);
    return 1;
  }
  B = api->bt;
  for (u32 i = 0; i < F_N; i++)
    if ((fn[i] = B->sym(fn_name[i])) != 0) found++;
  p = mm_int(mm_put(t, "kbdimg syms n="), (int32_t)found);
  mm_int(mm_put(p, "/"), (int32_t)F_N);
  api->say(t);
  if (found != F_N) {
    for (u32 i = 0; i < F_N; i++)
      if (!fn[i]) {
        mm_put(mm_put(t, "kbdimg missing "), fn_name[i]);
        api->say(t);
      }
    return 1;
  }
  ble_to_controller = B->acl;
  memcpy(K.own, mac, 6);                           /* (the pairing's confirm values use our address) */
  rc = B->run(&host);
#ifdef BT_APP
  app_end();
#endif
  p = mm_int(mm_put(t, "kbdimg end rc="), rc);
  p = mm_int(mm_put(p, " ev="), (int32_t)n_ev);
  p = mm_int(mm_put(p, " acl="), (int32_t)n_acl);
  p = mm_int(mm_put(p, " back="), (int32_t)rx_freed);
  p = mm_int(mm_put(p, " sent="), (int32_t)n_tx);
  mm_int(mm_put(p, " lost="), (int32_t)oq_lost);
  api->say(t);
  kbd_say();
  return rc ? 2 : 0;
}
