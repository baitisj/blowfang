/* SPDX-License-Identifier: MIT
 * Image 8's Bluetooth (module API level 5): JieLi's dual-mode controller (btctrler.a, classic
 * and LE, Apache-2.0, fetched at build time, never committed) and our shim for it, in the image
 * instead of in every module. Nothing here runs at boot: a module starts the controller with
 * bt_run and the image takes everything back when it returns, so the image boots, receives,
 * takes cable updates and loads modules with Bluetooth absent or broken
 * (docs/uv5rmini-bluetooth.md, "The split").
 *
 * The shim is the modules' own (mod/bt/bt_rt.c, bt_irq.c, bt_os.c), built here with BT_IMAGE
 * and BT_CLASSIC: the controller's build choices for both modes, ACL data passed up in the
 * controller's own buffers (the host gives them back), one-shot timers, and the few RTOS pieces
 * the classic part asks for besides (below). The controller runs as it does in mod/ble.c: its
 * task is called through esc_run on the module's stack, and its queue's wait (os_taskq_pend) is
 * where the host's work runs: the events and data the controller sent up, then the host's poll.
 * bt_end posts the controller's own shutdown; bt_run returns when it has gone.
 *
 * The host calls the controller's HCI functions by name (bt_sym): the table below holds the
 * ones the hosts use (mod/ble.c's LE host, the headset thread's HFP gateway), so the image
 * keeps them and a host needs no fixed API field for each. */
#include "../mod/mini_mod.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define BT_IMAGE 1
#define BT_CLASSIC 1
#define BT_KBD 1                        /* (the central's prototypes and roles) */
#define BT_SERIAL 1
#define BLE_OSC_CAP 11                  /* this board's crystal load capacitors (mod/ble.c) */
#define BLE_OSC_SWEEP 0u
#define BLE_LIVE 1

extern const mm_api_t mm_image_api;            /* arena.c: the image's own calls */
static const mm_api_t *A = &mm_image_api;

/* A breadcrumb that lives through the watchdog's restart (a run that hangs leaves no line): 16
 * words just under the update hand-over record, in the second RAM bank that neither the core
 * nor this image uses (core/core.ld). bt_run marks it, the shim's steps write where they are,
 * a run that ends wipes it; the next start finds it and says "bt crumb" (bt_crumb_say). */
#define CRUMB ((volatile u32 *)0x2FF40u)
#define CRUMB_MAGIC 0x42464352u                    /* "BFCR" */
enum { CR_MAGIC, CR_MS, CR_HIST, CR_LOOP, CR_ISR, CR_TIMER, CR_MSG, CR_EV, CR_EVLAST, CR_T0,
       CR_HEAP, CR_ECDH, CR_N = 16 };
static void crumb(u32 w);
#define CR(w) crumb(w)

#include "../mod/bt/bt_rt.c"
#include "../mod/bt/bt_irq.c"
#include "../mod/bt/bt_os.c"

/* where the controller's task is: the step, its time, the last four steps (newest low) */
static void crumb(u32 w) {
  volatile u32 *c = CRUMB;
  if (c[CR_MAGIC] != CRUMB_MAGIC) return;          /* (only inside a run) */
  c[CR_HIST] = c[CR_HIST] << 8 | (w & 0xFFu);
  c[CR_MS] = now_ms();
  c[CR_EV] = ev_count;
  c[CR_EVLAST] = ev_last;
  c[CR_HEAP] = heap_now;
}

/* ---- what the classic part asks for besides (the headset thread's link probe, 2026-12-08) ---- */
#define OS_NO_ERR 0
#define OS_TIMEOUT 11                   /* include_lib/system/os/os_error.h */
int os_sem_create(void *sem, int n) { *(volatile u32 *)sem = (u32)n; return OS_NO_ERR; }
int os_sem_set(void *sem, u16 n) { *(volatile u32 *)sem = n; return OS_NO_ERR; }
/* The controller's one task waits here only for what its own interrupts post (it has no other
 * task to wait for): the timers keep running meanwhile, as they would under JieLi's RTOS. A
 * timeout is in the RTOS's 10 ms ticks, 0 for no end. */
