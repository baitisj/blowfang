/* saver.c: the screensaver, a RAM module (Jeff, 2026-12-09: "a 'screensaver' ram module that
 * turns off the screen / backlight and maybe even temporarily drops the cpu clock speed -- to
 * save energy", run "when the mini is not busy").
 *
 * While it runs: the backlight is off (PB7), the panel is asleep (ST7735S display off 0x28,
 * sleep in 0x10: its memory keeps the picture), and, only in a -D SS_MHZ build, the CPU runs
 * at SS_MHZ instead of the image's 48 MHz (JieLi's clock code, cpu.a clock.c.o, the way
 * mod/hs_clk.h sets it up). The
 * receiver goes on receiving where the image listened: the module reads the squelch ten times a
 * second and switches the speaker as the image does (on while the squelch is open, or always
 * when monitor was on). The cable is answered as during any module (BFID, BFRS, BFSG, BFMX).
 *
 * Any key or either PTT wakes it: the clock goes back to 48 MHz, the panel wakes (sleep out,
 * 120 ms, display on), the backlight comes on, it waits for the key to be let go (so the image
 * does not take the press as UP or DOWN), and it returns; the image then draws its screen
 * again and listens as before. BFMX (the bench runner's "stop", before a job that needs the
 * Mini) does the same. A key already down when it starts: it returns at once, untouched.
 *
 * If the CPU's bus to the BK4829 does not read right at the lower clock (its ID, register 0x38
 * as at 48 MHz), the clock goes back to 48 MHz and the rest goes on. A module that hangs is
 * ended by the watchdog after 4 s, and the image comes up from the bootloader's clocks with the
 * panel reset and the backlight on.
 *
 * Lines:
 *   ss start mhz=M got=KHZ loops=N bus=ok|bad id=XXXX bat=N sq=0|1 mon=0|1 bl=0|1
 *   ss wake why=key|stop|max|rx s=SECONDS bat=N opens=N clk=KHZ regs=N key=KK
 * (key: the keys word that woke it, MM_KEY_* low byte and the PTT bits; a key must read down on
 * two ticks running, 50 ms apart, so one bad read does not wake it)
 *   ss regs OFF:WAS>NOW ...       (only when regs is not 0)
 * (regs: words of the clock registers 0x1E0000-0x1E005F that differ from before the module)
 * and returns 1 key, 2 stop, 3 SS_MAX_S passed, 4 the squelch opened (SS_WAKE_RX), 5 a key was
 * down at the start.
 *
 * Build switches (-D):
 *   SS_MHZ=48     the clock while dark; 48 (the default) leaves the clock alone. Measured on
 *                 image 8 (12-09): 12 MHz saves nothing the battery shows (0.05 count beside the
 *                 backlight's 2.07), and JieLi's set-up leaves the clock tree changed after it
 *                 returns (0x1E0034 3440002B -> 15400003, 0x1E0038 1FA030EE -> 1FB03026, the image
 *                 then loops 17% slower at "48 MHz" until the next reset), so the clock stays
 *                 put unless a bench build asks (24, 12, 8, 6, 4, 2 all ran)
 *   SS_MAX_S=0    wake by itself after this many seconds (0: never)
 *   SS_WAKE_RX=0  1: wake when the squelch opens
 *   SS_PANEL=1    0: the backlight off only, the panel left awake
 *   SS_LOG_S=0    say "ss bat s=SECONDS bat=N" this often while dark (the bench's long runs)
 *   SS_MEASURE=1  no screensaver: the bench's measurement. The battery is read through the
 *                 chip's converter in four states, each held SS_HOLD_MS, in the order
 *                 0 1 2 3 3 2 1 0 (drift cancels), SS_CYCLES times: 0 as the image runs, 1 the
 *                 backlight off, 2 the panel asleep too, 3 the clock at SS_MHZ too. The battery
 *                 sags by the current times its resistance, so the differences rank what each
 *                 step saves (a count is 87/8 mV):
 *                   ss meas s=S n=N mean100=C min=N max=N loops=N
 *                   ss meas d1=C d2=C d3=C (hundredths of a count above state 0, the saving)
 *   SS_TRACE=1    no screensaver: the battery's mean every SS_HOLD_MS for SS_TRACE_N windows,
 *                 JieLi's clock tree set up (at 48 MHz) at window SS_TRACE_INIT_AT, dark at
 *                 SS_TRACE_DARK_AT, SS_MHZ at SS_TRACE_SLOW_AT; the clock registers as they are
 *                 at the start, after the set-up and at the end:
 *                   ss abs0 OFF W W W ... (twelve words a line, two lines)
 *                   ss trace w=W n=N mean100=C clk=KHZ dark=0|1 bus=0|1
 *   SS_PROBE=1    no screensaver: each clock in SS_PROBE_MHZ for SS_HOLD_MS, its line said at
 *                 that clock (a line that does not arrive: the cable's UART did not follow),
 *                 then back to 48 MHz:
 *                   ss probe mhz=M got=KHZ loops=N bus=ok|bad bad=N bat=N
 *                   ss probe back clk=KHZ loops=N regs=N
 *
 * Link: --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o (SS_MHZ != 48, SS_PROBE
 * or SS_TRACE)
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef SS_MHZ
#define SS_MHZ 48
#endif
#ifndef SS_MAX_S
#define SS_MAX_S 0
#endif
#ifndef SS_WAKE_RX
#define SS_WAKE_RX 0
#endif
#ifndef SS_MEASURE
#define SS_MEASURE 0
#endif
#ifndef SS_PROBE
#define SS_PROBE 0
#endif
#ifndef SS_PROBE_MHZ
#define SS_PROBE_MHZ 24, 12
#endif
#ifndef SS_TRACE
#define SS_TRACE 0
#endif
#ifndef SS_TRACE_N
#define SS_TRACE_N 48
#endif
#ifndef SS_TRACE_INIT_AT
#define SS_TRACE_INIT_AT 12
#endif
#ifndef SS_TRACE_DARK_AT
#define SS_TRACE_DARK_AT 24
#endif
#ifndef SS_TRACE_SLOW_AT
#define SS_TRACE_SLOW_AT 36
#endif
#ifndef SS_PANEL
#define SS_PANEL 1
#endif
#ifndef SS_LOG_S
#define SS_LOG_S 0
#endif
#ifndef SS_HOLD_MS
#define SS_HOLD_MS 3000
#endif
#ifndef SS_CYCLES
#define SS_CYCLES 4
#endif
#define SS_SETTLE_MS 600                /* after a change, before the battery counts */
#define SS_TICK_US 50000u               /* the dark loop's pace: keys, cable, watchdog */
#define SS_RX_MS 100u                   /* the squelch, as often as the image reads it */
#define SS_RELEASE_MS 5000u             /* the waking key let go, at most */
#define HOME_HZ 48000000u               /* the image's clock (the bootloader's) */

