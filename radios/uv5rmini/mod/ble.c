/* ble.c: Bluetooth LE on the UV-5R Mini as a RAM module, phase 1: the radio advertises as
 * "BLOWFANG MINI" for BLE_SECONDS (a phone or hamlet's ble_serial_probe.py scan sees it), then
 * stops the Bluetooth hardware and returns. Nothing is flashed.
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
 * every 10 s, and "ble end ..." last; returns 0 when it ran its time or a key ended it, below 0
 * when something failed (-201 a controller assert, -202 a reset it asked for, -203 no task).
 *
 * Built with -D BLE_DRY the controller is left out and a stand-in task of a few lines takes its
 * place: the simulator (emu_system.py --ble) runs the rest (queue, timers, interrupts on and
 * back off, the way out) on a chip it has no Bluetooth model of.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef BLE_SECONDS
#define BLE_SECONDS 120
#endif
#define BLE_NAME "BLOWFANG MINI"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static const mm_api_t *A;

/* ---- the C library pieces the controller calls (no libc in a module); kept through the
 * link-time optimisation, which may emit calls to them late ---- */
#define KEEP __attribute__((used))
KEEP void *memcpy(void *d, const void *s, unsigned n) {
  u8 *a = d;
  const u8 *b = s;
  while (n--) *a++ = *b++;
  return d;
}
KEEP void *memset(void *d, int c, unsigned n) {
  u8 *a = d;
  while (n--) *a++ = (u8)c;
  return d;
}
KEEP int memcmp(const void *x, const void *y, unsigned n) {
  const u8 *a = x, *b = y;
  for (; n; n--, a++, b++)
    if (*a != *b) return *a - *b;
  return 0;
}
KEEP unsigned strlen(const char *s) {
  unsigned n = 0;
  while (s[n]) n++;
  return n;
}
KEEP char *strcpy(char *d, const char *s) {
  char *r = d;
  while ((*d++ = *s++)) {}
  return r;
}
/* CRC-16/CCITT as JieLi's CRC16 (init 0); the controller checks its saved trims with it */
u16 CRC16(const void *p, u32 len) {
  const u8 *b = p;
  u16 crc = 0;
  while (len--) {
    crc ^= (u16)(*b++ << 8);
    for (int i = 0; i < 8; i++) crc = (u16)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
  }
  return crc;
}

/* ---- logs: all off (a tag at 0 keeps the library from formatting anything) ---- */
#define TAG(n) const char log_tag_const_##n = 0;
TAG(d_Analog) TAG(e_Analog) TAG(i_Analog) TAG(d_LE_BB) TAG(e_LE_BB) TAG(i_LE_BB) TAG(d_LL)
TAG(e_LL) TAG(i_LL) TAG(e_HCI_STD) TAG(i_HCI_STD) TAG(e_LL_ADV) TAG(e_LL_INIT) TAG(e_LL_M)
TAG(i_LL_M) TAG(e_LL_SCAN) TAG(i_LL_SCAN) TAG(i_HCI_LL) TAG(i_HCI_LL5) TAG(i_HCI_LMP) TAG(i_LMP)
TAG(i_LL_E) TAG(d_LL_E) TAG(i_LL_ADV) TAG(i_LL_PHY) TAG(i_LL_S) TAG(i_RF) TAG(i_Thread)
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
void printf_buf(const void *b, int n) { (void)b; (void)n; }

/* ---- the controller's build choices (JieLi's apps/spp_and_le lib_btctrler_config.c, for one
 * LE link as advertiser and slave, no encryption, 1M PHY, 27-byte packets) ---- */
