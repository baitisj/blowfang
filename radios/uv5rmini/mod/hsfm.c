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
 * Squelch: the FM block's power estimate (fm_rx.h fmrx_pw, ~1 dB a step) against a floor that
 * follows it down at once and up 1 dB a second while closed: open at FH_SQ_DB over it for 5 ms,
 * closed again FH_HANG_MS after it falls 3 dB under that. -D FH_SQ_DB=0: always open.
 * The voice link: whenever it is up (the headset's talk button, AT+BVRA=1) the FM audio goes into
 * it; with FH_AUTO (default 1) the radio also opens it itself when the squelch opens, and closes it
 * FH_HANG_MS after the squelch closes, as a radio's speaker would. The bench builds -D FH_AUTO=0
 * (hamlet's stand-in headset asks for the voice link itself, tools/bench_hfp.py).
 *
 * Lines (besides hshost.c's):
 *   fh fm on khz=N pw=N lo=MHZ hi=MHZ          the FM receiver tuned, before Bluetooth starts
 *   fh fm fail why                              (then the radio resets)
 *   fh sec=N pw=N fl=N sq=0|1 hv=N gap=N rms=N pk=N st=N   each FH_LINE_S seconds: power, floor,
 *       squelch, halves taken in the second (1,175 if the poll keeps up), the longest time between
 *       two polls (100 us ticks), the audio's rms and peak (after the gain), the headset's state
 *   fh play on|off st=N                         the module's audio into the voice link, or not
 *   fh end halves=N plays=N                     then the watchdog's reset (the FM clock tree)
 * Builds: -D FH_KHZ (145750), -D FH_AUTO, -D FH_SQ_DB (10), -D FH_HANG_MS (1500), -D FH_GAIN (16),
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
#ifndef FH_SQ_DB
#define FH_SQ_DB 10
#endif
#ifndef FH_HANG_MS
#define FH_HANG_MS 1500u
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

/* ---- the squelch ---- */
static int sq_open, sq_floor = 127, sq_over;
static uint32_t t_sq_low, t_floor, t_sq_ms;

static void sq_step(uint32_t ms) {
  int pw = fmrx_pw();
  if (ms == t_sq_ms) return;                       /* (once a millisecond) */
  t_sq_ms = ms;
  if (pw < sq_floor) sq_floor = pw;
  if (!sq_open && ms - t_floor >= 1000u) {         /* up 1 dB a second while closed */
    t_floor = ms;
    if (sq_floor < 127) sq_floor++;
  }
  if (FH_SQ_DB <= 0) { sq_open = 1; return; }
  if (pw >= sq_floor + FH_SQ_DB) {
    if (++sq_over >= 5) sq_open = 1;
    t_sq_low = ms;
  } else {
    sq_over = 0;
    if (pw >= sq_floor + FH_SQ_DB - 3) t_sq_low = ms;
    else if (sq_open && ms - t_sq_low >= FH_HANG_MS) sq_open = 0;
  }
}

/* ---- the discriminator's halves into 8 kHz audio ---- */
static uint32_t fh_b, fh_halves, sec_hv;
static int32_t acc, dc8, de4;
static int acc_n, dec_k;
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

static void fh_half(const int32_t *src) {
  for (int i = 0; i < 512; i++) {
    acc += src[i];
    if (++acc_n >= (dec_k == 4 ? 76 : 75)) {       /* 75, 75, 75, 75, 76: 75.2 words a sample */
      fh_sample(acc / acc_n);
      acc = 0;
      acc_n = 0;
      dec_k = dec_k == 4 ? 0 : dec_k + 1;
    }
  }
  fh_halves++;
  sec_hv++;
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
  } else if (st < HAG_READY || (!sq_open && ms - t_sq_low >= FH_HANG_MS) ||
             (st != HAG_TALK && ms - t_open >= 10000u)) {          /* quiet again, or no voice link */
    play(0, ms);
  }
}

/* ---- the app ---- */
static uint32_t t_line, t_last_poll, gap_max, n_sec;

static void line(void) {
  char t[112], *p;
  uint32_t rms = 0, v = sec_n2 ? (uint32_t)(sec_sq2 / sec_n2) : 0u;
  for (uint32_t bit = 1u << 15; bit; bit >>= 1)    /* integer square root */
    if ((rms | bit) * (rms | bit) <= v) rms |= bit;
  p = mm_int(mm_put(t, "fh sec="), (int32_t)(n_sec += FH_LINE_S));
  p = mm_int(mm_put(p, " pw="), fmrx_pw());
  p = mm_int(mm_put(p, " fl="), sq_floor);
  p = mm_int(mm_put(p, " sq="), sq_open);
  p = mm_int(mm_put(p, " hv="), (int32_t)(sec_hv / FH_LINE_S));
  p = mm_int(mm_put(p, " gap="), (int32_t)gap_max);
  p = mm_int(mm_put(p, " rms="), (int32_t)rms);
  p = mm_int(mm_put(p, " pk="), (int32_t)sec_pk);
  mm_int(mm_put(p, " st="), hag_state());
  hs_say(t);
  sec_hv = sec_n2 = sec_pk = gap_max = 0;
  sec_sq2 = 0;
}

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  char t[80], *p;
  (void)ram;
  (void)ram_len;
  hs_clk_start();                                  /* the clock tree and the CPU at 96 MHz */
  if (!fmrx_init(A)) { hs_say("fh fm fail bank table"); fmrx_end(); }
  if (!fmrx_tune(fmrx_reach(FH_KHZ))) {          /* (1.25 m on the LO's 3rd harmonic) */ hs_say("fh fm fail out of reach"); fmrx_end(); }
  A->delay_us(5000);                               /* the power estimate settles in 1-2 ms */
  p = mm_int(mm_put(t, "fh fm on khz="), (int32_t)FH_KHZ);
  p = mm_int(mm_put(p, " pw="), fmrx_pw());
  p = mm_int(mm_put(p, " lo="), (int32_t)fx_bank_lo);
  mm_int(mm_put(p, " hi="), (int32_t)fx_bank_hi);
  hs_say(t);
  fh_b = FX_HF_CON1 & 0x20u;
  t_line = t_floor = A->ms();
  t_last_poll = A->ticks();
  return 0;
}

static void hs_app_pcm(const int16_t *x, int n) { (void)x; (void)n; }   /* (the headset's mic: unused) */
static void hs_app_event(int e) { (void)e; }

static int hs_app_poll(uint32_t ms) {
  uint32_t now = FX_HF_CON1 & 0x20u, tk = A->ticks();
  if (tk - t_last_poll > gap_max) gap_max = tk - t_last_poll;
  t_last_poll = tk;
  if (now != fh_b) {                               /* a half just filled: the other one is being written */
    fh_b = now;
    fh_half(now ? fm_adc_dat : fm_adc_dat + 512);
  }
  sq_step(ms);
  play_step(ms);
  if (ms - t_line >= FH_LINE_S * 1000u) {
    t_line = ms;
    line();
  }
  return 0;
}

static void hs_app_end(void) {
  char t[64], *p;
  if (playing) hag_play(0);
  p = mm_int(mm_put(t, "fh end halves="), (int32_t)fh_halves);
  mm_int(mm_put(p, " plays="), (int32_t)n_plays);
  hs_say(t);
  if (clk_up) clk_set("sys", 48000000);
  fmrx_end();                                      /* the receiver off, the watchdog's reset */
}
