/* hsssb.c: the headset's voice as live SSB. Image 11 on (REG_36 while keyed; module level 5). The
 * headset host is mod/hshost.c, built in (HS_APP), at 96 MHz (mod/hs_clk.h); this adds:
 *
 *   - a talk (the headset's button, AT+BVRA, or the radio's PTT) keys the transmitter at its first
 *     voice and goes out as upper sideband while it is spoken, about 0.4 s behind the voice; its
 *     end carries AG7EW as CW inside the SSB; a talk past ~6.9 s goes on in another over (the
 *     image's 10 s a key-up), its voice waiting in the ring meanwhile;
 *   - the voice link's 8 kHz samples, 64 at a time, become 64 writes (mod/ssblive_core.h, its
 *     FFTs on the chip's FFT block) in the loop, whenever Bluetooth hands some over;
 *   - timer 3's interrupt, 8,000 a second, sends them on time over the
 *     module's own bus (mod/ssbtalk_core.h, mod/bus_fast.h).
 *
 * THE INTERRUPT AND THE IMAGE SHARE THE BK4829'S BUS: it is on only between st_begin and ST_DONE,
 * and nothing in between calls the image's fd_*, tx_* or tune. The image's own time limit would,
 * at HS_OVER_MS; the interrupt has stopped by itself (ST_CAP) before that. It comes
 * before the controller's own interrupts (HS_IRQ_PRIO) and holds them off 16 us at a time.
 *
 * Lines on the cable, beside hshost's and hs_clk.h's:
 *   hs ssb start fft=1 err=E bus=1 us10=N pa=N bat=MV    before Bluetooth: the FFT block against the
 *                                software one, the fast bus's check, a write's tenths of a us
 *   hs ssb no WHY                the check failed, or timer 3 is not free: the module ends
 *   hs over n=N rc=N voice=MS late=N dry=N low=MS lost=N id=N blk=US isr=N held=N/US max=US
 *                                each over, once the air is free again: rc tx_on's answer, late
 *                                and dry slots, the least that waited in the ring, samples that
 *                                found no room, a block's mean time, the interrupt's count, how
 *                                many ran over 20 us after their time, the latest, the longest gap
 *   hs ssb end talks=N overs=N
 * Builds: -D HS_HZ (440850000), -D HS_PA (120: the bias the envelope's table is measured at),
 * -D HS_FAST (3: the bus's wait), -D HS_ITERS (0: APC passes), -D HS_DRIVE (16, eighths),
 * -D HS_TALKS=N ends the module after N talks (a bench run), -D HS_RESET_END=1 as mod/hssotto.c.
 * -D HS_CLIP: a clip built in (mod/fmssb_seq_alt.h) in the voice's place, for the
 * bench; then three times more with no voice link.
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#define HS_TITLE "HEADSET SSB"
#include "hshost.c"
#include "hs_clk.h"
#include "bus_fast.h"
#include "hw_fft.h"

#ifndef HS_HZ
#define HS_HZ 440850000u
#endif
#ifndef HS_PA
#define HS_PA 120u
#endif
#ifndef HS_FAST
#define HS_FAST 3u
#endif
#ifndef HS_ITERS
#define HS_ITERS 0u
#endif
#ifndef HS_DRIVE
#define HS_DRIVE 16u
#endif
#ifndef HS_IRQ_PRIO
#define HS_IRQ_PRIO 5u                  /* 1 to 7. At 1 the controller held one write in 27 off, up to 113 us;
                                           at 5 none, and the voice link lost nothing (runs -c, -d) */
#endif
#ifndef HS_TALKS
#define HS_TALKS 0
#endif
#ifndef HS_RESET_END
#define HS_RESET_END 0
#endif
#define HS_OVER_MS 9900u                /* ST_CAP and the modulator's start fit inside it */
_Static_assert(HS_HZ >= 430000000u && HS_HZ <= 450000000u, "70 cm, where the bench may send");
_Static_assert(HS_PA <= 120u, "the envelope's table is measured at bias 120");

