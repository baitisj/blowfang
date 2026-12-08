/* bt/bt_os.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). What the controller asks of the system: time, chip, power, the ADC, a heap, the RTOS pieces, timers, the HCI transport.
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
/* ---- time, chip, power: what the controller asks of the system ---- */
static u32 last_feed;
void delay(unsigned n) {                           /* JieLi's: a loop of nops */
  while (n--) CPU("nop");
  if (in_isr()) {                                  /* (see now_ms: no API call from a handler) */
    isr_asks++;
    return;
  }
  if (A->ticks() - last_feed > 1000u) {          /* 100 ms: keep the watchdog fed */
    last_feed = A->ticks();
    A->delay_us(1);
  }
}
void os_time_dly(int ticks) {                      /* JieLi's tick is 10 ms */
  if (in_isr()) {
    isr_asks++;
    return;
  }
  A->delay_us((u32)ticks * 10000u);
}
u32 get_chip_version(void) { return *(volatile u32 *)0x1E0200u; }
/* The crystal's load capacitors: analog register WLA_CON8, the left one in bits 11 to 14, the
 * right one in 15 to 18 (JieLi's clock.c, clk_set_osc_cap). The controller asks for "the
 * default" when it starts; JieLi's own answer sets what the board's start gave clk_init_osc_cap,
 * which nothing here has called. */
#define ANA_WLA_CON8 (*(volatile u32 *)0x1E1920u)
#define OSC_CAPS 0x0007F800u
static u32 osc_was;
static u8 osc_set, osc_cap = 0xFF;
static int osc_want = BLE_OSC_CAP;
static void osc_caps(u32 c) {
  ANA_WLA_CON8 = (ANA_WLA_CON8 & ~OSC_CAPS) | (c & 15u) << 11 | (c & 15u) << 15;
  osc_cap = (u8)(c & 15u);
}
void clk_set_default_osc_cap(void) {
  if (osc_want >= 0 && osc_set) osc_caps((u32)osc_want);
}
u8 power_is_poweroff_post(void) { return 0; }
static const int power_dummy;
void *low_power_get(void *priv, const void *ops) { (void)priv; (void)ops; return (void *)&power_dummy; }
void low_power_put(void *priv) { (void)priv; }
void low_power_on(void) {}
void low_power_request(void) {}
u8 low_power_get_osc_type(void) { return 0; }
int low_power_trace_drift(u32 usec) { (void)usec; return 0; }
int br23_fm_tx_mode(void) { return 0; }            /* no FM transmitter here */
int fm_tx_ch(void) { return 0; }

/* the controller keeps its RF trims in JieLi's config store; here there is none, so it
 * calibrates every run (a read fails, a write is dropped) */
/* what it asks for is kept, to be said once ("ble cfg": id:length, r read, w written, h asked
 * of the factory's store): JieLi's ids are in include_lib/system/syscfg_id.h (93 the trim
 * information, 110 the crystal's frequency offset, 601 the RF power) */
#define CFG_N 12
static struct { u16 id; u8 len, how; } cfg_asked[CFG_N];
static u32 cfg_n;
static void cfg_note(u16 id, u32 len, u8 how) {
  for (u32 i = 0; i < cfg_n && i < CFG_N; i++)
    if (cfg_asked[i].id == id && cfg_asked[i].how == how) return;
  if (cfg_n < CFG_N) {
    cfg_asked[cfg_n].id = id;
    cfg_asked[cfg_n].len = (u8)len;
    cfg_asked[cfg_n].how = how;
  }
  cfg_n++;
}
int syscfg_read(u16 id, void *buf, u16 len) { (void)buf; cfg_note(id, len, 'r'); return -1; }
int syscfg_write(u16 id, void *buf, u16 len) { (void)buf; cfg_note(id, len, 'w'); return len; }
static int btif_has(u16 id) { cfg_note(id, 0, 'h'); return 0; }
static const struct { void *a; int (*has)(u16); } btif_ops = {0, btif_has};
const void *get_syscfg_btif_ops(void) { return &btif_ops; }

