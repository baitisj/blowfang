/* clk.c: the system clock raised from a RAM module, for image 8's plan (the headset chain needs
 * about 4x the speed of today's clock; docs/uv5rmini-bluetooth.md step B). It sets the clock
 * tree up with JieLi's own clock code (cpu.a:clock.c.o, linked in), the way JieLi's BR23 start
 * does (cpu/br23/setup.c: osc LDOs, the crystal's load capacitors, the voltage mode, then
 * clk_early_init from the 24 MHz crystal through the PLL), then steps the system clock through
 * CLK_STEPS and back to CLK_HOME. At every step it measures a loop of the module's own against
 * the image's crystal clock, and says JieLi's account of the clock tree (sys, hsb, lsb, sfc, uart,
 * spi) with the clock registers. The cable UART is set again for every new clock from the clock
 * tree's critical-handler hook, as JieLi's UART driver does, so the cable lines themselves show
 * that the UART follows; the screen is redrawn at every step for the display.
 *
 * All of this code runs from RAM (a module), so changing the flash's clock under it is safe;
 * a hang is ended by the watchdog and the image comes back at the bootloader's clocks. With
 * CLK_RESET_END 1 (the default) it ends by the watchdog's reset ("clk end reset" first, then no
 * more feeding, as mod/hang.c, whose recovery is proven on the radio), so the
 * image always comes back up at the bootloader's clocks whatever the tree was left in; with 0 it
 * returns the loop count a millisecond at the highest step and leaves the clock at CLK_HOME.
 *
 * First radio run (2026-12-08, job mini-clk-2c87689-a): after clk_early_init the cable's lines
 * stopped being readable although the module went on to its end (the tool counted ~35 lines it
 * could not read): JieLi's account says the UART clock is 48 MHz both before and after, so the
 * UART's real clock is not what the account says. With CLK_SWEEP (the default) every step after
 * the first says its lines again at the divisor of each UART clock in CLK_UARTS ("clk u<MHz>"
 * in front): the lines the host can read name the UART's real clock at that step.
 * Second run (mini-clk-7a20f12-a): loops 49/98/122/49 at 48/96/120/48 MHz, only the u48 copies
 * readable at every step: the UART's clock stays 48 MHz. -D CLK_UART_FIX=0 -D CLK_SWEEP=0 then
 * leaves the UART alone altogether (the third run's question: are plain lines readable so?).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef CLK_HOME
#define CLK_HOME 48000000u              /* where it leaves the clock: the UART's 48 MHz of today */
#endif
#ifndef CLK_STEPS
#define CLK_STEPS 48000000u, 96000000u, 120000000u, 48000000u
#endif

#ifndef CLK_SWEEP
#define CLK_SWEEP 1
#endif
#ifndef CLK_UARTS                       /* MHz: the UART clocks tried at every step */
#define CLK_UARTS 12, 24, 32, 40, 48, 60, 64, 80, 96, 120, 160, 192, 240
#endif

#ifndef CLK_UART_FIX                    /* 0: the cable UART is never touched (run 2 showed its */
#define CLK_UART_FIX 1                  /* clock stays 48 MHz at every system clock) */
#endif

#ifndef CLK_RESET_END
#define CLK_RESET_END 1
#endif

#define REG32(a) (*(volatile uint32_t *)(a))
#define UT_CON1  REG32(0x1E2104u)        /* the cable UART (core/uart_poll.c) */
#define UT_BAUD  REG32(0x1E2108u)
#define UT_OTCNT REG32(0x1E2110u)
#define CABLE_BAUD 9600u

typedef uint8_t u8;
typedef uint32_t u32;

/* JieLi's clock code (cpu.a clock.c.o); the arguments as cpu/br23/setup.c gives them */
void clk_init_osc_ldos(u8 sel);
void clk_init_osc_cap(u8 sel_l, u8 sel_r);
void clk_voltage_init(u8 mode, u8 sys_dvdd, u8 pwr_mode, u8 vdc13);
int clk_early_init(u8 sys_in, u32 input_freq, u32 out_freq);
int clk_set(const char *name, int clk);
int clk_get(const char *name);
u32 clock_get_hsb_freq(void);
u32 clock_get_lsb_freq(void);
u32 clock_get_sfc_freq(void);
u32 clock_get_uart_freq(void);
u32 clock_get_spi_freq(void);
#define SYS_CLOCK_INPUT_PLL_BT_OSC 7    /* include_lib/driver/cpu/br23/asm/clock.h's order */
#define CLOCK_MODE_ADAPTIVE 0
#define PWR_LDO15 2                     /* asm/power_interface.h */
#define OSC_CAP 11                      /* this board's, as mod/ble.c sets them (BLE_OSC_CAP) */

static const mm_api_t *A;
static u32 fixes;

/* what JieLi's library asks of the system around its clock code: the image runs with
 * interrupts off, its own logs go nowhere */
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
/* its log switches, all off */
const char log_tag_const_v_CLOCK = 0, log_tag_const_i_CLOCK = 0, log_tag_const_d_CLOCK = 0,
           log_tag_const_w_CLOCK = 0, log_tag_const_e_CLOCK = 0;
/* its answer to a clock it cannot make (an assert): the chip's reset, as core/jl_shim.c's
 * (power_hw.c: P33_CON_SET(0xA0, 4, 1, 1)); the image comes back up at the bootloader's clocks */
void P33_CON_SET(uint16_t addr, u8 start, u8 len, u8 data);
void p33_soft_reset(void) { P33_CON_SET(0xA0, 4, 1, 1); }
/* JieLi's efuse.c.o (get_sysdvdd_trim) is linked; its other parts read the bootloader's record */
char boot_info[64];