int os_sem_pend(void *sem, int timeout) {
  u32 t0 = now_ms();
  volatile u32 *s = (volatile u32 *)sem;
  for (;;) {
    u32 o = irq_save();
    if (*s) {
      --*s;
      irq_restore(o);
      return OS_NO_ERR;
    }
    irq_restore(o);
    if (timeout && now_ms() - t0 >= (u32)timeout * 10u) return OS_TIMEOUT;
    CR(9);
    timers_run(now_ms());
    delay(100);
  }
}
const char *os_current_task(void) { return "btctrler"; }
void *zalloc(u32 n) { return malloc(n); }          /* (malloc clears what it gives) */
static u16 timeout_add(void *priv, void (*f)(void *), u32 msec) {
  u16 id = sys_timer_add(priv, f, msec);
  if (id) tm[id - 1].once = 1;
  return id;
}
u16 sys_timeout_add(void *priv, void (*f)(void *), u32 msec) { return timeout_add(priv, f, msec); }
u16 usr_timeout_add(void *priv, void (*f)(void *), u32 msec, u8 prio) { (void)prio; return timeout_add(priv, f, msec); }
u16 usr_timer_add(void *priv, void (*f)(void *), u32 msec, u8 prio) { (void)prio; return sys_timer_add(priv, f, msec); }
void usr_timeout_del(u16 id) { sys_timeout_del(id); }
void usr_timer_del(u16 id) { sys_timeout_del(id); }
void sys_timer_del(u16 id) { sys_timeout_del(id); }
void unrequest_irq(u8 index) {
  u32 sh;
  if (index >= 64) return;
  sh = (index & 7u) * 4u;
  local_irq_disable();
  IP_REG[index >> 3] &= ~(15u << sh);
  local_irq_enable();
}
#define ANA_WLA_CON8_CAPS (*(volatile u32 *)0x1E1920u)
u32 clk_get_osc_cap(void) { return ANA_WLA_CON8_CAPS >> 11 & 0xFFu; }
u8 low_power_get_default_osc_type(void) { return 0; }
void low_power_reset_osc_type(u8 type) { (void)type; }
/* nothing of these here: no TWS, no flash writes, no events to an app, no trim store */
const u8 sniff_support_reset_anchor_point = 0;
const u32 sniff_long_interval = 0;
void lmp_ch_update_resume_hdl(void *p) { (void)p; }
int norflash_ioctl(void *dev, u32 cmd, u32 arg) { (void)dev; (void)cmd; (void)arg; return -1; }
void sys_event_notify(void *e) { (void)e; }
int user_send_cmd_prepare(int op, int argc, u8 *argv) { (void)op; (void)argc; (void)argv; return -1; }
void put_buf(const u8 *b, int n) { (void)b; (void)n; }
u32 get_chip_id(void) { return 0; }
void doe(u16 k, void *p, int n, u32 a) { (void)k; (void)p; (void)n; (void)a; }
const char __VERSION_BEGIN[4] = "BF8";
struct tws_func_stub_t { void *a; };
TAG(c_BL) TAG(d_BL) TAG(e_BL) TAG(i_BL) TAG(d_LMP) TAG(e_LMP) TAG(v_LMP) TAG(d_TWS) TAG(i_TWS)
/* the classic ACL pools (JieLi's linker scripts place them; 3 x 512 each is the HFP's need) */
#define BT_ACL_POOL (3u * 512u)
u8 acl_tx_pool[BT_ACL_POOL] __attribute__((aligned(4)));
u8 acl_rx_pool[BT_ACL_POOL] __attribute__((aligned(4)));
__asm__(".global acl_tx_pool_end\n"
        ".set acl_tx_pool_end, acl_tx_pool + 1536\n"
        ".global acl_rx_pool_end\n"
        ".set acl_rx_pool_end, acl_rx_pool + 1536\n");

/* ---- the controller's heap: the image's own RAM, under the module arena ---- */
#define BT_HEAP (24u * 1024u)
static u8 bt_heap[BT_HEAP] __attribute__((aligned(8)));