static int sx_fft_bad;                  /* the block did not answer: the software from then on */
static void sx_fft(int32_t *x);
#define SL_YIELD() ((void)0)
#define SL_FFT(x) sx_fft(x)
#include "ssblive_core.h"
#define ST_WRITE(reg, v) bf_write((reg), (v), HS_FAST)
#include "ssbtalk_core.h"

static void sx_fft(int32_t *x) {
  if (!sx_fft_bad && hwfft_run(hwfft_config(SL_N, 7u, 1, 0, 0), x, x) == 0) return;
  sx_fft_bad = 1;                       /* (this block's points may be spoilt: 8 ms) */
  sl_fft_sw(x);
}

/* ---- timer 3 and its interrupt ---- */
#define SX_T3_CON (*(volatile uint32_t *)0x1E0700u)
#define SX_T3_CNT (*(volatile uint32_t *)0x1E0704u)
#define SX_T3_PRD (*(volatile uint32_t *)0x1E0708u)
#define SX_T2_CNT (*(volatile uint32_t *)0x1E0604u)   /* the image's clock (crystal / 512), only read */
#define SX_ISR_BASE ((volatile uint32_t *)0x2BF00u)
#define SX_IP_REG (*(volatile uint32_t *)0x10F100u)   /* interrupts 0 to 7, a nibble each */
#define SX_IRQ_IDX 7u
#define SX_IRQ_SH (SX_IRQ_IDX * 4u)

static sl_state sx __attribute__((aligned(8)));
static st_t st;
static volatile uint32_t sx_on, sx_isrs, sx_gap, sx_gave_up, sx_held, sx_held_max;
static uint32_t sx_ahead;               /* timer 2's time not yet used by slots, 1/64 counts; a slot is 375 */
static uint16_t sx_last;

/* the slots whose time has come: one an interrupt, also when the controller's own interrupts
   held it off (the next then follows at once: run mini-hsssb-b); more only once two or more
   have been lost for good. sx_ahead starts a count ahead, for timer 2's steps */
static inline void sx_tick(void) {
  uint16_t c = (uint16_t)SX_T2_CNT;
  uint32_t d = (uint16_t)(c - sx_last), due;
  sx_last = c;
  if (d > sx_gap) sx_gap = d;
  sx_ahead += d * 64u;
  if (sx_ahead < 375u) return;
  due = sx_ahead >= 3u * 375u ? sx_ahead / 375u - 1u : 1u;
  sx_ahead -= due * 375u;
  st_slot(&st, due);
}

static void sx_irq_off(void) {
  SX_IP_REG &= ~(15u << SX_IRQ_SH);
  __asm__ volatile("csync" ::: "memory");
  SX_T3_CON = 1u << 14;                 /* stopped, nothing pending */
  sx_on = 0;
}

__attribute__((interrupt(""))) static void sx_isr(void) {
  SX_T3_CON |= 1u << 14;                /* the pending bit cleared */
  {
    uint32_t c = SX_T3_CNT;             /* how long after its time, 24 a us */
    if (c > 480u) sx_held++;
    if (c > sx_held_max) sx_held_max = c;
  }
  sx_isrs++;
  if (sx_isrs > ST_CAP + ST_CAP / 8u) { /* a pending bit that does not clear */
    sx_gave_up = 1;
    SX_IP_REG &= ~(15u << SX_IRQ_SH);
    return;
  }
  sx_tick();
}

static void sx_clock(void) {
  sx_last = (uint16_t)SX_T2_CNT;
  sx_ahead = 64u;
  sx_gap = 0;
}

static void sx_irq_on(void) {
  SX_T3_CON = 1u << 14;
  SX_T3_CNT = 0;
  SX_T3_PRD = 2999u;                    /* the 24 MHz crystal / 8,000: it counts 0 to PRD (3000 lost a slot in 3,000) */
  SX_ISR_BASE[SX_IRQ_IDX] = (uint32_t)(uintptr_t)sx_isr;
  sx_isrs = sx_gave_up = sx_held = sx_held_max = 0;
  sx_clock();
  sx_on = 1;
  SX_T3_CON = 1u << 3 | 1u;             /* the crystal, undivided, counting */
  SX_IP_REG = (SX_IP_REG & ~(15u << SX_IRQ_SH)) | (HS_IRQ_PRIO << 1 | 1u) << SX_IRQ_SH;
}