const int config_btctler_modules = 2;              /* BT_MODULE_LE */
const int config_btctler_mode = 1;                 /* BT_NORMAL */
const int config_btctler_hci_standard = 0;
const unsigned long long config_btctler_le_features = 0;
const int config_btctler_le_roles = 2 | 4;         /* LE_SLAVE | LE_ADV */
const int config_btctler_le_hw_nums = 1;
const int config_btctler_le_rx_nums = 7;
const int config_btctler_le_acl_packet_length = 27;
const int config_btctler_le_acl_total_nums = 7;
const int config_btctler_le_master_multilink = 0;
const int config_btctler_le_slave_multilink = 0;
const int config_btctler_le_afh_en = 0;
const int config_btctler_le_slave_conn_update_winden = 500;
const int config_btctler_single_carrier_en = 1;    /* LE only */
const int config_force_bt_pwr_tab_using_normal_level = 0;
const int config_bt_temperature_pll_trim = 0;
const int CONFIG_WIFI_DETECT_ENABLE = 0;
const int CONFIG_TEST_DUT_CODE = 0, CONFIG_TEST_FCC_CODE = 0, CONFIG_TEST_DUT_ONLY_BOX_CODE = 0;
const int CONFIG_BREDR_INQUIRY = 0;
const int ble_disable_wait_enable = 1;
const int config_asser = 0;
u32 config_vendor_le_bb = 0;

/* ---- the controller's own entry points (hci_ll.h, btcontroller) ---- */
typedef struct {
  const char *name;
  void (*init)(const void *config);
  int (*open)(void);
  int (*close)(void);
  void (*register_packet_handler)(void (*handler)(int type, const u8 *packet, int size));
  int (*can_send_packet_now)(u8 type);
  int (*send_packet)(int type, const u8 *packet, int size);
  int (*set_baudrate)(u32 baud);
  void (*reset_link)(void);
  void (*set_sco_config)(u16 voice, int n);
} hci_transport_t;
int btctrler_task_init(const hci_transport_t *t, const void *config);
void bt_pll_para(u32 osc, u32 sys, u8 low_power, u8 xosc);
int le_controller_set_mac(void *addr);
void ll_hci_init(void);
void ll_hci_adv_set_params(u16 min, u16 max, u8 type, u8 direct_type, u8 *direct, u8 map, u8 filter);
void ll_hci_adv_set_data(u8 len, u8 *data);
void ll_hci_adv_scan_response_set_data(u8 len, u8 *data);
int ll_hci_adv_enable(int enable);

/* ---- leaving: esc_run calls f(arg) with the registers it needs to come back saved on the
 * stack; esc_out(rc), from anywhere below, unwinds to there and makes esc_run return rc ---- */
KEEP u32 esc_sp;
int esc_run(void (*f)(void *), void *arg);
void esc_out(int rc) __attribute__((noreturn));
__asm__(
  "	.section .text.esc_run,\"ax\"\n"
  "	.globl esc_run\n"
  "esc_run:\n"
  "	[--sp] = {rets, r14-r4}\n"
  "	r2 = esc_sp\n"
  "	r3 = sp\n"
  "	[r2+0] = r3\n"
  "	r3 = r0\n"
  "	r0 = r1\n"
  "	call r3\n"
  "	{pc, r14-r4} = [sp++]\n"
  "	.section .text.esc_out,\"ax\"\n"
  "	.globl esc_out\n"
  "esc_out:\n"
  "	r2 = esc_sp\n"
  "	r3 = [r2+0]\n"
  "	sp = r3\n"
  "	{pc, r14-r4} = [sp++]\n");

/* ---- interrupts: JieLi's table and priority registers (system.a hwi.c, port.c) ---- */
#define ISR_BASE ((volatile u32 *)0x2BF00u)        /* 64 handlers, fixed by the hardware */
#define IP_REG ((volatile u32 *)0x10F100u)         /* a nibble an interrupt: prio << 1 | enable */
#define IPMASK (*(volatile u32 *)0x10F1A8u)        /* 6 holds off everything below priority 7 */
static inline void cpu_cli(void) { __asm__ volatile("cli" ::: "memory"); }
static inline void cpu_sti(void) { __asm__ volatile("sti" ::: "memory"); }
static volatile int irq_lock;
static u32 saved_ip[8], saved_isr[64], saved_ipmask;
static u32 irqs_asked;                             /* bit per interrupt the controller took */