/* ---- the run ---- */
static const mm_bt_host_t *H;
static volatile u32 end_sem;
static int end_rc, phase, end_posted;                          /* 0 not running, 1 up, 2 ending */
static u32 t_end_asked, t_up;
static u32 saved_icfg, saved_ipmask, saved_ip[8], saved_isr[64];

/* What the controller sent up, to the host: the ring, data that found it full, then the spare
 * slot. At most a ringful each time, so a busy link cannot hold the loop (Gemini's review). */
static void bt_up(void) {
  if (in_tail != in_head || ov_tail != ov_head || in_keep_full) CR(2);   /* to the host */
  for (u32 k = 0; k < IN_N && in_tail != in_head; k++) {
    u32 i = in_tail;
    if (in[i].type == 2 && in[i].p) H->in(2, in[i].p, in[i].n);
    else H->in(in[i].type, in[i].b, in[i].len);
    in_tail = (in_tail + 1) % IN_N;
  }
  for (u32 k = 0; k < ACL_OV && ov_tail != ov_head; k++) {
    u32 i = ov_tail;
    H->in(2, acl_ov[i].p, acl_ov[i].n);
    ov_tail = (ov_tail + 1) % ACL_OV;
  }
  if (in_keep_full) {                             /* (taken whole: t_send may move it to the ring) */
    u8 b[IN_SZ], type, len, got = 0;
    local_irq_disable();
    if (in_keep_full) {
      type = in_keep.type;
      len = in_keep.len;
      memcpy(b, in_keep.b, len);
      in_keep_full = 0;
      got = 1;
    }
    local_irq_enable();
    if (got) H->in(type, b, len);
  }
}

/* The controller's task waits here; the host's work runs while its queue is empty. The
 * watchdog and what came up go first, also while the queue keeps filling, and everything that
 * came up reaches the host before the end: the host gives back the controller's data buffers
 * (Gemini's review, 2026-12-08). */
int os_taskq_pend(const char *fmt, int *msg, int n) {
  (void)fmt;
  for (;;) {
    u32 now = now_ms();
    CRUMB[CR_LOOP] = now;
    CR(1);
    if (A->ticks() - last_feed > 1000u) {          /* 100 ms: the watchdog, as delay() does */
      last_feed = A->ticks();
      A->delay_us(1);
    }
    bt_up();
    if (phase == 2) {
      if (end_sem || now - t_end_asked > 1000u) esc_out(end_rc);
      if (!end_posted) {                           /* the queue was full when the end was asked */
        int m[1] = {(int)(intptr_t)&end_sem};
        end_posted = os_taskq_post_type("btctrler", 0x40000D, 1, m) == 0;
      }
    }
    if (q_take(msg, n)) {
      CRUMB[CR_MSG] = (u32)msg[0];
      CR(8);                                       /* the controller's task runs this message */
      return OS_TASKQ;
    }
    timers_run(now);
    if (phase == 1 && H->poll) {
      CR(4);
      H->poll(now);
      CR(5);
    }
  }
}

static void bt_end(int rc) {
  if (phase != 1) return;
  phase = 2;
  end_rc = rc;
  t_end_asked = now_ms();
  int msg[1] = {(int)(intptr_t)&end_sem};
  end_posted = os_taskq_post_type("btctrler", 0x40000D, 1, msg) == 0;   /* the controller's own shutdown */
}

static void bt_acl(int type, const u8 *p, int n) {
  if (phase == 1 && ble_to_controller) ble_to_controller(type, p, n);
}