/* The ADC, for the controller's LDO trim: it starts a conversion here and reads the result
 * registers itself. Channel numbers and the mux as JieLi's cpu/br23/adc_api.c (facts only). */
#define ADC_CON (*(volatile u32 *)0x1E3100u)
#define ANA_WLA_CON4 (*(volatile u32 *)0x1E1910u)
#define ANA_WLA_CON25 (*(volatile u32 *)0x1E1964u)
#define ANA_ADA_CON3 (*(volatile u32 *)0x1E19C0u)
#define CLK_PLL_CON1 (*(volatile u32 *)0x1E0020u)
void P33_CON_SET(u16 addr, u8 start, u8 len, u8 data);   /* cpu.a p33.c.o */
void adc_pmu_detect_en(u32 en);
void adc_pmu_ch_select(u32 ch);
u32 adc_sample(u32 ch) {
  u32 con = 6u | 15u << 12 | (ch & 15u) << 8 | 1u << 3 | 1u << 6;   /* no interrupt */
  if ((ch & 0xFFFFu) == 0xFu) {                    /* the mux: PMU, audio, PLL, FM or BT */
    P33_CON_SET(4, 0, 1, 0);
    ANA_ADA_CON3 = (ANA_ADA_CON3 & ~(0x7Fu << 24)) | 0x73u << 24;
    CLK_PLL_CON1 &= ~(1u << 18);
    ANA_WLA_CON25 &= ~(1u << 19);
    ANA_WLA_CON4 &= ~(1u << 6);
    switch ((ch >> 16) & 15u) {
      case 0: adc_pmu_detect_en(1); adc_pmu_ch_select(ch >> 20); break;
      case 4: ANA_WLA_CON4 |= 1u << 6; break;
      default: break;
    }
  }
  ADC_CON = con;
  ADC_CON |= 1u << 4;
  ADC_CON |= 1u << 6;
  return 0;
}
u32 adc_value_to_voltage(u32 vbg, u32 val) { return vbg ? val * 1168u / vbg : 0; }  /* mV, untrimmed */

/* ---- a heap: first fit over the module's spare RAM, blocks merged when freed ---- */
typedef struct blk { u32 size; u32 used; } blk_t;
static u8 *heap;
static u32 heap_len, heap_peak;
#ifdef BT_HEAP_MISS
static u32 heap_miss;                  /* -D BT_HEAP_MISS: allocations that found no block */
#endif
#ifndef BLE_HOST
static u32 heap_now;
static blk_t *blk_next(blk_t *b) { return (blk_t *)((u8 *)b + b->size); }
/* under the lock: the controller allocates a link inside its receive interrupt */
void *malloc(u32 n) {
  void *got = 0;
  n = (n + sizeof(blk_t) + 7u) & ~7u;
  local_irq_disable();
  for (blk_t *b = (blk_t *)heap; (u8 *)b < heap + heap_len; b = blk_next(b)) {
    if (b->used) continue;
    while ((u8 *)blk_next(b) < heap + heap_len && !blk_next(b)->used) b->size += blk_next(b)->size;
    if (b->size < n) continue;
    if (b->size - n >= 16u) {
      blk_t *r = (blk_t *)((u8 *)b + n);
      r->size = b->size - n;
      r->used = 0;
      b->size = n;
    }
    b->used = 1;
    heap_now += b->size;
    if (heap_now > heap_peak) heap_peak = heap_now;
    got = b + 1;
    break;
  }
  local_irq_enable();
#ifdef BT_HEAP_MISS
  if (!got) heap_miss++;
#endif
  if (got) memset(got, 0, ((blk_t *)got - 1)->size - sizeof(blk_t));
  return got;
}
void free(void *p) {
  if (!p) return;
  blk_t *b = (blk_t *)p - 1;
  local_irq_disable();
  b->used = 0;
  heap_now -= b->size;
  local_irq_enable();
}
#endif

/* ---- the RTOS pieces: mutexes do nothing (one thread), a semaphore is a count ---- */
int os_mutex_create(void *m) { (void)m; return 0; }
int os_mutex_del(void *m, int how) { (void)m; (void)how; return 0; }
int os_mutex_pend(void *m, int timeout) { (void)m; (void)timeout; return 0; }
int os_mutex_post(void *m) { (void)m; return 0; }
int os_sem_post(void *sem) { ++*(volatile u32 *)sem; return 0; }