/* ---- the over ---- */
static uint16_t sx_keep[9];
static const uint8_t SX_REGS[9] = {
  0x58,
  0x59,
  0x5A,
  0x5B,
  0x5C,
  0x5D,
  0x70,
  0x71,
  0x72,
};
static uint32_t talking, n_talks, n_overs, sx_keyed, sx_lost, sx_blk_t, sx_blk_n, blk_n, sx_pa, sx_key_ms;
static int sx_rc;
static int16_t blk[SL_HOP];
#define SX_LINES 16u                    /* overs' lines held while the air or the voice link is busy */
static char sx_line[SX_LINES][152];
static uint32_t sx_l_in, sx_l_out;

/* the held-FSK modulator: 512 ones at 50 baud, 10 s, their deviation REG_70's gain (mod/fmssb.c) */
static void sx_fsk_start(void) {
  uint32_t i;
  A->fd_write(0x70, 0);
  A->fd_write(0x58, 0x00E9u);
  A->fd_write(0x72, 0x0204u);
  A->fd_write(0x5A, 0xFFFFu);
  A->fd_write(0x5B, 0xFFFFu);
  A->fd_write(0x5C, 0x5625u);
  A->fd_write(0x5D, (uint16_t)(63u << 8));
  A->fd_write(0x70, 0x80u);
  A->fd_write(0x59, 0xC000u);
  A->fd_write(0x59, 0x0000u);
  for (i = 0; i < 32u; i++) A->fd_write(0x5F, 0xFFFFu);
  A->fd_write(0x59, 0x0800u);
}

static int sx_key(void) {
  sx_pa = A->tx_pa_max();
  if (sx_pa > HS_PA) sx_pa = HS_PA;
  sx_rc = A->tx_on(HS_OVER_MS, HS_PA);
  if (sx_rc) return -1;
  sx_keyed = 1;
  sx_key_ms = A->ms();
  st_begin(&st, sx_pa);
  A->fd_write(0x36, (uint16_t)st_muted(&st));
  sx_fsk_start();
  sx_irq_on();
  return 0;
}

static void sx_unkey(void) {
  uint32_t i;
  char *p;
  if (sx_on) sx_irq_off();
  A->fd_write(0x36, (uint16_t)st_muted(&st));
  A->fd_write(0x59, 0x0000u);
  A->fd_write(0x02, 0);
  A->fd_write(0x70, 0);
  A->tx_off();
  for (i = 0; i < 9u; i++) A->fd_write(SX_REGS[i], sx_keep[i]);
  sx_keyed = 0;
  n_overs++;
  if (sx_l_in - sx_l_out >= SX_LINES) return;
  p = mm_int(mm_put(sx_line[sx_l_in++ % SX_LINES], "hs over n="), (int32_t)n_overs);
  p = mm_int(mm_put(p, " rc="), sx_rc);
  p = mm_int(mm_put(p, " voice="), (int32_t)(st.voice / 8u));
  p = mm_int(mm_put(p, " late="), (int32_t)st.late);
  p = mm_int(mm_put(p, " dry="), (int32_t)st.dry);
  p = mm_int(mm_put(p, " low="), (int32_t)(st.low / 8u));
  p = mm_int(mm_put(p, " lost="), (int32_t)sx_lost);
  p = mm_int(mm_put(p, " id="), (int32_t)st.ided);
  p = mm_int(mm_put(p, " blk="), (int32_t)(sx_blk_n ? sx_blk_t * 64u / 3u / sx_blk_n : 0u));
  p = mm_int(mm_put(p, " isr="), sx_gave_up ? -1 : (int32_t)sx_isrs);
  p = mm_int(mm_put(p, " held="), (int32_t)sx_held);
  p = mm_int(mm_put(p, "/"), (int32_t)(sx_held_max / 24u));
  mm_int(mm_put(p, " max="), (int32_t)(sx_gap * 64u / 3u));
  sx_blk_t = sx_blk_n = 0;
}