static void say_end(int rc) {
  char t[160], *p = mm_int(mm_put(t, "bt end rc="), rc);
  p = mm_int(mm_put(p, " t="), (int32_t)(now_ms() - t_up));
  p = mm_int(mm_put(p, " posts="), (int32_t)q_posts);
  p = mm_int(mm_put(p, " full="), (int32_t)q_full);
  p = mm_int(mm_put(p, " ev="), (int32_t)ev_count);
  p = mm_int(mm_put(p, " drop="), (int32_t)in_drop);
  p = mm_int(mm_put(p, " kept="), (int32_t)in_kept);
  p = mm_int(mm_put(p, " ov="), (int32_t)ov_used);
  p = mm_int(mm_put(p, " lost="), (int32_t)acl_lost);
  p = mm_int(mm_put(p, " heap="), (int32_t)heap_peak);
  p = mm_int(mm_put(p, " irq="), (int32_t)isr_count);
  p = mm_int(mm_put(p, " fail="), fail);
  if (fail) {                                      /* where: the reset's caller, then code words on the stack */
    p = mm_hex(mm_put(p, " at="), fail_at, 8);
    p = mm_int(mm_put(p, " isr="), fail_in_irq);
    line(t);
    p = mm_put(t, "bt fail s");
    for (int i = 0; i < FAIL_W && fail_w[i]; i++) p = mm_hex(mm_put(p, " "), fail_w[i], 8);
  }
  line(t);
}

static int bt_run(const mm_bt_host_t *h) {
  static const u8 mac0[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  u32 icfg_end;
  int rc;

  if (phase || !h || !h->in) return -1;
  H = h;
  heap = bt_heap;
  heap_len = BT_HEAP;
  heap_now = heap_peak = 0;
  ((blk_t *)heap)->size = heap_len;
  ((blk_t *)heap)->used = 0;
  q_head = q_tail = q_full = q_posts = q_wakes = 0;
  in_head = in_tail = 0;
  in_keep_full = in_kept = 0;
  ev_count = ev_types = ev_last = in_drop = rx_freed = 0;   /* each run's "bt end" counts its own */
  isr_count = isr_rx = isr_event = 0;
  wake_owed = wake_folded = 0;                     /* (no wake owed from a run that ended) */
  ov_head = ov_tail = ov_used = acl_lost = 0;
  end_sem = 0;
  fail = fail_in_irq = 0;
  memset(fail_w, 0, sizeof fail_w);
  memset(tm, 0, sizeof tm);
  clk_last = (u16)T2_CNT;
  clk_ms = clk_rem = 0;
  last_feed = A->ticks();
  t_up = now_ms();
  for (int i = 0; i < CR_N; i++) CRUMB[i] = 0;
  CRUMB[CR_T0] = A->ms();                          /* (the image's clock: from boot) */
  CRUMB[CR_MAGIC] = CRUMB_MAGIC;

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
  osc_was = ANA_WLA_CON8;
  osc_set = 1;
  clk_set_default_osc_cap();
  bt_pll_para(24000000u, 96000000u, 0, 0);
  bt_max_pwr_set(h->tx_step, h->tx_step, h->tx_step, h->tx_step);
  le_controller_set_mac((void *)(h->mac ? h->mac : mac0));
  phase = 1;
  btctrler_task_init(&transport, 0);
  if (!task_fn) {
    rc = -203;
  } else {
    icfg_set(icfg_get() | ICFG_GATE);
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
  ANA_WLA_CON8 = (ANA_WLA_CON8 & ~OSC_CAPS) | (osc_was & OSC_CAPS);
  task_fn = 0;
  phase = 0;
  H = 0;
  CRUMB[CR_MAGIC] = 0;                             /* it ended: nothing to tell at the next start */
  say_end(rc);
  return rc;
}

/* The P-256/P-192 steps (the linker's --wrap, Makefile): the controller runs Secure Simple
 * Pairing's inline (config_bt_function 0), from LMP, with no watchdog feed inside. */
int __real_uECC_compute_public_key(const u8 *priv, u8 *pub, const void *curve);
int __real_uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *secret, const void *curve);
int __wrap_uECC_compute_public_key(const u8 *priv, u8 *pub, const void *curve) {
  u32 t = now_ms();
  CR(10);
  int r = __real_uECC_compute_public_key(priv, pub, curve);
  CRUMB[CR_ECDH] = 1u << 30 | (now_ms() - t);   /* 4xxxxxxx: public key */
  CR(11);
  return r;
}
int __wrap_uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *secret, const void *curve) {
  u32 t = now_ms();
  CR(12);
  int r = __real_uECC_shared_secret(pub, priv, secret, curve);
  CRUMB[CR_ECDH] = 2u << 30 | (now_ms() - t);   /* 8xxxxxxx: shared secret */
  CR(13);
  return r;
}