static void (*task_fn)(void *);
static void *task_arg;
int task_create(void (*f)(void *), void *arg, const char *name) {
  (void)name;
  task_fn = f;
  task_arg = arg;
  return 0;
}

/* the task's queue: messages of up to 14 words, type first */
#define QN 24
#define QW 14
static int q[QN][QW];
static volatile u32 q_head, q_tail;
static u32 q_full, q_posts, q_wakes;
#define OS_TASKQ 13
#define OS_Q_FULL 21
#define MSG_WAKE 255                               /* a controller thread to run */
/* Each of the controller's thread_resume calls counts one more pending run of that thread and
 * posts one wake; its thread_schedule runs each thread with a count once per wake. So a wake
 * folded into one already queued is a run owed: until 2026-12-08 it was dropped, and the last
 * packet of a burst (the third piece of a 65-byte key) stayed in the controller until some
 * other message made its task run, 25-40 s later on the radio. Owed wakes are counted here and
 * put back in the queue each time a wake is taken (q_take), as a queue that held them all. */
static u32 wake_owed, wake_folded;
static int wake_msg[QW];                           /* the last wake folded: given out if the queue is empty */
int os_taskq_post_type(const char *name, int type, int argc, int *argv) {
  (void)name;
  int rc = 0;
  local_irq_disable();
  if (type == MSG_WAKE) {
    q_wakes++;
    for (u32 i = q_tail; i != q_head; i = (i + 1) % QN)
      if (q[i][0] == MSG_WAKE) {                   /* one queued already: this one is owed */
        wake_msg[0] = type;
        for (int k = 0; k < argc && k < QW - 1; k++) wake_msg[1 + k] = argv[k];
        wake_owed++;
        wake_folded++;
        goto out;
      }
  }
  if ((q_head + 1) % QN == q_tail) {
    q_full++;
    rc = OS_Q_FULL;
    goto out;
  }
  q[q_head][0] = type;
  for (int i = 0; i < argc && i < QW - 1; i++) q[q_head][1 + i] = argv[i];
  q_head = (q_head + 1) % QN;
  q_posts++;
  {
    u32 i = pl_n++ % PL_N;
    pl[i].t = now_ms();
    pl[i].ty = (u32)type;
    pl[i].a = argc > 0 ? (u32)argv[0] : 0;
    pl[i].b = argc > 1 ? (u32)argv[1] : 0;
    pl[i].isr = (u8)in_isr();
  }
out:
  local_irq_enable();
  return rc;
}

/* the next message for the controller's task, if any (1); a wake taken leaves the next owed
 * one queued behind whatever else is waiting */
static int q_take(int *msg, int n) {
  int got = 0;
  local_irq_disable();
  if (q_tail != q_head) {
    for (int i = 0; i < n && i < QW; i++) msg[i] = q[q_tail][i];
    if (q[q_tail][0] == MSG_WAKE && wake_owed) {   /* the same slot goes to the back of the queue */
      if (q_tail != (q_head + 1) % QN) {
        for (int i = 0; i < QW; i++) q[q_head][i] = q[q_tail][i];
        q_head = (q_head + 1) % QN;
        wake_owed--;
      }
    }
    q_tail = (q_tail + 1) % QN;
    got = 1;
  } else if (wake_owed) {                          /* (owed while the queue was full at a take) */
    for (int i = 0; i < n && i < QW; i++) msg[i] = wake_msg[i];
    wake_owed--;
    got = 1;
  }
  local_irq_enable();
  return got;
}