/* ---- the app ---- */
static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  static int32_t ref[2 * SL_N];
  char t[96], *p;
  const char *why = 0;
  uint32_t i, us10 = 0, k;
  int32_t err = 0;
  int bus;
  (void)ram;
  (void)ram_len;
  hs_clk_start();
  A->tune(HS_HZ, 1);
  for (i = 0; i < 9u; i++) sx_keep[i] = A->fd_read(SX_REGS[i]);
  for (i = 0; i < 2u * SL_N; i++) ref[i] = sx.z[i] = (int32_t)(i * 2731u & 0x3FFFu) - 8192;
  sl_fft_sw(ref);
  sx_fft(sx.z);
  for (i = 0; i < 2u * SL_N; i++) {
    int32_t d = sl_abs(sx.z[i] - ref[i]);
    if (d > err) err = d;
  }
  bus = bf_ok(A, HS_FAST);
  if (bus) {
    uint32_t v = A->fd_read(0x38), t0 = A->ticks();
    for (k = 0; k < 200u; k++) bf_write(0x38u, v, HS_FAST);
    us10 = (A->ticks() - t0) * 5u;
  }
  p = mm_int(mm_put(t, "hs ssb start fft="), !sx_fft_bad);
  p = mm_int(mm_put(p, " err="), err);
  p = mm_int(mm_put(p, " bus="), bus);
  p = mm_int(mm_put(p, " us10="), (int32_t)us10);
  p = mm_int(mm_put(p, " pa="), (int32_t)A->tx_pa_max());
  mm_int(mm_put(p, " bat="), (int32_t)A->batt());
  hs_say(t);
  if (!bus_ok) why = "clock";
  else if (sx_fft_bad || err > 256) why = "fft";
  else if (!bus || us10 > 600u) why = "bus";
  else if ((SX_T3_CON & 3u) || (SX_IP_REG >> SX_IRQ_SH & 1u)) why = "timer";
  if (!why) return 0;
  mm_put(mm_put(t, "hs ssb no "), why);
  hs_say(t);
  if (clk_up) clk_set("sys", 48000000);
  return -4;
}

static void sx_block(void) {
  uint8_t w[SL_HOP];
  uint16_t t0 = (uint16_t)SX_T2_CNT;
  sl_block(&sx, blk, w);
  sx_blk_t += (uint16_t)((uint16_t)SX_T2_CNT - t0);
  sx_blk_n++;
  blk_n = 0;
  if (!st_put(&st, w, SL_HOP)) sx_lost += SL_HOP;
}

#ifdef HS_CLIP
/* the bench's voice: the headset's samples keep the time, a clip in the module gives the sound
   (mu-law, tools/mini_ssblive.py clip; over and over) */
#include "fmssb_seq_alt.h"
static uint32_t clip_at;
static int16_t sx_sample(int16_t x) {
  uint32_t u = (uint32_t)FS_PCM[clip_at] ^ 0xFFu;
  int32_t v = (int32_t)((((u & 15u) << 3) + 132u) << (u >> 4 & 7u)) - 132;
  (void)x;
  if (++clip_at == FS_N) clip_at = 0;
  return (int16_t)(u & 0x80u ? -v : v);
}
#else
static inline int16_t sx_sample(int16_t x) { return x; }
#endif

static void hs_app_pcm(const int16_t *x, int n) {
  int k;
  if (talking != 1) return;
  for (k = 0; k < n; k++) {
    blk[blk_n++] = sx_sample(x[k]);
    if (blk_n == SL_HOP) sx_block();
  }
}

static void hs_app_event(int e) { (void)e; }

static void talk_start(void) {
  st.in = st.out = 0;
  st.ended = 0;
  sl_init(&sx, HS_ITERS, HS_DRIVE);
  blk_n = sx_lost = 0;
#ifdef HS_CLIP
  clip_at = 0;
#endif
  n_talks++;
  talking = 1;
}

/* the first voice is in the ring (the headset's packets begin up to a second after the voice
   link: the over's lead then fills the ring with a head start) */
static void talk_key(void) {
  char t[32];
  if (sx_key() == 0) return;
  mm_int(mm_put(t, "hs over rc="), sx_rc);
  hs_say(t);
  st.out = st.in;
  if (talking) talking = 2;             /* refused: the voice link stays, nothing is sent */
}

