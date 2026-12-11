/* hsfm.c: the FM receiver heard in the Bluetooth headset (Jeff 2026-12-10: "Is there a route to the
 * Bluetooth headset from the Mini FM receiver?"). Image 8 or later (module level 5).
 *
 * The headset host is mod/hshost.c, built in (HS_APP, with hfp_ag.c's HAG_PLAY, as mod/hsplay.c);
 * the second receiver is mod/fm_rx.h (the AC695N's own FM block, tuned to FH_KHZ with the n5
 * channel filter; 1.25 m through fmrx_reach). The FM block's output is its discriminator at 601.6 kS/s (two halves of 512
 * words, a half every 0.85 ms); each half the poll finds new is folded into 8 kHz audio (means of
 * 75 or 76 words, 75.2 on average: 8,000 samples a second exactly), its DC (the carrier's offset)
 * taken out, de-emphasised (750 us, -D FH_DEEMPH=0 for flat), scaled (FH_GAIN) and, while the
 * squelch is open, played into the headset's earpiece; closed, silence.
 *
 * The halves come by the FM block's interrupt while Bluetooth runs (FH_IRQ, below); the squelch is
 * a noise squelch (hiss is wide, a carrier's audio is not), below.
 * The voice link: whenever it is up (the headset's talk button, AT+BVRA=1) the FM audio goes into
 * it; with FH_AUTO (default 1) the radio also opens it itself when the squelch opens, and closes it
 * FH_LINK_HANG_MS after the squelch closes, as a radio's speaker would. The bench builds -D FH_AUTO=0
 * (hamlet's stand-in headset asks for the voice link itself, tools/bench_hfp.py).
 *
 * Lines (besides hshost.c's):
 *   fh fm on khz=N pw=N lo=MHZ hi=MHZ          the FM receiver tuned, before Bluetooth starts
 *   fh fm fail why                              (then the radio resets)
 *   fh irq on | fh irq gave up: the poll alone
 *   fh sec=N pw=N nz=N ref=N sq=0|1 hv=N irq=0|1 ov=N gap=N rms=N pk=N st=N   each FH_LINE_S
 *       seconds while not playing (fh ps lines after a play: the seconds while it played): power, noise and its hiss reference, squelch, halves taken in the second (1,175
 *       when none is missed), the interrupt on, samples the ring dropped, the longest time between
 *       two polls (100 us ticks), the audio's rms and peak (after the gain), the headset's state
 *   fh play on|off st=N                         the module's audio into the voice link, or not
 *   fh end halves=N isr=N spur=N ov=N plays=N   then the watchdog's reset (the FM clock tree)
 * Builds: -D FH_KHZ (145750), -D FH_AUTO, -D FH_IRQ (1), -D FH_SQ (1), -D FH_HANG_MS (250), -D FH_GAIN (16),
 * -D FH_DEEMPH (1), -D FH_LINE_S (1), -D HS_SECONDS (hshost.c, default 600), -D HAG_DIAL_BACK=0
 * for the bench.
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 *   --jl-lib cpu.a:fm_rf.c.o --jl-lib cpu.a:fm_init.c.o --jl-lib cpu.a:fm_scan.c.o
 *   --jl-lib cpu.a:fm_inside_api.c.o
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#define HAG_PLAY 1                      /* hfp_ag.c's audio to the headset */
#include "hshost.c"
#include "hs_clk.h"                     /* first: fm_rx.h then leaves the clock's stubs to it */
#include "fm_rx.h"

#ifndef FH_KHZ
#define FH_KHZ 145750u                  /* the bench's standing 2 m channel */
#endif
#ifndef FH_AUTO
#define FH_AUTO 1
#endif
#ifndef FH_GAIN
#define FH_GAIN 16
#endif
#ifndef FH_DEEMPH
#define FH_DEEMPH 1
#endif
#ifndef FH_LINE_S
#define FH_LINE_S 1u
#endif