typedef uint8_t u8;
typedef uint32_t u32;
static const mm_api_t *A;

#define REG32(a) (*(volatile uint32_t *)(a))

/* ---- the backlight and the panel: the facts in platform/ac695n.h and platform/lcd.c ---- */
#define PORTB_OUT REG32(0x1E5040u)
#define BL_BIT (1u << 7)                /* PB7, high = on */
#define LCD_CS_BIT (1u << 5)            /* PB5, low = selected */
#define SPI1_CON REG32(0x1E1D00u)
#define SPI1_BUF REG32(0x1E1D08u)
#define SPI_PND 0x8000u
#define SPI_CLRPND 0x4000u
#define P33_SPI_CON REG32(0x1E3E08u)
#define P33_SPI_DAT REG32(0x1E3E0Cu)
#define R3_PR_OUT 0x8099u
#define PR_LCD_DC 0x02u                 /* PR1, low = command */

/* one P33 operation on the RTC part (platform/p33.c; the image runs with interrupts off) */
static void p33_byte(u32 b) {
  P33_SPI_DAT = b & 0xFFu;
  P33_SPI_CON |= 0x10u;
  for (u32 k = 0; (P33_SPI_CON & 0x02u) && k < 100000u; k++) {}
}
static void pr_out(u32 op, u32 val) {   /* op 0x20 OR, 0x40 AND */
  P33_SPI_CON |= 0x101u;
  p33_byte(op | ((R3_PR_OUT >> 8) & 3u));
  p33_byte(R3_PR_OUT);
  p33_byte(val);
  P33_SPI_CON &= ~0x101u;
}

