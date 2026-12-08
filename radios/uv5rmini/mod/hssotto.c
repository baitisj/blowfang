/* hssotto.c: the headset's voice into sotto, out on the air (docs/uv5rmini-headset.md, step 4).
 * Image 8 (module level 5). The headset host is mod/hshost.c, built in (HS_APP); this adds:
 *
 *   - the CPU at 96 MHz while Bluetooth runs (JieLi's clock code, as mod/clk.c; set before
 *     bt_run, put back to 48 MHz after it), with a check of the BK4829's bus at the new clock
 *     first (its ID, then register 0x38 written and read back HS_BUS_TRIES times and restored):
 *     the image times that bus once at boot, at 48 MHz. If the check fails, the clock goes back
 *     to 48 MHz around every over instead;
 *   - each talk (the headset's button, AT+BVRA, or the radio's PTT) coded by the slim sotto 1200
 *     encoder as it comes in: a superframe (6 bytes) every 40 ms, up to HS_TALK_S seconds;
 *   - when the talk ends, the superframes go out as link packets (mod/link.h: plain FSK at
 *     2400 baud on 440.850, each packet twice, AG7EW in Morse at the end of every over, the
 *     image's transmit gate), six superframes a packet, up to five packets an over.
 *
 * A packet's data (ML_MAX = 40 bytes): 'S', the first superframe's number (2 bytes, low first,
 * counted from the talk's start), the count (1..6), then the superframes.
 *
 * Lines on the cable, beside hshost's:
 *   hs clk sys=KHZ loops=N bus=ok|bad id=XXXX tries=N bad=N    after the clock change
 *   hs sotto talk=N sf=N slim=MEAN/MAX us full=N    when a talk ends (the encoder's time, 10 ms block)
 *   hs air seq=N first=N n=N HEX                    each packet as it is handed to the link
 *   hs over r=N pkts=N bat=IDLE/KEYED               each over (r 0 sent, -2 busy channel, -3 refused)
 *   hs sotto end overs=N pkts=N left=N
 * Builds: -D HS_PA=N the image's power step (default 0); -D HS_TALK_S (default 20);
 * -D HS_CLK_MHZ (default 96; 48 leaves the clock alone); -D HS_RESET_END=1 ends by the watchdog's
 * reset, as mod/clk.c does, so the image comes back at the bootloader's clocks whatever happened;
 * -D HS_TALKS=N ends the module once N talks have gone out (a bench run: 1).
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#include "hshost.c"
#define LINK_TXGAIN 0x00C0u             /* 3 kHz at 2400 baud (the gears' gain; docs/uv5rmini-characteristics.md) */
#include "link.h"
#include "slim_mini.h"
#include "slim_small.h"
#include "../../../c/fixed/sotto_fx_slim.c"
#include "../../../c/fixed/fx_tables.c"

#ifndef HS_PA
#define HS_PA 0
#endif
#ifndef HS_TALK_S
#define HS_TALK_S 20
#endif
#ifndef HS_CLK_MHZ
#define HS_CLK_MHZ 96
#endif
#ifndef HS_TALKS                        /* N: the module ends once N talks have gone out (0: at HS_SECONDS) */
#define HS_TALKS 0
#endif
#ifndef HS_RESET_END                    /* 1: end by the watchdog's reset (as mod/clk.c), so the image */
#define HS_RESET_END 0                  /* always comes back at the bootloader's clocks: a sure way back */
#endif
#define HS_BUS_TRIES 300
#define HS_Q_SF (HS_TALK_S * 25)        /* 25 superframes a second */
#define HS_PKT_SF 6                     /* 6 x 6 + 4 = ML_MAX */
#define HS_AIR_TAG 'S'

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

/* ---- the app ---- */
static slim_enc_t *enc;
static link_t lk;
static link_tx_t tx;
static uint8_t q[HS_Q_SF * SLIM_BYTES];
static uint32_t q_n, q_sent;            /* superframes of this talk; handed to the link */
static int16_t blk[80];
static uint32_t blk_n, talking, n_full, slim_sum, slim_max, slim_blocks, n_talks;
static uint32_t n_overs, n_pkts, seq;
static int clk_up, bus_ok, armed;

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

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  char t[120], *p;
  uint16_t id48 = A->fd_read(0x00);
  if (slim_enc_bytes() > ram_len) { hs_say("hs sotto no ram"); return -1; }
  enc = (slim_enc_t *)(void *)ram;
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
  if (!bus_ok) hs_clk(48000000u);                  /* 96 only while no over is on */
  return 0;
}

static void q_put(const uint8_t *sf) {
  if (q_n >= HS_Q_SF) { n_full++; return; }
  memcpy(q + q_n * SLIM_BYTES, sf, SLIM_BYTES);
  q_n++;
}

static void hs_app_pcm(const int16_t *x, int n) {
  int k;
  if (!talking) return;
  for (k = 0; k < n; k++) {
    blk[blk_n++] = x[k];
    if (blk_n == 80) {
      uint8_t sf[SLIM_BYTES];
      uint32_t t0 = A->ticks(), dt;
      blk_n = 0;
      if (slim_encode10(enc, blk, sf)) q_put(sf);
      dt = A->ticks() - t0;
      slim_sum += dt;
      slim_blocks++;
      if (dt > slim_max) slim_max = dt;
    }
  }
}