/* the clock tree's critical handlers (JieLi's CLOCK_CRITICAL_HANDLE_REG): enter before a
 * change, exit after it. Ours sets the cable UART from the new UART clock, as JieLi's
 * uart_dev.c does from its own handler. */
static void cable_enter(void) {}
static void cable_at(u32 uart, u32 lsb) {
  if (lsb) UT_OTCNT = lsb / 1000000u * (30000000u / CABLE_BAUD);
  UT_BAUD = (uart / CABLE_BAUD >> 2) - 1u;
  UT_CON1 = (UT_CON1 & ~0x30u) | ((uart / CABLE_BAUD) << 4 & 0x30u);
}
static void cable_exit(void) {
  if (!CLK_UART_FIX) return;
  u32 uart = clock_get_uart_freq(), lsb = clock_get_lsb_freq();
  if (!uart || !lsb) return;
  cable_at(uart, lsb);
  fixes++;
}
struct clock_critical_handler {
  void (*enter)(void);
  void (*exit)(void);
};
const struct clock_critical_handler clock_critical_handler_begin[1] = {{cable_enter, cable_exit}};
__asm__(".global clock_critical_handler_end\n"
        ".set clock_critical_handler_end, clock_critical_handler_begin + 8");

static char *dec(char *p, u32 v) {
  char t[11];
  int n = 0;
  do t[n++] = (char)('0' + v % 10u); while (v /= 10u);
  while (n) *p++ = t[--n];
  *p = 0;
  return p;
}

/* the loop's count in 100 ms of the image's crystal clock, a millisecond's worth */
static u32 loops_per_ms(void) {
  u32 t0 = A->ticks(), n = 0;
  while (A->ticks() - t0 < 1000u) {
    for (int k = 0; k < 100; k++) __asm__ volatile("nop");
    n++;
  }
  return n / 100u;
}

/* the clock registers, eight words a line (the image's lines are cut past about 200) */
static void say_regs(const char *tag) {
  for (u32 a = 0x1E0000u; a < 0x1E0060u; a += 32) {
    char t[128], *p = mm_put(t, tag);
    p = mm_put(p, "reg ");
    p = mm_hex(p, a, 6);
    *p++ = ':';
    for (u32 k = 0; k < 32; k += 4) {
      *p++ = ' ';
      p = mm_hex(p, REG32(a + k), 8);
    }
    *p = 0;
    A->say(t);
  }
}

static void say_step(const char *tag, const char *what, u32 hz, u32 lpm) {
  char t[160], *p;
  p = mm_put(t, tag);
  p = mm_put(p, what);
  p = mm_put(p, " ask=");
  p = dec(p, hz / 1000000u);
  p = mm_put(p, " sys=");
  p = dec(p, (u32)clk_get("sys") / 1000u);
  p = mm_put(p, " hsb=");
  p = dec(p, clock_get_hsb_freq() / 1000u);
  p = mm_put(p, " lsb=");
  p = dec(p, clock_get_lsb_freq() / 1000u);
  p = mm_put(p, " sfc=");
  p = dec(p, clock_get_sfc_freq() / 1000u);
  p = mm_put(p, " uart=");
  p = dec(p, clock_get_uart_freq() / 1000u);
  p = mm_put(p, " spi=");
  p = dec(p, clock_get_spi_freq() / 1000u);
  p = mm_put(p, " fixes=");
  p = dec(p, fixes);
  p = mm_put(p, " loops=");
  dec(p, lpm);
  A->say(t);
  say_regs(tag);
}

static u32 step(const char *what, u32 hz) {
  static char l1[11], l2[11];
  const char *text[4] = {"CLOCK TEST", l1, l2, ""};
  u32 lpm = loops_per_ms();

  say_step("clk ", what, hz, lpm);
  dec(mm_put(l1, "ASK "), hz / 1000000u);
  dec(mm_put(l2, "LOOP "), lpm);
  A->lines(text, 3);
  A->delay_us(400000);                  /* the lines out at 9600 baud before the next change */
  if (CLK_SWEEP && hz) {
    static const u32 uarts[] = {CLK_UARTS};
    for (u32 k = 0; k < sizeof uarts / sizeof uarts[0]; k++) {
      char tag[12];
      mm_put(dec(mm_put(tag, "clk u"), uarts[k]), " ");
      cable_at(uarts[k] * 1000000u, 0);
      A->delay_us(20000);               /* the host's reader over a stretch of noise */
      say_step(tag, what, hz, lpm);
      A->delay_us(100000);
    }
    cable_exit();
  }
  return lpm;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const u32 steps[] = {CLK_STEPS};
  u32 best = 0;
  (void)ram;
  (void)ram_len;
  A = api;

  step("bootloader", 0);
  clk_init_osc_ldos(3);
  clk_init_osc_cap(OSC_CAP, OSC_CAP);
  clk_voltage_init(CLOCK_MODE_ADAPTIVE, 0, PWR_LDO15, 0);
  clk_early_init(SYS_CLOCK_INPUT_PLL_BT_OSC, 24000000u, steps[0]);
  cable_exit();                         /* (clk_early_init calls no handler) */
  step("early", steps[0]);
  for (u32 k = 1; k < sizeof steps / sizeof steps[0]; k++) {
    u32 lpm;
    clk_set("sys", (int)steps[k]);
    lpm = step("set", steps[k]);
    if (lpm > best) best = lpm;
    if (api->poll()) break;
  }
  if ((u32)clk_get("sys") != CLK_HOME) {
    clk_set("sys", (int)CLK_HOME);
    step("home", CLK_HOME);
  }
  if (CLK_RESET_END) {
    char t[40];
    dec(mm_put(t, "clk end reset best="), best);
    api->say(t);
    api->delay_us(300000);
    for (;;) {}                         /* the watchdog's reset, the way mod/hang.c is ended */
  }
  return (int)best;
}
