/* btimg.c: image 8's Bluetooth controller (system/bt.c), driven from a module through module
 * level 5 (api->bt). The first look on the radio, hands-free, and a check of the call table in
 * the simulator.
 *
 * 1. Every controller function a host needs (the headset host's and the LE layer's names) by
 *    api->bt->sym, and a name the image does not have:
 *        btimg syms n=48/48 none=0 flash=1
 *    (flash=1: every address is in the image's code). BTIMG_SYMS_ONLY ends here (the
 *    simulator's build: no Bluetooth model there).
 * 2. api->bt->run with this module as the host: from the first poll it advertises on LE as
 *    BTIMG_NAME (not connectable), makes the radio discoverable on classic (inquiry scan and
 *    page scan, the same name) and asks for a classic inquiry of BTIMG_INQ x 1.28 s. What the
 *    controller sends up is counted, never said in full (no other station's address goes on the
 *    cable):
 *        btimg ev n=... cc=... cs=... inq=... inqdone=... best=-NN types=...
 *    and the image's own "bt end" line (its interrupts, heap, posts) after the run.
 *    After BTIMG_SECONDS (or the cable's stop) it ends the run with api->bt->end(0).
 *
 * Pass on the radio: the run starts and ends (rc 0), irq > 0, the inquiry completes (inqdone=1
 * with status 0), and a BlueZ scan on hamlet sees BTIMG_NAME on LE and on classic.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef BTIMG_SECONDS
#define BTIMG_SECONDS 30
#endif
#ifndef BTIMG_NAME
#define BTIMG_NAME "BLOWFANG MINI 8"
#endif
#ifndef BTIMG_INQ
#define BTIMG_INQ 8                     /* x 1.28 s */
#endif
#ifndef BTIMG_TX
#define BTIMG_TX 4                      /* JieLi's power step, as mod/ble.c */
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

/* the table's names, one a line: the headset host's (classic, eSCO) and the LE layer's */
static const char *const names[] = {
  "lmp_hci_reset",
  "lmp_hci_write_local_address",
  "lmp_hci_read_local_address",
  "lmp_hci_write_scan_enable",
  "lmp_hci_write_class_of_device",
  "lmp_hci_write_local_name",
  "lmp_hci_write_simple_pairing_mode",
  "lmp_hci_write_page_timeout",
  "lmp_hci_write_connection_accept_timeout",
  "lmp_hci_write_link_supervision_timeout",
  "lmp_hci_inquiry",
  "lmp_hci_cancel_inquiry",
  "lmp_hci_remote_name_request",
  "lmp_hci_create_connection",
  "lmp_hci_connection_cancel",
  "lmp_hci_accept_connection_request",
  "lmp_hci_reject_connection_request",
  "lmp_hci_disconnect",
  "lmp_hci_io_capability_request_reply",
  "lmp_hci_user_confirmation_request_reply",
  "lmp_hci_user_confirmation_request_negative_reply",
  "lmp_hci_link_key_request_reply",
  "lmp_hci_link_key_request_negative_reply",
  "lmp_hci_pin_code_request_reply",
  "lmp_hci_pin_code_request_negative_reply",
  "lmp_hci_authentication_requested",
  "lmp_hci_set_connection_encryption",
  "lmp_hci_setup_sync_connection",
  "lmp_hci_accept_sco_connection_request",
  "lmp_hci_disconnect_sync_connection",
  "lmp_hci_exit_sniff_mode",
  "lmp_hci_send_packet",
  "lmp_private_get_tx_packet_buffer",
  "lmp_hci_private_free_acl_packet",
  "lmp_private_get_esco_packet",
  "lmp_private_free_esco_packet",
  "lmp_private_send_esco_packet",
  "lmp_private_get_esco_data_len",
  "lmp_private_get_esco_remain_buffer_size",
  "lmp_private_get_esco_conn_exist",
  "ll_hci_init",
  "ll_hci_private_free_dma_rx",
  "ll_hci_set_data_length",
  "uECC_make_key",
  "uECC_shared_secret",
  "uECC_valid_public_key",
  "uECC_secp256r1",
  "uECC_set_rng",
};
#define N_NAMES (sizeof names / sizeof names[0])

static const mm_bt_api_t *B;
#ifndef BTIMG_SYMS_ONLY
static const mm_api_t *A;
static u32 t0, ev_n, ev_cc, ev_cs, inq_n, inq_done, inq_st = 0xFF, types, acl_n;
static int best = -128, started, ended;

static void *sym(const char *n) { return B->sym(n); }

static void say_ev(void) {
  char t[128], *p = mm_put(t, "btimg ev n=");
  p = mm_int(p, (int32_t)ev_n);
  p = mm_int(mm_put(p, " cc="), (int32_t)ev_cc);
  p = mm_int(mm_put(p, " cs="), (int32_t)ev_cs);
  p = mm_int(mm_put(p, " inq="), (int32_t)inq_n);
  p = mm_int(mm_put(p, " inqdone="), (int32_t)inq_done);
  p = mm_hex(mm_put(p, " st="), inq_st, 2);
  p = mm_int(mm_put(p, " best="), best);
  p = mm_int(mm_put(p, " acl="), (int32_t)acl_n);
  mm_hex(mm_put(p, " types="), types, 8);
  A->say(t);
}