static u32 lcd_bad;
static void lcd_command(u32 c) {        /* a command with no data, as lcd.c's command() */
  u32 k;
  PORTB_OUT &= ~LCD_CS_BIT;
  pr_out(0x40u, ~PR_LCD_DC & 0xFFu);
  SPI1_BUF = c;
  for (k = 0; !(SPI1_CON & SPI_PND); k++) {
    if (k > 20000u) {                   /* the bus never finished: leave the panel alone */
      lcd_bad = 1;
      break;
    }
  }
  SPI1_CON |= SPI_CLRPND;
  pr_out(0x20u, PR_LCD_DC);
  PORTB_OUT |= LCD_CS_BIT;
}

static u32 bl_was, asleep, slept_at;
static void dark(int panel) {
  PORTB_OUT &= ~BL_BIT;
  if (panel && !asleep && !lcd_bad) {
    lcd_command(0x28);                  /* display off */
    lcd_command(0x10);                  /* sleep in */
    slept_at = A->ms();
    asleep = 1;
  }
}
/* the panel awake again: the ST7735S wants 120 ms from sleep in to sleep out, and 120 ms from
   sleep out to the next command */
static void panel_wake(void) {
  u32 since = A->ms() - slept_at;
  if (!asleep) return;
  if (since < 125u) A->delay_us((125u - since) * 1000u);
  lcd_command(0x11);                    /* sleep out */
  A->delay_us(125000);
  lcd_command(0x29);                    /* display on: the picture it kept */
  asleep = 0;
}
static void light(void) {
  panel_wake();
  if (bl_was) PORTB_OUT |= BL_BIT;
}

/* ---- the clock: JieLi's clock code (cpu.a clock.c.o), as mod/hs_clk.h ---- */
static u32 clk_regs[24];                /* 0x1E0000-0x1E005F as the module found them */
static void regs_keep(void) {
  for (u32 k = 0; k < 24; k++) clk_regs[k] = REG32(0x1E0000u + 4u * k);
}
static u32 regs_changed(void) {
  u32 n = 0;
  for (u32 k = 0; k < 24; k++) n += REG32(0x1E0000u + 4u * k) != clk_regs[k];
  return n;
}
/* the clock registers that changed: ss regs OFF:WAS>NOW ... (offsets from 0x1E0000) */
static void regs_say(void) {
  char t[200], *p = mm_put(t, "ss regs");
  for (u32 k = 0; k < 24 && p < t + 170; k++) {
    u32 now = REG32(0x1E0000u + 4u * k);
    if (now == clk_regs[k]) continue;
    p = mm_hex(mm_put(p, " "), 4u * k, 2);
    p = mm_hex(mm_put(p, ":"), clk_regs[k], 8);
    p = mm_hex(mm_put(p, ">"), now, 8);
  }
  A->say(t);
}

#if SS_MHZ != 48 || SS_PROBE || SS_TRACE
void clk_init_osc_ldos(u8 sel);
void clk_init_osc_cap(u8 sel_l, u8 sel_r);
void clk_voltage_init(u8 mode, u8 sys_dvdd, u8 pwr_mode, u8 vdc13);
int clk_early_init(u8 sys_in, u32 input_freq, u32 out_freq);
int clk_set(const char *name, int clk);
int clk_get(const char *name);
#define SYS_CLOCK_INPUT_PLL_BT_OSC 7
#define CLOCK_MODE_ADAPTIVE 0
#define PWR_LDO15 2
#define OSC_CAP 11
void local_irq_disable(void) {}
void local_irq_enable(void) {}
void delay(unsigned n) {
  while (n--) __asm__ volatile("nop");
}
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int printf(const char *fmt, ...) { (void)fmt; return 0; }
void printf_buf(const void *p, int n) { (void)p; (void)n; }
void cpu_assert_debug(void) {}
const int config_asser = 0;
int strcmp(const char *a, const char *b) {
  while (*a && *a == *b) a++, b++;
  return (u8)*a - (u8)*b;
}
const char log_tag_const_v_CLOCK = 0, log_tag_const_i_CLOCK = 0, log_tag_const_d_CLOCK = 0,
           log_tag_const_w_CLOCK = 0, log_tag_const_e_CLOCK = 0;
