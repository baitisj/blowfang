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
 * BTIMG_DIAG (-D BTIMG_DIAG): after the run, what the image's controller left in its own RAM,
 * for a run that ends early (the first one on the radio, 2026-12-08, ended at 1.4 s with
 * rc=-202: the controller asked for a soft reset). The addresses are the image's statics, out of
 * that image's ELF (llvm-nm -S build/system-trial/system.elf): -D BTIMG_A_<name>=0x... for each
 * below; the defaults are image 8 as built from 9aeeb1d. Said: the interrupts it asked for and
 * got, the first of them by time, its timers (callback addresses), the messages posted to its
 * task, and every word on the two stacks that looks like an address in the image's code, so a
 * return address left by the call that asked for the reset can be found in the ELF. Only
 * addresses, counts and times go on the cable. BTIMG_NOCLASSIC: LE advertising only (no name,
 * class, scan or inquiry on classic). BTIMG_STEP (with BTIMG_DIAG): the classic calls one at a
 * time, 1.5 s apart, each said first ("btimg step N what"), and every 500 ms from the loop a
 * line of the controller's state as it runs ("btimg w t= n= ev= posts= ip3= ip4="): its
 * interrupts served, events up, messages posted, and the enable/priority nibbles of interrupts
 * 24-31 (27 BREDR, 28 BT_CLKN, 30 WL_LOFC) and 32-39 (38 BLE_RX, 39 BLE_EVENT). The last lines
 * before a hang or an early end name the call.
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

#if defined(BTIMG_STEP) && !defined(BTIMG_DIAG)
#error "BTIMG_STEP needs BTIMG_DIAG"
#endif
#ifdef BTIMG_DIAG
/* image 8 from 9aeeb1d (llvm-nm -S): change all of them with the image */
#ifndef BTIMG_A_ISR_RX
#define BTIMG_A_ISR_RX 0x00003170u      /* isr_rx, isr_event follow; il_n at +0xC, il[64] at +0x10 (52 B each) */
#endif
#ifndef BTIMG_A_IRQS_ASKED
#define BTIMG_A_IRQS_ASKED 0x00003E80u  /* irqs_asked, isr_asks follows */
#endif
#ifndef BTIMG_A_Q
#define BTIMG_A_Q 0x00003E88u           /* q[24][14] ints */
#endif
#ifndef BTIMG_A_TM
#define BTIMG_A_TM 0x000043CCu          /* tm[16], 32 B each: f, priv, period, due, rr_isr, rr_loop, rr_t, once */
#endif
#ifndef BTIMG_A_EV_COUNT
#define BTIMG_A_EV_COUNT 0x0000B720u
#endif
#ifndef BTIMG_A_Q_POSTS
#define BTIMG_A_Q_POSTS 0x0000B6D8u
#endif
#ifndef BTIMG_A_ISR_COUNT
#define BTIMG_A_ISR_COUNT 0x0000B6A8u
#endif
#ifndef BTIMG_CODE_LO
#define BTIMG_CODE_LO 0x01E4C010u       /* the image's code: SYSTEM_BASE + 16 ... */
#endif
#ifndef BTIMG_CODE_HI
#define BTIMG_CODE_HI 0x01E68D4Cu     /* ... + the image's code length (118,076 B) */
#endif
#ifndef BTIMG_STK_LO
#define BTIMG_STK_LO 0x00027DC0u        /* the interrupt stack's bottom (sys.ld: __sstack_top - 0x2000) */
#endif
#ifndef BTIMG_SSTK_TOP
#define BTIMG_SSTK_TOP 0x00029DC0u      /* __sstack_top; the task's stack runs from here to __stack_top */
#endif
#ifndef BTIMG_STK_TOP
#define BTIMG_STK_TOP 0x0002BDC0u
#endif
#define RD(a) (*(volatile u32 *)(uintptr_t)(a))
#define BTIMG_IP_REG 0x0010F100u                 /* a nibble an interrupt: prio << 1 | enable */

#ifdef BTIMG_STEP
static void say_w(u32 now) {
  char t[128], *p = mm_int(mm_put(t, "btimg w t="), (int32_t)(now - t0));
  p = mm_int(mm_put(p, " n="), (int32_t)RD(BTIMG_A_ISR_COUNT));
  p = mm_int(mm_put(p, " ev="), (int32_t)RD(BTIMG_A_EV_COUNT));
  p = mm_int(mm_put(p, " posts="), (int32_t)RD(BTIMG_A_Q_POSTS));
  p = mm_hex(mm_put(p, " ip3="), RD(BTIMG_IP_REG + 12u), 8);
  mm_hex(mm_put(p, " ip4="), RD(BTIMG_IP_REG + 16u), 8);
  A->say(t);
}
#endif

/* code-like words in [lo, hi), four to a line, as offset from hi: at most cap of them */
static void stk_scan(const char *tag, u32 lo, u32 hi, u32 cap) {
  char t[128], *p = t;
  u32 n = 0, k = 0;
  for (u32 a = hi - 4u; a >= lo && n < cap; a -= 4u) {
    u32 v = RD(a);
    if (v < BTIMG_CODE_LO || v >= BTIMG_CODE_HI) continue;
    if (!k) p = mm_put(t, tag);
    p = mm_hex(mm_put(p, " "), hi - a, 4);
    p = mm_hex(mm_put(p, "="), v, 8);
    n++;
    if (++k == 4) {
      A->say(t);
      k = 0;
    }
  }
  if (k) A->say(t);
  p = mm_put(t, tag);
  p = mm_int(mm_put(p, " n="), (int32_t)n);
  A->say(t);
}

