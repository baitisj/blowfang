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
#ifdef BLE_LINK
#include "link.h"                      /* the data link with a K6 on 440.850 (phase 3) */
#ifndef BLE_LINK_PA
#define BLE_LINK_PA 0u                 /* the image's power step for an over: 0, the amplifier off */
#endif
#endif

#ifndef BLE_SECONDS
#define BLE_SECONDS 120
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

/* ---- the C library pieces the controller calls (no libc in a module); kept through the
 * link-time optimisation, which may emit calls to them late ---- */
#define KEEP __attribute__((used))
#ifndef BLE_HOST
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
#endif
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
#ifndef BLE_HOST
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
#endif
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
void bt_max_pwr_set(u8 pwr, u8 pg_pwr, u8 iq_pwr, u8 ble_pwr);   /* the power steps, the last one LE's (0 to 9) */
int le_controller_set_mac(void *addr);
void ll_hci_init(void);
void ll_hci_adv_set_params(u16 min, u16 max, u8 type, u8 direct_type, u8 *direct, u8 map, u8 filter);
void ll_hci_adv_set_data(u8 len, u8 *data);
void ll_hci_adv_scan_response_set_data(u8 len, u8 *data);
int ll_hci_adv_enable(int enable);
void ll_hci_set_event_mask(const u8 *mask);        /* which LE events it reports */
void dev_hci_set_event_mask(const u8 *mask);       /* and which events at all */

/* ---- leaving: esc_run calls f(arg) with the registers it needs to come back saved on the
 * stack; esc_out(rc), from anywhere below, unwinds to there and makes esc_run return rc ---- */
KEEP u32 esc_sp;
int esc_run(void (*f)(void *), void *arg);
void esc_out(int rc) __attribute__((noreturn));
#ifndef BLE_HOST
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
#endif

/* ---- interrupts: JieLi's table and priority registers (system.a hwi.c, port.c) ---- */
#ifndef BLE_HOST
#define ISR_BASE ((volatile u32 *)0x2BF00u)        /* 64 handlers, fixed by the hardware */
#define IP_REG ((volatile u32 *)0x10F100u)         /* a nibble an interrupt: prio << 1 | enable */
#define IPMASK (*(volatile u32 *)0x10F1A8u)        /* 6 holds off everything below priority 7 */
#else
static u32 host_regs[64 + 8 + 1];
#define ISR_BASE host_regs
#define IP_REG (host_regs + 64)
#define IPMASK host_regs[72]
#endif
#ifndef BLE_HOST
#define CPU(op) __asm__ volatile(op ::: "memory")
#else
#define CPU(op) ((void)0)                          /* mod/host/ble_host.c: the host part on a PC */
#endif
static inline void cpu_cli(void) { CPU("cli"); }
static inline void cpu_sti(void) { CPU("sti"); }
/* icfg holds the CPU's two interrupt gates: bit 9 is what cli and sti move, bit 8 is a second one
 * that only a write to icfg moves. An interrupt is taken with both open (measured on a pi32v2 chip,
 * jvitkauskas/pi32v2-isa hw/fm1-2026-10-24-app2; JieLi's cpu_irq_disabled reads them the same
 * way). Our core shuts both at its start and the system image never opens them, so this module
 * opens bit 8 for the time it runs: with it shut the radio advertised (the Bluetooth hardware
 * repeats that by itself) but no interrupt ran, and a connection request went unheard. The low
 * byte is the level of the interrupt being served, 0 outside one. */
#define ICFG_GATE 0x100u
#define ICFG_GATES 0x300u
#ifndef BLE_HOST
static inline u32 icfg_get(void) {
  u32 v;
  __asm__ volatile("%0 = icfg" : "=r"(v));
  return v;
}
static inline void icfg_set(u32 v) { __asm__ volatile("csync\n\ticfg = %0\n\tcsync" :: "r"(v) : "memory"); }
#else
static u32 host_icfg;
static inline u32 icfg_get(void) { return host_icfg; }
static inline void icfg_set(u32 v) { host_icfg = v; }
#endif
#if !defined(BLE_HOST) && !defined(BLE_DRY)
/* the Bluetooth hardware's own interrupt words: bit 0 its event, bit 8 a received packet */
#define BLE_IRQ_ON (*(volatile u32 *)0x1C8028u)
#define BLE_IRQ_PEND (*(volatile u32 *)0x1C8030u)
#else
#define BLE_IRQ_ON 0u
#define BLE_IRQ_PEND 0u
#endif
static volatile int irq_lock;
static u32 saved_ip[8], saved_isr[64], saved_ipmask, saved_icfg;
static u32 irqs_asked;                             /* bit per interrupt the controller took */
static volatile u32 isr_count, isr_rx, isr_event;  /* interrupts served, by what was pending */

/* The image's API is not for interrupt handlers: its clock (system/tick.c) reads the timer and
 * then its own last reading, and a handler that asks the time between the two leaves the loop's
 * difference just under a whole turn of the 16 bits, 1.4 s gained at once. On the radio
 * (2026-12-07) the clock made that jump 0.9 s into a link, and the link was lost 0.3 s later:
 * the controller's radio code calls delay() from its handlers, and delay() fed the watchdog by
 * the clock. So inside a handler nothing here calls the API (delay and os_time_dly return, and
 * the count of such asks is said on the "ble irq" line, ck=), and the time is the module's
 * own. */
static u32 loop_t;
static volatile u32 isr_asks;
static inline int in_isr(void) { return (icfg_get() & 0xFFu) != 0; }

/* The module's own clock, good in a handler too: the controller starts its timers again from
 * its handlers (the link's supervision timer at every packet heard), and a time that stood
 * still while the loop said a line would end a good link. The image's timer 2 is only read
 * (system/tick.c: the crystal / 512, 46.875 counts a millisecond, 16 bits), with a last
 * reading of its own, and no interrupt between the two. It has to be asked every 1.4 s. */
#ifndef BLE_HOST
#define T2_CNT (*(volatile u32 *)0x1E0604u)
static u32 clk_ms, clk_rem;
static u16 clk_last;
static u32 now_ms(void) {
  u32 v, open = icfg_get() & 0x200u;               /* the gate cli and sti move: left as found */
  u16 now, d;
  cpu_cli();
  now = (u16)T2_CNT;
  d = (u16)(now - clk_last);
  clk_last = now;
  clk_rem += (u32)d * 8u;                          /* 375 eighths of a count a millisecond */
  clk_ms += clk_rem / 375u;
  clk_rem %= 375u;
  v = clk_ms;
  if (open) cpu_sti();
  return v;
}
#else
static u32 now_ms(void) { return A->ms(); }
#endif
/* a line on the cable (about a millisecond a character), and the clock kept turning */
static void line(const char *t) {
  A->say(t);
  (void)now_ms();
}

/* What the controller did in the last second or two, said after a link ends ("ble isr",
 * "ble tm", "ble post", "ble cs"): its interrupts, its timers, the messages to its task and
 * the link's own record. For finding why a link is lost. The record may hold the other
 * side's address (hamlet's adapter, a phone), and a bench job's lines go back to a public
 * branch, so "ble cs" is said only by a build with -D BLE_SAY_CS, whose lines stay on hamlet;
 * the channel map out of the record ("ble map") is always said. */
