/* dacprobe.c: does the AC695N's own audio DAC reach the UV-5R Mini's speaker? (Jeff 2026-12-10:
 * FM ZOOM should play what it hears.) The stock firmware plays its voice prompts and its FM
 * broadcast radio through this DAC, mixed with the BK4829's receive audio before the volume knob
 * and the speaker amplifier (Open-UV5R-Mini RE notes, facts only); which DAC pin the board uses
 * is not known, so the module plays a 1 kHz tone four ways in turn and the listener says which
 * number sounded:
 *   1 LEFT   the left channel only
 *   2 RIGHT  the right channel only
 *   3 BOTH   both, in phase
 *   4 ANTI   both, in opposite phase (a differential connection hears this one loudest)
 *
 * The DAC driver is JieLi's (audio_dac.c.o from media.a, Apache-2.0, see NOTICE), linked with
 * mini_mod.py --jl-lib media.a:audio_dac.c.o: audio_dac_init, set_sample_rate (8000), set_buff,
 * start (its analog and digital set-up); the ring is then fed by hand (feed below) and the DAC
 * switched off by hand, since JieLi's own write, stop and close lean on its interrupt. Stereo
 * output (DAC_OUTPUT_LR), no trim (the factory trims live in the stock firmware's VM, which we
 * do not read), the SDK board's other settings.
 *
 * Steps, with the cable in first:
 *   - a second of the tone at once, cable in: the lines "dk ..." give the DAC's registers and
 *     how far its read pointer ran (the speaker is cut while the cable is in, so this proves the
 *     DAC runs, not that it is heard)
 *   - the screen says PULL CABLE / THEN MENU with the backlight flashing (Jeff 2026-12-09: a
 *     flashing light and a key press before every hands-on step); MENU starts the four ways,
 *     each 3 s with its number on the screen and 1 s of quiet between, again and again for
 *     DK_PLAY_S seconds or until EXIT
 *   - the speaker amplifier is on (api->speaker) with the BK4829's own audio muted (REG_47
 *     0x6042, the image's "off" value) so only the DAC is heard; both are put back after
 *   - PLUG CABLE back; the module returns when MENU is pressed again or after DK_END_S
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
typedef int16_t s16;

#ifndef DK_RATE
#define DK_RATE 8000
#endif
#ifndef DK_PLAY_S
#define DK_PLAY_S 180u          /* the four ways, again and again, this long at most */
#endif
#ifndef DK_WAIT_MS
#define DK_WAIT_MS 1200000u     /* 20 minutes for MENU */
#endif
#ifndef DK_END_S
#define DK_END_S 300u           /* PLUG CABLE: this long for MENU, then it returns anyway */
#endif
#ifndef DK_AVOL
#define DK_AVOL 20              /* the DAC's analog volume (JieLi's scale; the knob comes after) */
#endif
#ifndef DK_DVOL
#define DK_DVOL 16384           /* digital volume: JieLi's most */
#endif
#ifndef DK_AMP
#define DK_AMP 12000            /* the tone's peak, of 32767 */
#endif

static const mm_api_t *A;
#define R32(a) (*(volatile u32 *)(a))
#define PB_BASE 0x1E5040u
#define BL (1u << 7)            /* the backlight, PB7 */

/* ---- JieLi's DAC driver (include_lib/media/media_develop/media/cpu/br23/asm/dac.h) ---- */
struct dk_pd {                  /* struct dac_platform_data */
  void (*analog_open_cb)(void *);
  void (*analog_close_cb)(void *);
  u32 output : 4;
  u32 ldo_volt : 4;
  u32 ldo_isel : 4;
  u32 lpf_isel : 4;
  u32 ldo_fb_isel : 2;
  u32 vcmo_en : 1;
  u32 keep_vcmo : 1;
  u32 dsm_clk : 1;
  u32 vcm_risetime : 1;
  u32 zero_cross_detect : 1;
  u32 vdd_setting_enable : 1;
};
#define DAC_OUTPUT_LR 2
#define DACVDD_LDO_2_70V 3
int audio_dac_init(void *dac, const struct dk_pd *pd);
int audio_dac_set_sample_rate(void *dac, int rate);
int audio_dac_set_buff(void *dac, s16 *buf, int len);
int audio_dac_start(void *dac);
int audio_dac_set_analog_vol(void *dac, u16 vol);
int audio_dac_set_digital_vol(void *dac, u16 vol);