/* a talk is the voice link's time up (whoever opened it: the headset's button, the radio's PTT,
 * the headset itself) */
static void talk_start(void) {
  slim_enc_init(enc);
  talking = 1;
  blk_n = q_n = q_sent = 0;
  n_full = slim_sum = slim_max = slim_blocks = 0;
  n_talks++;
}

static void talk_end(void) {
  char t[96], *p;
  uint8_t sf[SLIM_BYTES];
  talking = 0;
  while (slim_flush(enc, sf)) q_put(sf);
  p = mm_int(mm_put(t, "hs sotto talk="), (int32_t)n_talks);
  p = mm_int(mm_put(p, " sf="), (int32_t)q_n);
  p = mm_put(p, " slim=");
  p = mm_int(p, (int32_t)(slim_sum * 100u / (slim_blocks ? slim_blocks : 1u)));
  *p++ = '/';
  p = mm_int(p, (int32_t)(slim_max * 100u));
  p = mm_int(mm_put(p, " us full="), (int32_t)n_full);
  hs_say(t);
}

static void hs_app_event(int e) { (void)e; }

/* the next packet of what is waiting, as link packet number pseq: its data in d, its length back */
static int next_packet(uint8_t *d, uint32_t pseq) {
  uint32_t n = q_n - q_sent, k;
  char t[120], *p;
  if (!n) return 0;
  if (n > HS_PKT_SF) n = HS_PKT_SF;
  d[0] = HS_AIR_TAG;
  d[1] = (uint8_t)q_sent;
  d[2] = (uint8_t)(q_sent >> 8);
  d[3] = (uint8_t)n;
  memcpy(d + 4, q + q_sent * SLIM_BYTES, n * SLIM_BYTES);
  p = mm_int(mm_put(t, "hs air seq="), (int32_t)(pseq & 0xFFu));
  p = mm_int(mm_put(p, " first="), (int32_t)q_sent);
  p = mm_put(mm_int(mm_put(p, " n="), (int32_t)n), " ");
  for (k = 0; k < n * SLIM_BYTES; k++) p = mm_hex(p, d[4 + k], 2);
  hs_say(t);
  q_sent += n;
  return 4 + (int)(n * SLIM_BYTES);
}

static int hs_app_poll(uint32_t ms) {
  uint8_t d[ML_MAX];
  int n, voice = hag_state() == HAG_TALK;
  (void)ms;
  if (voice && !talking && tx.st == LT_IDLE && q_sent >= q_n) talk_start();
  else if (!voice && talking) talk_end();          /* (a talk that opens during an over waits for it) */
  if (tx.st != LT_IDLE) {                          /* an over is on */
    if (q_sent < q_n && tx.st < LT_ID_LEAD && !tx.has_next && tx.pkts < tx.many) {
      n = next_packet(d, ++seq);                   /* the next packet behind the one going out */
      link_tx_add(&tx, ML_DATA, (int)(seq & 0xFFu), d, n);
    }
    if (link_tx_step(A, &lk, &tx)) return 1;
    {
      char t[80], *p;
      p = mm_int(mm_put(t, "hs over r="), tx.r);
      p = mm_int(mm_put(p, " pkts="), tx.pkts);
      link_tx_bat(p, tx.bat_idle, tx.bat_tx);
      hs_say(t);
    }
    n_overs++;
    n_pkts += (uint32_t)tx.pkts;
    if (!bus_ok && clk_up) hs_clk(HS_CLK_MHZ * 1000000u);
    if (tx.r < 0) q_sent = q_n;                    /* refused or a busy channel: the rest is dropped */
    if (q_sent >= q_n && HS_TALKS > 0 && n_talks >= HS_TALKS) {
      hs_say("hs sotto talks done");
      hag_close();
      B->end(0);
    }
    return q_sent < q_n;
  }
  if (talking || q_sent >= q_n) return 0;
  if (!bus_ok && clk_up) hs_clk(48000000u);
  if (!armed) { link_arm(A, &lk); armed = 1; }     /* (the clear-channel check listens) */
  n = next_packet(d, ++seq);
  link_tx_begin(A, &tx, ML_DATA, (int)(seq & 0xFFu), d, n, HS_PA);
  link_tx_many(&tx);
  return 1;
}

static void hs_app_end(void) {
  char t[80], *p;
  if (tx.st != LT_IDLE) link_tx_end(A, &lk, &tx, -4);
  if (armed) link_off(A, &lk);
  if (clk_up) clk_set("sys", 48000000);
  p = mm_int(mm_put(t, "hs sotto end overs="), (int32_t)n_overs);
  p = mm_int(mm_put(p, " pkts="), (int32_t)n_pkts);
  mm_int(mm_put(p, " left="), (int32_t)(q_n - q_sent));
  hs_say(t);
  if (HS_RESET_END && clk_up) {
    hs_say("hs end reset");
    A->delay_us(300000);                           /* the lines out at 9600 baud first */
    for (;;) {}                                    /* no more feeding: the watchdog resets (mod/hang.c) */
  }
}