#define IL_N 64
#define LK_W 22                                    /* the block's words +16 to +58 */
static struct { u32 t; u8 f; u16 s[LK_W]; } il[IL_N]; /* f: 1 a packet received, 2 an event, 3 both; s: the block's words */
static volatile u32 il_n;
/* A link's block of memory shared with the radio hardware (the controller's link record
 * points to it): the hardware leaves each packet's status and header words there, and the
 * controller's handlers for the link hang on it. Its words +16 to +58 are kept at every
 * interrupt: what the receive handler is about to read (two packet slots: +38/+40, the
 * header words +42/+44 with the length in the high byte, the status words +56/+58) and what
 * is set up to be sent (two slots: buffers +18/+20, +22/+24, +26/+28 with the length in the
 * high byte). Two of the handlers are ours
 * while a link is up (rx_tap, ev_tap): they note what passes and call the controller's. */
static volatile u8 *lk_ent;                        /* 0 with no link */
#define RP_N 64
static struct { u16 t, fl, ev; u8 len, ch, lv, op; } rp[RP_N];   /* packets the receive handler passed on */
static volatile u32 rp_n;
#define EP_N 64
static struct { u16 t, ev; u8 a; } ep[EP_N];       /* the event handler's calls */
static volatile u32 ep_n;
static u16 hw_end[8];                              /* words of the block when the link's timer ran out */
static u8 hw_have;
/* The lists stand still from a link's end until they have been said: the event interrupt
 * goes on after a lost link, and the first trace of one (2026-12-07) had only that in it. */
static volatile u8 lk_frozen;
static volatile u32 lk_ok, lk_bad, lk_run, lk_run_max;   /* a link's packets: good, bad, bad ones in a row */
static volatile u16 ch_ok[40], ch_bad[40];         /* the same by channel: a busy channel or a poor receiver? */
static volatile u32 ch_lv[40];                     /* levels of the good ones, added up */
#define TL_N 24
static struct { u32 t, x; u16 ms; u8 what, id, isr; } tl[TL_N];
static volatile u32 tl_n;
#define PL_N 24
static struct { u32 t, ty, a, b; u8 isr; } pl[PL_N];
static volatile u32 pl_n;
static u8 cs_a[64], cs_b[64];                      /* the link's record at its start and at its timer's end */
static u8 cs_have;
static void tl_add(int what, int id, u32 ms, u32 x) {
  u32 i = tl_n++ % TL_N;
  tl[i].t = now_ms();
  tl[i].x = x;
  tl[i].ms = (u16)(ms > 0xFFFFu ? 0xFFFFu : ms);
  tl[i].what = (u8)what;
  tl[i].id = (u8)id;
  tl[i].isr = (u8)in_isr();
}

void local_irq_disable(void) {
  cpu_cli();
  IPMASK = 6;
  irq_lock++;
  CPU("csync;");
  /* both handlers start with this call: the first one inside an interrupt counts it */
  if (irq_lock == 1 && (icfg_get() & 0xFFu)) {
    u32 pend = BLE_IRQ_ON & BLE_IRQ_PEND;
    isr_count++;
    if (pend & 0xFF00u) isr_rx++;
    if (pend & 0xFFu) isr_event++;
    if (!lk_frozen) {
      u32 i = il_n++ % IL_N;
      il[i].t = now_ms();
      il[i].f = (u8)((pend & 0xFF00u ? 1 : 0) | (pend & 0xFFu ? 2 : 0));
      if (lk_ent)
        for (int k = 0; k < LK_W; k++) il[i].s[k] = (u16)(lk_ent[16 + 2 * k] | lk_ent[17 + 2 * k] << 8);
      else
        memset(il[i].s, 0xEE, sizeof il[i].s);
    }
  }
  cpu_sti();
}
void local_irq_enable(void) {
  if (--irq_lock == 0) IPMASK = 0;
}
void request_irq(u8 index, u8 priority, void (*handler)(void), u8 cpu) {
  (void)cpu;
  if (index >= 64) return;
  irqs_asked |= index < 32 ? 0 : 1u << (index - 32);
  ISR_BASE[index] = (u32)(uintptr_t)handler;
  u32 sh = (index & 7u) * 4u;
  local_irq_disable();
  IP_REG[index >> 3] = (IP_REG[index >> 3] & ~(15u << sh)) | (((priority & 7u) << 1 | 1u) << sh);
  local_irq_enable();
}

/* ---- why it stopped, if it did not end on its own ---- */
static int fail, fail_in_irq;
static u32 fail_at;
#ifndef BLE_HOST
static void fail_thunk(void) { esc_out(fail); }
#endif
static void fail_out(int rc, u32 at) {
  fail = rc;
  fail_at = at;
#ifndef BLE_HOST
  if (icfg_get() & 0xFFu) {
    /* inside a handler: end the interrupt first (JieLi's task switch leaves one the same way:
     * the interrupt stack back to its top, then rti), so that the CPU is not left at that level */
    fail_in_irq = 1;
    __asm__ volatile("sp = ssp\n\treti = %0\n\trti" :: "r"(fail_thunk) : "memory");
  }
#endif
  esc_out(rc);
}
void cpu_assert_debug(void) { fail_out(-201, (u32)(uintptr_t)__builtin_return_address(0)); }
void p33_soft_reset(void) { fail_out(-202, (u32)(uintptr_t)__builtin_return_address(0)); }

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