/* what that code calls back: nothing of an OS here */
void log_print(int level, const char *tag, const char *fmt, ...);
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level, (void)tag, (void)fmt; }
void local_irq_disable(void);
void local_irq_disable(void) {}
void local_irq_enable(void);
void local_irq_enable(void) {}
void request_irq(u8 idx, u8 prio, void (*h)(void), u8 cpu);
void request_irq(u8 idx, u8 prio, void (*h)(void), u8 cpu) { (void)idx, (void)prio, (void)h, (void)cpu; }
int os_mutex_create(void *m);
int os_mutex_create(void *m) { (void)m; return 0; }
int os_sem_create(void *s, int n);
int os_sem_create(void *s, int n) { (void)s, (void)n; return 0; }
int os_sem_pend(void *s, int t);
int os_sem_pend(void *s, int t) { (void)s, (void)t; return 0; }
int os_sem_set(void *s, int n);
int os_sem_set(void *s, int n) { (void)s, (void)n; return 0; }
int os_sem_post(void *s);
int os_sem_post(void *s) { (void)s; return 0; }
void os_time_dly(int ticks);    /* a tick is 10 ms */
void os_time_dly(int ticks) { A->delay_us(10000u * (u32)ticks); }
void delay(unsigned n);
void delay(unsigned n) {
  while (n--) __asm__ volatile("nop");
}
u16 usr_timeout_add(void *p, void (*f)(void *), u32 ms, u8 prio);
u16 usr_timeout_add(void *p, void (*f)(void *), u32 ms, u8 prio) { (void)p, (void)f, (void)ms, (void)prio; return 0; }
void usr_timeout_del(u16 id);
void usr_timeout_del(u16 id) { (void)id; }

static u32 dac_hdl[96] __attribute__((aligned(4)));    /* struct audio_dac_hdl: 280 bytes cleared by init */
static s16 dac_buf[1024] __attribute__((aligned(4)));  /* the ring: 512 stereo points, 64 ms */
static const struct dk_pd dac_pd = {
    .output = DAC_OUTPUT_LR,
    .ldo_volt = DACVDD_LDO_2_70V,
    .ldo_isel = 3,
    .ldo_fb_isel = 2,
    .lpf_isel = 0x8,
};

/* ---- lines and the screen ---- */
static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}
static char *hex(char *p, u32 v, int n) {
  while (n--) *p++ = "0123456789abcdef"[(v >> (4 * n)) & 15u];
  *p = 0;
  return p;
}
static char *dec(char *p, int32_t v) {
  char t[12];
  int n = 0;
  u32 u = v < 0 ? (u32)-v : (u32)v;
  if (v < 0) *p++ = '-';
  do t[n++] = (char)('0' + u % 10u), u /= 10u;
  while (u);
  while (n) *p++ = t[--n];
  *p = 0;
  return p;
}
static void regs(const char *what) {
  char t[160], *p = put(put(t, "dk "), what);
  u32 a;
  for (a = 0x1E2F00u; a <= 0x1E2F30u; a += 4u) p = hex(put(p, " "), R32(a), 8);
  A->say(t);
  p = put(put(t, "dk "), what);
  p = put(p, " ana");
  for (a = 0x1E19C0u; a <= 0x1E19DCu; a += 4u) p = hex(put(p, " "), R32(a), 8);
  A->say(t);
}
static void show(const char *a, const char *b) {
  const char *l[4] = {"DAC SPEAKER", a, b, ""};
  A->lines(l, 3);
}

/* MENU pressed and let go (1), or the time ran out or the cable said stop (0); the backlight
 * flashes meanwhile and is left as found */
static int menu(u32 wait_ms) {
  u32 t0 = A->ms(), bl = R32(PB_BASE) & BL, n = 0;
  int down = 0, rc = 0;
  while (A->ms() - t0 < wait_ms) {
    u32 k = A->keys() & 0xFFu;
    if (k == MM_KEY_MENU) down = 1;
    else if (down && k == MM_KEY_NONE) {
      rc = 1;
      break;
    }
    if (A->poll()) break;
    if (++n % 15u == 0) R32(PB_BASE) ^= BL;
    A->delay_us(20000);
  }
  R32(PB_BASE) = (R32(PB_BASE) & ~BL) | bl;
  return rc;
}