void P33_CON_SET(uint16_t addr, u8 start, u8 len, u8 data);
void p33_soft_reset(void) { P33_CON_SET(0xA0, 4, 1, 1); }
char boot_info[64];
static void clk_nop(void) {}            /* the cable's UART stays at 48 MHz whatever sys is (mod/clk.c run 2) */
struct clock_critical_handler {
  void (*enter)(void);
  void (*exit)(void);
};
const struct clock_critical_handler clock_critical_handler_begin[1] = {{clk_nop, clk_nop}};
__asm__(".global clock_critical_handler_end\n"
        ".set clock_critical_handler_end, clock_critical_handler_begin + 8");

static u32 clk_ready;
static void clk_to(u32 hz) {
  if (!clk_ready) {                     /* JieLi's tree set up at the image's own 48 MHz first */
    clk_init_osc_ldos(3);
    clk_init_osc_cap(OSC_CAP, OSC_CAP);
    clk_voltage_init(CLOCK_MODE_ADAPTIVE, 0, PWR_LDO15, 0);
    clk_early_init(SYS_CLOCK_INPUT_PLL_BT_OSC, 24000000u, HOME_HZ);
    clk_ready = 1;
  }
  if ((u32)clk_get("sys") != hz) clk_set("sys", (int)hz);
}
static u32 clk_khz(void) { return clk_ready ? (u32)clk_get("sys") / 1000u : HOME_HZ / 1000u; }
#else
static void clk_to(u32 hz) { (void)hz; }
static u32 clk_khz(void) { return HOME_HZ / 1000u; }
#endif

/* a loop of the module's own against the image's crystal clock: passes a millisecond */
static u32 loops_per_ms(void) {
  u32 t0 = A->ticks(), n = 0;
  while (A->ticks() - t0 < 200u) {
    for (int k = 0; k < 100; k++) __asm__ volatile("nop");
    n++;
  }
  return n / 20u;
}

/* the BK4829's bus at this clock: its ID and register 0x38 as they read at 48 MHz (reads only) */
static u32 bus_bad;
static int bus_ok(u32 id48, u32 r38) {
  bus_bad = 0;
  for (u32 k = 0; k < 50u; k++) bus_bad += A->fd_read(0x00) != id48 || A->fd_read(0x38) != r38;
  return bus_bad == 0;
}

static u32 batt(void) { return A->level >= 4 ? A->batt() : 0; }

static char *kv(char *p, const char *k, int32_t v) { return mm_int(mm_put(p, k), v); }

#if SS_MEASURE
/* ---- the measurement: the battery's sag in the four states ---- */
static void state(u32 s, u32 id48, u32 r38) {
  if (s == 0) {
    clk_to(HOME_HZ);
    light();
  } else {
    if (s < 3) clk_to(HOME_HZ);
    dark(s >= 2);
    if (s < 2) panel_wake();            /* back from 2 to 1: the panel wakes, the light stays off */
    if (s == 3) {
      clk_to(SS_MHZ * 1000000u);
      if (!bus_ok(id48, r38)) clk_to(HOME_HZ);
    }
  }
}

static int measure(u32 id48, u32 r38) {
  static const u8 order[8] = {0, 1, 2, 3, 3, 2, 1, 0};
  u32 sum[4] = {0}, n[4] = {0}, lo[4], hi[4] = {0}, lpm[4] = {0};
  char t[120], *p;
  for (int s = 0; s < 4; s++) lo[s] = 0x3FFu;
  for (u32 c = 0; c < SS_CYCLES; c++) {
    for (u32 i = 0; i < 8; i++) {
      u32 s = order[i], t0;
      state(s, id48, r38);
      A->delay_us(SS_SETTLE_MS * 1000u);
      if (A->poll()) goto out;
      if (!lpm[s]) lpm[s] = loops_per_ms();
      t0 = A->ms();
      while (A->ms() - t0 < SS_HOLD_MS - SS_SETTLE_MS) {
        u32 v = batt();
        if (v) {
          sum[s] += v;
          n[s]++;
          if (v < lo[s]) lo[s] = v;
          if (v > hi[s]) hi[s] = v;
        }
        if ((n[s] & 63u) == 0 && A->poll()) goto out;
      }
    }
  }
out:
  state(0, id48, r38);
  for (u32 s = 0; s < 4; s++) {
    p = kv(mm_put(t, "ss meas"), " s=", (int32_t)s);
    p = kv(p, " n=", (int32_t)n[s]);
    p = kv(p, " mean100=", n[s] ? (int32_t)(((uint64_t)sum[s] * 100u + n[s] / 2u) / n[s]) : 0);
    p = kv(p, " min=", (int32_t)(n[s] ? lo[s] : 0));
    p = kv(p, " max=", (int32_t)hi[s]);
    kv(p, " loops=", (int32_t)lpm[s]);
    A->say(t);
  }
  {
    int32_t m[4];
    for (u32 s = 0; s < 4; s++) m[s] = n[s] ? (int32_t)(((uint64_t)sum[s] * 100u + n[s] / 2u) / n[s]) : 0;
    p = kv(mm_put(t, "ss meas"), " d1=", m[1] - m[0]);
    p = kv(p, " d2=", m[2] - m[0]);
    p = kv(p, " d3=", m[3] - m[0]);
    kv(p, " regs=", (int32_t)regs_changed());
    A->say(t);
  }
  if (regs_changed()) regs_say();
  return 0;
}
#endif