/* ---- the discriminator's halves, taken by the FM block's interrupt (IRQ 43, JieLi's
 * IRQ_FMRX_IDX) while Bluetooth runs (the image's controller loop has the CPU's interrupts on; a
 * poll alone kept up with only half the halves while the voice link was up, run mini-hsfm-a):
 * HF_CON1 bit 7 says a half is full, bit 6 clears it, bit 5 names the half being written (as
 * JieLi's fmrx_state_debug treats HF_CON0). Each half becomes 6 or 7 samples at 8 kHz (means of
 * 75 or 76 words) in a ring for the poll, and its noise (the mean step between neighbouring
 * words: hiss is wide, a carrier's audio is not) for the squelch. The handler turns its own
 * interrupt off if it runs 400 times with no poll between (a pending bit that does not clear). */
#define FH_ISR_BASE ((volatile uint32_t *)0x2BF00u)
#define FH_IP_REG ((volatile uint32_t *)0x10F100u)
#define FH_IRQ_IDX 43u
#ifndef FH_IRQ
#define FH_IRQ 1                        /* 0: the poll alone (as run mini-hsfm-a) */
#endif
#ifndef FH_IRQ_PRIO
#define FH_IRQ_PRIO 1u                  /* low: the controller's own come first */
#endif
#define FH_Q_N 4096u                    /* 512 ms of 8 kHz samples: the poll stalled up to 262 ms
                                           while the headset connected (run mini-hsfm-b) */
static int16_t q[FH_Q_N];
static volatile uint32_t q_h, q_t, q_ov, n_isr, isr_burst, isr_spur, nz_sum, nz_cnt;
static volatile int irq_on, irq_gave_up;
static uint32_t fh_halves, sec_hv;
static int32_t acc;
static int acc_n, dec_k;

static void fh_half(const volatile int32_t *src) {
  int32_t prev = src[0], d;
  uint32_t nz = 0;
  for (int i = 0; i < 512; i++) {
    int32_t x = src[i];
    d = x - prev;
    nz += (uint32_t)(d < 0 ? -d : d);
    prev = x;
    acc += x;
    if (++acc_n >= (dec_k == 4 ? 76 : 75)) {       /* 75, 75, 75, 75, 76: 75.2 words a sample */
      int32_t m = acc / acc_n;
      if (m > 32767) m = 32767;                    /* (+-97 kHz is +-32,700) */
      if (m < -32768) m = -32768;
      if (q_h - q_t < FH_Q_N) q[q_h++ & (FH_Q_N - 1u)] = (int16_t)m;
      else q_ov++;
      acc = 0;
      acc_n = 0;
      dec_k = dec_k == 4 ? 0 : dec_k + 1;
    }
  }
  nz_sum += nz >> 9;
  nz_cnt++;
  fh_halves++;
  sec_hv++;
}

static void fh_irq_off(void) {
  FH_IP_REG[FH_IRQ_IDX >> 3] &= ~(15u << ((FH_IRQ_IDX & 7u) * 4u));
  irq_on = 0;
  irq_gave_up = 1;
}

__attribute__((interrupt(""))) static void fh_isr(void) {
  uint32_t c = FX_HF_CON1;
  n_isr++;
  if (++isr_burst > 400u) { fh_irq_off(); return; }
  if (!(c & 0x80u)) { isr_spur++; return; }
  FX_HF_CON1 = c | 0x40u;                         /* the pending bit cleared */
  fh_half(c & 0x20u ? fm_adc_dat : fm_adc_dat + 512);
}

static void fh_irq_start(void) {
  uint32_t sh = (FH_IRQ_IDX & 7u) * 4u;
  FH_ISR_BASE[FH_IRQ_IDX] = (uint32_t)(uintptr_t)fh_isr;
  FX_HF_CON1 |= 0x40u;                            /* a stale pending bit off first */
  irq_on = 1;
  FH_IP_REG[FH_IRQ_IDX >> 3] = (FH_IP_REG[FH_IRQ_IDX >> 3] & ~(15u << sh)) | ((FH_IRQ_PRIO & 7u) << 1 | 1u) << sh;
  hs_say("fh irq on");
}