/* timers: JieLi's sys_timer (periodic) and sys_timeout (once) share the ids */
#ifdef BT_CLASSIC                                  /* (the image's dual-mode controller: more of them, one-shots) */
#define TN 16
static struct { void (*f)(void *); void *priv; u32 period, due, rr_isr, rr_loop, rr_t; u8 once; } tm[TN];
#else
#define TN 8
static struct { void (*f)(void *); void *priv; u32 period, due, rr_isr, rr_loop, rr_t; } tm[TN];
#endif
u16 sys_timer_add(void *priv, void (*f)(void *), u32 msec) {
  for (int i = 0; i < TN; i++)
    if (!tm[i].f) {
      tm[i].f = f;
      tm[i].priv = priv;
      tm[i].period = msec ? msec : 1;
      tm[i].due = now_ms() + tm[i].period;
      tm[i].rr_isr = tm[i].rr_loop = tm[i].rr_t = 0;
#ifdef BT_CLASSIC
      tm[i].once = 0;
#endif
      tl_add('A', i + 1, msec, (u32)(uintptr_t)f);
      return (u16)(i + 1);
    }
  return 0;
}
int sys_timer_modify(u16 id, u32 msec) {
  if (!id || id > TN || !tm[id - 1].f) return -1;
  u32 o = irq_save();
  tm[id - 1].period = msec ? msec : 1;
  tm[id - 1].due = now_ms() + tm[id - 1].period;
  irq_restore(o);
  tl_add('M', id, msec, 0);
  return 0;
}
void sys_timer_re_run(u16 id) {
  if (!id || id > TN || !tm[id - 1].f) return;
  u32 o = irq_save();
  tm[id - 1].rr_t = now_ms();
  tm[id - 1].due = tm[id - 1].rr_t + tm[id - 1].period;
  irq_restore(o);
  if (in_isr()) tm[id - 1].rr_isr++;
  else tm[id - 1].rr_loop++;
}
void sys_timer_set_user_data(u16 id, void *priv) {
  if (id && id <= TN) tm[id - 1].priv = priv;
}
void sys_timeout_del(u16 id) {
  if (id && id <= TN && tm[id - 1].f) {
    tl_add('D', id, tm[id - 1].rr_isr, tm[id - 1].rr_loop);
    tm[id - 1].f = 0;
  }
}
/* The receive handler restarts the link's supervision timer (sys_timer_re_run) while the
 * loop is here: the check and the new due time are one section, so a packet heard between
 * them cannot be lost and the timer fire right behind it (Gemini's review, 2026-12-08). */
static void timers_run(u32 now) {
  for (int i = 0; i < TN; i++) {
    u32 o = irq_save();
    int fire = tm[i].f && (int32_t)(now - tm[i].due) >= 0;
    if (fire) tm[i].due = now + tm[i].period;
    irq_restore(o);
    if (fire) {
      if (tm[i].period >= 100u) tl_add('F', i + 1, tm[i].period, tm[i].rr_t);
      if (tm[i].priv && tm[i].period >= 100u && tm[i].period != 1280u && !(cs_have & 2)) {
        memcpy(cs_b, tm[i].priv, sizeof cs_b);     /* (1280: advertising's own timer) */
        cs_have |= 2;
        if (lk_ent) {
          static const u16 at[8] = {16, 52, 88, 326, 350, 354, 356, 102};
          for (int k = 0; k < 8; k++) hw_end[k] = (u16)(lk_ent[at[k]] | lk_ent[at[k] + 1] << 8);
          hw_have = 1;
          lk_frozen = 1;
        }
      }
#ifdef BT_CLASSIC
      if (tm[i].once) {                            /* a timeout: once, then its slot is free */
        void (*f)(void *) = tm[i].f;
        tm[i].f = 0;
        f(tm[i].priv);
        continue;
      }
#endif
      tm[i].f(tm[i].priv);
    }
  }
}

/* ---- the transport between controller and host ---- */
void (*ble_to_controller)(int type, const u8 *packet, int size);   /* hci_h4_download_data (phase 2) */
static u32 ev_count, ev_types, ev_last;
static void t_init(const void *config) { (void)config; }
static int t_open(void) { return 0; }
static int t_close(void) { return 0; }
static void t_register(void (*h)(int, const u8 *, int)) { ble_to_controller = h; }
static int t_can_send(u8 type) { (void)type; return 1; }
/* what the controller sends up (events, ACL data) waits in a ring for the module's loop: the
 * controller calls this from inside its own work, where sending back into it is not safe */