#if SS_PROBE
static int probe(u32 id48, u32 r38) {
  static const u32 mhz[] = {SS_PROBE_MHZ};
  char t[120], *p;
  for (u32 i = 0; i < sizeof mhz / sizeof mhz[0]; i++) {
    u32 ok, t0;
    clk_to(mhz[i] * 1000000u);
    ok = bus_ok(id48, r38);
    p = kv(mm_put(t, "ss probe"), " mhz=", (int32_t)mhz[i]);
    p = kv(p, " got=", (int32_t)clk_khz());
    p = kv(p, " loops=", (int32_t)loops_per_ms());
    p = mm_put(mm_put(p, " bus="), ok ? "ok" : "bad");
    p = kv(p, " bad=", (int32_t)bus_bad);
    kv(p, " bat=", (int32_t)batt());
    A->say(t);                          /* at this clock: it arrives only if the UART followed */
    t0 = A->ms();
    while (A->ms() - t0 < SS_HOLD_MS) {
      A->delay_us(SS_TICK_US);
      if (A->poll()) break;
    }
    clk_to(HOME_HZ);
    A->delay_us(200000);
  }
  p = kv(mm_put(t, "ss probe back"), " clk=", (int32_t)clk_khz());
  p = kv(p, " loops=", (int32_t)loops_per_ms());
  kv(p, " regs=", (int32_t)regs_changed());
  A->say(t);
  if (regs_changed()) regs_say();
  return 0;
}
#endif

#if SS_TRACE
/* ---- the trace: the battery a window at a time while one thing changes at a time ---- */
static void regs_abs(const char *tag) {    /* the clock registers as they are: two lines */
  for (u32 h = 0; h < 2; h++) {
    char t[160], *p = mm_hex(mm_put(mm_put(t, "ss "), tag), h * 48u, 2);
    for (u32 k = h * 12u; k < h * 12u + 12u; k++) p = mm_hex(mm_put(p, " "), REG32(0x1E0000u + 4u * k), 8);
    A->say(t);
  }
}
static int trace(u32 id48, u32 r38) {
  char t[120], *p;
  u32 w, ok = 1;
  regs_abs("abs0 ");
  for (w = 0; w < SS_TRACE_N; w++) {
    u32 sum = 0, n = 0, t0;
    if (w == SS_TRACE_INIT_AT) {        /* JieLi's clock tree set up, the clock left at 48 MHz */
      clk_to(HOME_HZ);
      regs_abs("abs1 ");
    }
    if (w == SS_TRACE_DARK_AT) dark(1);
    if (w == SS_TRACE_SLOW_AT) {
      clk_to(SS_MHZ * 1000000u);
      ok = bus_ok(id48, r38);
      if (!ok) clk_to(HOME_HZ);
    }
    t0 = A->ms();
    while (A->ms() - t0 < SS_HOLD_MS) {
      u32 v = batt();
      if (v) sum += v, n++;
      A->delay_us(2000);
      if (A->poll()) goto out;
    }
    p = kv(mm_put(t, "ss trace"), " w=", (int32_t)w);
    p = kv(p, " n=", (int32_t)n);
    p = kv(p, " mean100=", n ? (int32_t)((sum * 100u + n / 2u) / n) : 0);
    p = kv(p, " clk=", (int32_t)clk_khz());
    p = kv(p, " dark=", (int32_t)asleep);
    kv(p, " bus=", (int32_t)ok);
    A->say(t);
  }
out:
  if (clk_ready) clk_to(HOME_HZ);       /* never set up (SS_TRACE_INIT_AT past the end): untouched */
  light();
  regs_abs("abs2 ");
  return 0;
}
#endif