/* ---- the squelch: the noise each millisecond (smoothed, x16) against the loudest hiss seen
 * (it follows hiss up at once and decays 1.5 % a second, never under FH_NZ_FLOOR): open when the noise falls under a
 * FH_NZ_OPEN-th of it for 5 ms, closed FH_HANG_MS after it rises over a FH_NZ_CLOSE-th. -D FH_SQ=0:
 * always open. */
#ifndef FH_SQ
#define FH_SQ 1
#endif
#ifndef FH_NZ_OPEN
#define FH_NZ_OPEN 4
#endif
#ifndef FH_NZ_CLOSE
#define FH_NZ_CLOSE 2
#endif
#ifndef FH_NZ_MIN
#define FH_NZ_MIN 320u                  /* (x16) a reference under this is not hiss yet: closed */
#endif
#ifndef FH_NZ_FLOOR
#define FH_NZ_FLOOR 16000u              /* (x16) the reference never decays under this: hiss on this
                                           radio measured 2,000-2,400 (runs mini-hsfm-b, -c), a carrier
                                           ~95; run -c started with the Pluto on, never saw hiss, and
                                           stayed closed until the first gap */
#endif
#ifndef FH_HANG_MS
#define FH_HANG_MS 250u
#endif
#ifndef FH_LINK_HANG_MS
#define FH_LINK_HANG_MS 2000u           /* FH_AUTO: the voice link closes this long after the squelch */
#endif
static int sq_open, sq_low_n;
static uint32_t nz_s, nz_ref = FH_NZ_FLOOR, t_sq_ms, t_decay, t_sq_noisy, t_sq_shut;

static void sq_step(uint32_t ms) {
  uint32_t s, c;
  if (ms == t_sq_ms) return;                       /* (once a millisecond) */
  t_sq_ms = ms;
  s = nz_sum, c = nz_cnt;
  nz_sum = 0, nz_cnt = 0;                          /* (a half between the two reads is lost: no matter) */
  if (c) nz_s += (int32_t)((s * 16u / c) - nz_s) >> 3;
  if (nz_s > nz_ref) nz_ref = nz_s;
  if (ms - t_decay >= 1000u) {
    t_decay = ms;
    nz_ref -= nz_ref >> 6;
    if (nz_ref < FH_NZ_FLOOR) nz_ref = FH_NZ_FLOOR;
  }
  if (!FH_SQ) { sq_open = 1; return; }
  if (nz_ref >= FH_NZ_MIN && nz_s * FH_NZ_OPEN < nz_ref) {
    if (++sq_low_n >= 5) sq_open = 1;
  } else {
    sq_low_n = 0;
  }
  if (!(nz_ref >= FH_NZ_MIN && nz_s * FH_NZ_CLOSE < nz_ref)) {
    if (sq_open && ms - t_sq_noisy >= FH_HANG_MS) { sq_open = 0; t_sq_shut = ms; }
  } else {
    t_sq_noisy = ms;
  }
}

/* ---- the 8 kHz samples: DC (the carrier's offset) out, de-emphasis, gain, the squelch ---- */
static int32_t dc8, de4;
static uint64_t sec_sq2;
static uint32_t sec_n2, sec_pk;
static int playing, auto_open;
static uint32_t t_open, n_plays;

static void fh_sample(int32_t x) {
  int16_t s;
  int32_t y;
  dc8 += ((x << 8) - dc8) >> 10;                   /* the carrier's offset, ~128 ms */
  y = x - (dc8 >> 8);
#if FH_DEEMPH
  de4 += (((y << 4) - de4) * 5) >> 5;              /* one pole, a = 0.156: 750 us at 8 kHz */
  y = de4 >> 4;
#endif
  y *= FH_GAIN;
  if (y > 32767) y = 32767;
  if (y < -32768) y = -32768;
  s = sq_open ? (int16_t)y : 0;
  sec_sq2 += (uint64_t)((int64_t)s * s);
  sec_n2++;
  if ((uint32_t)(s < 0 ? -s : s) > sec_pk) sec_pk = (uint32_t)(s < 0 ? -s : s);
  if (playing && hag_out_room() > 0) hag_out(&s, 1);
}