/* At the image's start: a run the watchdog ended left its breadcrumb. One line, then wiped:
 * "bt crumb h=<last four steps, newest last> ms=<bt clock> loop=<bt clock at the loop's last
 * pass> isr=<interrupts> tm=<last timer callback> msg=<last message type> ev=<events> evl=<last
 * event: type, three bytes> t0=<image clock at bt_run> heap=<bytes> ecdh=<kind<<30 | ms>". */
void bt_crumb_say(void) {
  volatile u32 *c = CRUMB;
  /* the words in the order said, their names, and which are said in hex (a table: image 10
   * needed the flash this saves) */
  static const char *const name[] = {
    "bt crumb h=",
    " ms=",
    " loop=",
    " isr=",
    " tm=",
    " msg=",
    " ev=",
    " evl=",
    " t0=",
    " heap=",
    " ecdh=",
  };
  static const u8 word[] = {
    CR_HIST,
    CR_MS,
    CR_LOOP,
    CR_ISR,
    CR_TIMER,
    CR_MSG,
    CR_EV,
    CR_EVLAST,
    CR_T0,
    CR_HEAP,
    CR_ECDH,
  };
  const u32 in_hex = 1u << 0 | 1u << 4 | 1u << 7 | 1u << 10;
  char t[200], *p = t;
  if (c[CR_MAGIC] != CRUMB_MAGIC) return;
  for (u32 i = 0; i < sizeof(word); i++) {
    p = mm_put(p, name[i]);
    p = (in_hex >> i) & 1u ? mm_hex(p, c[word[i]], 8) : mm_int(p, (int32_t)c[word[i]]);
  }
  c[CR_MAGIC] = 0;
  line(t);
}

/* ---- the controller's functions by name ---- */
#define S(f) {#f, (void *)f},
void lmp_hci_reset(void);
void lmp_hci_write_local_address(void);
void lmp_hci_read_local_address(void);
void lmp_hci_write_scan_enable(void);
void lmp_hci_write_class_of_device(void);
void lmp_hci_write_local_name(void);
void lmp_hci_write_simple_pairing_mode(void);
void lmp_hci_write_page_timeout(void);
void lmp_hci_write_connection_accept_timeout(void);
void lmp_hci_write_link_supervision_timeout(void);
void lmp_hci_inquiry(void);
void lmp_hci_cancel_inquiry(void);
void lmp_hci_remote_name_request(void);
void lmp_hci_create_connection(void);
void lmp_hci_connection_cancel(void);
void lmp_hci_accept_connection_request(void);
void lmp_hci_reject_connection_request(void);
void lmp_hci_disconnect(void);
void lmp_hci_io_capability_request_reply(void);
void lmp_hci_user_confirmation_request_reply(void);
void lmp_hci_user_confirmation_request_negative_reply(void);
void lmp_hci_link_key_request_reply(void);
void lmp_hci_link_key_request_negative_reply(void);
void lmp_hci_pin_code_request_reply(void);
void lmp_hci_pin_code_request_negative_reply(void);
void lmp_hci_authentication_requested(void);
void lmp_hci_set_connection_encryption(void);
void lmp_hci_setup_sync_connection(void);
void lmp_hci_accept_sco_connection_request(void);
void lmp_hci_disconnect_sync_connection(void);
void lmp_hci_exit_sniff_mode(void);
void lmp_hci_send_packet(void);
void lmp_private_get_tx_packet_buffer(void);
void lmp_hci_private_free_acl_packet(void);
void lmp_private_get_esco_packet(void);
void lmp_private_free_esco_packet(void);
void lmp_private_send_esco_packet(void);
void lmp_private_get_esco_data_len(void);
void lmp_private_get_esco_remain_buffer_size(void);
void lmp_private_get_esco_conn_exist(void);
void ll_hci_private_free_dma_rx(u8 *rx_head);
void ll_hci_set_data_length(u16 h, u16 tx_octets, u16 tx_time);
/* crypto_toolbox_Osize.a's micro-ecc: P-256 for LE Secure Connections, done by the host (the
 * controller's own LE P-256 commands end in weak hooks that do nothing) */
