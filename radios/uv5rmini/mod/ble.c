/* ble.c: Bluetooth LE on the UV-5R Mini as a RAM module. The radio advertises as
 * "BLOWFANG MINI" with the BLE-KISS service for BLE_SECONDS (phase 1: a phone or hamlet's
 * ble_serial_probe.py scan sees it) and takes one connection: what the other side writes to the
 * service's ...0002 comes back as notifications on ...0003 (phase 2, an echo; phase 3 hands the
 * frames to the modem). Then it stops the Bluetooth hardware and returns. Nothing is flashed.
 *
 * The Bluetooth controller is JieLi's (fw-AC63_BT_SDK cpu/br23/liba/btctrler.a, Apache-2.0,
 * fetched at build time and never committed): built with tools/mini_mod.py build --jl-lib
 * btctrler.a, link-time optimised down to its LE advertiser and slave (about 51 KB). JieLi runs
 * it as a task of its RTOS; the system image has none, so this file gives it what it calls,
 * cooperatively:
 *   - its task loop runs here, called once (esc_run) and left by esc_out when the module ends;
 *     its message queue (os_taskq_*) is a ring in this file, and waiting on it is where this
 *     module does its own work: timers, the cable (api->poll), keys, the screen, the host steps
 *   - interrupts: the controller asks for its two (BLE RX 38, BLE event 39) with request_irq;
 *     the table is JieLi's fixed one at RAM 0x2BF00, which the system image does not use (it
 *     runs with interrupts off). Every other interrupt is held off while the module runs, and
 *     at the end all is put back as found, interrupts off again.
 *   - a heap for its buffers, a few timers on api->ms, the ADC for its LDO trim, silent logs.
 * The host is ours and small: the controller's own calls (hci_ll.h's ll_hci_*), no pairing.
 *
 * Says: "ble up ..." once the controller runs, "ble adv ..." when advertising, "ble t=N ..."
 * every 10 s while no link is up, and at a link's end "ble conn", "ble disc" with "ble why RR"
 * (the controller's reason: 08 the link was lost, 13 the other side ended it), "ble att ..."
 * (what was asked and answered on it) and "ble ll ..." (the link layer's control PDUs from the
 * other side); "ble adv again" when advertising is set up anew, "ble end ..."
 * and "ble links ..." last; returns 0 when it ran its time or a key ended it, below 0
 * when something failed (-201 a controller assert, -202 a reset it asked for, -203 no task).
 *
 * Built with -D BLE_LINK (and --level 2, or --level 3 on image 6 for the transmitter) the pipe's
 * other end is the radio: the data link with a K6 on 440.850 (mod/link.h), a KISS frame each
 * way ("ble link ..." lines; phase 3 below).
 *
 * Built with -D BLE_DRY the controller is left out and a stand-in task of a few lines takes its
 * place: the simulator (emu_system.py --ble) runs the rest (queue, timers, interrupts on and
 * back off, the way out) on a chip it has no Bluetooth model of.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
/* What it carries (docs/uv5rmini-bluetooth.md): -D BT_SERIAL the BLE-KISS service (the
 * default when nothing is chosen), -D BT_KBD the keyboard host (bt/bt_kbd.h), both together
 * too; -D BT_APP: a module of its own around this file (bt/bt.h) */
#if !defined(BT_KBD) && !defined(BT_SERIAL)
#define BT_SERIAL 1
#endif
#if defined(BLE_LINK) && (!defined(BT_SERIAL) || defined(BT_APP))
#error "BLE_LINK is the BLE-KISS service's pipe to the radio: BT_SERIAL, no BT_APP"
#endif
#ifdef BT_APP
#include "bt/bt.h"
#endif
#ifdef BLE_LINK
#include "link.h"                      /* the data link with a K6 on 440.850 (phase 3) */
#ifndef BLE_LINK_PA
#define BLE_LINK_PA 0u                 /* the image's power step for an over: 0, the amplifier off */
#endif
#endif

#ifndef BLE_SECONDS
#ifdef BT_APP
#define BLE_SECONDS 0                  /* the module ends it (bt_app_poll), or the cable's stop */
#else
#define BLE_SECONDS 120
#endif
#endif
#define BLE_NAME "BLOWFANG MINI"
/* The supervision timeout this side asks the other for, a second into a link (an L2CAP
 * connection parameter update request; 0: none). BlueZ starts a link with 420 ms, nine
 * events at its 45 ms: one bad half second on 2.4 GHz and the link is gone. */