/* ---- the voice link ---- */
static void play(int on, uint32_t ms) {
  char t[32], *p;
  hag_play(on);
  playing = on;
  if (on) t_open = ms, n_plays++;
  p = mm_put(t, on ? "fh play on st=" : "fh play off st=");
  mm_int(p, hag_state());
  hs_say(t);
}

static void play_step(uint32_t ms) {
  int st = hag_state();
  if (!playing) {
    if (st == HAG_TALK) { auto_open = 0; play(1, ms); }          /* the headset's own talk */
    else if (FH_AUTO && st == HAG_READY && sq_open && ms - t_open >= 3000u) { auto_open = 1; play(1, ms); }
    return;
  }
  if (!auto_open) {
    if (st != HAG_TALK) play(0, ms);                               /* its talk is over */
  } else if (st < HAG_READY || (!sq_open && ms - t_sq_shut >= FH_LINK_HANG_MS) ||
             (st != HAG_TALK && ms - t_open >= 10000u)) {          /* quiet again, or no voice link */
    play(0, ms);
  }
}

/* ---- the app ----
 * A line on the cable holds the CPU's interrupts off while it goes out (~90 ms each: run
 * mini-hsfm-b lost ~106 halves a second to them), so none goes while the module plays: each
 * second's numbers are kept (FH_KEEP_S of them) and said after the voice link as
 *   fh ps N hv=N ov=N gap=N rms=N pk=N sq=0|1 */
#ifndef FH_KEEP_S
#define FH_KEEP_S 40
#endif
static uint32_t t_line, t_last_poll, gap_max, n_sec, fh_b;
static struct { uint16_t hv, gap, rms, pk; uint32_t ov; uint8_t sq; } fps[FH_KEEP_S];
static uint32_t fps_n, fps_said;

static uint32_t sec_rms(void) {
  uint32_t rms = 0, v = sec_n2 ? (uint32_t)(sec_sq2 / sec_n2) : 0u;
  for (uint32_t bit = 1u << 15; bit; bit >>= 1)    /* integer square root */
    if ((rms | bit) * (rms | bit) <= v) rms |= bit;
  return rms;
}

static void sec_reset(void) {
  sec_hv = sec_n2 = sec_pk = gap_max = 0;
  sec_sq2 = 0;
}

static void ps_keep(void) {                        /* a second while playing: kept, not said */
  n_sec += FH_LINE_S;
  if (fps_n < FH_KEEP_S) {
    fps[fps_n].hv = (uint16_t)(sec_hv / FH_LINE_S);
    fps[fps_n].gap = (uint16_t)(gap_max > 65535u ? 65535u : gap_max);
    fps[fps_n].rms = (uint16_t)sec_rms();
    fps[fps_n].pk = (uint16_t)sec_pk;
    fps[fps_n].ov = q_ov;
    fps[fps_n].sq = (uint8_t)sq_open;
    fps_n++;
  }
  sec_reset();
}

static void ps_say(void) {                         /* one kept second a pass, once not playing */
  char t[120], *p;
  uint32_t k = fps_said++;
  p = mm_int(mm_put(t, "fh ps "), (int32_t)k);
  p = mm_int(mm_put(p, " hv="), fps[k].hv);
  p = mm_int(mm_put(p, " ov="), (int32_t)fps[k].ov);
  p = mm_int(mm_put(p, " gap="), fps[k].gap);
  p = mm_int(mm_put(p, " rms="), fps[k].rms);
  p = mm_int(mm_put(p, " pk="), fps[k].pk);
  mm_int(mm_put(p, " sq="), fps[k].sq);
  hs_say(t);
  if (fps_said >= fps_n) fps_said = fps_n = 0;
}