#ifndef IN_N
#define IN_N 8
#endif
#ifdef BT_DLE
#define IN_SZ 80                                   /* (a whole SC public key: 4 + 4 + 65 bytes) */
#else
#define IN_SZ 72
#endif
#ifdef BT_IMAGE
/* In the image, ACL data (type 2) is not copied: the ring keeps the controller's own buffer,
 * the host reads it there and gives it back itself (LE: ll_hci_private_free_dma_rx; classic:
 * lmp_hci_private_free_acl_packet), so classic packets of any length come up whole. */
static struct { u8 type, len, b[IN_SZ]; const u8 *p; u16 n; } in[IN_N];
/* With the ring full a dropped ACL buffer was never given back, and a link loses its data for
 * good once the controller's receive buffers are all out (LE has 7; see t_send). So data that
 * finds the ring full waits here instead, by pointer, after the ring: more places than the
 * controller has LE buffers, and the classic pool's packets are given back as fast. */
#define ACL_OV 16
static struct { const u8 *p; u16 n; } acl_ov[ACL_OV];
static volatile u32 ov_head, ov_tail;
static u32 ov_used, acl_lost;
#else
static struct { u8 type, len, b[IN_SZ]; } in[IN_N];
#endif
static volatile u32 in_head, in_tail;
static u32 in_drop, rx_freed;
/* With the ring full anything was dropped, a disconnection complete too, and the module then
 * held a link that was gone (Gemini's review). Those two events (and the LE connection
 * complete) take this spare slot instead; the loop reads it after the ring. */
static struct { u8 type, len, b[IN_SZ]; } in_keep;
static volatile u32 in_keep_full, in_kept;
#ifdef BT_KBD
static u32 adv_drop;
#endif
static int t_must_keep(int type, const u8 *p, int size) {
  return type == 4 && size >= 3 && (p[0] == 0x05 || (p[0] == 0x3E && p[2] == 0x01));
}
#if !defined(BLE_HOST) && !defined(BLE_DRY)
void ll_hci_private_free_dma_rx(u8 *rx_head);
#endif
static int t_send(int type, const u8 *packet, int size) {   /* controller -> host */
  ev_count++;
  ev_types |= 1u << (type & 31);
  ev_last = (u32)(type & 0xFF) << 24 | (u32)(size > 0 ? packet[0] : 0) << 16 |
            (u32)(size > 1 ? packet[1] : 0) << 8 | (u32)(size > 2 ? packet[2] : 0);
  local_irq_disable();
#ifdef BT_IMAGE
  if (in_keep_full && (in_head + 1) % IN_N != in_tail) {   /* the kept event first: in order */
    in[in_head].type = in_keep.type;
    in[in_head].len = in_keep.len;
    memcpy(in[in_head].b, in_keep.b, in_keep.len);
    in[in_head].p = 0;
    in_head = (in_head + 1) % IN_N;
    in_keep_full = 0;
  }
#endif
  if (size >= 0 && size <= IN_SZ && (in_head + 1) % IN_N == in_tail && !in_keep_full &&
      t_must_keep(type, packet, size)) {
    in_keep.type = (u8)type;
    in_keep.len = (u8)size;
    memcpy(in_keep.b, packet, (unsigned)size);
    in_keep_full = 1;
    in_kept++;
#ifdef BT_IMAGE
  } else if (type == 2 && size >= 0 && (ov_head != ov_tail || (in_head + 1) % IN_N == in_tail)) {
    if ((ov_head + 1) % ACL_OV != ov_tail) {       /* (behind any already waiting: in order) */
      acl_ov[ov_head].p = packet;
      acl_ov[ov_head].n = (u16)size;
      ov_head = (ov_head + 1) % ACL_OV;
      ov_used++;
    } else {
      acl_lost++;                                  /* 23 buffers out at once: cannot happen with LE */
    }
  } else if (type == 2 && size >= 0) {
    in[in_head].type = 2;
    in[in_head].p = packet;
    in[in_head].n = (u16)size;
    in_head = (in_head + 1) % IN_N;
#endif
  } else if (size < 0 || size > IN_SZ || (in_head + 1) % IN_N == in_tail) {
    in_drop++;
#ifdef BT_KBD
  } else if (type == 4 && size >= 3 && packet[0] == 0x3E && packet[2] == 0x02 &&
             (in_head + IN_N - in_tail) % IN_N >= IN_N / 2) {
    adv_drop++;                                    /* the scan's reports: only into a half empty ring */
#endif
  } else {
    in[in_head].type = (u8)type;
    in[in_head].len = (u8)size;
    memcpy(in[in_head].b, packet, (unsigned)size);
#ifdef BT_IMAGE
    in[in_head].p = 0;
#endif
    in_head = (in_head + 1) % IN_N;
  }
  local_irq_enable();
#if !defined(BLE_HOST) && !defined(BLE_DRY) && !defined(BT_IMAGE)
  /* Received data comes up in the controller's own receive buffer, and the host gives it back:
   * the controller has config_btctler_le_rx_nums of them and frees only what is not data
   * (le_hw_upload_data). Not given back, the eighth data packet of a link had nowhere to go:
   * the radio kept answering the central, nothing came up any more, and the controller's own
   * supervision timer ended the link (reason 08) 420 ms after the seventh (2026-12-07: every
   * link ended right after its seventh request). It is copied above, so it goes back here. */
  if (type == 2) {
    ll_hci_private_free_dma_rx((u8 *)(uintptr_t)packet);
    rx_freed++;
  }
#endif
  return 0;
}
static const hci_transport_t transport = {
  "blowfang", t_init, t_open, t_close, t_register, t_can_send, t_send, 0, 0, 0};