/* ---- the tone: 1 kHz at 8 kHz is 8 points ---- */
static const s16 sine8[8] = {0, 23170, 32767, 23170, 0, -23170, -32767, -23170};
static u32 ph;

/* The ring, fed by hand. JieLi's get_write_ptr / update_write_ptr start the ring with its
 * interrupt on (DAC_CON bit 5) and the image has no handler for IRQ 12: the module hung there
 * (run mini-dacprobe-a, 2026-12-11). What those functions do, without the interrupt: once
 * running, +0x14 is where the next point goes, +0x18 how many points are free, and writing n to
 * +0x18 hands the hardware n new points; +0x10 is the hardware's read point. Before the start
 * the points go in from 0, +0x18 = how many, then DAC_CON bit 6 (clear pending). */
#define DAC_CON R32(0x1E2F00u)
#define DAC_LEN R32(0x1E2F08u)
#define DAC_HRP R32(0x1E2F10u)
#define DAC_SWP R32(0x1E2F14u)
#define DAC_FREE R32(0x1E2F18u)
static u8 running;
static u32 ana_was[8], pll_was;
#ifndef DK_IRQ_OFF
#define DK_IRQ_OFF 0            /* 1: IRQ 12's enable cleared while the module runs */
#endif
#ifndef DK_PLL_TEST
#define DK_PLL_TEST 0           /* 1: PLL_CON1 bit 30 alone first, with lines around it */
#endif
#ifndef DK_TRACE
#define DK_TRACE 0              /* 1: a line at each step of the first feeds (hunting a hang) */
#endif
static u32 traced;
static void tr(const char *what) {
  char t[100], *p;
  if (!DK_TRACE || traced > 6u) return;
  p = put(put(t, "dk tr "), what);
  p = hex(put(p, " con "), DAC_CON, 8);
  p = hex(put(p, " hrp "), DAC_HRP, 4);
  p = hex(put(p, " swp "), DAC_SWP, 4);
  hex(put(p, " free "), DAC_FREE, 4);
  A->say(t);
}

/* fills what the ring has room for: way 0 quiet, 1 left, 2 right, 3 both, 4 opposite; the
 * points written */
static u32 feed(int way) {
  u32 len = DAC_LEN, at = running ? DAC_SWP : 0u, n = running ? DAC_FREE : len - 64u, i;
  if (at >= len) return 0;
  if (n > len - at) n = len - at;
  if (n < 8u) return 0;
  n &= ~7u;
  tr("feed");
  for (i = 0; i < n; i++) {
    int32_t v = (int32_t)sine8[ph++ & 7u] * DK_AMP / 32767;
    s16 l = way == 1 || way >= 3 ? (s16)v : 0, r = way == 2 || way == 3 ? (s16)v : way == 4 ? (s16)-v : 0;
    dac_buf[2u * (at + i)] = l;
    dac_buf[2u * (at + i) + 1u] = r;
  }
  tr("filled");
  DAC_FREE = n;
  tr("free set");
  __asm__ volatile("csync;");
  if (!running) {
    DAC_CON |= 1u << 6;
    running = 1;
    tr("started");
  }
  traced++;
  return n;
}

/* plays `way` for ms, feeding every 4 ms; the points written, or -1 for EXIT / stop */
static int32_t play(int way, u32 ms) {
  u32 t0 = A->ms();
  int32_t n = 0;
  while (A->ms() - t0 < ms) {
    n += (int32_t)feed(way);
    if (DK_TRACE && traced <= 6u) tr("fed");
    if ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll()) return -1;
    A->delay_us(4000);
  }
  return n;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const name[5] = {"", "1 LEFT", "2 RIGHT", "3 BOTH", "4 ANTI"};
  char t[80], *p;
  u32 r47 = api->fd_read(0x47), hrp0, t0;
  int32_t n;
  int way, stop = 0;
  (void)ram, (void)ram_len;
  A = api;
  {                       /* the CPU's interrupt gates and IRQ 12's (audio) priority nibble */
    u32 ic, ip = R32(0x10F100u + 4u * (12u / 8u));
    __asm__ volatile("%0 = icfg" : "=r"(ic));
    p = hex(put(t, "dk irq icfg "), ic, 8);
    p = hex(put(p, " ip12 "), (ip >> (4u * (12u % 8u))) & 15u, 1);
    p = hex(put(p, " ipmask "), R32(0x10F1A8u), 8);
    hex(put(p, " isr12 "), R32(0x2BF00u + 4u * 12u), 8);
    api->say(t);
#if DK_IRQ_OFF
    R32(0x10F100u + 4u * (12u / 8u)) = ip & ~(15u << (4u * (12u % 8u)));
    api->say("dk irq 12 off");
#endif
  }
  regs("was");
  {
    u32 i;
    for (i = 0; i < 8u; i++) ana_was[i] = R32(0x1E19C0u + 4u * i);
    pll_was = R32(0x1E0044u);
  }
