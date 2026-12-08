/* hs_clk.h: the CPU at HS_CLK_MHZ (default 96) for the headset modules (mod/hssotto.c,
 * mod/hsplay.c), set before bt_run and put back to 48 MHz after it: JieLi's clock code (cpu.a
 * clock.c.o), as mod/clk.c, with a check of the BK4829's bus at the new clock first (its ID,
 * then register 0x38 written and read back HS_BUS_TRIES times and restored): the image times
 * that bus once at boot, at 48 MHz. If the check fails, the clock goes back to 48 MHz around
 * every over instead (hs_clk). Uses A and hs_say (mod/hshost.c).
 *   hs clk sys=KHZ loops=N bus=ok|bad id=XXXX tries=N bad=N    after the clock change
 * Link: --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#ifndef HS_CLK_H
#define HS_CLK_H
#ifndef HS_CLK_MHZ
#define HS_CLK_MHZ 96
#endif
#define HS_BUS_TRIES 300

/* ---- the clock: JieLi's clock code (cpu.a clock.c.o), as mod/clk.c ---- */
typedef uint8_t u8;
typedef uint32_t u32;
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
static void hs_clk_nop(void) {}         /* the cable UART stays at 48 MHz whatever sys is (mod/clk.c run 2) */
struct clock_critical_handler {
  void (*enter)(void);
  void (*exit)(void);
};
const struct clock_critical_handler clock_critical_handler_begin[1] = {{hs_clk_nop, hs_clk_nop}};
__asm__(".global clock_critical_handler_end\n"
        ".set clock_critical_handler_end, clock_critical_handler_begin + 8");

static int clk_up, bus_ok;

static uint32_t hs_loops_per_ms(void) {           /* a loop against the image's crystal clock */
  u32 t0 = A->ticks(), n = 0;
  while (A->ticks() - t0 < 200u) {
    for (int k = 0; k < 100; k++) __asm__ volatile("nop");
    n++;
  }
  return n / 20u;
}

static void hs_clk(uint32_t hz) {
  if (HS_CLK_MHZ == 48) return;
  clk_set("sys", (int)hz);
}

/* the BK4829's bus at this clock: the ID as it read at 48 MHz, then 0x38 written and read back */
static uint32_t bus_bad;
static int hs_bus_check(uint16_t id48) {
  uint16_t keep = A->fd_read(0x38);
  uint32_t k;
  bus_bad = A->fd_read(0x00) != id48;
  for (k = 0; k < HS_BUS_TRIES; k++) {
    uint16_t v = (uint16_t)(k * 40503u + 0x1234u);
    A->fd_write(0x38, v);
    bus_bad += A->fd_read(0x38) != v;
  }
  A->fd_write(0x38, keep);
  return bus_bad == 0 && A->fd_read(0x38) == keep;
}

/* the clock up (and checked), its line said; 96 only while no over is on if the bus failed */
static void hs_clk_start(void) {
  char t[120], *p;
  uint16_t id48 = A->fd_read(0x00);
  bus_ok = 1;
  if (HS_CLK_MHZ != 48) {
    clk_init_osc_ldos(3);
    clk_init_osc_cap(OSC_CAP, OSC_CAP);
    clk_voltage_init(CLOCK_MODE_ADAPTIVE, 0, PWR_LDO15, 0);
    clk_early_init(SYS_CLOCK_INPUT_PLL_BT_OSC, 24000000u, 48000000u);
    hs_clk(HS_CLK_MHZ * 1000000u);
    clk_up = 1;
    bus_ok = hs_bus_check(id48);
  }
  p = mm_int(mm_put(t, "hs clk sys="), (int32_t)((u32)clk_get("sys") / 1000u));
  p = mm_int(mm_put(p, " loops="), (int32_t)hs_loops_per_ms());
  p = mm_put(mm_put(p, " bus="), bus_ok ? "ok" : "bad");
  p = mm_hex(mm_put(p, " id="), id48, 4);
  p = mm_int(mm_put(p, " tries="), HS_BUS_TRIES);
  mm_int(mm_put(p, " bad="), (int32_t)bus_bad);
  hs_say(t);
  if (!bus_ok) hs_clk(48000000u);
}
#endif