#ifdef BLE_DRY
/* the stand-in: a task that takes messages, a timer, a wake, and the shutdown message */
static u32 dry_msgs, dry_ticks;
int os_taskq_pend(const char *fmt, int *msg, int n);
static void dry_tick(void *p) { (void)p; dry_ticks++; }
static void dry_task(void *a) {
  int m[QW];
  (void)a;
  sys_timer_add(0, dry_tick, 100);
  for (;;)
    if (os_taskq_pend(0, m, QW) == OS_TASKQ) {
      dry_msgs++;
      if (m[0] == 0x40000D) os_sem_post((void *)(intptr_t)m[1]);
    }
}
#define bt_pll_para(o, s, l, x) ((void)0)
#define bt_max_pwr_set(a, b, c, d) ((void)0)
#define le_controller_set_mac(m) ((void)(m))
#define btctrler_task_init(t, c) ((t)->register_packet_handler(0), task_create(dry_task, 0, "btctrler"))
#define ll_hci_init() ((void)0)
#define ll_hci_set_event_mask(m) ((void)(m))
#define dev_hci_set_event_mask(m) ((void)(m))
#define ll_hci_adv_set_params(a, b, c, d, e, f, g) ((void)0)
#define ll_hci_adv_set_data(n, d) ((void)(d))
#define ll_hci_adv_scan_response_set_data(n, d) ((void)(d))
#define ll_hci_adv_enable(e) os_taskq_post_type("btctrler", MSG_WAKE, 0, 0)
#ifndef KBD_HOST                                   /* (host/kbd_host.c plays these itself) */
#define ll_hci_disconnect(h, r) ((void)(h), (void)(r))
#ifdef BT_KBD
#define ll_hci_scan_set_params(t, i, w) ((void)(t), (void)(i), (void)(w))
#define ll_hci_scan_enable(e, f) ((void)(e), (void)(f))
#define ll_hci_create_conn_ext(p) ((void)(p))
#define ll_hci_create_conn_cancel() ((void)0)
#define ll_hci_start_encryption(h, lo, hi, e, k) ((void)(h), (void)(lo), (void)(hi), (void)(e), (void)(k))
#define ll_hci_get_le_rand() ((void)0)
#define ll_hci_connection_update(h, a, b, c, d, e, f) \
  ((void)(h), (void)(a), (void)(b), (void)(c), (void)(d), (void)(e), (void)(f))
#endif
#endif
#endif

