/* bt/bt_irq.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). Interrupts (table, priorities, the icfg gates), the module's own interrupt-safe clock, the trace rings, why it stopped.
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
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
/* A short section no interrupt may split: the gate cli and sti move, shut and then left as
 * found (shut already inside a handler). For what the loop and the controller's handlers
 * share: the timer table, the event ring's spare slot. */
static inline u32 irq_save(void) {
  u32 open = icfg_get() & 0x200u;
  cpu_cli();
  return open;
}
static inline void irq_restore(u32 open) {
  if (open) cpu_sti();
}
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
#ifdef CRUMB
    CRUMB[CR_ISR] = isr_count;
#endif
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
#ifdef BT_IMAGE
/* the image's code words on the stack where the controller gave up (2026-12-08: image 8 ended
 * -202 0.1 s after a classic scan enable, and the caller of the reset was not kept): the first
 * few, nearest first, for the end line; symbolize against system.elf */
#define FAIL_W 6
static u32 fail_w[FAIL_W];
extern char __text_start[], __text_end[];
#endif
static void fail_out(int rc, u32 at) {
  fail = rc;
  fail_at = at;
#ifdef BT_IMAGE
  {
    u32 *sp, n = 0;
    __asm__ volatile("%0 = sp" : "=r"(sp));
    for (int i = 0; i < 96 && n < FAIL_W; i++)
      if (sp[i] >= (u32)(uintptr_t)__text_start && sp[i] < (u32)(uintptr_t)__text_end) fail_w[n++] = sp[i];
  }
#endif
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