int uECC_make_key(u8 *pub, u8 *priv, const void *curve);
int uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *secret, const void *curve);
int uECC_valid_public_key(const u8 *pub, const void *curve);
const void *uECC_secp256r1(void);
void uECC_set_rng(int (*rng)(u8 *dest, unsigned size));
static const struct { const char *name; void *f; } syms[] = {
  S(lmp_hci_reset)
  S(lmp_hci_write_local_address)
  S(lmp_hci_read_local_address)
  S(lmp_hci_write_scan_enable)
  S(lmp_hci_write_class_of_device)
  S(lmp_hci_write_local_name)
  S(lmp_hci_write_simple_pairing_mode)
  S(lmp_hci_write_page_timeout)
  S(lmp_hci_write_connection_accept_timeout)
  S(lmp_hci_write_link_supervision_timeout)
  S(lmp_hci_inquiry)
  S(lmp_hci_cancel_inquiry)
  S(lmp_hci_remote_name_request)
  S(lmp_hci_create_connection)
  S(lmp_hci_connection_cancel)
  S(lmp_hci_accept_connection_request)
  S(lmp_hci_reject_connection_request)
  S(lmp_hci_disconnect)
  S(lmp_hci_io_capability_request_reply)
  S(lmp_hci_user_confirmation_request_reply)
  S(lmp_hci_user_confirmation_request_negative_reply)
  S(lmp_hci_link_key_request_reply)
  S(lmp_hci_link_key_request_negative_reply)
  S(lmp_hci_pin_code_request_reply)
  S(lmp_hci_pin_code_request_negative_reply)
  S(lmp_hci_authentication_requested)
  S(lmp_hci_set_connection_encryption)
  S(lmp_hci_setup_sync_connection)
  S(lmp_hci_accept_sco_connection_request)
  S(lmp_hci_disconnect_sync_connection)
  S(lmp_hci_exit_sniff_mode)
  S(lmp_hci_send_packet)
  S(lmp_private_get_tx_packet_buffer)
  S(lmp_hci_private_free_acl_packet)
  S(lmp_private_get_esco_packet)
  S(lmp_private_free_esco_packet)
  S(lmp_private_send_esco_packet)
  S(lmp_private_get_esco_data_len)
  S(lmp_private_get_esco_remain_buffer_size)
  S(lmp_private_get_esco_conn_exist)
  S(ll_hci_init)
  S(ll_hci_set_event_mask)
  S(dev_hci_set_event_mask)
  S(ll_hci_adv_set_params)
  S(ll_hci_adv_set_data)
  S(ll_hci_adv_scan_response_set_data)
  S(ll_hci_adv_enable)
  S(ll_hci_disconnect)
  S(ll_hci_scan_set_params)
  S(ll_hci_scan_enable)
  S(ll_hci_create_conn_ext)
  S(ll_hci_create_conn_cancel)
  S(ll_hci_start_encryption)
  S(ll_hci_get_le_rand)
  S(ll_hci_connection_update)
  S(ll_hci_private_free_dma_rx)
  S(ll_hci_set_data_length)
  S(uECC_make_key)                          /* LE Secure Connections (the K250) */
  S(uECC_shared_secret)
  S(uECC_valid_public_key)
  S(uECC_secp256r1)
  S(uECC_set_rng)
};

int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (u8)*a - (u8)*b;
}

static void *bt_sym(const char *name) {
  for (u32 i = 0; i < sizeof syms / sizeof syms[0]; i++)
    if (!strcmp(syms[i].name, name)) return syms[i].f;
  return 0;
}

const mm_bt_api_t bt_api = {bt_run, bt_end, bt_acl, bt_sym};