void local_irq_disable(void) {
  cpu_cli();
  IPMASK = 6;
  irq_lock++;
  __asm__ volatile("csync;");
  cpu_sti();
}
void local_irq_enable(void) {
  if (--irq_lock == 0) IPMASK = 0;
}
void request_irq(u8 index, u8 priority, void (*handler)(void), u8 cpu) {
  (void)cpu;
  if (index >= 64) return;
  irqs_asked |= index < 32 ? 0 : 1u << (index - 32);
  ISR_BASE[index] = (u32)handler;
  u32 sh = (index & 7u) * 4u;
  local_irq_disable();
  IP_REG[index >> 3] = (IP_REG[index >> 3] & ~(15u << sh)) | (((priority & 7u) << 1 | 1u) << sh);
  local_irq_enable();
}

/* ---- why it stopped, if it did not end on its own ---- */
static int fail;
static u32 fail_at;
void cpu_assert_debug(void) {
  fail = -201;
  fail_at = (u32)__builtin_return_address(0);
  esc_out(-201);
}
void p33_soft_reset(void) {
  fail = -202;
  fail_at = (u32)__builtin_return_address(0);
  esc_out(-202);
}

/* ---- time, chip, power: what the controller asks of the system ---- */
static u32 last_feed;
void delay(unsigned n) {                           /* JieLi's: a loop of nops */
  while (n--) __asm__ volatile("nop");
  if (A->ticks() - last_feed > 1000u) {          /* 100 ms: keep the watchdog fed */
    last_feed = A->ticks();
    A->delay_us(1);
  }
}
void os_time_dly(int ticks) { A->delay_us((u32)ticks * 10000u); }  /* JieLi's tick is 10 ms */
u32 get_chip_version(void) { return *(volatile u32 *)0x1E0200u; }
void clk_set_default_osc_cap(void) {}              /* the crystal's trim stays as it is */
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
int syscfg_read(u16 id, void *buf, u16 len) { (void)id; (void)buf; (void)len; return -1; }
int syscfg_write(u16 id, void *buf, u16 len) { (void)id; (void)buf; return len; }
static int btif_has(u16 id) { (void)id; return 0; }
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
static u32 heap_len, heap_peak, heap_now;
static blk_t *blk_next(blk_t *b) { return (blk_t *)((u8 *)b + b->size); }
void *malloc(u32 n) {
  n = (n + sizeof(blk_t) + 7u) & ~7u;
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
    memset(b + 1, 0, b->size - sizeof(blk_t));
    return b + 1;
  }
  return 0;
}
void free(void *p) {
  if (!p) return;
  blk_t *b = (blk_t *)p - 1;
  b->used = 0;
  heap_now -= b->size;
}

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
int os_taskq_post_type(const char *name, int type, int argc, int *argv) {
  (void)name;
  int rc = 0;
  local_irq_disable();
  if (type == MSG_WAKE) {
    q_wakes++;
    for (u32 i = q_tail; i != q_head; i = (i + 1) % QN)
      if (q[i][0] == MSG_WAKE) goto out;           /* one wake runs every thread that is ready */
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
out:
  local_irq_enable();
  return rc;
}

/* timers: JieLi's sys_timer (periodic) and sys_timeout (once) share the ids */
#define TN 8
static struct { void (*f)(void *); void *priv; u32 period, due; } tm[TN];
u16 sys_timer_add(void *priv, void (*f)(void *), u32 msec) {
  for (int i = 0; i < TN; i++)
    if (!tm[i].f) {
      tm[i].f = f;
      tm[i].priv = priv;
      tm[i].period = msec ? msec : 1;
      tm[i].due = A->ms() + tm[i].period;
      return (u16)(i + 1);
    }
  return 0;
}
int sys_timer_modify(u16 id, u32 msec) {
  if (!id || id > TN || !tm[id - 1].f) return -1;
  tm[id - 1].period = msec ? msec : 1;
  tm[id - 1].due = A->ms() + tm[id - 1].period;
  return 0;
}
void sys_timer_re_run(u16 id) {
  if (id && id <= TN && tm[id - 1].f) tm[id - 1].due = A->ms() + tm[id - 1].period;
}
void sys_timer_set_user_data(u16 id, void *priv) {
  if (id && id <= TN) tm[id - 1].priv = priv;
}
void sys_timeout_del(u16 id) {
  if (id && id <= TN) tm[id - 1].f = 0;
}
static void timers_run(u32 now) {
  for (int i = 0; i < TN; i++)
    if (tm[i].f && (int32_t)(now - tm[i].due) >= 0) {
      tm[i].due = now + tm[i].period;
      tm[i].f(tm[i].priv);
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
static int t_send(int type, const u8 *packet, int size) {   /* controller -> host */
  ev_count++;
  ev_types |= 1u << (type & 31);
  ev_last = (u32)(type & 0xFF) << 24 | (u32)(size > 0 ? packet[0] : 0) << 16 |
            (u32)(size > 1 ? packet[1] : 0) << 8 | (u32)(size > 2 ? packet[2] : 0);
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
      if (m[0] == 0x40000D) os_sem_post((void *)m[1]);
    }
}
#define bt_pll_para(o, s, l, x) ((void)0)
#define le_controller_set_mac(m) ((void)(m))
#define btctrler_task_init(t, c) ((t)->register_packet_handler(0), task_create(dry_task, 0, "btctrler"))
#define ll_hci_init() ((void)0)
#define ll_hci_adv_set_params(a, b, c, d, e, f, g) ((void)0)
#define ll_hci_adv_set_data(n, d) ((void)(d))
#define ll_hci_adv_scan_response_set_data(n, d) ((void)(d))
#define ll_hci_adv_enable(e) os_taskq_post_type("btctrler", MSG_WAKE, 0, 0)
#endif

/* ---- the module ---- */
static u32 t_start, t_poll, t_said, t_end_asked;
static int phase;                                  /* 0 start, 1 advertising, 2 ending */
static volatile u32 end_sem;
static int end_rc;

static void say_state(const char *what) {
  char t[120], *p = mm_put(t, what);
  p = mm_put(p, " t=");
  p = mm_int(p, (int32_t)(A->ms() - t_start));
  p = mm_put(p, " posts=");
  p = mm_int(p, (int32_t)q_posts);
  p = mm_put(p, " wakes=");
  p = mm_int(p, (int32_t)q_wakes);
  p = mm_put(p, " ev=");
  p = mm_int(p, (int32_t)ev_count);
  p = mm_put(p, " evt=");
  p = mm_hex(p, ev_types, 8);
  p = mm_put(p, " last=");
  p = mm_hex(p, ev_last, 8);
  p = mm_put(p, " heap=");
  p = mm_int(p, (int32_t)heap_peak);
  p = mm_put(p, " irq=");
  p = mm_hex(p, irqs_asked, 8);
  A->say(t);
}

static void host_start(void) {
  static u8 adv[3 + 2 + sizeof BLE_NAME - 1] = {2, 1, 6, sizeof BLE_NAME, 9};
  /* scan response: the BLE-KISS service, 00000001-ba2a-46c9-ae49-01b0961f68bb (LSB first) */
  static u8 rsp[18] = {17, 7, 0xbb, 0x68, 0x1f, 0x96, 0xb0, 0x01, 0x49, 0xae,
                       0xc9, 0x46, 0x2a, 0xba, 0x01, 0x00, 0x00, 0x00};
  memcpy(adv + 5, BLE_NAME, sizeof BLE_NAME - 1);
  ll_hci_init();
  ll_hci_adv_set_params(160, 160, 0, 0, 0, 7, 0);  /* 100 ms, connectable undirected, 3 channels */
  ll_hci_adv_set_data(sizeof adv, adv);
  ll_hci_adv_scan_response_set_data(sizeof rsp, rsp);
  ll_hci_adv_enable(1);
}

static void ask_end(int rc) {
  if (phase == 2) return;
  phase = 2;
  end_rc = rc;
  t_end_asked = A->ms();
  int msg[1] = {(int)&end_sem};
  os_taskq_post_type("btctrler", 0x40000D, 1, msg);   /* the controller's own shutdown */
}

/* The controller's task waits here for its next message: the module's own work runs while
 * the queue is empty. */
int os_taskq_pend(const char *fmt, int *msg, int n) {
  (void)fmt;
  for (;;) {
    u32 now = A->ms();
    if (phase == 2 && (end_sem || now - t_end_asked > 1000u)) esc_out(end_rc);
    if (q_tail != q_head) {
      local_irq_disable();
      for (int i = 0; i < n && i < QW; i++) msg[i] = q[q_tail][i];
      q_tail = (q_tail + 1) % QN;
      local_irq_enable();
      return OS_TASKQ;
    }
    timers_run(now);
    if (phase == 0) {
      say_state("ble up");
      host_start();
      phase = 1;
      say_state("ble adv");
      continue;
    }
    if (now - t_poll >= 20u) {
      t_poll = now;
      if (A->poll()) ask_end(0);
      else if ((A->keys() & 0x3FFu) != MM_KEY_NONE) ask_end(0);
      else if (now - t_start >= BLE_SECONDS * 1000u) ask_end(0);
    }
    if (phase == 1 && now - t_said >= 10000u) {
      t_said = now;
      say_state("ble");
    }
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"BLE SERIAL", "ADVERTISE", "BLOWFANG", "KEY ENDS"};
  /* an address of our own making: static random (top bits 11), "BFMINI" in spirit */
  static u8 mac[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  char t[96], *p;
  int rc;

  A = api;
  heap = ram;
  heap_len = ram_len > 1024u ? (ram_len - 1024u) & ~7u : 0;
  ((blk_t *)heap)->size = heap_len;
  ((blk_t *)heap)->used = 0;
  t_start = t_said = api->ms();
  last_feed = api->ticks();
  api->lines(text, 4);

  /* every interrupt off but the ones the controller asks for, all put back at the end */
  cpu_cli();
  saved_ipmask = IPMASK;
  for (int i = 0; i < 8; i++) {
    saved_ip[i] = IP_REG[i];
    IP_REG[i] = 0;
  }
  for (int i = 0; i < 64; i++) saved_isr[i] = ISR_BASE[i];
  IPMASK = 0;

  bt_pll_para(24000000u, 96000000u, 0, 0);        /* 96: the controller's waits run long, not short */
  le_controller_set_mac(mac);
  btctrler_task_init(&transport, 0);
  if (!task_fn) {
    rc = -203;
  } else {
    cpu_sti();
    rc = esc_run(task_fn, task_arg);              /* back here only through esc_out */
  }

  cpu_cli();
  for (int i = 0; i < 8; i++) IP_REG[i] = saved_ip[i];
  for (int i = 0; i < 64; i++) ISR_BASE[i] = saved_isr[i];
  IPMASK = saved_ipmask;
  irq_lock = 0;

#ifdef BLE_DRY
  p = mm_put(t, "ble dry msgs ");
  p = mm_int(p, (int32_t)dry_msgs);
  p = mm_put(p, " ticks ");
  p = mm_int(p, (int32_t)(dry_ticks > 5));
  api->say(t);
#endif
  say_state(fail ? "ble fail" : "ble end");
  p = mm_put(t, "ble rc ");
  p = mm_int(p, rc);
  p = mm_put(p, " at ");
  p = mm_hex(p, fail_at, 8);
  p = mm_put(p, " qfull ");
  p = mm_int(p, (int32_t)q_full);
  p = mm_put(p, " sem ");
  p = mm_int(p, (int32_t)end_sem);
  api->say(t);
  return rc;
}