static u32 key_word;                    /* the keys as they read when one was last down */
static int any_key(void) {
  u32 k = A->keys();
  if ((k & 0xFFu) == MM_KEY_NONE && !(k & (MM_PTT_A | MM_PTT_B))) return 0;
  key_word = k;
  return 1;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[160], *p;
  u32 id48, r38, ok = 1, mon, sq, on, opens = 0, why, t0, t_rx, downs = 0, t_log;
  (void)ram;
  (void)ram_len;
  A = api;

  if (any_key()) return 5;              /* someone is using it */
  regs_keep();
  bl_was = (PORTB_OUT & BL_BIT) != 0;
  id48 = api->fd_read(0x00);
  r38 = api->fd_read(0x38);
  sq = (api->fd_read(0x0C) >> 1) & 1u;
  /* the image's speaker: register 0x47 0x6142 is its audio on; on with the squelch shut = monitor */
  mon = !sq && api->fd_read(0x47) == 0x6142u;
  on = mon || sq;

#if SS_TRACE
  return trace(id48, r38);
#elif SS_PROBE
  return probe(id48, r38);
#elif SS_MEASURE
  return measure(id48, r38);
#endif
  dark(SS_PANEL);
  if (SS_MHZ != 48) {
    clk_to(SS_MHZ * 1000000u);
    ok = bus_ok(id48, r38);
    if (!ok) clk_to(HOME_HZ);
  }
  p = kv(mm_put(t, "ss start"), " mhz=", SS_MHZ);
  p = kv(p, " got=", (int32_t)clk_khz());
  p = kv(p, " loops=", (int32_t)loops_per_ms());
  p = mm_put(mm_put(p, " bus="), ok ? "ok" : "bad");
  p = mm_hex(mm_put(p, " id="), id48, 4);
  p = kv(p, " bat=", (int32_t)batt());
  p = kv(p, " sq=", (int32_t)sq);
  p = kv(p, " mon=", (int32_t)mon);
  kv(p, " bl=", (int32_t)bl_was);
  api->say(t);

  t0 = t_rx = t_log = api->ms();
  for (;;) {
    u32 now;
    api->delay_us(SS_TICK_US);
    if (api->poll()) {
      why = 2;
      break;
    }
    downs = any_key() ? downs + 1u : 0u;
    if (downs >= 2u) {
      why = 1;
      break;
    }
    now = api->ms();
    if (SS_LOG_S && now - t_log >= SS_LOG_S * 1000u) {
      t_log = now;
      p = kv(mm_put(t, "ss bat"), " s=", (int32_t)((now - t0) / 1000u));
      kv(p, " bat=", (int32_t)batt());
      api->say(t);
    }
    if (now - t_rx >= SS_RX_MS) {
      u32 s = (api->fd_read(0x0C) >> 1) & 1u;
      t_rx = now;
      if (s && !sq) opens++;
      sq = s;
      if (SS_WAKE_RX && sq) {
        why = 4;
        break;
      }
      if ((mon || sq) != on) {
        on = mon || sq;
        api->speaker((int)on);
      }
    }
    if (SS_MAX_S && now - t0 >= SS_MAX_S * 1000u) {
      why = 3;
      break;
    }
  }

  clk_to(HOME_HZ);
  light();
  if (why == 1) {                       /* the waking press is the module's, not the image's */
    u32 r0 = api->ms();
    while (any_key() && api->ms() - r0 < SS_RELEASE_MS) {
      api->delay_us(20000);
      if (api->poll()) break;
    }
  }
  p = mm_put(mm_put(t, "ss wake why="), why == 1 ? "key" : why == 2 ? "stop" : why == 3 ? "max" : "rx");
  p = kv(p, " s=", (int32_t)((api->ms() - t0) / 1000u));
  p = kv(p, " bat=", (int32_t)batt());
  p = kv(p, " opens=", (int32_t)opens);
  p = kv(p, " clk=", (int32_t)clk_khz());
  p = kv(p, " regs=", (int32_t)regs_changed());
  mm_hex(mm_put(p, " key="), why == 1 ? key_word & 0x3FFu : 0x0FFu, 3);
  api->say(t);
  if (regs_changed()) regs_say();
  return (int)why;
}