#if DK_PLL_TEST
  {                       /* audio_dac_init sets PLL_CON1 bit 30: alone, does that stop the cable? */
    u32 pll = R32(0x1E0044u);
    p = hex(put(t, "dk pll was "), pll, 8);
    api->say(t);
    R32(0x1E0044u) = pll | 1u << 30;
    api->delay_us(100000);
    p = hex(put(t, "dk pll set "), R32(0x1E0044u), 8);
    api->say(t);
    api->delay_us(300000);
    api->say("dk pll still alive");
  }
#endif
  audio_dac_init(dac_hdl, &dac_pd);
  if (DK_TRACE) api->delay_us(300000), api->say("dk tr init");
  audio_dac_set_sample_rate(dac_hdl, DK_RATE);
  audio_dac_set_buff(dac_hdl, dac_buf, (int)sizeof dac_buf);
  if (DK_TRACE) regs("tr set");
  audio_dac_start(dac_hdl);
  if (DK_TRACE) {         /* alive after the start? a short line every 50 ms for a second */
    u32 i;
    for (i = 0; i < 20u; i++) {
      p = dec(put(t, "dk tr alive "), (int32_t)i);
      p = hex(put(p, " con "), R32(0x1E2F00u), 8);
      hex(put(p, " hrp "), R32(0x1E2F10u), 4);
      api->say(t);
      api->delay_us(50000);
    }
  }
  audio_dac_set_analog_vol(dac_hdl, DK_AVOL);
  if (DK_TRACE) api->say("dk tr avol");
  audio_dac_set_digital_vol(dac_hdl, DK_DVOL);
  regs("run");
  /* a second at once, cable in: does the DAC take the points? (its read pointer, +0x10) */
  if (DK_TRACE) api->say("dk tr play");
  hrp0 = R32(0x1E2F10u);
  t0 = api->ms();
  n = play(3, 1000);
  p = dec(put(t, "dk cable-in 1 s: points "), n);
  p = dec(put(p, " ms "), (int32_t)(api->ms() - t0));
  p = hex(put(p, " ptr "), hrp0, 4);
  hex(put(p, " -> "), R32(0x1E2F10u), 4);
  api->say(t);
  regs("now");
  play(0, 200);

  show("PULL CABLE", "THEN MENU");
  api->say("dk armed: pull the cable, then MENU");
  if (!menu(DK_WAIT_MS)) {
    api->say("dk no MENU");
    stop = 1;
  }
  if (!stop) {
    api->speaker(1);
    api->fd_write(0x47, 0x6042);  /* the BK4829's own audio off, the amplifier on */
    t0 = api->ms();
    while (!stop && api->ms() - t0 < 1000u * DK_PLAY_S) {
      for (way = 1; way <= 4 && !stop; way++) {
        show(name[way], "EXIT ENDS");
        if (play(way, 3000) < 0 || play(0, 1000) < 0) stop = 1;
      }
    }
    api->fd_write(0x47, r47);
    api->speaker(0);
  }
  /* JieLi's stop and close wait on its interrupt's semaphores and hung here (run
   * mini-dacprobe-g): the DAC off by hand, its analog side and the PLL bit as they were */
  DAC_CON = 0;
  {
    u32 i;
    for (i = 0; i < 8u; i++) R32(0x1E19C0u + 4u * i) = ana_was[i];
  }
  R32(0x1E0044u) = (R32(0x1E0044u) & ~(1u << 30)) | (pll_was & 1u << 30);
  regs("end");
  show("PLUG CABLE", "THEN MENU");
  menu(1000u * DK_END_S);
  api->say("dk done");
  return 0;
}
