/* cpu_clk.h: the Mini's CPU at 48, 96 or 120 MHz for one module, and back. Any module (SURF,
 * FSTV, ...) asks for a speed, reads back what it runs at, and puts the image's clock back
 * before it returns. The image itself boots and stays at 48 MHz.
 *
 *   int cpu_clk_set(const mm_api_t *api, unsigned mhz)   48, 96 or 120: the MHz now, or 0 (refused:
 *                                                         another speed, or registers not as known)
 *   unsigned cpu_clk_mhz(void)                            the CPU's MHz from the clock registers
 *                                                         (0: a set-up this header doesn't know)
 *   void cpu_clk_restore(const mm_api_t *api)             the clock as it was before the first set
 *
 * How: the system PLL already runs (480 MHz, with a 192 MHz output), and CLK_CON2 (0x1E0014)
 * picks the CPU's clock from it; SYS_DIV (0x1E0008) keeps the slow bus (lsb) at 40-48 MHz,
 * which the 2.4 GHz radio needs. This is FSTV round 4b's VID_CLKD 4/6 (runs
 * mini-13cm-vid-r5b..r5l, 12-14): the 13 cm receiver keeps working at 96 and 120 MHz, the
 * cable and the timers (T2, the image's ms) don't change. JieLi's clk_early_init (mod/hs_clk.h,
 * the headset modules) also reaches 96/120 MHz, but it deafens the 13 cm receiver until a reset.
 *
 *   48 MHz   CLK_CON2 [5:0] 0x20 (192 MHz / 4), SYS_DIV lsb /1   (the image's boot state)
 *   96 MHz   CLK_CON2 [5:0] 0x10 (192 MHz / 2), SYS_DIV lsb /2 = 48 MHz
 *   120 MHz  CLK_CON2 [5:0] 0x23 (480 MHz / 4), SYS_DIV lsb /3 = 40 MHz
 *
 * After every change (and the restore) the image times the BK4829's bus again
 * (api->bus_retime, level 6 on), so fd_read and fd_write keep their margins. A module that
 * ends by the watchdog leaves the clock to the reset (the image boots at 48 MHz).
 * SPDX-License-Identifier: MIT */
#ifndef CPU_CLK_H
#define CPU_CLK_H
#include <stdint.h>

#include "mini_mod.h"

#define CPU_CLK_CON0 (*(volatile uint32_t *)0x1E000Cu)   /* [8:6] the CPU's source: 7 = PLL_SYS */
#define CPU_CLK_DIV (*(volatile uint32_t *)0x1E0008u)    /* SYS_DIV: [10:8] lsb, [14:12] sfc */
#define CPU_CLK_CON2 (*(volatile uint32_t *)0x1E0014u)   /* [1:0] PLL output, [5:2] divider */
#define CPU_CLK_PLL1 (*(volatile uint32_t *)0x1E0044u)

static uint32_t cpu_clk_con0, cpu_clk_div0, cpu_clk_con20;
static uint8_t cpu_clk_saved;

/* the CPU's MHz from CLK_CON2: PLL output [1:0] (0: 192 MHz, 3: 480 MHz) over the divider
   [5:2] (1, 2, 4, 8 times 1, 3, 5, 7) */
static unsigned cpu_clk_mhz(void) {
  static const uint8_t d0[4] = {1, 2, 4, 8}, d1[4] = {1, 3, 5, 7};
  uint32_t c2 = CPU_CLK_CON2, src, idx = (c2 >> 2) & 15u;
  if (((CPU_CLK_CON0 >> 6) & 7u) != 7u) return 0;
  src = (c2 & 3u) == 0u ? 192u : (c2 & 3u) == 3u ? 480u : 0u;
  return (unsigned)(src / ((uint32_t)d0[idx >> 2] * d1[idx & 3u]));
}

static void cpu_clk_retime(const mm_api_t *api) {
  if (api && api->level >= 6 && api->bus_retime) api->bus_retime();
}

/* the switch itself, with the CPU on the slow fallback source while CON2 and SYS_DIV change
   (as JieLi's clock code: the slow buses first, so nothing runs over) */
static void cpu_clk_write(uint32_t c2, uint32_t dv, uint32_t sel) {
  uint32_t c0 = CPU_CLK_CON0;
  CPU_CLK_CON0 = c0 & ~0xCu;
  CPU_CLK_CON0 = (CPU_CLK_CON0 & ~0x1C0u) | 0x100u;
  CPU_CLK_DIV = dv;
  CPU_CLK_CON2 = c2;
  CPU_CLK_PLL1 |= 0x1F000000u;          /* PLL outputs enabled, as __hw_pll_all_oe */
  CPU_CLK_CON0 = (CPU_CLK_CON0 & ~0x1CCu) | (sel & 0x1CCu);
}

static int cpu_clk_set(const mm_api_t *api, unsigned mhz) {
  uint32_t c2, dv;
  if (!cpu_clk_saved) {                 /* the image's own clock, as only the image set it */
    cpu_clk_con0 = CPU_CLK_CON0, cpu_clk_div0 = CPU_CLK_DIV, cpu_clk_con20 = CPU_CLK_CON2;
    if (((cpu_clk_con0 >> 6) & 7u) != 7u || (cpu_clk_con20 & 0x3Fu) != 0x20u || (cpu_clk_div0 & 0x7700u))
      return 0;                         /* not the boot clock this was measured from */
    cpu_clk_saved = 1;
  }
  c2 = cpu_clk_con20 & ~0x3Fu;
  dv = cpu_clk_div0 & ~0x77FFu;
  if (mhz == 48u) c2 = cpu_clk_con20, dv = cpu_clk_div0;
  else if (mhz == 96u) c2 |= (4u << 2) | 0u, dv |= 1u << 8;
  else if (mhz == 120u) c2 |= (8u << 2) | 3u, dv |= 2u << 8;
  else return 0;
  cpu_clk_write(c2, dv, (cpu_clk_con0 & 0xCu) | 0x1C0u);
  cpu_clk_retime(api);
  return (int)cpu_clk_mhz();
}

static void cpu_clk_restore(const mm_api_t *api) {
  if (!cpu_clk_saved) return;
  cpu_clk_write(cpu_clk_con20, cpu_clk_div0, cpu_clk_con0);
  cpu_clk_retime(api);
}
#endif