static void line(void) {
  char t[160], *p;                                 /* (the longest line is ~120 characters) */
  uint32_t rms = sec_rms();
  p = mm_int(mm_put(t, "fh sec="), (int32_t)(n_sec += FH_LINE_S));
  p = mm_int(mm_put(p, " pw="), fmrx_pw());
  p = mm_int(mm_put(p, " nz="), (int32_t)(nz_s >> 4));
  p = mm_int(mm_put(p, " ref="), (int32_t)(nz_ref >> 4));
  p = mm_int(mm_put(p, " sq="), sq_open);
  p = mm_int(mm_put(p, " hv="), (int32_t)(sec_hv / FH_LINE_S));
  p = mm_int(mm_put(p, " irq="), irq_on);
  p = mm_int(mm_put(p, " ov="), (int32_t)q_ov);
  p = mm_int(mm_put(p, " gap="), (int32_t)gap_max);
  p = mm_int(mm_put(p, " rms="), (int32_t)rms);
  p = mm_int(mm_put(p, " pk="), (int32_t)sec_pk);
  mm_int(mm_put(p, " st="), hag_state());
  hs_say(t);
  sec_reset();
}

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  char t[80], *p;
  (void)ram;
  (void)ram_len;
  hs_clk_start();                                  /* the clock tree and the CPU at 96 MHz */
  if (!fmrx_init(A)) { hs_say("fh fm fail bank table"); fmrx_end(); }
  if (!fmrx_tune(fmrx_reach(FH_KHZ))) { hs_say("fh fm fail out of reach"); fmrx_end(); }   /* (1.25 m: the LO's 3rd harmonic) */
  A->delay_us(5000);                               /* the power estimate settles in 1-2 ms */
  p = mm_int(mm_put(t, "fh fm on khz="), (int32_t)FH_KHZ);
  p = mm_int(mm_put(p, " pw="), fmrx_pw());
  p = mm_int(mm_put(p, " lo="), (int32_t)fx_bank_lo);
  mm_int(mm_put(p, " hi="), (int32_t)fx_bank_hi);
  hs_say(t);
  fh_b = FX_HF_CON1 & 0x20u;
  t_line = t_decay = A->ms();
  t_last_poll = A->ticks();
  return 0;
}

static void hs_app_pcm(const int16_t *x, int n) { (void)x; (void)n; }   /* (the headset's mic: unused) */
static void hs_app_event(int e) { (void)e; }

static int hs_app_poll(uint32_t ms) {
  uint32_t tk = A->ticks();
  if (tk - t_last_poll > gap_max) gap_max = tk - t_last_poll;
  t_last_poll = tk;
  if (FH_IRQ && !irq_on && !irq_gave_up) fh_irq_start();   /* (inside the run: interrupts are on) */
  isr_burst = 0;
  if (!irq_on) {                                   /* the poll alone: a half if one just filled */
    uint32_t now = FX_HF_CON1 & 0x20u;
    if (now != fh_b) {
      fh_b = now;
      fh_half(now ? fm_adc_dat : fm_adc_dat + 512);
    }
  }
  if (irq_gave_up == 1) { irq_gave_up = 2; hs_say("fh irq gave up: the poll alone"); }
  sq_step(ms);
  while (q_t != q_h) fh_sample(q[q_t++ & (FH_Q_N - 1u)]);
  play_step(ms);
  if (ms - t_line >= FH_LINE_S * 1000u) {
    t_line = ms;
    if (playing) ps_keep();
    else line();
  } else if (!playing && fps_said < fps_n) {
    ps_say();
  }
  return 0;
}

static void hs_app_end(void) {
  char t[96], *p;
  if (irq_on) fh_irq_off();                        /* (the image puts its own table back too) */
  if (playing) hag_play(0);
  p = mm_int(mm_put(t, "fh end halves="), (int32_t)fh_halves);
  p = mm_int(mm_put(p, " isr="), (int32_t)n_isr);
  p = mm_int(mm_put(p, " spur="), (int32_t)isr_spur);
  p = mm_int(mm_put(p, " ov="), (int32_t)q_ov);
  mm_int(mm_put(p, " plays="), (int32_t)n_plays);
  hs_say(t);
  if (clk_up) clk_set("sys", 48000000);
  fmrx_end();                                      /* the receiver off, the watchdog's reset */
}
