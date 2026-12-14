/* cpuclk.c: mod/cpu_clk.h on the radio. Cycles the CPU 48 -> 96 -> 120 -> 48 MHz (then restores)
 * for CC_RUN_S seconds, and at every speed says:
 *   cc MHZ got=G loops=L bus=RETIME id=XXXX bad=N rssi=R
 * G cpu_clk_mhz() after cpu_clk_set, L a nop loop's count a ms against the image's timer (49 at
 * 48 MHz), RETIME what api->bus_retime gave (wait << 16 | us a read), id the BK4829's ID (as at
 * the start), bad how many of CC_BUS_TRIES words written to 0x38 read back wrong, R the chip's
 * RSSI (0x67 [8:0], a mean of 32) on CC_HZ (145.750 MHz: the bench's 2 m channel, a Pluto
 * carrier there in the job). A last line "cc end mhz=M loops=L" after cpu_clk_restore: the
 * image's clock back (48, 49). Build: mini_mod.py build mod/cpuclk.c --level 6.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "cpu_clk.h"

#ifndef CC_RUN_S
#define CC_RUN_S 150
#endif
#ifndef CC_HZ
#define CC_HZ 145750000u
#endif
#define CC_BUS_TRIES 300

static const mm_api_t *A;

static uint32_t cc_loops_per_ms(void) {
  uint32_t t0 = A->ticks(), n = 0;
  while (A->ticks() - t0 < 200u) {      /* 20 ms in 100 us ticks */
    for (int k = 0; k < 100; k++) __asm__ volatile("nop");
    n++;
  }
  return n / 20u;
}

static uint32_t cc_bus_bad(void) {
  uint16_t keep = A->fd_read(0x38);
  uint32_t bad = 0;
  for (uint32_t k = 0; k < CC_BUS_TRIES; k++) {
    uint16_t v = (uint16_t)(k * 40503u + 0x1234u);
    A->fd_write(0x38, v);
    bad += A->fd_read(0x38) != v;
  }
  A->fd_write(0x38, keep);
  return bad + (A->fd_read(0x38) != keep);
}

static uint32_t cc_rssi(void) {
  uint32_t s = 0;
  for (int k = 0; k < 32; k++) {
    s += A->fd_read(0x67) & 0x1FFu;
    A->delay_us(1000);
  }
  return s / 32u;
}

static int cc_step(unsigned mhz, uint16_t id0) {
  char t[160], *p;
  int got = cpu_clk_set(A, mhz);
  uint32_t rt = A->bus_retime ? A->bus_retime() : 0;
  uint32_t lpm = cc_loops_per_ms();
  uint16_t id = A->fd_read(0x00);
  uint32_t bad = cc_bus_bad(), rs = cc_rssi();
  p = mm_int(mm_put(t, "cc "), (int32_t)mhz);
  p = mm_int(mm_put(p, " got="), got);
  p = mm_int(mm_put(p, " loops="), (int32_t)lpm);
  p = mm_hex(mm_put(p, " bus="), rt, 8);
  p = mm_hex(mm_put(p, " id="), id, 4);
  p = mm_int(mm_put(p, " bad="), (int32_t)(bad + (id != id0)));
  mm_int(mm_put(p, " rssi="), (int32_t)rs);
  A->say(t);
  return got;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const unsigned steps[] = {
      48,
      96,
      120,
      48,
  };
  char t[80], *p;
  uint16_t id0;
  int rc = 0;
  (void)ram, (void)ram_len;
  A = api;
  A->tune(CC_HZ, 1);
  id0 = A->fd_read(0x00);
  p = mm_int(mm_put(t, "cc ready mhz="), (int32_t)cpu_clk_mhz());
  p = mm_int(mm_put(p, " loops="), (int32_t)cc_loops_per_ms());
  mm_hex(mm_put(p, " id="), id0, 4);
  A->say(t);
  for (uint32_t t0 = A->ms(); A->ms() - t0 < CC_RUN_S * 1000u && !rc;) {
    for (unsigned k = 0; k < sizeof steps / sizeof steps[0]; k++) {
      if (!cc_step(steps[k], id0)) rc = -1;
      if (A->poll()) rc = rc ? rc : 1;
    }
  }
  cpu_clk_restore(A);
  p = mm_int(mm_put(t, "cc end mhz="), (int32_t)cpu_clk_mhz());
  p = mm_int(mm_put(p, " loops="), (int32_t)cc_loops_per_ms());
  mm_int(mm_put(p, " rc="), rc);
  A->say(t);
  return rc;
}