static void talk_end(void) {
  uint32_t i;
  if (talking == 1 && (blk_n || st_held(&st) || sx_keyed)) {   /* the last samples, and a block behind them */
    for (i = 0; i < 2u; i++) {
      while (blk_n < SL_HOP) blk[blk_n++] = 0;
      sx_block();
    }
    __asm__ volatile("" ::: "memory");
    st.ended = 1;
  }
  talking = 0;
}

#ifdef HS_CLIP
/* the clip three times more, by itself, 30 s after the first talk went out: no voice link and hamlet's tool gone, so its
   Pluto capture is whole (while bt.hf ran it lost a tenth of its samples: runs mini-hsssb-c, -d, -f) */
static uint32_t alone_t, alone_left;
static int clip_alone(uint32_t ms) {
  static const int16_t none[SL_HOP];
  if (!alone_t) {
    if (n_talks == 1u && !talking && !sx_keyed && !st_held(&st) && hag_state() != HAG_TALK) alone_t = ms + 30000u;
    return 0;
  }
  if (n_talks == 1u && !alone_left && (int32_t)(ms - alone_t) >= 0) alone_left = 3u * FS_N;
  if (alone_left && talking == 1 && st_held(&st) < ST_RING / 4u) {
    hs_app_pcm(none, SL_HOP);
    alone_left = alone_left > SL_HOP ? alone_left - SL_HOP : 0u;
  }
  return alone_left != 0u;
}
#else
static inline int clip_alone(uint32_t ms) { (void)ms; return 0; }
#endif

static int hs_app_poll(uint32_t ms) {
  int voice = clip_alone(ms) || hag_state() == HAG_TALK;
  if (!voice && talking) talk_end();
  if (sx_keyed && voice && !talking && (st.phase == ST_IN_GAP || st.phase == ST_IN_ID)) {
    sx_unkey();                         /* another talk already: the call sign at its end instead */
    talk_start();
    return 1;
  }
  if (sx_keyed) {
    if (st.phase != ST_DONE && !sx_gave_up) return 1;
    sx_unkey();
    if (!st.ided && !sx_gave_up && !hs_stopped) {   /* the talk goes on, or its call sign is owed */
      if (sx_key() == 0) return 1;
      if (talking == 1) talking = 2;
    }
    return 1;
  }
  if (hs_stopped) return 0;
  if (st_held(&st)) {
    talk_key();
    return 1;
  }
  if (voice && !talking) {              /* (a talk begun during the last one's end comes in here) */
    talk_start();
    return 1;
  }
  if (talking) return 0;
  if (sx_l_out != sx_l_in) hs_say(sx_line[sx_l_out++ % SX_LINES]);
  else if (HS_TALKS > 0 && n_talks >= HS_TALKS) {
    hag_close();
    B->end(0);
  }
  return 0;
}

/* Bluetooth is over and the image has its interrupts back. An over still on (the cable's stop):
   the voice is dropped and the call sign sent from here, the slots by timer 2 */
static void hs_app_end(void) {
  char t[64], *p;
  if (sx_on) sx_irq_off();
  if (sx_keyed) {
    st.out = st.in;
    st.ended = 1;
    if (sx_gave_up) st.phase = ST_DONE;
    sx_clock();
    while (st.phase != ST_DONE) {
      if (A->ms() - sx_key_ms > ST_CAP / 8u) break;   /* the image's time limit is near */
      sx_tick();
    }
    sx_unkey();
  }
  while (sx_l_out != sx_l_in) hs_say(sx_line[sx_l_out++ % SX_LINES]);
  SX_T3_CON = 0;
  if (clk_up) clk_set("sys", 48000000);
  p = mm_int(mm_put(t, "hs ssb end talks="), (int32_t)n_talks);
  mm_int(mm_put(p, " overs="), (int32_t)n_overs);
  hs_say(t);
  if (HS_RESET_END && clk_up) {
    hs_say("hs end reset");
    A->delay_us(300000);                /* the lines out at 9600 baud first */
    for (;;) {}                         /* no more feeding: the watchdog resets (mod/hang.c) */
  }
}