static void diag(u32 sp) {
  char t[128], *p;
  u32 il_n = RD(BTIMG_A_ISR_RX + 0xCu);
  p = mm_hex(mm_put(t, "btimg irq asked="), RD(BTIMG_A_IRQS_ASKED), 8);
  p = mm_int(mm_put(p, " n="), (int32_t)RD(BTIMG_A_ISR_COUNT));
  p = mm_int(mm_put(p, " rx="), (int32_t)RD(BTIMG_A_ISR_RX));
  p = mm_int(mm_put(p, " evn="), (int32_t)RD(BTIMG_A_ISR_RX + 4u));
  p = mm_int(mm_put(p, " il="), (int32_t)il_n);
  mm_int(mm_put(p, " asks="), (int32_t)RD(BTIMG_A_IRQS_ASKED + 4u));
  A->say(t);
  for (u32 i = 0; i < il_n && i < 8u; i++) {
    u32 e = BTIMG_A_ISR_RX + 0x10u + i * 52u;
    p = mm_int(mm_put(t, "btimg il t="), (int32_t)RD(e));
    mm_hex(mm_put(p, " f="), RD(e + 4u) & 0xFFu, 2);
    A->say(t);
  }
  for (u32 i = 0; i < 16u; i++) {
    u32 e = BTIMG_A_TM + i * 32u;
    if (!RD(e) && !RD(e + 8u)) continue;
    p = mm_int(mm_put(t, "btimg tm "), (int32_t)(i + 1u));
    p = mm_hex(mm_put(p, " f="), RD(e), 8);
    p = mm_int(mm_put(p, " p="), (int32_t)RD(e + 8u));
    p = mm_int(mm_put(p, " due="), (int32_t)RD(e + 12u));
    p = mm_int(mm_put(p, " rr="), (int32_t)(RD(e + 16u) + RD(e + 20u)));
    mm_int(mm_put(p, " once="), (int32_t)(RD(e + 28u) & 0xFFu));
    A->say(t);
  }
  for (u32 i = 0; i < 6u; i++) {
    u32 e = BTIMG_A_Q + i * 56u;
    p = mm_int(mm_put(t, "btimg q "), (int32_t)i);
    for (u32 k = 0; k < 4u; k++) p = mm_hex(mm_put(p, " "), RD(e + 4u * k), 8);
    A->say(t);
  }
  p = mm_hex(mm_put(t, "btimg sp="), sp, 8);
  mm_hex(mm_put(p, " code="), RD(BTIMG_CODE_LO), 8);
  A->say(t);
  stk_scan("btimg sstk", BTIMG_STK_LO, BTIMG_SSTK_TOP, 48);
  if (sp > BTIMG_SSTK_TOP && sp <= BTIMG_STK_TOP) stk_scan("btimg ustk", BTIMG_SSTK_TOP, sp, 96);
}
#endif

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
#if defined(BTIMG_STEP)
  (void)name;
  (void)cod;
  (void)scan;
  (void)inq;
#elif !defined(BTIMG_NOCLASSIC)
  if (name) name(BTIMG_NAME);
  if (cod) cod(0x000204);                        /* phone/cellular: shows in a scan list */
  if (scan) scan(3);                             /* inquiry scan + page scan */
  if (inq) inq(0x9E8B33, BTIMG_INQ, 0);          /* GIAC */
#else
  (void)name;
  (void)cod;
  (void)scan;
  (void)inq;
#endif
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
#ifdef BTIMG_STEP
  {
    static u32 step, last_w;
    if (now - last_w >= 500u) {
      last_w = now;
      say_w(now);
    }
    if (step < 4u && now - t0 >= 1500u * (step + 1u)) {
      void (*name)(const char *) = (void (*)(const char *))sym("lmp_hci_write_local_name");
      void (*cod)(int) = (void (*)(int))sym("lmp_hci_write_class_of_device");
      int (*scan)(u8) = (int (*)(u8))sym("lmp_hci_write_scan_enable");
      void (*inq)(int, u8, u8) = (void (*)(int, u8, u8))sym("lmp_hci_inquiry");
      static const char *const what[4] = {"1 name+class", "2 inquiry scan", "3 page scan too", "4 inquiry"};
      char t[48];
      mm_put(mm_put(t, "btimg step "), what[step]);
      A->say(t);
      switch (step) {
      case 0:
        if (name) name(BTIMG_NAME);
        if (cod) cod(0x000204);
        break;
      case 1: if (scan) scan(1); break;
      case 2: if (scan) scan(3); break;
      case 3: if (inq) inq(0x9E8B33, BTIMG_INQ, 0); break;
      }
      step++;
    }
  }
#endif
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
#ifdef BTIMG_DIAG
    {
      u32 sp;
      __asm__ volatile("%0 = sp" : "=r"(sp));
      diag(sp);
    }
#endif
    mm_int(mm_put(t, "btimg end rc="), rc);
    api->say(t);
    return rc ? 2 : 0;
  }
#endif
}