/* Transmit power, JieLi's step 0 to 9 (bt_max_pwr_set). LE has five steps of its own, 0 to 4,
 * and takes the smaller of this and 4: so 4 and up is LE's most. */
#ifndef BLE_TX_STEP
#define BLE_TX_STEP 7
#endif
/* The 24 MHz crystal's two load capacitors, 0 to 15 each (-1: left as found). Bluetooth's
 * carrier comes from this crystal: as the bootloader leaves them (3 and 3) the Mini's
 * advertising measured 125 kHz high on the Pluto (52 ppm; the link layer allows 150 kHz for
 * both ends together). JieLi's boards and the stock firmware set 10. Measured on the one
 * Mini we have, against the middle of a dozen neighbours' carriers (2026-12-07): 199 kHz
 * high at 0, 125 at 3, 16 at 10, 5 at 11, 6 low at 12, 33 low at 15. So 11.
 * BLE_OSC_SWEEP (ms a step, 0: none) goes through all sixteen values in turn while
 * advertising, the value in the advertising data, for tools/pluto_ble.py --by-data to read
 * the carrier at each. */
#ifndef BLE_OSC_CAP
#define BLE_OSC_CAP 11
#endif
#ifndef BLE_OSC_SWEEP
#define BLE_OSC_SWEEP 0u
#endif
#ifndef BLE_SUP_MS
#define BLE_SUP_MS 5000
#endif
#ifdef BLE_LINK
#define BLE_SAY_MS 30000u              /* the state line: seldom, a line holds the loop and the link listens */
#else
#define BLE_SAY_MS 10000u
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static const mm_api_t *A;

#include "bt/bt_rt.c"
#include "bt/bt_irq.c"
#include "bt/bt_os.c"

/* ---- the module ---- */
static u32 t_start, t_poll, t_said, t_end_asked;
static int phase;                                  /* 0 start, 1 advertising, 2 ending */
static volatile u32 end_sem;
static int end_rc;

static void say_state(const char *what) {
  char t[160], *p = mm_put(t, what);
  p = mm_put(p, " t=");
  p = mm_int(p, (int32_t)(now_ms() - t_start));
  p = mm_put(p, " posts=");
  p = mm_int(p, (int32_t)q_posts);
  p = mm_put(p, " wakes=");
  p = mm_int(p, (int32_t)q_wakes);
  p = mm_put(p, " fold=");                         /* wakes folded into a queued one, each run later (q_take) */
  p = mm_int(p, (int32_t)wake_folded);
  p = mm_put(p, " ev=");
  p = mm_int(p, (int32_t)ev_count);
  p = mm_put(p, " evt=");
  p = mm_hex(p, ev_types, 8);
  p = mm_put(p, " last=");
  p = mm_hex(p, ev_last, 8);
  p = mm_put(p, " heap=");
  p = mm_int(p, (int32_t)heap_peak);
#if defined(BT_HEAP_MISS) && !defined(BLE_HOST)
  p = mm_put(p, " miss=");
  p = mm_int(p, (int32_t)heap_miss);
  p = mm_put(p, "/");
  p = mm_int(p, (int32_t)heap_len);
#endif
  p = mm_put(p, " irq=");
  p = mm_hex(p, irqs_asked, 8);
  line(t);
}

/* the interrupt side: served (received packets, events), the gates, the lock, the hardware's words */
static void say_irq(u32 icfg) {
  char t[120], *p = mm_put(t, "ble irq n=");
  p = mm_int(p, (int32_t)isr_count);
  p = mm_put(p, " rx=");
  p = mm_int(p, (int32_t)isr_rx);
  p = mm_put(p, " evn=");
  p = mm_int(p, (int32_t)isr_event);
  p = mm_put(p, " icfg=");
  p = mm_hex(p, icfg, 8);
  p = mm_put(p, " was=");
  p = mm_hex(p, saved_icfg, 8);
  p = mm_put(p, " ipm=");
  p = mm_int(p, (int32_t)IPMASK);
  p = mm_put(p, " lock=");
  p = mm_int(p, irq_lock);
  p = mm_put(p, " on=");
  p = mm_hex(p, BLE_IRQ_ON, 4);
  p = mm_put(p, " pend=");
  p = mm_hex(p, BLE_IRQ_PEND, 4);
  p = mm_put(p, " fin=");
  p = mm_int(p, fail_in_irq);
  p = mm_put(p, " ck=");
  p = mm_int(p, (int32_t)isr_asks);
  line(t);
}