/* controller -> host: events (4) counted by code; ACL (2) given back at once */
static void host_in(int type, const u8 *b, int len) {
  if (type == 2) {
    void (*free_le)(u8 *) = (void (*)(u8 *))sym("ll_hci_private_free_dma_rx");
    acl_n++;
    if (free_le) free_le((u8 *)(uintptr_t)b);     /* (only LE can come: nothing connects) */
    return;
  }
  if (type != 4 || len < 2) return;
  ev_n++;
  types |= 1u << (b[0] & 31);
  switch (b[0]) {
  case 0x0E: ev_cc++; break;                     /* command complete */
  case 0x0F: ev_cs++; break;                     /* command status */
  case 0x01:                                     /* inquiry complete */
    inq_done++;
    inq_st = len > 2 ? b[2] : 0xFE;
    break;
  case 0x02: inq_n += len > 2 ? b[2] : 0; break; /* inquiry result: count only */
  case 0x22:                                     /* with RSSI, and extended: one response, */
  case 0x2F:                                     /* its RSSI at byte 16 in both */
    inq_n++;
    if (len >= 17) {
      int r = (int8_t)b[16];
      if (r > best) best = r;
    }
    break;
  }
}

static void host_start(void) {
  static const u8 events[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
  static const u8 le_events[8] = {0x05, 0, 0, 0, 0, 0, 0, 0};
  static u8 adv[3 + 2 + sizeof BTIMG_NAME - 1] = {2, 1, 6, sizeof BTIMG_NAME, 9};
  void (*ll_init)(void) = (void (*)(void))sym("ll_hci_init");
  void (*dev_mask)(const u8 *) = (void (*)(const u8 *))sym("dev_hci_set_event_mask");
  void (*le_mask)(const u8 *) = (void (*)(const u8 *))sym("ll_hci_set_event_mask");
  void (*adv_params)(u16, u16, u8, u8, u8 *, u8, u8) =
      (void (*)(u16, u16, u8, u8, u8 *, u8, u8))sym("ll_hci_adv_set_params");
  void (*adv_data)(u8, u8 *) = (void (*)(u8, u8 *))sym("ll_hci_adv_set_data");
  int (*adv_on)(u8) = (int (*)(u8))sym("ll_hci_adv_enable");
  void (*name)(const char *) = (void (*)(const char *))sym("lmp_hci_write_local_name");
  void (*cod)(int) = (void (*)(int))sym("lmp_hci_write_class_of_device");
  int (*scan)(u8) = (int (*)(u8))sym("lmp_hci_write_scan_enable");
  void (*inq)(int, u8, u8) = (void (*)(int, u8, u8))sym("lmp_hci_inquiry");

  for (u32 i = 0; i < sizeof BTIMG_NAME - 1; i++) adv[5 + i] = (u8)BTIMG_NAME[i];
  if (ll_init) ll_init();
  if (dev_mask) dev_mask(events);
  if (le_mask) le_mask(le_events);
  if (adv_params) adv_params(160, 160, 3, 0, 0, 7, 0);   /* 100 ms, not connectable (ADV_NONCONN_IND) */
  if (adv_data) adv_data(sizeof adv, adv);
  if (adv_on) adv_on(1);
  if (name) name(BTIMG_NAME);
  if (cod) cod(0x000204);                        /* phone/cellular: shows in a scan list */
  if (scan) scan(3);                             /* inquiry scan + page scan */
  if (inq) inq(0x9E8B33, BTIMG_INQ, 0);          /* GIAC */
  A->say("btimg up");
}

static void host_poll(u32 now) {
  static u32 last_poll, last_said;
  if (!started) {
    started = 1;
    t0 = now;
    last_poll = last_said = now;
    host_start();
    return;
  }
  if (ended) return;
  if (now - last_poll >= 100u) {
    last_poll = now;
    if (A->poll() || now - t0 >= BTIMG_SECONDS * 1000u) {
      int (*adv_on)(u8) = (int (*)(u8))sym("ll_hci_adv_enable");
      int (*scan)(u8) = (int (*)(u8))sym("lmp_hci_write_scan_enable");
      ended = 1;
      if (adv_on) adv_on(0);
      if (scan) scan(0);
      say_ev();
      B->end(0);
      return;
    }
  }
  if (now - last_said >= 10000u) {
    last_said = now;
    say_ev();
  }
}

#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  u32 found = 0, flash = 1;
  const char *none = 0;
  (void)ram;
  (void)ram_len;
#ifndef BTIMG_SYMS_ONLY
  A = api;
#endif
  if (api->level < 5 || !api->bt) {
    mm_int(mm_put(t, "btimg level "), (int32_t)api->level);
    api->say(t);
    return 1;
  }
  B = api->bt;
  for (u32 i = 0; i < N_NAMES; i++) {
    u32 a = (u32)(uintptr_t)B->sym(names[i]);
    if (a) found++;
    else if (!none) none = names[i];
    if (a && (a < 0x01E00000u || a >= 0x01F00000u)) flash = 0;
  }
  p = mm_int(mm_put(t, "btimg syms n="), (int32_t)found);
  p = mm_int(mm_put(p, "/"), (int32_t)N_NAMES);
  p = mm_int(mm_put(p, " none="), B->sym("no_such_function") ? 1 : 0);
  mm_int(mm_put(p, " flash="), (int32_t)flash);
  api->say(t);
  if (none) {
    mm_put(mm_put(t, "btimg missing "), none);
    api->say(t);
  }
  if (found != N_NAMES || B->sym("no_such_function") || !flash) return 1;
#ifdef BTIMG_SYMS_ONLY
  return 0;
#else
  {
    static const mm_bt_host_t host = {0, BTIMG_TX, host_in, host_poll};
    int rc = B->run(&host);
    if (!started) say_ev();
    mm_int(mm_put(t, "btimg end rc="), rc);
    api->say(t);
    return rc ? 2 : 0;
  }
#endif
}
