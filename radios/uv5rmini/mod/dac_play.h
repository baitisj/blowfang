/* dac_play.h: 8 kHz mono into the AC695N's audio DAC from a RAM module, the way mod/dacprobe.c
 * found works (runs mini-dacprobe-a..h, 2026-12-10/11): JieLi's audio_dac.c.o (media.a,
 * Apache-2.0, linked with mini_mod.py --jl-lib media.a:audio_dac.c.o) sets the DAC up
 * (init, sample rate, ring, start, volumes); the ring is then fed by hand, since JieLi's own
 * write, stop and close lean on an interrupt the image does not serve:
 *   - before the start the points go in from 0, +0x18 = how many, then DAC_CON bit 6;
 *   - running: +0x14 is where the next point goes, +0x18 how many are free, and writing n to
 *     +0x18 hands the hardware n new points; +0x10 is the hardware's read point.
 * Which DAC output reaches the Mini's speaker is not known yet (dacprobe's four ways), so the
 * caller says the way: 1 left, 2 right, 3 both, 4 both in opposite phase. The speaker needs the
 * cable out (the K-plug cable cuts it), the amplifier on (api->speaker) and the BK4829's own
 * audio off (REG_47 0x6042), as dacprobe plays it. A module that starts the DAC ends by the
 * watchdog's reset or puts the DAC off by hand (dacprobe's end).
 * The module defines the OS stubs audio_dac.c.o calls that it does not have already
 * (DAC_PLAY_STUBS 1: all of them; mod/fm_rx.h has the interrupt, delay and log ones).
 * SPDX-License-Identifier: MIT */
#ifndef DAC_PLAY_H
#define DAC_PLAY_H
#include "mini_mod.h"

#define DP_R(a) (*(volatile uint32_t *)(a))
#define DP_CON DP_R(0x1E2F00u)
#define DP_LEN DP_R(0x1E2F08u)
#define DP_HRP DP_R(0x1E2F10u)
#define DP_SWP DP_R(0x1E2F14u)
#define DP_FREE DP_R(0x1E2F18u)
#ifndef DP_AVOL
#define DP_AVOL 20              /* the DAC's analog volume (JieLi's scale; the knob comes after) */
#endif
#ifndef DP_DVOL
#define DP_DVOL 16384           /* digital volume: JieLi's most */
#endif

struct dp_pd {                  /* struct dac_platform_data (include_lib/.../br23/asm/dac.h) */
  void (*analog_open_cb)(void *);
  void (*analog_close_cb)(void *);
  uint32_t output : 4;
  uint32_t ldo_volt : 4;
  uint32_t ldo_isel : 4;
  uint32_t lpf_isel : 4;
  uint32_t ldo_fb_isel : 2;
  uint32_t vcmo_en : 1;
  uint32_t keep_vcmo : 1;
  uint32_t dsm_clk : 1;
  uint32_t vcm_risetime : 1;
  uint32_t zero_cross_detect : 1;
  uint32_t vdd_setting_enable : 1;
};
int audio_dac_init(void *dac, const struct dp_pd *pd);
int audio_dac_set_sample_rate(void *dac, int rate);
int audio_dac_set_buff(void *dac, int16_t *buf, int len);
int audio_dac_start(void *dac);
int audio_dac_set_analog_vol(void *dac, uint16_t vol);
int audio_dac_set_digital_vol(void *dac, uint16_t vol);

static const mm_api_t *DPA;
#ifdef DAC_PLAY_STUBS
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level, (void)tag, (void)fmt; }
void local_irq_disable(void) {}
void local_irq_enable(void) {}
void request_irq(uint8_t idx, uint8_t prio, void (*h)(void), uint8_t cpu) { (void)idx, (void)prio, (void)h, (void)cpu; }
void delay(unsigned n) {
  while (n--) __asm__ volatile("nop");
}
#endif
int os_mutex_create(void *m) { (void)m; return 0; }
int os_sem_create(void *s, int n) { (void)s, (void)n; return 0; }
int os_sem_pend(void *s, int t) { (void)s, (void)t; return 0; }
int os_sem_set(void *s, int n) { (void)s, (void)n; return 0; }
int os_sem_post(void *s) { (void)s; return 0; }
void os_time_dly(int ticks) { DPA->delay_us(10000u * (uint32_t)ticks); }   /* a tick is 10 ms */
uint16_t usr_timeout_add(void *p, void (*f)(void *), uint32_t ms, uint8_t prio) { (void)p, (void)f, (void)ms, (void)prio; return 0; }
void usr_timeout_del(uint16_t id) { (void)id; }

static uint32_t dp_hdl[96] __attribute__((aligned(4)));    /* struct audio_dac_hdl: 280 bytes */
static int16_t dp_buf[1024] __attribute__((aligned(4)));   /* the ring: 512 stereo points, 64 ms */
static uint8_t dp_running, dp_up;
static uint32_t dp_points, dp_short;   /* points handed over; points that found no room */

/* the DAC up at 8 kHz (once); the ring empty until the first dp_push */
static void dp_start(const mm_api_t *api) {
  static const struct dp_pd pd = {
      .output = 2,              /* DAC_OUTPUT_LR */
      .ldo_volt = 3,            /* DACVDD_LDO_2_70V */
      .ldo_isel = 3,
      .ldo_fb_isel = 2,
      .lpf_isel = 0x8,
  };
  DPA = api;
  if (dp_up) return;
  audio_dac_init(dp_hdl, &pd);
  audio_dac_set_sample_rate(dp_hdl, 8000);
  audio_dac_set_buff(dp_hdl, dp_buf, (int)sizeof dp_buf);
  audio_dac_start(dp_hdl);
  audio_dac_set_analog_vol(dp_hdl, DP_AVOL);
  audio_dac_set_digital_vol(dp_hdl, DP_DVOL);
  dp_up = 1;
}

/* n mono points into the ring, way 1-4 (0: silence); the points taken (the rest found no room) */
static uint32_t dp_push(const int16_t *x, uint32_t n, int way) {
  uint32_t len, at, room, i, k = 0;
  if (!dp_up) return 0;
  len = DP_LEN;
  while (k < n) {
    at = dp_running ? DP_SWP : 0u;
    room = dp_running ? DP_FREE : len - 64u;
    if (at >= len || room == 0) break;
    if (room > len - at) room = len - at;
    if (room > n - k) room = n - k;
    for (i = 0; i < room; i++) {
      int32_t v = x ? x[k + i] : 0;
      int16_t l = (int16_t)(way == 1 || way >= 3 ? v : 0);
      int16_t r = (int16_t)(way == 2 || way == 3 ? v : way == 4 ? -v : 0);
      dp_buf[2u * (at + i)] = l;
      dp_buf[2u * (at + i) + 1u] = r;
    }
    DP_FREE = room;
    __asm__ volatile("csync;");
    if (!dp_running) DP_CON |= 1u << 6, dp_running = 1;
    k += room;
  }
  dp_points += k;
  dp_short += n - k;
  return k;
}
#endif