#if !defined(BLE_HOST) && !defined(BLE_DRY)
#define BLE_LIVE 1
#else
#define BLE_LIVE 0
#endif
static u32 adv_isr, adv_t, adv_due, n_readv;
static int silent_said;
static int adv_r;

/* advertising from the start: its timing, its data, the answer to a scan, and on. After a
 * link ends this is done whole again, a moment later (adv_watch): switched on alone from
 * inside the disconnection's event, the controller stayed silent on the radio (2026-12-07). */
static void adv_start(void) {
#if BLE_OSC_SWEEP
  /* (the crystal sweep: the capacitors' value behind the name, as test manufacturer data) */
  static u8 adv[3 + 2 + sizeof BLE_NAME - 1 + 5] = {2, 1, 6, sizeof BLE_NAME, 9};
  adv[sizeof adv - 5] = 4;
  adv[sizeof adv - 4] = 0xFF;
  adv[sizeof adv - 3] = 0xFF;
  adv[sizeof adv - 2] = 0xFF;
  adv[sizeof adv - 1] = osc_cap;
#else
  static u8 adv[3 + 2 + sizeof BLE_NAME - 1] = {2, 1, 6, sizeof BLE_NAME, 9};
#endif
  /* scan response: the BLE-KISS service, 00000001-ba2a-46c9-ae49-01b0961f68bb (LSB first) */
  static u8 rsp[18] = {17, 7, 0xbb, 0x68, 0x1f, 0x96, 0xb0, 0x01, 0x49, 0xae,
                       0xc9, 0x46, 0x2a, 0xba, 0x01, 0x00, 0x00, 0x00};
  /* Both event masks start at zero, and the controller then keeps a new link to itself: the
   * second run on the radio took three links and reported none, so hamlet's first request on
   * each went unanswered. The usual events, with "LE meta" (bit 61) among them, and of the LE
   * ones the link's start (1) and a change of its timing (3). */
  static const u8 events[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
#ifdef BT_KBD
  static const u8 le_events[8] = {0x07, 0, 0, 0, 0, 0, 0, 0};   /* + the scan's reports (bt_kbd.c) */
#else
  static const u8 le_events[8] = {0x05, 0, 0, 0, 0, 0, 0, 0};
#endif
  memcpy(adv + 5, BLE_NAME, sizeof BLE_NAME - 1);
  dev_hci_set_event_mask(events);
  ll_hci_set_event_mask(le_events);
  ll_hci_adv_set_params(160, 160, 0, 0, 0, 7, 0);  /* 100 ms, connectable undirected, 3 channels */
  ll_hci_adv_set_data(sizeof adv, adv);
  ll_hci_adv_scan_response_set_data(sizeof rsp, rsp);
  adv_r = ll_hci_adv_enable(1);
}

static void host_start(void) {
  ll_hci_init();
#if defined(BT_SERIAL) && !defined(BT_NO_ADV)        /* BT_NO_ADV: the radio is the module's (mod/bttx.c) */
  adv_start();
#endif
}

#include "bt/bt_att.c"
#ifdef BT_KBD
#include "bt/bt_kbd.c"
#endif
#include "bt/bt_serial.c"
#include "bt/bt_host.c"

/* Ending with a link up: an HCI Disconnect first (reason 0x13, "remote user terminated"), so
 * the other side hears LL_TERMINATE_IND instead of losing us to its supervision timeout
 * (before 2026-12-08 every module end with a link up showed as reason 08 there). The loop ends
 * the module once the disconnection complete has come, or a second after asking. */
static u32 bye_t;
static int bye_rc, bye_asked;
static void end_now(int rc);
#ifdef BT_APP
static int app_ended;
static void app_end(void) {
  if (app_ended) return;
  app_ended = 1;
  bt_app_end();
}
#endif
static void ask_end(int rc) {
  if (phase == 2) return;
#ifdef BT_KBD
  if (phase == 1 && !bye_asked && (conn != 0xFFFFu || KBD_UP)) {
    bye_asked = 1;
    bye_rc = rc;
    bye_t = now_ms();
#ifdef BT_APP
    app_end();
#endif
    bt_kbd_close();                                /* its Disconnect, as below */
    if (conn != 0xFFFFu) ll_hci_disconnect(conn, 0x13);
    return;
  }
#else
  if (phase == 1 && conn != 0xFFFFu && !bye_asked) {
    bye_asked = 1;
    bye_rc = rc;
    bye_t = now_ms();
#ifdef BT_APP
    app_end();
#endif
    ll_hci_disconnect(conn, 0x13);
    return;
  }
#endif
  end_now(bye_asked ? bye_rc : rc);
}
static void end_now(int rc) {
  if (phase == 2) return;
#ifdef BT_APP
  app_end();
#endif
#ifdef BT_KBD
  bt_kbd_close();
#endif
#ifdef BLE_LINK
  if (link_on) {
#if MM_NEED_LEVEL >= 3
    if (X.st != LT_IDLE) link_tx_end(A, &L, &X, -4);   /* keyed down, whatever the over was at */
#endif
    link_off(A, &L);
    link_on = 0;
  }
#endif
  phase = 2;
  end_rc = rc;
  t_end_asked = now_ms();
  int msg[1] = {(int)(intptr_t)&end_sem};
  os_taskq_post_type("btctrler", 0x40000D, 1, msg);   /* the controller's own shutdown */
}

/* The controller's task waits here for its next message: the module's own work runs while
 * the queue is empty. */
int os_taskq_pend(const char *fmt, int *msg, int n) {
  (void)fmt;
  for (;;) {
    u32 now = now_ms();
    /* nothing between two passes takes a second but a line said on the cable, and loop_t is
     * read anew after those: a step this size is the clock's own */
    if (loop_t && now - loop_t > 1000u) gaps++;
    loop_t = now;
    if (phase == 2 && (end_sem || now - t_end_asked > 1000u)) esc_out(end_rc);
    if (q_take(msg, n)) return OS_TASKQ;
    timers_run(now);
    host_poll();
#ifdef BT_KBD
    kbd_run(now);
#ifndef BT_APP
    {                                              /* no module to take them: kept as the typed line only */
      bt_key_t k;
      while (bt_kbd_poll(&k)) {}
    }
#endif
#endif
    if (bye_asked && phase == 1 && ((conn == 0xFFFFu && !KBD_UP) || now - bye_t > 1000u)) end_now(bye_rc);
    adv_watch(now);
    par_ask(now);
    loop_t = now_ms();
    if (phase == 0) {
      say_state("ble up");
      host_start();
      phase = 1;
      say_state("ble adv");
      say_irq(icfg_get());
      if (cfg_n) {                                   /* (the stand-in controller asks for nothing) */
        char c[120], *q = mm_int(mm_put(c, "ble cfg n="), (int32_t)cfg_n);
        for (u32 i = 0; i < cfg_n && i < CFG_N; i++) {
          q = mm_int(mm_put(q, " "), cfg_asked[i].id);
          q = mm_int(mm_put(q, ":"), cfg_asked[i].len);
          *q++ = (char)cfg_asked[i].how;
          *q = 0;
        }
        line(c);
      }
      if (osc_set) {                                 /* the crystal's capacitors: as found, and now */
        char c[64], *q = mm_hex(mm_put(c, "ble osc was="), osc_was, 8);
        q = mm_int(mm_put(q, " l="), (int32_t)(osc_was >> 11 & 15u));
        q = mm_int(mm_put(q, " r="), (int32_t)(osc_was >> 15 & 15u));
        q = mm_hex(mm_put(q, " now="), ANA_WLA_CON8, 8);
        q = mm_int(mm_put(q, " cap="), osc_cap == 0xFF ? -1 : osc_cap);
        line(c);
      }
      show();
#if defined(BT_KBD) && !defined(BT_APP)
      bt_kbd_open(0);                                /* the keyboard test: scan, pair, show what is typed */
#endif
#ifdef BT_APP
      {
        int r = bt_app_start(A);
        if (r) ask_end(r - 1);
      }
#endif
#ifdef BLE_LINK
      link_arm(A, &L);                               /* and the radio listens on 440.850 */
      link_on = 1;
      line("ble link on 440850000 level " LINK_LEVEL_TEXT);
#ifdef BLE_LINK_SELF                                 /* the simulator's: frames as if the pipe had brought them */
      for (int i = 1; i <= BLE_LINK_SELF; i++) {     /* (one, or as many as -D BLE_LINK_SELF=n says) */
        u8 f[] = {KISS_FEND, 0, 'P', 'I', 'N', 'G', ' ', '0', (u8)('0' + i), KISS_FEND};
        kiss_bytes(f, (int)sizeof f);
      }
#endif
#endif
      loop_t = now_ms();
      continue;
    }
#ifdef BLE_LINK
    if (phase == 1) link_run();
    if (link_busy()) {                               /* a packet coming in or an over going out: nothing slow now, */
      /* but the image's turn all the same: its poll is what feeds the watchdog, and an over
       * (4.5 s) outlasts the watchdog's 4 s. On the radio (2026-12-07) the first over sent
       * from here ended in the watchdog half a second before its last Morse letter. */
      if (now - t_poll >= 20u) {
        t_poll = now;
        if (A->poll()) ask_end(0);
      }
      continue;
    }
#endif
    if (now - t_poll >= 20u) {
      t_poll = now;
#ifdef BT_APP                                        /* the keys are the module's */
      if (A->poll()) ask_end(0);
      else if (BLE_SECONDS && now - t_start >= BLE_SECONDS * 1000u) ask_end(0);
#else
      if (A->poll()) ask_end(0);
      else if ((A->keys() & 0x3FFu) != MM_KEY_NONE) ask_end(0);
      else if (BLE_SECONDS && now - t_start >= BLE_SECONDS * 1000u) ask_end(0);   /* 0: no end */
#endif
    }
#ifdef BT_APP
    if (phase == 1 && !bye_asked) {
      int r = bt_app_poll(now);
      if (r) ask_end(r - 1);
      loop_t = now_ms();
    }
#endif
    if (show_due && now - show_t >= (show_due == 2 ? 100u : 1000u)) {
      show_due = 0;
      show_t = now;
      show();
      loop_t = now_ms();
    }
    if (conn != 0xFFFFu || KBD_UP) {
      t_said = now;                                  /* no line while a link is up (conn_told above) */
    } else if (phase == 1 && now - t_said >= BLE_SAY_MS) {
      t_said = now;
      say_state("ble");                              /* one line: a link may be starting under it */
      tr_say();
#ifdef BT_KBD
      kbd_say();
#endif
      loop_t = now_ms();
    }
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
#if defined(BT_APP)                                /* (the module draws its own) */
#elif defined(BT_SERIAL)
  static const char *const text[4] = {"BLE SERIAL", "ADVERTISE", "BLOWFANG", "KEY ENDS"};
#else
  static const char *const text[4] = {"BLE KBD", "STARTING", "BLOWFANG", "KEY ENDS"};
#endif
  /* an address of our own making: static random (top bits 11), "BFMINI" in spirit */
  static u8 mac[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  char t[128], *p;
  u32 icfg_end;
  int rc;

  A = api;
  heap = ram;
  heap_len = ram_len > 1024u ? (ram_len - 1024u) & ~7u : 0;
  ((blk_t *)heap)->size = heap_len;
  ((blk_t *)heap)->used = 0;
#ifndef BLE_HOST
  clk_last = (u16)T2_CNT;                          /* the module's clock starts here, at 0 */
  clk_ms = clk_rem = 0;
#endif
  t_start = t_said = now_ms();
  last_feed = api->ticks();
#ifdef BT_KBD
  memcpy(K.own, mac, 6);                           /* (the pairing's confirm values use our address) */
#endif
#ifndef BT_APP
  api->lines(text, 4);
#endif

  /* every interrupt off but the ones the controller asks for, all put back at the end */
  saved_icfg = icfg_get();
  cpu_cli();
  saved_ipmask = IPMASK;
  for (int i = 0; i < 8; i++) {
    saved_ip[i] = IP_REG[i];
    IP_REG[i] = 0;
  }
  for (int i = 0; i < 64; i++) saved_isr[i] = ISR_BASE[i];
  IPMASK = 0;

  if (BLE_LIVE) {
    osc_was = ANA_WLA_CON8;
    osc_set = 1;
    clk_set_default_osc_cap();
  }
  bt_pll_para(24000000u, 96000000u, 0, 0);        /* 96: the controller's waits run long, not short */
  /* The controller sends at its lowest step unless it is told its steps (its record starts
   * with all of them 0; JieLi's btcontroller_modules.h gives -15.7 dBm for step 0 and +6.4 for
   * step 9 on this chip family). The first runs on the radio sent at step 0, and hamlet
   * heard them at -82 dBm. */
  bt_max_pwr_set(BLE_TX_STEP, BLE_TX_STEP, BLE_TX_STEP, BLE_TX_STEP);
  le_controller_set_mac(mac);
  btctrler_task_init(&transport, 0);
  if (!task_fn) {
    rc = -203;
  } else {
    icfg_set(icfg_get() | ICFG_GATE);             /* the second gate; sti opens the first */
    cpu_sti();
    rc = esc_run(task_fn, task_arg);              /* back here only through esc_out */
  }

  cpu_cli();
  icfg_end = icfg_get();
  icfg_set((icfg_end & ~ICFG_GATES) | (saved_icfg & ICFG_GATES));
  for (int i = 0; i < 8; i++) IP_REG[i] = saved_ip[i];
  for (int i = 0; i < 64; i++) ISR_BASE[i] = saved_isr[i];
  IPMASK = saved_ipmask;
  irq_lock = 0;
  if (osc_set) ANA_WLA_CON8 = (ANA_WLA_CON8 & ~OSC_CAPS) | (osc_was & OSC_CAPS);

#ifdef BLE_DRY
  p = mm_put(t, "ble dry msgs ");
  p = mm_int(p, (int32_t)dry_msgs);
  p = mm_put(p, " ticks ");
  p = mm_int(p, (int32_t)(dry_ticks > 5));
  api->say(t);
#endif
  say_state(fail ? "ble fail" : "ble end");
  say_irq(icfg_end);
  tr_say();
#ifdef BLE_LINK
  p = mm_int(mm_put(t, "ble link rx="), (int32_t)L.n_rx);
  p = mm_int(mm_put(p, " bad="), (int32_t)L.n_bad);
  p = mm_int(mm_put(p, " tx="), (int32_t)n_link_tx);
  p = mm_int(mm_put(p, " kiss in="), (int32_t)n_kiss_in);
  p = mm_int(mm_put(p, " out="), (int32_t)n_kiss_out);
  p = mm_int(mm_put(p, " dropped="), (int32_t)n_kiss_bad);
  p = mm_int(mm_put(p, " again="), (int32_t)n_link_dup);
  p = mm_hex(mm_put(p, " sync="), L.rx.syncs, 4);
  p = mm_int(mm_put(p, " pkts="), (int32_t)n_link_pkts);
  api->say(t);
#endif
  p = mm_put(t, "ble rc ");
  p = mm_int(p, rc);
  p = mm_put(p, " at ");
  p = mm_hex(p, fail_at, 8);
  p = mm_put(p, " qfull ");
  p = mm_int(p, (int32_t)q_full);
  p = mm_put(p, " sem ");
  p = mm_int(p, (int32_t)end_sem);
  api->say(t);
  p = mm_put(t, "ble links ");
  p = mm_int(p, (int32_t)n_conn);
  p = mm_put(p, " disc ");
  p = mm_int(p, (int32_t)n_disc);
  p = mm_put(p, " writes ");
  p = mm_int(p, (int32_t)n_rx);
  p = mm_put(p, " bytes ");
  p = mm_int(p, (int32_t)n_bytes);
  p = mm_put(p, " sent ");
  p = mm_int(p, (int32_t)n_tx);
  p = mm_put(p, " drop ");
  p = mm_int(p, (int32_t)in_drop);
  p = mm_put(p, " back ");                           /* receive buffers given back to the controller */
  p = mm_int(p, (int32_t)rx_freed);
  p = mm_put(p, " kept ");                           /* events the full ring would have lost (bt_os.c in_keep) */
  p = mm_int(p, (int32_t)in_kept);
  p = mm_put(p, " bye ");                            /* 1: the module ended a live link with a Disconnect */
  p = mm_int(p, bye_asked);
  api->say(t);
#ifdef BT_KBD
  kbd_say();
#endif
  return rc;
}