/* timers: JieLi's sys_timer (periodic) and sys_timeout (once) share the ids */
#define TN 8
static struct { void (*f)(void *); void *priv; u32 period, due, rr_isr, rr_loop, rr_t; } tm[TN];
u16 sys_timer_add(void *priv, void (*f)(void *), u32 msec) {
  for (int i = 0; i < TN; i++)
    if (!tm[i].f) {
      tm[i].f = f;
      tm[i].priv = priv;
      tm[i].period = msec ? msec : 1;
      tm[i].due = now_ms() + tm[i].period;
      tm[i].rr_isr = tm[i].rr_loop = tm[i].rr_t = 0;
      tl_add('A', i + 1, msec, (u32)(uintptr_t)f);
      return (u16)(i + 1);
    }
  return 0;
}
int sys_timer_modify(u16 id, u32 msec) {
  if (!id || id > TN || !tm[id - 1].f) return -1;
  tm[id - 1].period = msec ? msec : 1;
  tm[id - 1].due = now_ms() + tm[id - 1].period;
  tl_add('M', id, msec, 0);
  return 0;
}
void sys_timer_re_run(u16 id) {
  if (!id || id > TN || !tm[id - 1].f) return;
  tm[id - 1].rr_t = now_ms();
  tm[id - 1].due = tm[id - 1].rr_t + tm[id - 1].period;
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
static void timers_run(u32 now) {
  for (int i = 0; i < TN; i++)
    if (tm[i].f && (int32_t)(now - tm[i].due) >= 0) {
      tm[i].due = now + tm[i].period;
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
/* what the controller sends up (events, ACL data) waits in a ring for the module's loop: the
 * controller calls this from inside its own work, where sending back into it is not safe */
#define IN_N 8
#define IN_SZ 72
static struct { u8 type, len, b[IN_SZ]; } in[IN_N];
static volatile u32 in_head, in_tail;
static u32 in_drop, rx_freed;
#if !defined(BLE_HOST) && !defined(BLE_DRY)
void ll_hci_private_free_dma_rx(u8 *rx_head);
#endif
static int t_send(int type, const u8 *packet, int size) {   /* controller -> host */
  ev_count++;
  ev_types |= 1u << (type & 31);
  ev_last = (u32)(type & 0xFF) << 24 | (u32)(size > 0 ? packet[0] : 0) << 16 |
            (u32)(size > 1 ? packet[1] : 0) << 8 | (u32)(size > 2 ? packet[2] : 0);
  local_irq_disable();
  if (size < 0 || size > IN_SZ || (in_head + 1) % IN_N == in_tail) {
    in_drop++;
  } else {
    in[in_head].type = (u8)type;
    in[in_head].len = (u8)size;
    memcpy(in[in_head].b, packet, (unsigned)size);
    in_head = (in_head + 1) % IN_N;
  }
  local_irq_enable();
#if !defined(BLE_HOST) && !defined(BLE_DRY)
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
#endif

/* ---- the module ---- */
static u32 t_start, t_poll, t_said, t_end_asked;
static int phase;                                  /* 0 start, 1 advertising, 2 ending */
static volatile u32 end_sem;
static int end_rc;

static void say_state(const char *what) {
  char t[120], *p = mm_put(t, what);
  p = mm_put(p, " t=");
  p = mm_int(p, (int32_t)(now_ms() - t_start));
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
  static const u8 le_events[8] = {0x05, 0, 0, 0, 0, 0, 0, 0};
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
  adv_start();
}

/* ---- phase 2: one link, the BLE-KISS service, writes echoed back as notifications ----
 * Handles: 1 the service (00000001-ba2a-46c9-ae49-01b0961f68bb), 2-3 the characteristic the
 * other side writes KISS frames to (...0002, write and write without response), 4-5 the one
 * this side notifies on (...0003), 6 its client configuration. ATT MTU 23, no pairing (a
 * pairing request is refused: the service is open, as BLE-KISS TNCs usually are). */
#define HCI_CMD 1
#define HCI_ACL 2
#define HCI_EVT 4
static u16 conn = 0xFFFFu, gone = 0xFFFFu, cccd, c_int, c_to;
static u32 par_due, n_par;                         /* when to ask for the longer timeout; updates the controller reported */
static u32 gaps;                                   /* times the loop's clock moved a second at once */
static u32 n_conn, n_disc, n_rx, n_tx, n_bytes;
static void l2cap_send(u16 cid, const u8 *d, int n);

/* What goes to the other side waits here for the controller's leave. The controller holds a
 * few packets only, and one handed to it with no room left ends everything (le_hw_send_packet
 * finds no buffer and calls cpu_reset). Its "number of completed packets" event (0x13) says
 * how many have gone out and been acknowledged: ll_thread_process counts one for each packet
 * handed down. So at most TX_ROOM are with the controller at a time, the rest wait in turn. */
#define OQ_N 24u
#define TX_ROOM 4
static struct { u8 n, b[8 + 23]; } oq[OQ_N];
static u32 oq_head, oq_tail, oq_lost, oq_peak;
static int tx_out;
static void tx_pump(void);

/* The link layer's own traffic (control PDUs: features, version, channel map, connection
 * update, ...) as the other side sent it, said after the link with the rest (rx_tap below
 * takes them in the receive interrupt). The link record's own hook for received packets
 * (+328) is no tap: with it set the controller hands data packets to the hook and frees
 * them, so nothing reaches the host (the radio, 2026-12-07: three links without a request). */
#define LL_N 16u
static struct { u16 t; u8 n, d[12]; } ll[LL_N];
static volatile u32 ll_n;
static u32 ll_hooked;

/* What was asked and answered on the link, kept here and said once the link is over (or at
 * the ten second line): a line on the cable takes tens of milliseconds, and the other side's
 * discovery does not wait. "<" a request in, ">" an answer out: milliseconds since the link
 * began, the opcode, the length, and of a request its two handles and its type. */
#define TR_N 48
static struct { u16 t, a, b, ty; u8 out, op, n; } tr[TR_N];
static u32 tr_n, tr_said, tr_t0, tr_lost;

static void tr_add(int out, const u8 *d, int n) {
  if (tr_n >= TR_N) { tr_lost++; return; }
  tr[tr_n].t = (u16)(now_ms() - tr_t0);
  tr[tr_n].out = (u8)out;
  tr[tr_n].op = n > 0 ? d[0] : 0;
  tr[tr_n].n = (u8)n;
  tr[tr_n].a = n >= 3 ? (u16)(d[1] | d[2] << 8) : 0;
  tr[tr_n].b = n >= 5 ? (u16)(d[3] | d[4] << 8) : 0;
  tr[tr_n].ty = n >= 7 ? (u16)(d[5] | d[6] << 8) : 0;
  tr_n++;
}

/* an event from the controller during a link, in the same list ("e": its code, length, and
 * the six bytes after the length; never the other side's address) */
static void tr_event(const u8 *b, int n) {
  if (tr_n >= TR_N) { tr_lost++; return; }
  tr[tr_n].t = (u16)(now_ms() - tr_t0);
  tr[tr_n].out = 2;
  tr[tr_n].op = b[0];
  tr[tr_n].n = (u8)n;
  tr[tr_n].a = n >= 4 ? (u16)(b[2] | b[3] << 8) : 0;
  tr[tr_n].b = n >= 6 ? (u16)(b[4] | b[5] << 8) : 0;
  tr[tr_n].ty = n >= 8 ? (u16)(b[6] | b[7] << 8) : 0;
  tr_n++;
}

static void log_say(void);
static int conn_say;                               /* a link began (2: with data, unannounced) and is not said yet */
static void show(void);
static void conn_told(void);

static void tr_say(void) {
  char t[64], *p;
  for (; tr_said < tr_n; tr_said++) {
    p = mm_int(mm_put(t, "ble att +"), tr[tr_said].t);
    p = mm_hex(mm_put(p, tr[tr_said].out == 2 ? " e " : tr[tr_said].out ? " > " : " < "), tr[tr_said].op, 2);
    p = mm_hex(mm_put(p, " n="), tr[tr_said].n, 2);
    if (tr[tr_said].out != 1) {
      p = mm_hex(mm_put(p, " "), tr[tr_said].a, 4);
      p = mm_hex(mm_put(p, " "), tr[tr_said].b, 4);
      p = mm_hex(mm_put(p, " "), tr[tr_said].ty, 4);
    }
    line(t);
  }
  if (tr_lost) {
    mm_int(mm_put(t, "ble att lost "), (int32_t)tr_lost);
    line(t);
    tr_lost = 0;
  }
}
static u8 echo[20], echo_len;
static const u8 kiss_uuid[16] = {0xbb, 0x68, 0x1f, 0x96, 0xb0, 0x01, 0x49, 0xae,
                                 0xc9, 0x46, 0x2a, 0xba, 0x01, 0x00, 0x00, 0x00};

static int show_due;
static u32 show_t;
/* the screen in the loop's own time, at most once a second: a redraw for every write held
 * the loop while the other side sent a burst */
static void show_soon(void) { show_due = 1; }

static void show(void) {
  static char rx[11];
  static const char *text[4] = {"BLE SERIAL", 0, rx, "KEY ENDS"};
  char *p = mm_put(rx, "RX ");
  mm_int(p, (int32_t)(n_bytes % 10000000u));
  text[1] = conn != 0xFFFFu ? "CONNECTED" : "ADVERTISE";
  A->lines(text, 4);
}

static void l2cap_send(u16 cid, const u8 *d, int n) {
  u8 b[8 + 23];
  if (conn == 0xFFFFu || n > 23 || !ble_to_controller) return;
  b[0] = (u8)conn;
  b[1] = (u8)(conn >> 8 & 0x0Fu);                  /* PB 00: first, not flushable; BC 00 */
  b[2] = (u8)(n + 4);
  b[3] = 0;
  b[4] = (u8)n;
  b[5] = 0;
  b[6] = (u8)cid;
  b[7] = (u8)(cid >> 8);
  memcpy(b + 8, d, (unsigned)n);
  if (cid == 4 || cid == 5) tr_add(1, d, n);       /* (5: the parameter request, its answer is 13 with the result) */
  if ((oq_head + 1u) % OQ_N == oq_tail) {          /* more waiting than the list holds: lost, counted */
    oq_lost++;
    return;
  }
  oq[oq_head].n = (u8)(8 + n);
  memcpy(oq[oq_head].b, b, (unsigned)(8 + n));
  oq_head = (oq_head + 1u) % OQ_N;
  if ((oq_head + OQ_N - oq_tail) % OQ_N > oq_peak) oq_peak = (oq_head + OQ_N - oq_tail) % OQ_N;
  tx_pump();
}

static void tx_pump(void) {
  while (oq_tail != oq_head && conn != 0xFFFFu && tx_out < TX_ROOM) {
    u32 i = oq_tail;
    oq_tail = (oq_tail + 1u) % OQ_N;
    tx_out++;
    n_tx++;
    ble_to_controller(HCI_ACL, oq[i].b, oq[i].n);
  }
}

#if !defined(BLE_HOST) && !defined(BLE_DRY)
static void *lk_tab[8];                            /* the controller's handlers for the link, two of them ours */
static u32 (*lk_rx)(void *, u8 *);
static u32 (*lk_ev)(void *, u32, u32);

/* in the receive interrupt: every packet the handler passes on, a bad one too (bit 11 of its
 * flags). A packet's flags are at +8 (its kind in bits 5:4: 1 and 2 data, 3 control), its
 * length at +10, the channel at +11, the event's number at +14, its bytes from +20. */
static u32 rx_tap(void *priv, u8 *pkt) {
  u32 i;
  u16 fl = (u16)(pkt[8] | pkt[9] << 8);
  if (fl & 0x0800u) {
    lk_bad++;
    if (++lk_run > lk_run_max) lk_run_max = lk_run;
  } else {
    lk_ok++;
    lk_run = 0;
  }
  if (pkt[11] < 40u) {
    if (fl & 0x0800u) ch_bad[pkt[11]]++;
    else { ch_ok[pkt[11]]++; ch_lv[pkt[11]] += pkt[12]; }
  }
  if (lk_frozen) return lk_rx(priv, pkt);
  i = rp_n++ % RP_N;
  rp[i].t = (u16)(now_ms() - tr_t0);
  rp[i].fl = fl;
  rp[i].len = pkt[10];
  rp[i].ch = pkt[11];
  rp[i].lv = pkt[12];
  rp[i].ev = (u16)(pkt[14] | pkt[15] << 8);
  rp[i].op = pkt[20];
  if ((fl & 0x0830u) == 0x0030u && pkt[10]) {      /* a control PDU, whole */
    if (ll_n < LL_N) {
      ll[ll_n].t = rp[i].t;
      ll[ll_n].n = pkt[10];
      memcpy(ll[ll_n].d, pkt + 20, pkt[10] < 12u ? pkt[10] : 12u);
    }
    ll_n++;
  }
  return lk_rx(priv, pkt);
}

/* in the event interrupt */
static u32 ev_tap(void *priv, u32 a, u32 ev) {
  if (!lk_frozen) {
    u32 i = ep_n++ % EP_N;
    ep[i].t = (u16)(now_ms() - tr_t0);
    ep[i].a = (u8)a;
    ep[i].ev = (u16)ev;
  }
  return lk_ev(priv, a, ev);
}

/* A link's record (rec, found by its supervision timer) leads to the block: [[rec+0]+0],
 * whose +480 points back to the record and +484 to the handlers' table (the controller's
 * conn_handler, six words: +0 a packet received, +8 one sent, +12 the event, +20 an echo
 * request). Set only where all of that agrees. */
static void taps_on(u8 *rec, u16 handle) {
  u8 *hw, *ent;
  void **tab, *back;
  if ((u16)(rec[168] | rec[169] << 8) != handle) return;
  memcpy(&hw, rec, sizeof hw);
  if (!hw) return;
  memcpy(&ent, hw, sizeof ent);
  if (!ent) return;
  memcpy(&back, ent + 480, sizeof back);
  memcpy(&tab, ent + 484, sizeof tab);
  if (back != (void *)rec || !tab || tab == lk_tab || !tab[0] || !tab[3]) return;
  local_irq_disable();
  memcpy(lk_tab, tab, 6 * sizeof lk_tab[0]);
  lk_rx = (u32 (*)(void *, u8 *))lk_tab[0];
  lk_ev = (u32 (*)(void *, u32, u32))lk_tab[3];
  lk_tab[0] = (void *)rx_tap;
  lk_tab[3] = (void *)ev_tap;
  tab = lk_tab;
  memcpy(ent + 484, &tab, sizeof tab);
  lk_ent = ent;
  local_irq_enable();
  ll_hooked++;
}
#endif

static void att_error(u8 op, u16 h, u8 code) {
  u8 r[5] = {0x01, op, (u8)h, (u8)(h >> 8), code};
  l2cap_send(4, r, 5);
}

/* an attribute's type: a 16-bit UUID, or 0 for the 128-bit ones (handles 3 and 5) */
static u16 att_type(u16 h) {
  static const u16 t[7] = {0, 0x2800, 0x2803, 0, 0x2803, 0, 0x2902};
  return h >= 1 && h <= 6 ? t[h] : 0xFFFFu;
}

/* an attribute's value into v, its length back */
static int att_value(u16 h, u8 *v) {
  switch (h) {
    case 1: memcpy(v, kiss_uuid, 16); return 16;
    case 2: case 4:
      v[0] = h == 2 ? 0x0C : 0x10;                 /* write + write without response; notify */
      v[1] = (u8)(h + 1);
      v[2] = 0;
      memcpy(v + 3, kiss_uuid, 16);
      v[3 + 12] = h == 2 ? 2 : 3;                  /* ...0002, ...0003 */
      return 19;
    case 3: return 0;
    case 5: memcpy(v, echo, echo_len); return echo_len;
    case 6: v[0] = (u8)cccd; v[1] = (u8)(cccd >> 8); return 2;
    default: return -1;
  }
}

#ifdef BLE_LINK
/* ---- phase 3: the pipe's other end is the radio ----
 * A KISS data frame written to ...0002 (FEND, a command byte whose low four bits are 0, up to
 * ML_MAX bytes, FEND) goes out on 440.850 as one data packet of the K6 link (mod/link.h: the
 * image's guarded transmitter, so only in a build --level 3 on image 6), and what the link
 * hears, a K6's data packet or its echo, comes back as a KISS frame notified on ...0003, 20
 * bytes a notification (once: an over carries its packet twice, and the copy heard second is
 * only counted, "again" on its line). One direction at a time: an over takes about four seconds.
 *
 * Frames written faster than that wait in a list of TXQ_N - 1, and an over takes with it what
 * waits when its packet before is out: up to LINK_MANY_PKTS packets on one carrier (mod/link.h),
 * so a program that cuts a message into several frames (Ragtime's plain KISS at 40 bytes a
 * frame) has it out in one or two overs. So that such a program's side can keep the list fed
 * and never overfilled, the radio says how it stands in a KISS frame of its own, command 6
 * (KISS's "set hardware", which is each TNC's to define), six bytes:
 *   'M', keyed (1 while an over is on the air), the list's free places, the last packet's
 *   number, the overs so far (low byte), how the last over ended (0 sent, 2 the channel stayed
 *   busy, 3 the image refused, 4 stopped)
 * when an over keys, when it ends, and in answer to a command 6 frame with 'M' written to it. */
#if MM_NEED_LEVEL >= 3
#define LINK_LEVEL_TEXT "3"
#else
#define LINK_LEVEL_TEXT "2"
#endif
#define KISS_FEND 0xC0u
#define KISS_FESC 0xDBu
#define TXQ_N 17u
static link_t L;
static int link_on;
static u8 kiss_b[ML_MAX], kiss_cmd;
static int kiss_n, kiss_st;                        /* 0 between frames, 1 the command byte next, 2 data, 3 escaped */
static u8 txq[TXQ_N][1 + ML_MAX];
static u32 txq_head, txq_tail;
static u32 n_kiss_in, n_kiss_bad, n_kiss_out, n_link_tx, n_link_dup, n_link_pkts;
static int status_asked, last_r;
#if MM_NEED_LEVEL >= 3
static link_tx_t X;
static u32 link_seq;
#endif

static void kiss_frame(void) {
  if ((kiss_cmd & 0x0Fu) == 6u && kiss_n >= 1 && kiss_st && kiss_b[0] == 'M') status_asked = 1;
  if ((kiss_cmd & 0x0Fu) || kiss_n < 1 || kiss_st == 0) return;   /* not data, or empty */
  if ((txq_head + 1u) % TXQ_N == txq_tail) {
    n_kiss_bad++;
    return;
  }
  txq[txq_head][0] = (u8)kiss_n;
  memcpy(txq[txq_head] + 1, kiss_b, (unsigned)kiss_n);
  txq_head = (txq_head + 1u) % TXQ_N;
  n_kiss_in++;
}

static void kiss_bytes(const u8 *d, int n) {
  for (int i = 0; i < n; i++) {
    u8 c = d[i];
    if (c == KISS_FEND) {
      if (kiss_st >= 2) kiss_frame();
      kiss_st = 1;
      kiss_n = 0;
    } else if (kiss_st == 1) {
      kiss_cmd = c;
      kiss_st = 2;
    } else if (kiss_st == 2 && c == KISS_FESC) {
      kiss_st = 3;
    } else if (kiss_st >= 2) {
      if (kiss_st == 3) c = c == 0xDCu ? KISS_FEND : c == 0xDDu ? KISS_FESC : c;
      kiss_st = 2;
      if (kiss_n < (int)ML_MAX) kiss_b[kiss_n++] = c;
      else { kiss_st = 0; n_kiss_bad++; }          /* longer than a packet holds: dropped whole */
    }
  }
}

/* a packet's data (cmd 0), or the link's state (cmd 6), to the other side as a KISS frame, in
 * notifications of 20 bytes */
static void kiss_out(u8 cmd, const u8 *d, int n) {
  u8 f[2 + 2 * ML_MAX + 1], r[23] = {0x1B, 5, 0};
  int k = 0;
  f[k++] = KISS_FEND;
  f[k++] = cmd;
  for (int i = 0; i < n; i++) {
    if (d[i] == KISS_FEND || d[i] == KISS_FESC) {
      f[k++] = KISS_FESC;
      f[k++] = d[i] == KISS_FEND ? 0xDCu : 0xDDu;
    } else {
      f[k++] = d[i];
    }
  }
  f[k++] = KISS_FEND;
  if (conn == 0xFFFFu || !(cccd & 1u)) return;
  for (int i = 0; i < k; i += 20) {
    int m = k - i > 20 ? 20 : k - i;
    memcpy(r + 3, f + i, (unsigned)m);
    l2cap_send(4, r, 3 + m);
  }
  if (!cmd) n_kiss_out++;
}

/* how the link stands, to the other side (the frame's six bytes: above) */
static void link_status(void) {
  u8 m[6] = {'M', 0, 0, 0, 0, 0};
#if MM_NEED_LEVEL >= 3
  m[1] = (u8)(X.st > LT_CLEAR);
  m[2] = (u8)((txq_tail + TXQ_N - txq_head - 1u) % TXQ_N);
  m[3] = (u8)link_seq;
#endif
  m[4] = (u8)n_link_tx;
  m[5] = (u8)-last_r;
  kiss_out(6, m, 6);
}

static int link_busy(void) {
#if MM_NEED_LEVEL >= 3
  if (X.st > LT_CLEAR) return 1;
#endif
  return link_on && L.rx.in_pkt;
}

/* the link's turn in the loop: an over's next step, or a look at the receiver */
static void link_run(void) {
  char t[64], *p;
  int way = 0;
  if (!link_on) return;
  if (status_asked) {
    status_asked = 0;
    link_status();
  }
#if MM_NEED_LEVEL >= 3
  if (X.st != LT_IDLE) {
    int was = X.st;
    /* keyed, what waits goes with this over (not before: an over the channel never lets
     * begin loses one frame, not two) */
    if (X.st > LT_CLEAR && txq_tail != txq_head &&
        link_tx_add(&X, ML_DATA, (int)((link_seq + 1u) & 0xFFu), txq[txq_tail] + 1, txq[txq_tail][0])) {
      link_seq++;
      txq_tail = (txq_tail + 1u) % TXQ_N;
    }
    if (!link_tx_step(A, &L, &X)) {
      n_link_tx++;
      n_link_pkts += (u32)X.pkts;
      last_r = X.r;
      p = mm_hex(mm_put(t, "ble link tx q="), link_seq & 0xFFu, 2);
      p = mm_int(mm_put(p, " r="), X.r);
      p = link_tx_bat(p, X.bat_idle, X.bat_tx);
      mm_int(mm_put(p, " n="), X.pkts);
      line(t);
      link_status();
    } else if (was == LT_CLEAR && X.st > LT_CLEAR) {
      link_status();
    }
  } else if (txq_tail != txq_head && !L.rx.in_pkt) {
    link_seq++;
    link_tx_begin(A, &X, ML_DATA, (int)(link_seq & 0xFFu), txq[txq_tail] + 1, txq[txq_tail][0], BLE_LINK_PA);
    link_tx_many(&X);
    txq_tail = (txq_tail + 1u) % TXQ_N;
  }
  if (!link_tx_listening(&X)) return;
#else
  if (txq_tail != txq_head) {                      /* no transmitter in this build: said, and dropped */
    txq_tail = (txq_tail + 1u) % TXQ_N;
    line("ble link tx none: built without the transmitter (--level 3, image 6)");
  }
#endif
  way = link_poll(A, &L);
  if (!way) return;
  /* an over carries its packet twice: the second copy heard is not passed on again */
  {
    static u16 last = 0xFFFFu;
    static u32 last_t;
    u16 id = (u16)(L.pkt[1] << 8 | L.pkt[2]);
    u32 now = now_ms();
    if (id == last && now - last_t < 2000u) {
      n_link_dup++;
      way = -way;
    } else {
      kiss_out(0, L.pkt + 4, L.pkt[3]);
    }
    last = id;
    last_t = now;
  }
  p = mm_put(t, "ble link rx ");
  *p++ = L.pkt[1] == ML_ECHO ? 'E' : L.pkt[1] == ML_DATA ? 'D' : '?';
  p = mm_hex(mm_put(p, " q="), L.pkt[2], 2);
  p = mm_hex(mm_put(p, " n="), L.pkt[3], 2);
  p = mm_int(mm_put(p, " r="), L.peak2 / 2);
  p = mm_int(mm_put(p, " w="), way < 0 ? -way : way);
  p = mm_int(mm_put(p, " out="), (int32_t)n_kiss_out);
  if (way < 0) p = mm_put(p, " again");
  line(t);
  L.peak2 = -400;
}
#endif

static void kiss_in(const u8 *d, int n) {          /* phase 2: back as it came */
  n_rx++;
  n_bytes += (u32)n;
#ifdef BLE_LINK
  kiss_bytes(d, n);                                /* phase 3: to the radio */
  show_soon();
  return;
#endif
  if (n > 20) n = 20;
  memcpy(echo, d, (unsigned)n);
  echo_len = (u8)n;
  if (cccd & 1u) {
    u8 r[23] = {0x1B, 5, 0};
    memcpy(r + 3, d, (unsigned)n);
    l2cap_send(4, r, 3 + n);
  }
  show_soon();
}

static void att_in(const u8 *d, int n) {
  u8 r[23], v[20];
  if (n < 1) return;
  u8 op = d[0];
  u16 a = n >= 3 ? (u16)(d[1] | d[2] << 8) : 0, b = n >= 5 ? (u16)(d[3] | d[4] << 8) : 0;
  u16 ty = n >= 7 ? (u16)(d[5] | d[6] << 8) : 0;
  switch (op) {
    case 0x02:                                     /* exchange MTU: ours is the least */
      r[0] = 0x03; r[1] = 23; r[2] = 0;
      l2cap_send(4, r, 3);
      return;
    case 0x04: {                                   /* find information */
      int k = 2, fmt = 0;
      r[0] = 0x05;
      for (u16 h = a ? a : 1; h <= b && h <= 6; h++) {
        u16 t = att_type(h);
        int f = t ? 1 : 2;
        if (!fmt) fmt = f;
        if (f != fmt || k + (f == 1 ? 4 : 18) > 23) break;
        r[k] = (u8)h; r[k + 1] = 0;
        if (f == 1) { r[k + 2] = (u8)t; r[k + 3] = (u8)(t >> 8); k += 4; }
        else { memcpy(r + k + 2, kiss_uuid, 16); r[k + 2 + 12] = (u8)(h == 3 ? 2 : 3); k += 18; }
      }
      if (!fmt) { att_error(op, a, 0x0A); return; }
      r[1] = (u8)fmt;
      l2cap_send(4, r, k);
      return;
    }
    case 0x06:                                     /* find by type value: our service by UUID */
      if (ty == 0x2800 && n == 7 + 16 && !memcmp(d + 7, kiss_uuid, 16) && a <= 1 && b >= 1) {
        r[0] = 0x07; r[1] = 1; r[2] = 0; r[3] = 6; r[4] = 0;
        l2cap_send(4, r, 5);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x08:                                     /* read by type: characteristic declarations */
      if (n == 7 && ty == 0x2803)
        for (u16 h = a; h <= b && h <= 6; h++)
          if (att_type(h) == 0x2803) {
            r[0] = 0x09; r[1] = 21; r[2] = (u8)h; r[3] = 0;
            att_value(h, r + 4);
            l2cap_send(4, r, 23);
            return;
          }
      att_error(op, a, 0x0A);
      return;
    case 0x10:                                     /* read by group type: the one service */
      if (n == 7 && ty == 0x2800 && a <= 1 && b >= 1) {
        r[0] = 0x11; r[1] = 20; r[2] = 1; r[3] = 0; r[4] = 6; r[5] = 0;
        memcpy(r + 6, kiss_uuid, 16);
        l2cap_send(4, r, 22);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x0A: {                                   /* read */
      int k = att_value(a, v);
      if (k < 0) { att_error(op, a, 0x01); return; }
      r[0] = 0x0B;
      memcpy(r + 1, v, (unsigned)(k > 22 ? 22 : k));
      l2cap_send(4, r, 1 + (k > 22 ? 22 : k));
      return;
    }
    case 0x12: case 0x52:                          /* write, write without response */
      if (a == 3) kiss_in(d + 3, n - 3);
      else if (a == 6 && n >= 5) cccd = (u16)(d[3] | d[4] << 8);
      else if (op == 0x12) { att_error(op, a, a >= 1 && a <= 6 ? 0x03 : 0x01); return; }
      if (op == 0x12) { r[0] = 0x13; l2cap_send(4, r, 1); }
      return;
    case 0x1E:                                     /* a confirmation: nothing asked one */
      return;
    default:
      if (!(op & 0x40)) att_error(op, a, 0x06);   /* requests get "not supported" */
      return;
  }
}

/* the controller's last second or two (see il, tl, pl, cs above), times from the link's start */
static void log_say(void) {
  char t[100], *p;
  u32 n, i, k;
  p = mm_hex(mm_put(t, "ble fn "), (u32)(uintptr_t)&sys_timer_re_run, 8);   /* to place the addresses below */
  line(t);
  n = il_n < IL_N ? il_n : IL_N;
  for (k = 0; k < n; k += 8) {
    p = mm_put(t, "ble isr");
    for (i = k; i < n && i < k + 8; i++) {
      u32 e = (il_n - n + i) % IL_N;
      p = mm_int(mm_put(p, " "), (int32_t)(il[e].t - tr_t0));
      *p++ = il[e].f == 1 ? 'r' : il[e].f == 2 ? 'e' : il[e].f == 3 ? 'b' : '-';
      *p = 0;
    }
    line(t);
  }
  n = tl_n < TL_N ? tl_n : TL_N;
  for (i = 0; i < n; i++) {
    u32 e = (tl_n - n + i) % TL_N;
    p = mm_int(mm_put(t, "ble tm "), (int32_t)(tl[e].t - tr_t0));
    *p++ = ' ';
    *p++ = (char)tl[e].what;
    p = mm_int(mm_put(p, " id="), tl[e].id);
    p = mm_int(mm_put(p, " ms="), tl[e].ms);
    p = mm_int(mm_put(p, " i="), tl[e].isr);
    if (tl[e].what == 'F') p = mm_int(mm_put(p, " rr="), (int32_t)(tl[e].x - tr_t0));   /* its last restart */
    else p = mm_hex(mm_put(p, " x="), tl[e].x, 8);
    line(t);
  }
  for (i = 0; i < TN; i++)
    if (tm[i].f) {
      p = mm_int(mm_put(t, "ble tm live id="), (int32_t)i + 1);
      p = mm_int(mm_put(p, " ms="), (int32_t)tm[i].period);
      p = mm_int(mm_put(p, " rr isr="), (int32_t)tm[i].rr_isr);
      p = mm_int(mm_put(p, " loop="), (int32_t)tm[i].rr_loop);
      p = mm_int(mm_put(p, " due="), (int32_t)(tm[i].due - tr_t0));
      line(t);
    }
  n = pl_n < PL_N ? pl_n : PL_N;
  for (i = 0; i < n; i++) {
    u32 e = (pl_n - n + i) % PL_N;
    p = mm_int(mm_put(t, "ble post "), (int32_t)(pl[e].t - tr_t0));
    p = mm_hex(mm_put(p, " ty="), pl[e].ty, 8);
    p = mm_hex(mm_put(p, " a="), pl[e].a, 8);
    p = mm_hex(mm_put(p, " b="), pl[e].b, 8);
    p = mm_int(mm_put(p, " i="), pl[e].isr);
    line(t);
  }
  /* the block's words +16 to +58 at the last interrupts */
  n = il_n < 32u ? il_n : 32u;
  for (k = 0; k < n; k++) {
    char w[160];
    u32 e = (il_n - n + k) % IL_N;
    p = mm_int(mm_put(w, "ble st "), (int32_t)(il[e].t - tr_t0));
    *p++ = ' ';
    *p++ = il[e].f == 1 ? 'r' : il[e].f == 2 ? 'e' : il[e].f == 3 ? 'b' : '-';
    for (i = 0; i < LK_W; i++) p = mm_hex(mm_put(p, " "), il[e].s[i], 4);
    line(w);
  }
  /* packets passed on by the receive handler: time, flags, length, event, channel, level, first byte */
  n = rp_n < RP_N ? rp_n : RP_N;
  for (k = 0; k < n; k += 3) {
    p = mm_put(t, "ble rp");
    for (i = k; i < n && i < k + 3; i++) {
      u32 e = (rp_n - n + i) % RP_N;
      p = mm_int(mm_put(p, " "), rp[e].t);
      p = mm_hex(mm_put(p, ":"), rp[e].fl, 4);
      p = mm_hex(mm_put(p, ":"), rp[e].len, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].ev, 4);
      p = mm_hex(mm_put(p, ":"), rp[e].ch, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].lv, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].op, 2);
    }
    line(t);
  }
  /* the link's packets by channel: channel, good, bad, the good ones' mean level */
  for (k = 0, i = 0, p = t; k < 40u; k++) {
    if (!ch_ok[k] && !ch_bad[k]) continue;
    if (!i) p = mm_put(t, "ble ch");
    p = mm_int(mm_put(p, " "), (int32_t)k);
    p = mm_int(mm_put(p, ":"), ch_ok[k]);
    p = mm_int(mm_put(p, ":"), ch_bad[k]);
    p = mm_hex(mm_put(p, ":"), ch_ok[k] ? ch_lv[k] / ch_ok[k] : 0u, 2);
    if (++i == 4u) { line(t); i = 0; }
  }
  if (i) line(t);
  n = ep_n < EP_N ? ep_n : EP_N;                   /* the event handler's calls: time, which, event */
  for (k = 0; k < n; k += 6) {
    p = mm_put(t, "ble ep");
    for (i = k; i < n && i < k + 6; i++) {
      u32 e = (ep_n - n + i) % EP_N;
      p = mm_int(mm_put(p, " "), ep[e].t);
      p = mm_int(mm_put(p, ":"), ep[e].a);
      p = mm_hex(mm_put(p, ":"), ep[e].ev, 4);
    }
    line(t);
  }
  if (hw_have) {                                   /* +16, +52, +88, +326, +350, +354, +356, +102 at the timer's end */
    p = mm_put(t, "ble hw");
    for (i = 0; i < 8; i++) p = mm_hex(mm_put(p, " "), hw_end[i], 4);
    line(t);
    hw_have = 0;
  }
  if (cs_have & 1) {                               /* the channel map in the link's record, at the start and the end */
    p = mm_put(t, "ble map");
    *p++ = ' ';
    for (i = 36; i < 41; i++) p = mm_hex(p, cs_a[i], 2);
    if (cs_have & 2) {
      *p++ = ' ';
      for (i = 36; i < 41; i++) p = mm_hex(p, cs_b[i], 2);
    }
    *p = 0;
    line(t);
  }
  p = mm_int(mm_put(t, "ble ll n="), (int32_t)ll_n);     /* the link layer's control PDUs, as they came */
  p = mm_int(mm_put(p, " hook="), (int32_t)ll_hooked);
  line(t);
  n = ll_n < LL_N ? ll_n : LL_N;
  for (k = 0; k < n; k++) {
    p = mm_int(mm_put(t, "ble ll +"), ll[k].t);
    p = mm_hex(mm_put(p, " n="), ll[k].n, 2);
    *p++ = ' ';
    for (i = 0; i < ll[k].n && i < 12u; i++) p = mm_hex(p, ll[k].d[i], 2);
    *p = 0;
    line(t);
  }
#ifdef BLE_SAY_CS                                    /* the record itself: it may hold the other side's address */
  for (k = 0; k < 4; k++) {
    const u8 *c = k < 2 ? cs_a : cs_b;
    if (!(cs_have & (k < 2 ? 1 : 2))) continue;
    p = mm_put(t, k < 2 ? "ble cs a" : "ble cs b");
    p = mm_hex(p, (k & 1) * 32u, 2);
    *p++ = ' ';
    for (i = 0; i < 32; i++) p = mm_hex(p, c[(k & 1) * 32 + i], 2);
    line(t);
  }
#endif
  cs_have = 0;
  lk_frozen = 0;
}

static void host_in(u8 type, const u8 *b, int n) {
  if (type == HCI_EVT && n >= 2) {
    if (b[0] == 0x3E && n >= 12 && b[2] == 0x03) {         /* LE connection update complete */
      if (b[3] == 0) {
        c_int = (u16)(b[6] | b[7] << 8);
        c_to = (u16)(b[10] | b[11] << 8);
        n_par++;
      }
      tr_event(b, n);
    } else if (b[0] == 0x3E && n >= 6 && b[2] == 0x01) {   /* LE connection complete */
      u16 h = (u16)(b[4] | (b[5] & 0x0F) << 8);
      if (b[3] == 0 && h != conn) {
        conn = h;
        gone = 0xFFFFu;
        cccd = 0;
        n_conn++;
        tr_n = tr_said = 0;
        tr_t0 = now_ms();
        conn_say = 1;
        par_due = BLE_SUP_MS ? tr_t0 + 1000u : 0;
        show_soon();
        if (n >= 20) {                                     /* its timing, as the other side set it */
          c_int = (u16)(b[14] | b[15] << 8);
          c_to = (u16)(b[18] | b[19] << 8);
        }
        oq_head = oq_tail = 0;
        tx_out = 0;
        ll_n = 0;
        rp_n = ep_n = 0;
        hw_have = 0;
        lk_ok = lk_bad = lk_run = lk_run_max = 0;
        for (int i = 0; i < 40; i++) ch_ok[i] = ch_bad[i] = 0, ch_lv[i] = 0;
        lk_frozen = 0;
        for (int i = 0; i < TN; i++)                       /* the link's record: its supervision timer holds it */
          if (tm[i].f && tm[i].priv && tm[i].period == c_to * 10u) {
            u8 *rec = (u8 *)tm[i].priv;
            memcpy(cs_a, rec, sizeof cs_a);
            cs_have = 1;
#if !defined(BLE_HOST) && !defined(BLE_DRY)
            taps_on(rec, h);
#endif
          }
      }
      tr_event(b, n);
    } else if (b[0] == 0x13 && n >= 7) {                   /* completed packets: room with the controller again */
      int k = b[5] | b[6] << 8;
      tx_out = tx_out > k ? tx_out - k : 0;
      tr_event(b, n);
      tx_pump();
    } else if (b[0] == 0x05 && n >= 6) {                   /* disconnection complete */
      char t[144], *p;
      tr_event(b, n);
      conn = 0xFFFFu;
      gone = (u16)(b[3] | (b[4] & 0x0F) << 8);
      n_disc++;
      lk_frozen = 1;
      lk_ent = 0;                                          /* the block is the controller's again */
      oq_head = oq_tail = 0;                               /* what still waited has nowhere to go */
      tx_out = 0;
      conn_told();
      say_state("ble disc");
      p = mm_hex(mm_put(t, "ble why "), b[5], 2);          /* 08 lost, 13 the other side ended it */
      p = mm_hex(mm_put(p, " link "), (u32)(b[3] | b[4] << 8), 4);
      p = mm_int(mm_put(p, " after "), (int32_t)(now_ms() - tr_t0));
      p = mm_int(mm_put(p, " int="), c_int);               /* units of 1.25 ms */
      p = mm_int(mm_put(p, " to="), c_to);                 /* units of 10 ms */
      p = mm_int(mm_put(p, " gap="), (int32_t)gaps);
      p = mm_int(mm_put(p, " rx="), (int32_t)lk_ok);        /* packets received whole, received bad, most bad in a row */
      p = mm_int(mm_put(p, " bad="), (int32_t)lk_bad);
      p = mm_int(mm_put(p, " run="), (int32_t)lk_run_max);
      p = mm_int(mm_put(p, " par="), (int32_t)n_par);       /* parameter updates the controller reported */
      p = mm_int(mm_put(p, " oq="), (int32_t)oq_peak);      /* most that waited to be sent; lost for want of room */
      p = mm_int(mm_put(p, " lost="), (int32_t)oq_lost);
      line(t);
      say_irq(icfg_get());
      tr_say();
      log_say();
      show();
      adv_due = now_ms() + 300u;                            /* visible again, once the link is cleared away */
    } else if (conn != 0xFFFFu) {
      tr_event(b, n);
    }
  } else if (type == HCI_ACL && n >= 8) {
    u16 len = (u16)(b[4] | b[5] << 8), cid = (u16)(b[6] | b[7] << 8);
    u16 from = (u16)(b[0] | (b[1] & 0x0F) << 8);
    if ((b[1] & 0x30) == 0x10 || len + 8 > n) return;      /* a continuation, or cut short */
    if (from != conn) {                                    /* data on a link nobody announced */
      /* ...or on the link that has just ended: its last request came up 0.7 s after the end
       * (2026-12-07), was taken for a new link, and advertising never started again */
      if (from == gone) return;
      conn = from;
      cccd = 0;
      n_conn++;
      tr_n = tr_said = 0;
      tr_t0 = now_ms();
      conn_say = 2;
      show_soon();
    }
    if (cid == 4) {
      tr_add(0, b + 8, len);
      att_in(b + 8, len);
    } else if (cid == 6 && len >= 1 && b[8] == 0x01) {     /* pairing request: not supported */
      u8 r[2] = {0x05, 0x05};
      l2cap_send(6, r, 2);
    } else if (cid == 5 && len >= 2 && b[8] == 0x13) {    /* the answer to the parameter request */
      tr_add(0, b + 8, len);
    } else if (cid == 5 && len >= 2 && b[8] != 0x01 && b[8] != 0x15) {
      u8 r[6] = {0x01, b[9], 2, 0, 0, 0};                  /* a signalling request: rejected */
      l2cap_send(5, r, 6);
    }
  }
}

/* a second into a link: the connection parameter update request (interval 30 to 50 ms, no
 * latency, the longer timeout). The other side answers on the same channel (13, result 0:
 * taken) and its controller then changes the link's timing at an instant. */
static void par_ask(u32 now) {
  static const u8 r[12] = {0x12, 0x01, 8, 0, 24, 0, 40, 0, 0, 0,
                           (u8)(BLE_SUP_MS / 10), (u8)(BLE_SUP_MS / 10 >> 8)};
  if (!par_due || conn == 0xFFFFu || (int32_t)(now - par_due) < 0) return;
  par_due = 0;
  l2cap_send(5, r, 12);
}

static void host_poll(void) {
  while (in_tail != in_head) {
    host_in(in[in_tail].type, in[in_tail].b, in[in_tail].len);
    in_tail = (in_tail + 1) % IN_N;
  }
}

/* "ble conn" at the link's end, with everything else about it. Nothing is said on the cable
 * while a link is up: a line holds the loop a millisecond a character, the controller's task
 * with it, and its seven receive buffers are full a third of a second later; from then on no
 * packet restarts the link's supervision timer. BlueZ asks for a timeout of 420 ms, and the
 * ten second state lines with the ATT trace behind them took a second or two: on the radio
 * (2026-12-07) the first link of a run ended right behind those lines, 11 s old. */
static void conn_told(void) {
  if (!conn_say) return;
  say_state(conn_say == 2 ? "ble conn data" : "ble conn");
  conn_say = 0;
}

/* Advertising again after a link, and whenever the controller has gone silent with no link:
 * while it advertises its interrupt comes several times a second. */
static void adv_watch(u32 now) {
  char t[48], *p;
  int again = 0;
  if (phase != 1 || conn != 0xFFFFu) {
    adv_isr = isr_count;
    adv_t = now;
    return;
  }
#if BLE_OSC_SWEEP
  {                                                /* the crystal sweep: the next value, said in the advertising data */
    static u32 osc_t;
    if (!osc_t) osc_t = now;
    if (BLE_LIVE && now - osc_t >= BLE_OSC_SWEEP) {
      osc_t = now;
      osc_want = (osc_want + 1) & 15;
      osc_caps((u32)osc_want);
      ll_hci_adv_enable(0);
      adv_start();
      adv_t = now;
      p = mm_int(mm_put(t, "ble osc cap="), osc_want);
      line(t);
      return;
    }
  }
#endif
  if (adv_due && (int32_t)(now - adv_due) >= 0) again = 1;
  if (isr_count != adv_isr) {
    adv_isr = isr_count;
    adv_t = now;
  } else if (BLE_LIVE && !adv_due && now - adv_t >= 2000u) {
    again = 2;                                     /* (only the real controller interrupts) */
  }
  if (!again) return;
  adv_due = 0;
  adv_t = now;
  ll_hci_adv_enable(0);
  adv_start();
  n_readv++;
  p = mm_int(mm_put(t, "ble adv again "), again);
  p = mm_int(mm_put(p, " r="), adv_r);
  p = mm_int(mm_put(p, " n="), (int32_t)n_readv);
  line(t);
  if (again == 2 && !silent_said) {                /* silent after a restart: what the controller did, once */
    silent_said = 1;
    say_irq(icfg_get());
    log_say();
  }
}

static void ask_end(int rc) {
  if (phase == 2) return;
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
    if (q_tail != q_head) {
      local_irq_disable();
      for (int i = 0; i < n && i < QW; i++) msg[i] = q[q_tail][i];
      q_tail = (q_tail + 1) % QN;
      local_irq_enable();
      return OS_TASKQ;
    }
    timers_run(now);
    host_poll();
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
      if (A->poll()) ask_end(0);
      else if ((A->keys() & 0x3FFu) != MM_KEY_NONE) ask_end(0);
      else if (now - t_start >= BLE_SECONDS * 1000u) ask_end(0);
    }
    if (show_due && now - show_t >= 1000u) {
      show_due = 0;
      show_t = now;
      show();
      loop_t = now_ms();
    }
    if (conn != 0xFFFFu) {
      t_said = now;                                  /* no line while a link is up (conn_told above) */
    } else if (phase == 1 && now - t_said >= BLE_SAY_MS) {
      t_said = now;
      say_state("ble");                              /* one line: a link may be starting under it */
      tr_say();
      loop_t = now_ms();
    }
  }
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"BLE SERIAL", "ADVERTISE", "BLOWFANG", "KEY ENDS"};
  /* an address of our own making: static random (top bits 11), "BFMINI" in spirit */
  static u8 mac[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  char t[96], *p;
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
  api->lines(text, 4);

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
  api->say(t);
  return rc;
}
