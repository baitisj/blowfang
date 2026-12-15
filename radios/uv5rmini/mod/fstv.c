/* fstv.c: fast-scan amateur TV on 13 cm, received by the Mini's own 2.4 GHz radio and drawn on
 * its glass (docs/uv5rmini-fstv-plan.md). Receive only: the radio's front end comes up with no
 * Bluetooth stack (mod/bt13_rx.h, the transmitter never switched on), its LO FV_IF (1.5 MHz)
 * under the picture's carrier, and the raw tap's 6 MS/s I/Q go through mod/fstv_core.h.
 *
 *   -D VID_MODE=0   the probe: single grabs of growing size, each timed, its I/Q levels and
 *                   the demodulator's sync said; -D VID_REARM=1 then re-arms after shorter and
 *                   shorter gaps, a line before each, so a hang shows the last gap that worked
 *   -D VID_MODE=1   strips: bursts of VID_WORDS until VID_DUMPS of them held a V-sync, each of
 *                   those said with its picture rows in hex (the host makes a PNG of them)
 *   -D VID_MODE=2   live: the picture on the glass, 128 x 120 and a status line, strips timed
 *                   from the V-sync (the image's 46.875 kHz timer), rows integrated over
 *                   2^VID_INTEG fields unclipped, the grey from the picture's own spread;
 *                   after VID_FREEZE_S the picture holds and is said in hex (8 bits a pixel, a row
 *                   in two lines), then the module waits to VID_RUN_S. Keys: EXIT ends, UP and
 *                   DOWN move 100 kHz, the upper PTT holds the picture, 2 AM/FM, 4/6 integration
 *
 *   -D VID_MODE=3   raw: VID_RAW bursts said word by word ("vid raw B I" + 16 words of 8 hex,
 *                   I in the low half), as the tap wrote them (backwards in time: fstv_lines.py
 *                   turns them round), for the host's own receiver (tools/fstv_lines.py);
 *                   -D VID_RAWV=1 varies the tap's set-up burst by burst ("vid rawv" lines)
 *
 *   -D VID_MODE=4   the line's mean envelope from the sync edge, the modem word MDM_24
 *                   (0x1CFC24) varied ("vid sweep" + "vid prof V K" lines), to find what makes
 *                   the tap's envelope ramp after each sync (run mini-13cm-vid-i)
 *
 *   -D VID_REV=0         bursts left as the tap writes them, backwards in time (fv_reverse)
 *   -D VID_DET=3         fast coherent AM (fv_front_fast); 2 coherent, 0 the envelope (default)
 *   -D VID_KHZ=2410000   the carrier         -D VID_FM=1   narrowband FM (default AM)
 *   -D VID_WORDS=12288   a burst (32 lines)  -D VID_RUN_S=60
 *   -D VID_WAIT_S=15     after the ready line, a noise grab said, then this wait (the Pluto's ID)
 *
 * Lines (all start "vid"):
 *   vid ready khz=K lo=K words=N ram=N mode=am|fm
 *   vid grab n=N ok=0|1 tk=T mi= mq= ri= rq=        (probe: T timer ticks of 21.33 us waiting)
 *   vid sync b=B ok= z= snr= tip= blk= nz= lines= vl= edge= fr= sy=   (fr/sy: ms in the
 *                                                    front end and in the sync)
 *   vid row LN HEX                                   (a field line's 128 pixels, 2 hex a pixel)
 *   vid fps=F10 lock= z= bursts= anchors= per=       (live, every ~2 s; F10 frames a s x 10)
 *   vid levels lo= hi=                               (the held picture's grey: lo black, hi white)
 *   vid pic R H HEX                                  (its row R, half H: 64 pixels, 2 hex each)
 *   vid end rc=N
 * Build: tools/mini_mod.py build mod/fstv.c -D VID_MODE=1 -o fstv1.m5u (no JieLi libraries)
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
/* built --opt 2 (CI and the bench): the loops a burst goes through fast, the rest kept small */
#define FV_COLD __attribute__((minsize))
#define FV_SMALL FV_COLD

#ifndef VID_MODE
#define VID_MODE 1
#endif
#ifndef VID_KHZ
#define VID_KHZ 2410000u
#endif
#ifndef VID_REV
#define VID_REV 1                        /* bursts put in time order (fv_reverse); 0: as the tap wrote them */
#endif
#ifndef VID_DET
#define VID_DET 5                        /* AM detection: 0 envelope, 2 coherent (FV_AMC), 3 fast coherent (FV_AMF),
                                            5 the same in one pass with a short half-band (FV_AMFX: the fastest, the
                                            live default; reads the burst as the tap writes it, backwards) */
#endif
#ifndef VID_CLK
#define VID_CLK 0                        /* MHz: the CPU raised (JieLi's clock code, mod/hs_clk.h) before the radio comes up; 0 leaves 48.
                                            Run mini-13cm-vid-s: twice the speed but the 13 cm receiver deaf, and the image stays on
                                            the changed clock tree after the module ends (every later run deaf until a reset) */
#endif
#ifndef VID_CLKD
#define VID_CLKD 0                       /* 1: the system clock doubled by its PLL divider alone (fast_clk), the
                                            radio's reference and the low-speed bus left as they were */
#endif
#ifndef VID_CPU_MHZ
#define VID_CPU_MHZ 0                    /* 0: leave 48 MHz; 96 or 120: mod/cpu_clk.h (keeps 13 cm awake & restores) */
#endif
#if VID_CPU_MHZ && (VID_CLK || VID_CLKD)
#error "use VID_CPU_MHZ alone (do not combine with VID_CLK / VID_CLKD)"
#endif
#ifndef VID_COLOR
#define VID_COLOR 0                      /* live: 1 enables I/Q line-sequential color demod (4:2:0 Cb/Cr on Q) + RGB565 */
#endif
#ifndef VID_FLYWHEEL
#define VID_FLYWHEEL 1                   /* live: the sync looked for only where the field's timing puts it
                                            (fv_sync_at), the whole line after a miss ("fb" counts them) */
#endif
#ifndef VID_DIRECT
#define VID_DIRECT 1                     /* live: locked AM picture strips skip fv_front_fuse and demodulate
                                            sync + active pixels straight from raw tap words (fv_direct_sync +
                                            fv_direct_line_acc, ~4x fewer RAM ops) */
#endif
#ifndef VID_HALF_LINES
#define VID_HALF_LINES 0                 /* live with VID_DIRECT: 1 demodulates 1 of the 2 field lines per row
                                            (halves active-video loads for fast motion, -3 dB SNR) */
#endif
#ifndef VID_ANCHOR_FIELDS
#define VID_ANCHOR_FIELDS 40             /* live: strip 0 (the V-sync, no picture rows of its own) only once the
                                            last anchor is this many fields old (else 1 burst in 9 went to it) */
#endif
#ifndef VID_LCD
#define VID_LCD 1                        /* live: 1 the strip goes to the panel by SPI1's own DMA (the image sends
                                            byte by byte, 0.73 ms a row), 0 through px_put */
#endif
#ifndef VID_LCD_OVERLAP
#define VID_LCD_OVERLAP VID_LCD          /* live: overlap ping-pong 256 B row SPI1 DMA with demod (0 ms draw wait,
                                            1 KB RAM: lcd_row[2] + gray565_be[256] LUT, idle during b13_grab) */
#endif
#ifndef VID_LCD_BAUD
#define VID_LCD_BAUD 3                   /* SPI1 divider while the DMA sends: clock / (n + 1); the image keeps 7
                                            (48 MHz / 8 = 6 MHz); the panel (ST7735S) is rated to 15 MHz */
#endif
#ifndef VID_STRIPS
#define VID_STRIPS 0                     /* live: picture strips a frame (0 = auto: 8/10/12 based on cap_words so no
                                            black rows; explicit 8, 10 or 12 overrides) */
#endif
#ifndef VID_STRIDE
#define VID_STRIDE 1                     /* live: frame todo mask picking soonest unvisited strip (every
                                            strip updated once a frame with minimal wait); 0: VID_RECENT FIFO */
#endif
#ifndef VID_RECENT
#define VID_RECENT 4                     /* live (VID_STRIDE=0): a strip is not taken again within this many bursts */
#endif
#ifndef VID_SPEED
#define VID_SPEED 0                      /* 1: time the CPU before and after the radio comes up ("vid speed") */
#endif
#ifndef VID_FM
#define VID_FM 0
#endif
#ifndef VID_WORDS
#define VID_WORDS 12288u
#endif
#ifndef VID_RUN_S
#define VID_RUN_S 60u
#endif
#ifndef VID_DUMPS
#define VID_DUMPS 3
#endif
#ifndef VID_FREEZE_S
#define VID_FREEZE_S 0u                  /* 0: never */
#endif
#ifndef VID_INTEG
#define VID_INTEG 4
#endif
#ifndef VID_REARM
#define VID_REARM 0
#endif
#ifndef VID_RAW
#define VID_RAW 2                        /* mode 3: bursts said raw */
#endif
#ifndef VID_RAWV
#define VID_RAWV 0                       /* mode 3: vary the tap's set-up burst by burst */
#endif
#ifndef VID_SWEEP
#define VID_SWEEP 0                      /* mode 4: 0 MDM_24, 1 WLA2/WLA3 RX preset and PGA bits,
                                            2 the carrier's offset from the LO, then WLA20 */
#endif
#ifndef VID_SWEEP_N
#define VID_SWEEP_N 40                   /* mode 4: bursts a variant */
#endif
#ifndef VID_SWEEP_PASSES
#define VID_SWEEP_PASSES 1               /* mode 4: times through the variants ("pass" on each line),
                                            so slow drift and the Pluto's own start show as spread */
#endif
#ifndef VID_WAIT_S
#define VID_WAIT_S 0u                    /* after "vid ready" (one noise grab said), before the work:
                                            the time a bench job's Pluto needs for its ID */
#endif

#ifndef VID_ARM
#define VID_ARM 0                        /* 1 (mode 2, --level 3): armed for a hands-on run with the
                                            cable out (Jeff 2026-12-13: "Make it so I can unplug the
                                            cable before I press the button -- maybe wait for a
                                            transmission from the Mini"). The screen says PULL CABLE /
                                            THEN PRESS UP with the backlight flashing; UP sends the cue
                                            (AG7EW in Morse at pa 1 on 440.850, for the bench's
                                            `pluto cue`), then the picture runs VID_RUN_S; after it
                                            PLUG CABLE / THEN PRESS UP before the last lines. EXIT, or
                                            VID_ARM_S with no UP, ends it with nothing sent.
                                            2: the shared paradigm (docs/armed-tests.md,
                                            mod/arm_mini.h): FSTV / ARMED / PRESS UP / OR DTMF 1,
                                            backlight flashing, the bench's `arm` step; cable in */
#endif
#ifndef VID_ARM_S
#define VID_ARM_S 1500u                  /* the longest wait for each UP */
#endif
#if VID_ARM == 1 && (VID_MODE != 2 || MM_NEED_LEVEL < 3)
#error "VID_ARM needs VID_MODE 2 and --level 3 (the cue uses tx_on)"
#endif
#if VID_COLOR && (VID_MODE != 2 || !VID_DIRECT || !VID_FLYWHEEL || VID_FM || VID_HALF_LINES)
#error "VID_COLOR requires VID_MODE=2, VID_DIRECT=1, VID_FLYWHEEL=1, VID_FM=0, VID_HALF_LINES=0"
#endif

#if VID_DIRECT && VID_FLYWHEEL && VID_MODE == 2 && !VID_FM && !VID_FM_KEY && VID_DET == 5
#define FV_FB_SMALL FV_COLD              /* fallback path kept small so cap_words fits 8 x 30-line strips */
#endif

static const mm_api_t *A;
#if VID_ARM == 2
#include "arm_mini.h"
#endif
#define B13_API A
#include "bt13_rx.h"
#include "fstv_core.h"
#if VID_CPU_MHZ
#include "cpu_clk.h"
#endif
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-const-variable"
#include "surf_fonts.h"
#pragma clang diagnostic pop

/* ---- time: the image's timer 2 (24 MHz / 512, 21.33 us a tick, 16 bits), read only ---- */
#define T2_CNT (*(volatile uint32_t *)0x1E0604u)
static uint32_t t2_hi, t2_last;
static uint32_t t2_now(void) {           /* 32 bits of ticks (call more often than every 1.4 s) */
  uint32_t c = T2_CNT & 0xFFFFu;
  if (c < t2_last) t2_hi += 0x10000u;
  t2_last = c;
  return t2_hi | c;
}
/* a field line is exactly 762/256 ticks (63.5 us x 24 MHz / 512); a field 262 of them */
#define TQ_LINE 762
#define TQ_FIELD (TQ_LINE * FV_LINES)

/* ---- the cable ---- */
static char ln_buf[300], *lp;
static void ln_start(const char *s) { lp = mm_put(ln_buf, s); }
static void ln_kv(const char *k, int32_t v) {
  *lp++ = ' ';
  lp = mm_put(lp, k);
  *lp++ = '=';
  lp = mm_int(lp, v);
}
/* say holds the caller about 1 ms a character (9,600 baud): the 2-second status lines cost the
   loop 100-200 ms of every 2 s. say_q (level 5 on) sends a line of up to 206 characters by DMA
   while the loop goes on (datv.c run e2a); longer lines, and older images, still use say */
static void ln_end(void) {
  if (A->level >= 5 && lp - ln_buf <= 206) A->say_q(ln_buf);
  else A->say(ln_buf);
}

static uint32_t *cap;                    /* the burst, in the arena's free RAM */
static uint32_t cap_words;
static uint32_t prof[FV_PROF];
#if VID_MODE == 1
static uint8_t px[FV_W];
#endif
static fv_sync_t sy;
#ifndef VID_FM_KEY
#define VID_FM_KEY 0                     /* live: key 2 switches AM / NBFM (NBFM stays under its threshold at the
                                            bench's level, run g; 1 keeps the FM front end in the module) */
#endif
#if VID_FM_KEY || VID_MODE != 2
static int vid_fm = VID_FM;
#else
static const int vid_fm = VID_FM;
#endif

/* one burst; ticks waited (or -1: the tap never finished) */
static int32_t grab(uint32_t words, uint32_t *t_start) {
  uint32_t t0 = t2_now();
  if (t_start) *t_start = t0;
  if (!b13_grab(cap, words)) return -1;
  t0 = t2_now() - t0;
  if (VID_REV && (vid_fm || (VID_DET != FV_AMF && VID_DET != FV_AMFX)))
    fv_reverse(cap, (int)words);         /* FV_AMFR/X do it on the way */
  return (int32_t)t0;
}

FV_COLD __attribute__((unused)) static void say_levels(uint32_t words, int32_t tk) {
  int32_t si = 0, sq = 0, ri = 0, rq = 0;
  for (uint32_t n = 0; n < words; n++) si += fv_i(cap[n]), sq += fv_q(cap[n]);
  si /= (int32_t)words;
  sq /= (int32_t)words;
  for (uint32_t n = 0; n < words; n++) ri += fv_abs(fv_i(cap[n]) - si), rq += fv_abs(fv_q(cap[n]) - sq);
  ln_start("vid grab");
  ln_kv("n", (int32_t)words);
  ln_kv("ok", tk >= 0);
  ln_kv("tk", tk);
  ln_kv("mi", si);
  ln_kv("mq", sq);
  ln_kv("ri", ri / (int32_t)words);
  ln_kv("rq", rq / (int32_t)words);
  ln_end();
}

/* the burst through the front end and the sync; samples made */
__attribute__((unused)) static int sync_hint = -1, sync_fb;   /* live: the sync box's expected start (fv_sync_at), whole-line folds after a miss */
__attribute__((unused)) FV_FB_SMALL static int demod(uint32_t words, int32_t *ms_fr, int32_t *ms_sy) {
  uint32_t t0 = A->ms(), t1;
#if VID_MODE == 2 && !VID_FM && !VID_FM_KEY && VID_DET == 5
  int n = fv_front_fuse(cap, (int)words);
#else
  int n = fv_front(cap, (int)words, vid_fm ? FV_FM : VID_DET == FV_AMF && VID_REV ? FV_AMFR : VID_DET);
#endif
  t1 = A->ms();
#if VID_MODE == 2 && VID_DIRECT && VID_FLYWHEEL && !VID_FM && !VID_FM_KEY && VID_DET == 5
  fv_sync((const uint16_t *)cap, n, &sy, prof);
#else
  if (sync_hint < 0 || !fv_sync_at((const uint16_t *)cap, n, &sy, prof, sync_hint)) {
    if (sync_hint >= 0) sync_fb++;
    fv_sync((const uint16_t *)cap, n, &sy, prof);
  }
#endif
  sync_hint = -1;
  if (ms_fr) *ms_fr = (int32_t)(t1 - t0);
  if (ms_sy) *ms_sy = (int32_t)(A->ms() - t1);
  return n;
}

FV_COLD __attribute__((unused)) static void say_sync(int32_t b, int32_t fr, int32_t sm) {
  ln_start("vid sync");
  ln_kv("b", b);
  ln_kv("ok", sy.ok);
  ln_kv("z", sy.z10);
  ln_kv("snr", sy.snr10);
  ln_kv("tip", sy.tip);
  ln_kv("blk", sy.blank);
  ln_kv("nz", sy.noise);
  ln_kv("lines", sy.lines);
  ln_kv("vl", sy.vline);
  ln_kv("edge", sy.edge_q);
  ln_kv("fr", fr);
  ln_kv("sy", sm);
  ln_end();
}

FV_COLD __attribute__((unused)) static void say_row(const char *what, int32_t num, const uint8_t *p, int nibbles) {
  ln_start(what);
  *lp++ = ' ';
  lp = mm_int(lp, num);
  *lp++ = ' ';
  for (int i = 0; i < FV_W; i++) lp = nibbles ? mm_hex(lp, p[i] >> 4, 1) : mm_hex(lp, p[i], 2);
  ln_end();
}

__attribute__((unused)) static int stop_asked(void) { return A->poll() != 0 || (A->keys() & 0xFFu) == MM_KEY_EXIT; }

/* ---- 0: the probe ---- */
#if VID_MODE == 0
FV_COLD static int run_probe(void) {
  static const uint32_t sizes[] = {
      512,
      2048,
      4096,
      8192,
      12288,
      16384,
  };
  for (unsigned k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
    uint32_t w = sizes[k];
    int32_t fr = 0, sm = 0, tk;
    if (w > cap_words) break;
    for (int rep = 0; rep < 3; rep++) {
      tk = grab(w, 0);
      say_levels(w, tk);
      if (tk < 0) return -2;
      if (w >= 2048) {
        demod(w, &fr, &sm);
        say_sync((int32_t)w, fr, sm);
      }
      A->delay_us(200000);
      if (stop_asked()) return 1;
    }
  }
#if VID_REARM
  {
    static const uint32_t gaps_us[] = {
        100000,
        20000,
        5000,
        1000,
        200,
        50,
        0,
    };
    for (unsigned g = 0; g < sizeof gaps_us / sizeof gaps_us[0]; g++) {
      int32_t a, b;
      uint32_t ta, tb;
      ln_start("vid rearm try");
      ln_kv("gap", (int32_t)gaps_us[g]);
      ln_end();
      A->delay_us(100000);
      a = grab(4096, &ta);
      if (gaps_us[g]) A->delay_us(gaps_us[g]);
      b = grab(4096, &tb);
      ln_start("vid rearm");
      ln_kv("gap", (int32_t)gaps_us[g]);
      ln_kv("a", a);
      ln_kv("b", b);
      ln_kv("dt", (int32_t)(tb - ta));
      ln_end();
      if (a < 0 || b < 0 || stop_asked()) break;
    }
  }
#endif
  return 0;
}
#endif

/* ---- 1: strips with their rows ---- */
#if VID_MODE == 1
FV_COLD static int run_strips(void) {
  int dumps = 0;
  uint32_t t_end = A->ms() + VID_RUN_S * 1000u;
  for (int32_t b = 0; dumps < VID_DUMPS && (int32_t)(A->ms() - t_end) < 0; b++) {
    int32_t fr, sm;
    if (grab(cap_words, 0) < 0) return -2;
    int n = demod(cap_words, &fr, &sm);
    say_sync(b, fr, sm);
    if (sy.ok && sy.vline >= 0) {
      for (int32_t i = 0; i < sy.lines; i++) {
        int32_t lnum = fv_field_line(&sy, i, 1);
        fv_pixels((const uint16_t *)cap, n, &sy, i, px);
        say_row("vid row", lnum, px, 0);
        if (stop_asked()) return 1;
      }
      dumps++;
    }
    if (stop_asked()) return 1;
    A->delay_us(20000 + 7000u * (uint32_t)(b % 5));   /* land elsewhere in the field next time */
  }
  return dumps ? 0 : 3;
}
#endif

/* ---- 3: raw bursts for the host ---- */
#if VID_MODE == 3
/* the bursts all go into RAM first (while the Pluto sends), then out over the cable, which is
 * slow (~0.15 s a line) */
FV_COLD static int run_raw(void) {
  uint32_t per = cap_words / VID_RAW & ~15u, t0[VID_RAW];
  int32_t tk[VID_RAW];
#if VID_RAWV
  /* the tap's set-up varied, burst by burst: b & 1 clears 0x1CFC7C bit 1 (btrx_dctrim's DC trim,
     bit 4 alone makes the DMA write), b & 2 takes tap mode 0 instead of 1; the AGC readout
     0x1CFD8C said before and after */
  uint32_t c7c = B13_MDM(0x7Cu), d8c[VID_RAW][2];
#endif
  for (int32_t b = 0; b < VID_RAW; b++) {
#if VID_RAWV
    B13_MDM(0x7Cu) = b & 1 ? (c7c & ~0x2u) | 0x10u : c7c;
    A->delay_us(2000);
    d8c[b][0] = B13_MDM(0x18Cu);
    t0[b] = t2_now();
    B13_DST = (uint32_t)(uintptr_t)(cap + (uint32_t)b * per);
    B13_TAP = (per << 16) | (b & 2 ? 0u : 1u);
    for (uint32_t spin = 0; B13_TAP > 0xFFFFu; spin++)
      if (spin > 2000000u) return -2;
    d8c[b][1] = B13_MDM(0x18Cu);
#else
    t0[b] = t2_now();
    if (!b13_grab(cap + (uint32_t)b * per, per)) return -2;
#endif
    tk[b] = (int32_t)(t2_now() - t0[b]);
    A->delay_us(30000);
  }
#if VID_RAWV
  B13_MDM(0x7Cu) = c7c;
  for (int32_t b = 0; b < VID_RAW; b++) {
    ln_start("vid rawv");
    ln_kv("b", b);
    ln_kv("c7c", (int32_t)(b & 1 ? (c7c & ~0x2u) | 0x10u : c7c));
    ln_kv("mode", b & 2 ? 0 : 1);
    lp = mm_put(lp, " d8c=");
    lp = mm_hex(lp, d8c[b][0], 8);
    *lp++ = '/';
    lp = mm_hex(lp, d8c[b][1], 8);
    ln_end();
  }
#endif
  for (int32_t b = 0; b < VID_RAW; b++) {
    uint32_t *w = cap + (uint32_t)b * per;
    ln_start("vid rawat");
    ln_kv("b", b);
    ln_kv("n", (int32_t)per);
    ln_kv("tk", tk[b]);
    ln_kv("t2", (int32_t)t0[b]);
    ln_end();
    for (uint32_t i = 0; i < per; i += 16) {
      ln_start("vid raw ");
      lp = mm_int(lp, b);
      *lp++ = ' ';
      lp = mm_int(lp, (int32_t)i);
      *lp++ = ' ';
      for (uint32_t k = i; k < i + 16 && k < per; k++) lp = mm_hex(lp, w[k], 8);
      ln_end();
      if (stop_asked()) return 1;
    }
  }
  return 0;
}
#endif

/* ---- 4: the line's step response, the modem's set-up varied ---- */
#if VID_MODE == 4
/* for each variant: the modem word written, then VID_SWEEP_N bursts of 3072 words, each one's
   envelope folded from its sync edge (from 10 samples before it) and summed; said as 191
   averages (3 MS/s samples) in 6 lines. The word put back after each. Variant 0 and the last
   are the set-up as it is (a check that nothing stuck); the one before the last is tap mode 0 */
#define SW_N 11
static uint32_t sw_sum[FV_PROF];
FV_COLD static int run_sweep(void) {
  uint32_t words = 3072;
#if VID_SWEEP == 1
  /* the RX preset and PGA bits b13_open sets: WLA2 [14:12] and bit 7, WLA3 [11:8] and bit 0 */
  volatile uint32_t *reg[SW_N] = {
      &B13_WLA(2),
      &B13_WLA(2),
      &B13_WLA(2),
      &B13_WLA(2),
      &B13_WLA(3),
      &B13_WLA(3),
      &B13_WLA(3),
      &B13_WLA(3),
      &B13_WLA(2),
      &B13_WLA(2),
      &B13_WLA(2),
  };
  const uint32_t w2 = B13_WLA(2), w3 = B13_WLA(3);
  const uint32_t val[SW_N] = {
      w2,
      (w2 & ~0x7000u) | 0x3000u,
      w2 & ~0x7000u,
      w2 ^ 0x80u,
      (w3 & ~0xF00u) | 0x500u,
      w3 | 0xF00u,
      w3 & ~0xF00u,
      w3 ^ 0x1u,
      (w2 & ~0x7000u) | 0x5000u,
      w2,
      w2,
  };
#elif VID_SWEEP == 2
  /* the carrier's offset from the LO (k x 250 kHz: does the ramp follow the LO, i.e. a DC servo
     in the analog chain?), then WLA20 (the AGC/sequencer word b13_open zeroes) as JieLi writes it */
  static const int8_t ifk[SW_N] = {
      6,
      3,
      9,
      2,
      -6,
      4,
      6,
      6,
      6,
      6,
      6,
  };
  volatile uint32_t *reg[SW_N];
  const uint32_t w20 = B13_WLA(20);
  uint32_t val[SW_N];
  for (int v = 0; v < SW_N; v++) reg[v] = &B13_WLA(20), val[v] = w20;
  val[6] = 0xFF4FFFFEu;
  val[7] = 0xFFFFFFFEu;
  val[8] = 0x00B00000u;
#else
  volatile uint32_t *reg[SW_N];
  uint32_t c24 = B13_MDM(0x24u);
  for (int v = 0; v < SW_N; v++) reg[v] = &B13_MDM(0x24u);
  const uint32_t val[SW_N] = {
      c24,
      0x006B4040u,
      c24 & ~0x80000000u,
      c24 & ~0x0000FF00u,
      (c24 & ~0x0000FF00u) | 0x00004000u,
      (c24 & ~0x00FF0000u) | 0x006B0000u,
      c24 & ~0x00FF0000u,
      c24 & ~0x000000FFu,
      c24 & ~0x7F000000u,
      c24,
      c24,
  };
#endif
  for (int pass = 0; pass < VID_SWEEP_PASSES; pass++)
  for (int v = 0; v < SW_N; v++) {
    int got = 0;
    int32_t zs = 0;
    for (int j = 0; j < FV_PROF; j++) sw_sum[j] = 0;
    uint32_t keep = *reg[v];
    *reg[v] = val[v];
#if VID_SWEEP == 2
    b13_tune(VID_KHZ - 250u * (uint32_t)(int32_t)ifk[v]);
#endif
    A->delay_us(2000);
    for (int b = 0; b < VID_SWEEP_N; b++) {
      B13_DST = (uint32_t)(uintptr_t)cap;
      B13_TAP = (words << 16) | (v == SW_N - 2 ? 0u : 1u);
      for (uint32_t spin = 0; B13_TAP > 0xFFFFu; spin++)
        if (spin > 2000000u) {
          *reg[v] = keep;
          return -2;
        }
      if (VID_REV) fv_reverse(cap, (int)words);
#if VID_SWEEP == 2
      if (ifk[v] != 6) fv_retune(cap, (int)words, ifk[v]);
#endif
      int n = fv_front(cap, (int)words, FV_AM);
      fv_sync((const uint16_t *)cap, n, &sy, prof);
      zs += sy.z10;
      if (sy.z10 < 30) continue;
      for (int32_t i = 0; i < sy.lines; i++) {
        int32_t q0 = sy.edge_q + i * FV_LINE_Q - 10 * FV_Q;
        if (q0 < 0 || q0 + FV_PROF * FV_Q >= n * FV_Q) continue;
        for (int j = 0; j < FV_PROF; j++) sw_sum[j] += (uint32_t)fv_at((const uint16_t *)cap, n, q0 + j * FV_Q);
        got++;
      }
      if (stop_asked()) {
        *reg[v] = keep;
        return 1;
      }
    }
    *reg[v] = keep;
#if VID_SWEEP == 2
    b13_tune(VID_KHZ - FV_IF / 1000u);
#endif
    A->delay_us(2000);
    ln_start("vid sweep");
    ln_kv("v", v);
    ln_kv("pass", pass);
    lp = mm_put(lp, " reg=");
    lp = mm_hex(lp, (uint32_t)(uintptr_t)reg[v], 8);
    lp = mm_put(lp, " val=");
    lp = mm_hex(lp, val[v], 8);
    ln_kv("mode", v == SW_N - 2 ? 0 : 1);
#if VID_SWEEP == 2
    ln_kv("ifk", ifk[v]);
#endif
    ln_kv("lines", got);
    ln_kv("z", zs / VID_SWEEP_N);
    ln_end();
    for (int k = 0; k < FV_PROF; k += 32) {
      ln_start("vid prof ");
      lp = mm_int(lp, v);
      *lp++ = ' ';
      lp = mm_int(lp, k);
      *lp++ = ' ';
      for (int j = k; j < k + 32 && j < FV_PROF; j++) lp = mm_hex(lp, got ? sw_sum[j] / (uint32_t)got : 0u, 4);
      ln_end();
    }
  }
  return 0;
}
#endif

/* ---- 2: live on the glass ---- */
#if VID_MODE == 2
static int16_t acc[FV_H][FV_W] __attribute__((aligned(4)));  /* fv_raw pixels integrated; row unseen: [0] -32768 */
#if VID_COLOR
static int8_t acc_u[FV_H / 2][FV_W / 2] __attribute__((aligned(4)));  /* 4:2:0 Cb (3,840 B) */
static int8_t acc_v[FV_H / 2][FV_W / 2] __attribute__((aligned(4)));  /* 4:2:0 Cr (3,840 B) */
#endif
static int32_t g_lo, g_hi = 1;
#if VID_DIRECT && VID_FLYWHEEL
static int16_t dir_r0[FV_W] __attribute__((aligned(4)));     /* first line of a row pair (256 B) */
#endif

#if VID_LCD
/* SPI1 (the panel's bus, br23.h JL_SPI_TypeDef order): CON, BAUD, BUF, ADR, CNT; writing CNT starts
   the DMA from ADR, PND comes up when the last byte is out (as the GPL firmware's strip_send does) */
#define LS_CON  (*(volatile uint32_t *)0x1E1D00u)
#define LS_BAUD (*(volatile uint32_t *)0x1E1D04u)
#define LS_ADR  (*(volatile uint32_t *)0x1E1D0Cu)
#define LS_CNT  (*(volatile uint32_t *)0x1E1D10u)
#define LS_IN     0x1000u
#define LS_CLRPND 0x4000u
#define LS_PND    0x8000u
static int lcd_dma_bad;                  /* the DMA never finished once: px_put from then on */
static uint32_t lcd_dma_n, lcd_dma_spin;
#if !VID_COLOR
static uint16_t gray565_be[64];          /* byte-swapped RGB565 grayscale LUT (128 B, bit-exact for 6-bit G) */

FV_COLD static void lcd_lut_init(void) {
  for (uint32_t g6 = 0; g6 < 64u; g6++) {
    uint32_t g5 = g6 >> 1;
    uint32_t c = g5 << 11 | g6 << 5 | g5;
    gray565_be[g6] = (uint16_t)(c >> 8 | (c & 0xFFu) << 8);
  }
}
#endif

/* Pack one acc[r] row into dst[FV_W] (big-endian RGB565) with 32-bit packed loads/stores */
__attribute__((noinline)) static void lcd_pack_row(int r, uint16_t *dst, int32_t gk) {
  uint32_t *o32 = (uint32_t *)dst;
  if (acc[r][0] == -32768) {
    for (int j = 0; j < FV_W / 2; j++) o32[j] = 0;
    return;
  }
  const uint32_t *a32 = (const uint32_t *)acc[r];
  int32_t lo = g_lo, hi = g_hi;
#if VID_COLOR
  const int8_t *ur = acc_u[r >> 1], *vr = acc_v[r >> 1];
  for (int j = 0; j < FV_W / 2; j++) {
    uint32_t w = a32[j];
    int32_t y0 = (int32_t)fv_grey_q((int16_t)(w & 0xFFFFu), lo, hi, gk);
    int32_t y1 = (int32_t)fv_grey_q((int16_t)(w >> 16), lo, hi, gk);
    int32_t u = ur[j], v = vr[j];
    int32_t dr = (359 * v + 128) >> 8;
    int32_t dg = (88 * u + 183 * v + 128) >> 8;
    int32_t db = (454 * u + 128) >> 8;
    uint32_t c0 = fv_rgb565_from_d(y0, dr, dg, db);
    uint32_t c1 = fv_rgb565_from_d(y1, dr, dg, db);
    c0 = (c0 >> 8) | ((c0 & 0xFFu) << 8);
    c1 = (c1 >> 8) | ((c1 & 0xFFu) << 8);
    o32[j] = c0 | (c1 << 16);
  }
#else
  for (int j = 0; j < FV_W / 2; j++) {
    uint32_t u = a32[j];
    uint32_t g0 = fv_grey_q((int16_t)(u & 0xFFFFu), lo, hi, gk);
    uint32_t g1 = fv_grey_q((int16_t)(u >> 16), lo, hi, gk);
    o32[j] = (uint32_t)gray565_be[g0 >> 2] | ((uint32_t)gray565_be[g1 >> 2] << 16);
  }
#endif
}

/* n bytes from out (already in the panel's byte order) in the open window; 0 if it never finished */
FV_COLD static int lcd_dma(const void *out, uint32_t n) {
  uint32_t baud = LS_BAUD, k = 0;
  LS_CON |= LS_CLRPND;
  LS_CON &= ~LS_IN;
  LS_BAUD = VID_LCD_BAUD;
  LS_ADR = (uint32_t)out;
  LS_CNT = n;
  while (!(LS_CON & LS_PND))
    if (++k > 2000000u) break;           /* ~0.5 s: far past 30 KB at 6 MHz */
  LS_CON |= LS_CLRPND;
  LS_BAUD = baud;
  lcd_dma_n++, lcd_dma_spin += k;
  return k <= 2000000u;
}

#if VID_LCD_OVERLAP
/* Overlapped ping-pong SPI1 DMA (512 B): streams the previous strip one 256-byte row at a time
   while demodulating the current strip. Always closed (px_end + baud restored) before A->poll()
   and before b13_grab(). */
static uint16_t lcd_row[2][FV_W] __attribute__((aligned(4)));
static struct {
  int active, r_cur, r_end, buf_i;
  uint32_t baud_saved;
  int32_t gk;
} lcd_as;

FV_COLD static void lcd_async_start(int r0, int r1) {
  if (lcd_dma_bad || r1 < r0) return;
  lcd_as.gk = fv_grey_k(g_lo, g_hi);
  lcd_pack_row(r0, lcd_row[0], lcd_as.gk);
  A->px_begin(0, r0, FV_W, r1 - r0 + 1);
  lcd_as.baud_saved = LS_BAUD;
  LS_CON |= LS_CLRPND;
  LS_CON &= ~LS_IN;
  LS_BAUD = VID_LCD_BAUD;
  LS_ADR = (uint32_t)lcd_row[0];
  LS_CNT = FV_W * 2u;
  lcd_as.active = 1;
  lcd_as.r_cur = r0 + 1;
  lcd_as.r_end = r1;
  lcd_as.buf_i = 1;
}

static void lcd_async_pump(void) {
  if (!lcd_as.active || lcd_as.r_cur > lcd_as.r_end) return;
  int b = lcd_as.buf_i;
  lcd_pack_row(lcd_as.r_cur, lcd_row[b], lcd_as.gk);   /* pack next row while current row clocks out */
  uint32_t k = 0;
  while (!(LS_CON & LS_PND))
    if (++k > 2000000u) break;
  LS_CON |= LS_CLRPND;
  lcd_dma_n++, lcd_dma_spin += k;
  if (k > 2000000u) {
    lcd_dma_bad = 1;
    LS_BAUD = lcd_as.baud_saved;
    A->px_end();
    lcd_as.active = 0;
    A->say("vid lcd dma never finished: px_put from now on");
    return;
  }
  LS_ADR = (uint32_t)lcd_row[b];
  LS_CNT = FV_W * 2u;
  lcd_as.r_cur++;
  lcd_as.buf_i = b ^ 1;
}

FV_COLD static void lcd_async_finish(void) {
  if (!lcd_as.active) return;
  while (lcd_as.active && lcd_as.r_cur <= lcd_as.r_end) lcd_async_pump();
  if (!lcd_as.active) return;
  uint32_t k = 0;
  while (!(LS_CON & LS_PND))
    if (++k > 2000000u) break;
  LS_CON |= LS_CLRPND;
  LS_BAUD = lcd_as.baud_saved;
  lcd_dma_n++, lcd_dma_spin += k;
  A->px_end();
  lcd_as.active = 0;
  if (k > 2000000u) {
    lcd_dma_bad = 1;
    A->say("vid lcd dma never finished: px_put from now on");
  }
}
#endif
#endif

FV_COLD static void draw_rows(int r0, int r1) {
  if (r1 < r0) return;
  int32_t gk = fv_grey_k(g_lo, g_hi);
  /* the whole run built in the burst's buffer (free between the pixels and the next grab) and sent
     in one go */
  uint16_t *out = (uint16_t *)cap, *o = out;
  if ((uint32_t)(r1 - r0 + 1) * FV_W > cap_words * 2u) r1 = r0 + (int)(cap_words * 2u / FV_W) - 1;
#if VID_LCD
  int dma = !lcd_dma_bad;
#endif
  for (int r = r0; r <= r1; r++) {
#if VID_LCD
    if (dma) {
      lcd_pack_row(r, o, gk);
      o += FV_W;
      continue;
    }
#endif
    if (acc[r][0] == -32768) {
      for (int x = 0; x < FV_W; x++) *o++ = 0;
      continue;
    }
    for (int x = 0; x < FV_W; x++) {
      uint32_t g = fv_grey_q(acc[r][x], g_lo, g_hi, gk);
#if VID_COLOR
      *o++ = fv_yuv_rgb565((int32_t)g, acc_u[r >> 1][x >> 1], acc_v[r >> 1][x >> 1]);
#else
      uint32_t c = (g >> 3) << 11 | (g >> 2) << 5 | (g >> 3);
      *o++ = (uint16_t)c;
#endif
    }
  }
  A->px_begin(0, r0, FV_W, r1 - r0 + 1);
#if VID_LCD
  if (dma && !lcd_dma(out, (uint32_t)(o - out) * 2u)) {
    lcd_dma_bad = 1;
    A->say("vid lcd dma never finished: px_put from now on");
  }
  if (!dma)
#endif
    A->px_put(out, (int)(o - out));
  A->px_end();
}

/* the status line under the picture: 5 x 5 capitals 6 px apart, yellow on near black */
FV_COLD static void status(const char *s) {
  static uint16_t row[FV_W];
  int len = 0;
  while (s[len] && len < FV_W / 6) len++;
  A->px_begin(0, FV_H, FV_W, 8);
  for (int y = 0; y < 8; y++) {
    for (int x = 0; x < FV_W; x++) {
      int c = x / 6, dx = x % 6, gy = y - 2, on = 0;
      if (c < len && dx < 5 && gy >= 0 && gy < 5 && s[c] >= ' ' && s[c] <= '_')
        on = SF_55[s[c] - ' '][gy] >> (4 - dx) & 1;
      row[x] = on ? 0xFFE0u : 0x0841u;
    }
    A->px_put(row, FV_W);
  }
  A->px_end();
}

#if VID_ARM == 1
/* ---- armed with the cable out (as miccodec.c): the backlight (PB7) flashes while a step waits
 * for UP (the screen says so), and the cue tells the bench's Pluto the key
 * came: AG7EW in Morse, an 800 Hz tone on FM at pa 1 on 440.850, where `pluto cue` listens ---- */
#define ARM_PB (*(volatile uint32_t *)0x1E5040u)
#define ARM_BL (1u << 7)
#define CUE_HZ 440850000u
#define CUE_WORD 8260u                   /* 0x71: 800 Hz */
#define CUE_ON 0xBC00u
#define CUE_UNIT_MS 48u
#define CUE_PA 1u
#define CUE_N 52                         /* AG7EW in units of CUE_UNIT_MS, first in bit 0, 1 = tone:
                                            dit 1, dah 3, 1 off after each element, 2 more a letter */
static const uint32_t CUE_UNITS[2] = {0x5771771Du, 0x0001DD11u};

FV_COLD static void arm_show(const char *a, const char *b, const char *c) {
  const char *l[4] = {"FSTV MOUSE", a, b, c};
  A->lines(l, 4);
}

/* -> 1 UP pressed and let go, 0 EXIT, VID_ARM_S gone or the cable's stop. UP, not MENU: MENU
   held a second is image 10's launcher, which stops the module (Jeff's first try, 12-14 04:3xZ) */
FV_COLD static int arm_key(void) {
  uint32_t t0 = A->ms(), bl = ARM_PB & ARM_BL, n = 0;
  int down = 0, rc = 0;
  while (A->ms() - t0 < VID_ARM_S * 1000u) {
    uint32_t k = A->keys() & 0xFFu;
    if (k == MM_KEY_EXIT || A->poll()) break;
    if (k == MM_KEY_UP) down = 1;
    else if (down && k == MM_KEY_NONE) {
      rc = 1;
      break;
    }
    if (++n % 15u == 0) ARM_PB ^= ARM_BL;       /* 300 ms on, 300 ms off */
    A->delay_us(20000);
  }
  ARM_PB = (ARM_PB & ~ARM_BL) | bl;
  return rc;
}

/* before the 13 cm side opens: UP with the cable out, then the cue. -> 1 go on, 0 not started */
__attribute__((noinline)) FV_COLD static int arm_start(void) {
  int on;
  ln_start("vid armed");
  ln_kv("bat", (int32_t)(A->level >= 4 ? A->batt() : 0));
  ln_end();
  arm_show("PULL CABLE", "THEN PRESS", "UP");
  if (!arm_key()) {
    arm_show("NOT STARTED", "", "");
    return 0;
  }
  arm_show("SENDING CUE", "AG7EW 70CM", "");
  A->tune(CUE_HZ, 1);
  A->fd_write(0x71, CUE_WORD);
  A->fd_write(0x70, 0);
  on = A->tx_on(8000, CUE_PA);
  if (!on) {
    for (int i = -4; i < CUE_N; i++) {          /* 4 units of carrier first */
      uint32_t t0 = A->ms();
      A->fd_write(0x70, i >= 0 && (CUE_UNITS[i >> 5] >> (i & 31) & 1u) ? CUE_ON : 0);
      while (A->ms() - t0 < CUE_UNIT_MS) A->delay_us(1000);
    }
    A->fd_write(0x70, 0);
    A->tx_off();
  }
  A->fd_write(0x71, 0);
  A->tune(CUE_HZ, 1);
  ln_start("vid cue");
  ln_kv("rc", on);
  ln_end();
  arm_show("CUE SENT", "WAIT FOR", "THE MOUSE");
  return 1;
}
#endif

FV_COLD static char *put_khz(char *p, uint32_t khz) {      /* 2410000 -> "2410.0" */
  p = mm_int(p, (int32_t)(khz / 1000u));
  *p++ = '.';
  p = mm_int(p, (int32_t)(khz % 1000u / 100u));
  *p = 0;
  return p;
}

FV_COLD static int vid_nstrips(void) {
  if (VID_STRIPS) return VID_STRIPS;
  if (cap_words >= 11850u) return 8;
  if (cap_words >= 9560u) return 10;
  return 12;
}

FV_COLD static int run_live(void) {
  uint32_t khz = VID_KHZ, t_end = A->ms() + VID_RUN_S * 1000u, t_say = A->ms() + 2000u;
  uint32_t phi = 0, per = TQ_FIELD, last_anchor = 0;
  int have_phi = 0, strip = 0, frames = 0, bursts = 0, anchors = 0, locked = 0, integ = VID_INTEG;
  int dir_ok = 0;
  int32_t fr_last = 0;
  uint32_t t_wait = 0, t_grab = 0, t_dsp = 0, t_pix = 0, t_draw = 0;
  int strips_done = 0, d_r0 = FV_H, d_r1 = -1;
  uint32_t d_ticks = 0;                  /* the last draw's T2 ticks */
  int nstrips = vid_nstrips();
  uint32_t strip_lines = (uint32_t)((FV_LAST - FV_FIRST + 1 + nstrips - 1) / nstrips);
#if VID_STRIDE
  uint16_t strip_all = (uint16_t)((1u << nstrips) - 1u);
  uint16_t todo = strip_all;             /* bit (k - 1): picture strips 1..nstrips still to grab this frame */
#else
  int8_t last_strips[VID_RECENT];
  for (int j = 0; j < VID_RECENT; j++) last_strips[j] = -1;
#endif
#if VID_DIRECT && VID_FLYWHEEL
  fv_carr_t carr = {0, 0, 0};            /* carrier (dph) carried across bursts for weak-signal lock */
#endif
  int hold = 0, frozen = 0, k_prev = 0;
  int32_t zlast = 0;
  char st[32], *p;
#if VID_LCD && !VID_COLOR
  lcd_lut_init();
#endif
  for (int r = 0; r < FV_H; r++) acc[r][0] = -32768;
#if VID_COLOR
  for (int cr = 0; cr < FV_H / 2; cr++)
    for (int x = 0; x < FV_W / 2; x++) acc_u[cr][x] = acc_v[cr][x] = 0;
#endif
  draw_rows(0, FV_H - 1);
  while ((int32_t)(A->ms() - t_end) < 0) {
    uint32_t ts, key;
    int32_t first = 1;
    if (A->poll()) return 1;
    key = A->keys();
    {
      int k = (int)(key & 0xFFu);
      if (k != k_prev && k != (int)MM_KEY_NONE) {
        if (k == (int)MM_KEY_EXIT) return 0;
        if (k == (int)MM_KEY_UP || k == (int)MM_KEY_DOWN) {
          khz += k == (int)MM_KEY_UP ? 100u : (uint32_t)-100;
          b13_tune(khz - FV_IF / 1000u);
          have_phi = 0;
#if VID_DIRECT && VID_FLYWHEEL
          carr.have_dph = 0;
#endif
        }
#if VID_FM_KEY
        if (k == 0x32) vid_fm = !vid_fm;               /* 2 */
#endif
        if (k == 0x23 && integ > 0) integ--;           /* 4 */
        if (k == 0x21 && integ < 7) integ++;           /* 6 */
      }
      k_prev = k;
      hold = (key & MM_PTT_A) != 0;
    }
    if (VID_FREEZE_S && !frozen && (int32_t)(A->ms() - (t_end - VID_RUN_S * 1000u + VID_FREEZE_S * 1000u)) >= 0) {
      if (d_r1 >= d_r0) {
        draw_rows(d_r0, d_r1);
        d_r0 = FV_H, d_r1 = -1;
      }
      frozen = 1;                         /* the picture held, and said */
      ln_start("vid frozen");
      ln_kv("frames", frames);
      ln_end();
      fv_levels32(&acc[0][0], FV_H * FV_W, &g_lo, &g_hi);
      ln_start("vid levels");
      ln_kv("lo", g_lo);
      ln_kv("hi", g_hi);
      ln_end();
      for (int r = 0; r < FV_H; r++) {   /* 8 bits a pixel, a row in two halves */
        for (int h = 0; h < 2; h++) {
          ln_start("vid pic ");
          lp = mm_int(lp, r);
          *lp++ = ' ';
          lp = mm_int(lp, h);
          *lp++ = ' ';
          for (int x = h * 64; x < h * 64 + 64; x++)
            lp = mm_hex(lp, acc[r][0] == -32768 ? 0u : fv_grey(acc[r][x], g_lo, g_hi), 2);
          ln_end();
        }
        if (A->poll()) return 1;
      }
#if VID_COLOR
      for (int cr = 0; cr < FV_H / 2; cr++) {   /* 4:2:0 signed int8 chroma rows (2 hex a byte, 64 bytes/row) */
        ln_start("vid u ");
        lp = mm_int(lp, cr);
        *lp++ = ' ';
        for (int x = 0; x < FV_W / 2; x++) lp = mm_hex(lp, (uint8_t)acc_u[cr][x], 2);
        ln_end();
        ln_start("vid v ");
        lp = mm_int(lp, cr);
        *lp++ = ' ';
        for (int x = 0; x < FV_W / 2; x++) lp = mm_hex(lp, (uint8_t)acc_v[cr][x], 2);
        ln_end();
        if (A->poll()) return 1;
      }
#endif
    }
    if (frozen || hold) continue;
    /* where the next burst goes: strip 0 from line 1 (to see the V-sync), strips 1..nstrips from
       line FV_FIRST - 2 + strip_lines * (k - 1). */
    int prev_r0 = FV_H, prev_r1 = -1;
    if (have_phi) {
      uint32_t now = t2_now() << 8, target = 0;
      int32_t ahead = 0x7FFFFFFF;
      /* When overlapping SPI1 DMA with demod, we don't need draw lead time before grab! */
#if VID_LCD && VID_LCD_OVERLAP
      int use_ovl = !lcd_dma_bad;
#else
      int use_ovl = 0;
#endif
      int32_t lead = 3 * 256 + (!use_ovl && d_r1 >= d_r0 ? (int32_t)(d_ticks + 1u) * 256 : 0);
      int pick = 0;
#if VID_STRIDE
      if (!todo) todo = strip_all;
      int need_anchor = (int32_t)(now - last_anchor) >= VID_ANCHOR_FIELDS * (int32_t)TQ_FIELD;
      for (int k = need_anchor ? 0 : 1; k <= nstrips; k++) {
        if (k > 0 && !(todo & (1u << (k - 1)))) continue;
        uint32_t sl = k == 0 ? 1u : (uint32_t)(FV_FIRST - 2) + strip_lines * (uint32_t)(k - 1);
        uint32_t tg = phi + (sl - 2u) * TQ_LINE;
        int32_t a = (int32_t)(tg - now);
        while (a < lead) a += (int32_t)per, tg += per;
        while (a >= (int32_t)per + lead) a -= (int32_t)per, tg -= per;
        if (a < ahead) ahead = a, target = tg, pick = k;
      }
      if (pick > 0) todo &= (uint16_t)~(1u << (pick - 1));
#else
      for (int k = 0; k <= nstrips; k++) {
        int recent = 0;
        for (int j = 0; j < VID_RECENT; j++) recent |= last_strips[j] == k;
        if (recent) continue;
        if (k == 0 && (int32_t)(now - last_anchor) < VID_ANCHOR_FIELDS * (int32_t)TQ_FIELD) continue;
        uint32_t sl = k == 0 ? 1u : (uint32_t)(FV_FIRST - 2) + strip_lines * (uint32_t)(k - 1);
        uint32_t tg = phi + (sl - 2u) * TQ_LINE;
        int32_t a = (int32_t)(tg - now);
        while (a < lead) a += (int32_t)per, tg += per;
        while (a >= (int32_t)per + lead) a -= (int32_t)per, tg -= per;
        if (a < ahead) ahead = a, target = tg, pick = k;
      }
      for (int j = VID_RECENT - 1; j > 0; j--) last_strips[j] = last_strips[j - 1];
      last_strips[0] = (int8_t)pick;
#endif
      strip = pick;
      uint32_t start_line = strip == 0 ? 1u : (uint32_t)(FV_FIRST - 2) + strip_lines * (uint32_t)(strip - 1);
      if (d_r1 >= d_r0) {
        if (use_ovl) {
          prev_r0 = d_r0, prev_r1 = d_r1;
          d_r0 = FV_H, d_r1 = -1;
        } else {
          uint32_t td0 = t2_now();
          draw_rows(d_r0, d_r1);
          d_r0 = FV_H, d_r1 = -1;
          d_ticks = t2_now() - td0;
          t_draw += d_ticks;
        }
      }
      uint32_t tw0 = t2_now();
      int spun = (int32_t)((tw0 << 8) - target) < 0;
      while ((int32_t)((t2_now() << 8) - target) < 0) {}
      t_wait += t2_now() - tw0;
      first = (int32_t)start_line - 1;
#if VID_FLYWHEEL
      if (spun) {                         /* started on a T2 edge: the lines' phase is known to a few samples */
        int32_t d = (int32_t)(phi - ((t2_now() << 8) + 30u)) % (int32_t)TQ_LINE;
        if (d < 0) d += TQ_LINE;
        sync_hint = (d / 4 + 2) % (FV_PROF - 1);   /* Q8 ticks -> 3 MS/s samples; the box ~2 after the edge */
      }
#else
      (void)spun;
#endif
    }
    uint32_t bw = cap_words;
    if (have_phi && strip != 0) {
      uint32_t need = ((strip_lines + 2u) * FV_LINE_H + 256u) & ~3u;
      if (need < bw) bw = need;
    }
    uint32_t tb0 = t2_now();
    if (grab(bw, &ts) < 0) return -2;
    bursts++;
    t_grab += t2_now() - tb0;
    /* Start overlapped SPI1 DMA of previous strip right after grab completes (no bus clash with tap) */
#if VID_LCD && VID_LCD_OVERLAP
    if (prev_r1 >= prev_r0) {
      uint32_t td0 = t2_now();
      lcd_async_start(prev_r0, prev_r1);
      t_draw += t2_now() - td0;
    }
#else
    (void)prev_r0, (void)prev_r1;
#endif
    tb0 = t2_now();
    {
      int32_t fr_ms = 0;
      int n = 0, used_direct = 0;
      int r0 = FV_H, r1 = -1;
#if VID_DIRECT && VID_FLYWHEEL
      if (have_phi && strip != 0 && !vid_fm && VID_DET == FV_AMFX && sync_hint >= 0) {
        uint32_t m0 = A->ms();
        if (fv_direct_sync(cap, (int)bw, sync_hint, &sy, prof, &carr)) {
#if VID_COLOR
          fv_direct_color_ph(cap, (int)bw, &sy, &carr);
#endif
          used_direct = 1;
          dir_ok++;
          fr_ms = (int32_t)(A->ms() - m0);
          sync_hint = -1;
        } else {
          sync_fb++;
          sync_hint = -1;
        }
      }
#endif
      if (!used_direct) n = demod(bw, &fr_ms, 0);
      fr_last = fr_ms;
      t_dsp += t2_now() - tb0;
      tb0 = t2_now();
      zlast = sy.z10;
      if (!sy.ok) {
        locked = 0;
        if (have_phi && (int32_t)((ts << 8) - last_anchor) > 64 * TQ_FIELD) {
          have_phi = 0;
#if VID_DIRECT && VID_FLYWHEEL
          carr.have_dph = 0;
#endif
        }
#if VID_LCD && VID_LCD_OVERLAP
        uint32_t td0 = t2_now();
        lcd_async_finish();
        t_draw += t2_now() - td0;
#endif
        continue;
      }
      /* each line's start in Q8 ticks: the burst's start, then 1/128 tick a word */
      uint32_t t0q = (ts << 8) + 30u;
      if (sy.vline >= 0) {                 /* an anchor: line 1's time, and the field's length */
        uint32_t ph = t0q + (uint32_t)((sy.edge_q + sy.vline * FV_LINE_Q) / 64) - 3u * TQ_LINE;
        if (have_phi) {
          int32_t d = (int32_t)(ph - phi), nf = (d + (int32_t)per / 2) / (int32_t)per;
          if (nf > 0 && nf < 64) {
            int32_t pn = d / nf;
            if (pn > TQ_FIELD - TQ_FIELD / 2000 && pn < TQ_FIELD + TQ_FIELD / 2000)
              per = (uint32_t)((int32_t)per + (pn - (int32_t)per) / 4);
          }
        }
        phi = ph;
        last_anchor = ph;
        have_phi = 1;
        anchors++;
      }
      locked = have_phi;
#if VID_DIRECT && VID_FLYWHEEL
      if (used_direct) {
        int pend_r = -1;
#if VID_COLOR
        int kc = integ > 2 ? 2 : integ;
#endif
        for (int32_t i = 0; i < sy.lines; i++) {
          uint32_t tl = t0q + (uint32_t)((sy.edge_q + i * FV_LINE_Q) / 64);
          int32_t d = (int32_t)(tl - phi) % (int32_t)per;
          if (d < 0) d += (int32_t)per;
          int32_t lnum = (d + TQ_LINE / 2) / TQ_LINE % FV_LINES + 1;
          if (lnum < FV_FIRST || lnum > FV_LAST) continue;
          int r = (lnum - FV_FIRST) / 2;
#if VID_COLOR
          int8_t *cacc = ((lnum - FV_FIRST) & 1) ? acc_v[r >> 1] : acc_u[r >> 1];
          int c_first = acc[r & ~1][0] == -32768 && acc[(r & ~1) + 1][0] == -32768;
          if (pend_r == r) {
            if (fv_direct_line_acc_color(cap, (int)bw, &carr, &sy, i, dir_r0, acc[r], integ, acc[r][0] == -32768,
                                         cacc, kc, c_first)) {
              pend_r = -1;
              if (r < r0) r0 = r;
              if (r > r1) r1 = r;
#if VID_LCD && VID_LCD_OVERLAP
              lcd_async_pump();
#endif
              continue;
            }
          }
          if (pend_r >= 0) {
            fv_acc_one(acc[pend_r], dir_r0, integ, acc[pend_r][0] == -32768);
            if (pend_r < r0) r0 = pend_r;
            if (pend_r > r1) r1 = pend_r;
#if VID_LCD && VID_LCD_OVERLAP
            lcd_async_pump();
#endif
            pend_r = -1;
          }
          if (fv_direct_line_color(cap, (int)bw, &carr, &sy, i, dir_r0, cacc, kc, c_first)) pend_r = r;
#elif VID_HALF_LINES
          if ((lnum - FV_FIRST) & 1) continue;
          if (fv_direct_line(cap, (int)bw, &carr, &sy, i, dir_r0)) {
            fv_acc_one(acc[r], dir_r0, integ, acc[r][0] == -32768);
            if (r < r0) r0 = r;
            if (r > r1) r1 = r;
#if VID_LCD && VID_LCD_OVERLAP
            lcd_async_pump();
#endif
          }
#else
          if (pend_r == r) {
            if (fv_direct_line_acc(cap, (int)bw, &carr, &sy, i, dir_r0, acc[r], integ, acc[r][0] == -32768)) {
              pend_r = -1;
              if (r < r0) r0 = r;
              if (r > r1) r1 = r;
#if VID_LCD && VID_LCD_OVERLAP
              lcd_async_pump();
#endif
              continue;
            }
          }
          if (pend_r >= 0) {
            fv_acc_one(acc[pend_r], dir_r0, integ, acc[pend_r][0] == -32768);
            if (pend_r < r0) r0 = pend_r;
            if (pend_r > r1) r1 = pend_r;
#if VID_LCD && VID_LCD_OVERLAP
            lcd_async_pump();
#endif
            pend_r = -1;
          }
          if (fv_direct_line(cap, (int)bw, &carr, &sy, i, dir_r0)) pend_r = r;
#endif
        }
        if (pend_r >= 0) {
          fv_acc_one(acc[pend_r], dir_r0, integ, acc[pend_r][0] == -32768);
          if (pend_r < r0) r0 = pend_r;
          if (pend_r > r1) r1 = pend_r;
        }
      } else
#endif
      {
        for (int32_t i = 0; i < sy.lines; i++) {
          int32_t lnum;
          if (have_phi) {                   /* the line's number from its time since line 1 */
            uint32_t tl = t0q + (uint32_t)((sy.edge_q + i * FV_LINE_Q) / 64);
            int32_t d = (int32_t)(tl - phi) % (int32_t)per;
            if (d < 0) d += (int32_t)per;
            lnum = (d + TQ_LINE / 2) / TQ_LINE % FV_LINES + 1;
          } else {
            lnum = fv_field_line(&sy, i, first);
          }
          if (lnum < FV_FIRST || lnum > FV_LAST) continue;
          int r = (lnum - FV_FIRST) / 2;
          fv_raw_acc((const uint16_t *)cap, n, &sy, i, acc[r], integ, acc[r][0] == -32768);
          if (r < r0) r0 = r;
          if (r > r1) r1 = r;
#if VID_LCD && VID_LCD_OVERLAP
          if ((i & 1) == 1) lcd_async_pump();
#endif
        }
      }
      t_pix += t2_now() - tb0;
      tb0 = t2_now();
#if VID_LCD && VID_LCD_OVERLAP
      lcd_async_finish();                   /* finish previous strip strictly before A->poll() or draw */
#endif
      if (r0 < d_r0) d_r0 = r0;             /* rows to draw on the next pass */
      if (r1 > d_r1) d_r1 = r1;
      if (!have_phi && d_r1 >= d_r0) {      /* no strip to wait for: now */
        draw_rows(d_r0, d_r1);
        d_r0 = FV_H, d_r1 = -1;
      }
      t_draw += t2_now() - tb0;
      if (have_phi && strip != 0 && ++strips_done >= nstrips) {   /* a frame: all picture strips' worth */
        strips_done = 0, frames++;
        fv_levels32_fast(&acc[0][0], FV_H * FV_W, &g_lo, &g_hi);
      }
    }
    if ((int32_t)(A->ms() - t_say) >= 0) {
      static int frames_said;
      int32_t f10 = (frames - frames_said) * 10000 / 2000;
      frames_said = frames;
      t_say += 2000u;
      ln_start("vid");
      ln_kv("fps", f10);
      ln_kv("lock", locked);
      ln_kv("z", zlast);
      ln_kv("bursts", bursts);
      ln_kv("anchors", anchors);
      ln_kv("per", (int32_t)per);
      ln_kv("fr", fr_last);
      ln_kv("dir", dir_ok);
      ln_kv("fb", sync_fb);
      ln_kv("wait", (int32_t)(t_wait * 2133u / 100000u));   /* ms of the 2 s spent so (T2 ticks 21.33 us) */
      ln_kv("grab", (int32_t)(t_grab * 2133u / 100000u));
      ln_kv("dsp", (int32_t)(t_dsp * 2133u / 100000u));
      ln_kv("pix", (int32_t)(t_pix * 2133u / 100000u));
      ln_kv("draw", (int32_t)(t_draw * 2133u / 100000u));
      t_wait = t_grab = t_dsp = t_pix = t_draw = 0;
      ln_end();
      p = put_khz(st, khz);
      p = mm_put(p, VID_COLOR ? " CLR " : (vid_fm ? " FM " : " AM "));
      p = mm_put(p, locked ? "LOCK " : "SCAN ");
      p = mm_int(p, f10 / 10);
      *p++ = '.';
      p = mm_int(p, f10 % 10);
      p = mm_put(p, " Z");
      mm_int(p, zlast / 10);
      status(st);
    }
  }
  return 0;
}
#endif

#if VID_CLK
#define HS_CLK_MHZ VID_CLK
#define hs_say(t) A->say(t)
#include "hs_clk.h"
#endif

#if VID_CLKD
/* System clock raised without clk_early_init (which deafens 13 cm, run mini-13cm-vid-s):
 * Runs r4d1c/r4d2/r4d3 proved PLL is already at 480 MHz (c2=0x0ce0 = 192M/4 = 48 MHz) and
 * CLK_CON2 switched PLL_SYS to 96 MHz (c2=0x0cd0) / 120 MHz (c2=0x0ce3) without deafening 13 cm,
 * while setting SYS_DIV=0x1100 (/2) or 0x2200 (/3) divided the CPU right back to 48 / 40 MHz!
 *   VID_CLKD=1/2/3: original probes (kept for reference).
 *   VID_CLKD=4: 96 MHz (c2=0x0cd0), SYS_DIV=0x0100 (lsb=/2 -> 48 MHz, sfc=/1).
 *   VID_CLKD=5: 96 MHz (c2=0x0cd0), SYS_DIV=0x1000 (lsb=/1, sfc=/2 -> 48 MHz).
 *   VID_CLKD=6: 120 MHz (c2=0x0ce3), SYS_DIV=0x0200 (lsb=/3 -> 40 MHz, sfc=/1). */
#define FC_CON0 (*(volatile uint32_t *)0x1E000Cu)
#define FC_DIV  (*(volatile uint32_t *)0x1E0008u)
#define FC_CON2 (*(volatile uint32_t *)0x1E0014u)
#define FC_PLL0 (*(volatile uint32_t *)0x1E0040u)
#define FC_PLL1 (*(volatile uint32_t *)0x1E0044u)
static uint32_t fc_con0, fc_div0, fc_con2;
static void fc_say_regs(const char *tag) {
  ln_start(tag);
  lp = mm_put(lp, " c0="); lp = mm_hex(lp, FC_CON0, 8);
  lp = mm_put(lp, " dv="); lp = mm_hex(lp, FC_DIV, 8);
  lp = mm_put(lp, " c2="); lp = mm_hex(lp, FC_CON2, 8);
  lp = mm_put(lp, " p0="); lp = mm_hex(lp, FC_PLL0, 8);
  lp = mm_put(lp, " p1="); lp = mm_hex(lp, FC_PLL1, 8);
  ln_end();
}
FV_COLD static int fast_clk(void) {
  uint32_t c0 = FC_CON0, dv = FC_DIV, c2 = FC_CON2;
  uint32_t nc2 = c2, ndv = dv;
  fc_con0 = c0, fc_div0 = dv, fc_con2 = c2;
  fc_say_regs("vid clkd pre");
#if VID_CLKD == 2
  {
    uint32_t lsb = (dv >> 8) & 7u, sfc = (dv >> 12) & 7u;
    if (lsb > 3u || sfc > 3u) return 0;
    nc2 = (c2 & ~0x3Fu) | (4u << 2) | 0u;  /* 192 MHz / 2 = 96 MHz */
    ndv = (dv & ~0x77FFu) | (2u * lsb + 1u) << 8 | (2u * sfc + 1u) << 12;
  }
#elif VID_CLKD == 3
  nc2 = (c2 & ~0x3Fu) | (8u << 2) | 3u;  /* 480 MHz / 4 = 120 MHz */
  ndv = (dv & ~0x77FFu) | (2u << 8) | (2u << 12);   /* lsb/sfc = 120 / 3 = 40 MHz */
#elif VID_CLKD == 4
  nc2 = (c2 & ~0x3Fu) | (4u << 2) | 0u;  /* 192 MHz / 2 = 96 MHz */
  ndv = (dv & ~0x77FFu) | (1u << 8);     /* lsb = 48 MHz (/2), sfc = /1 */
#elif VID_CLKD == 5
  nc2 = (c2 & ~0x3Fu) | (4u << 2) | 0u;  /* 192 MHz / 2 = 96 MHz */
  ndv = (dv & ~0x77FFu) | (1u << 12);    /* lsb = /1, sfc = 48 MHz (/2) */
#elif VID_CLKD == 6
  nc2 = (c2 & ~0x3Fu) | (8u << 2) | 3u;  /* 480 MHz / 4 = 120 MHz */
  ndv = (dv & ~0x77FFu) | (2u << 8);     /* lsb = 40 MHz (/3), sfc = /1 */
#else
  {
    static const uint8_t d0[4] = {1, 2, 4, 8}, d1[4] = {1, 3, 5, 7};
    uint32_t hsb = dv & 0xFFu, lsb = (dv >> 8) & 7u, sfc = (dv >> 12) & 7u;
    if (lsb > 3u || sfc > 3u) return 0;
    if (hsb > 0u && ((hsb + 1u) & 1u) == 0u) {
      ndv = (dv & ~0x77FFu) | ((hsb + 1u) / 2u - 1u) | (2u * lsb + 1u) << 8 | (2u * sfc + 1u) << 12;
    } else {
      uint32_t idx = (c2 >> 2) & 15u, want = (uint32_t)d0[idx >> 2] * d1[idx & 3u], nidx = 99u;
      for (uint32_t i = 0; i < 16u; i++)
        if ((uint32_t)d0[i >> 2] * d1[i & 3u] * 2u == want) nidx = i;
      if (nidx == 99u) {
        A->say("vid clkd skip");
        return 0;
      }
      nc2 = (c2 & ~0x3Cu) | (nidx << 2);
      ndv = (dv & ~0x7700u) | (2u * lsb + 1u) << 8 | (2u * sfc + 1u) << 12;
    }
  }
#endif
  FC_CON0 = c0 & ~0xCu;
  FC_CON0 = (FC_CON0 & ~0x1C0u) | 0x100u;
  FC_DIV = ndv;                          /* the slow buses first, so nothing runs over */
  FC_CON2 = nc2;
  FC_PLL1 |= 0x1F000000u;                /* PLL outputs enabled, as __hw_pll_all_oe */
  FC_CON0 |= 0x1C0u;                     /* [8:6] = 7 (PLL_SYS_CLK) */
  if (VID_CLKD == 1) FC_CON0 = (FC_CON0 & ~0xCu) | (c0 & 0xCu);
  fc_say_regs("vid clkd now");
  return 1;
}
FV_COLD static void slow_clk(void) {
  uint32_t c0 = FC_CON0;
  FC_CON0 = c0 & ~0xCu;
  FC_CON0 = (FC_CON0 & ~0x1C0u) | 0x100u;
  FC_CON2 = fc_con2;
  FC_DIV = fc_div0;
  FC_CON0 = (FC_CON0 & ~0x1CCu) | (fc_con0 & 0x1CCu);
}
#endif

#if VID_SPEED
/* how fast this CPU runs a plain loop, a pass over the arena, one over the statics and the front
   end, in us: before b13_open and after (does the radio's set-up slow the clock?) */
FV_COLD static void speed(const char *tag) {
  uint32_t t, rep;
  volatile uint32_t x = 1;
  uint32_t s = 0;
  ln_start("vid speed ");
  lp = mm_put(lp, tag);
  t = A->ms();
  for (uint32_t i = 0; i < 200000u; i++) x = x * 3u + 1u;
  ln_kv("loop200k", (int32_t)(A->ms() - t));
  t = A->ms();
  for (rep = 0; rep < 8u; rep++)
    for (uint32_t i = 0; i < cap_words; i++) s += cap[i];
  ln_kv("cap8", (int32_t)(A->ms() - t));
  t = A->ms();
  for (rep = 0; rep < 512u; rep++)
    for (uint32_t i = 0; i < FV_PROF; i++) s += prof[i];
  ln_kv("stat512", (int32_t)(A->ms() - t));
  for (uint32_t i = 0; i < cap_words; i++) cap[i] = i * 2654435761u;
  t = A->ms();
  fv_front(cap, (int)cap_words, FV_AMF);
  ln_kv("amf", (int32_t)(A->ms() - t));
  for (uint32_t i = 0; i < cap_words; i++) cap[i] = i * 2654435761u;
  t = A->ms();
  fv_front(cap, (int)cap_words, FV_AM);
  ln_kv("am", (int32_t)(A->ms() - t));
  ln_kv("s", (int32_t)(s & 1u));
  ln_end();
}
#endif

FV_COLD int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  int rc;
  A = api;
  cap = (uint32_t *)(((uintptr_t)ram + 7u) & ~(uintptr_t)7u);
  cap_words = (ram_len - 8u) / 4u;
  if (cap_words > VID_WORDS) cap_words = VID_WORDS;
  t2_last = T2_CNT & 0xFFFFu;
#if VID_SPEED
  speed("pre");
#endif
#if VID_CLK || VID_CLKD
#if VID_CLK
  hs_clk_start();
#else
  int fc_on = fast_clk();
#endif
  {                                       /* T2 (the strip timing) against the image's ms clock */
    uint32_t m0 = A->ms(), t0;
    while (A->ms() == m0) {}
    m0 = A->ms(), t0 = t2_now();
    while (A->ms() - m0 < 200u) t2_now();
    ln_start("vid clk t2_200ms=");
    lp = mm_int(lp, (int32_t)(t2_now() - t0));
    ln_end();
  }
#if VID_SPEED
  speed("clk");
#endif
#endif
#if VID_ARM == 1
  if (!arm_start()) return -3;
#elif VID_ARM == 2
  {
    arm_t a;
    arm_cfg_t c;
    c.name = "FSTV";
    c.wait_s = VID_ARM_S;
    c.hz = 440850000u;
    c.dtmf = 1;
    c.clear_dbm = 0;
    c.cue = 0;
    c.cable_out = 0;
    arm_init(&a, A);
    if (arm_go(&a, &c) == ARM_NO) return -3;      /* nothing of the test has run */
  }
#endif
#if VID_CPU_MHZ
  int mhz_now = cpu_clk_set(A, VID_CPU_MHZ);
#endif
  b13_open();
  b13_tune(VID_KHZ - FV_IF / 1000u);
#if VID_SPEED
  speed("rf");
#endif
  ln_start("vid ready");
  ln_kv("khz", (int32_t)VID_KHZ);
  ln_kv("lo", (int32_t)(VID_KHZ - FV_IF / 1000u));
  ln_kv("words", (int32_t)cap_words);
  ln_kv("ram", (int32_t)ram_len);
#if VID_MODE == 2
  ln_kv("strips", vid_nstrips());
#endif
#if VID_CPU_MHZ
  ln_kv("mhz", mhz_now);
#endif
  lp = mm_put(lp, VID_COLOR ? " mode=color" : (vid_fm ? " mode=fm" : " mode=am"));
  ln_end();
  {                                       /* the floor before any picture: one grab through it all */
    int32_t tk = grab(cap_words, 0), fr = 0, sm = 0;
    say_levels(cap_words, tk);
    if (tk >= 0) {
      demod(cap_words, &fr, &sm);
      say_sync(-1, fr, sm);
    }
  }
  for (uint32_t t = A->ms(); A->ms() - t < VID_WAIT_S * 1000u;)
    if (stop_asked()) break;
#if VID_MODE == 0
  rc = run_probe();
#elif VID_MODE == 1
  rc = run_strips();
#elif VID_MODE == 3
  rc = run_raw();
#elif VID_MODE == 4
  rc = run_sweep();
#else
  rc = run_live();
#endif
  b13_close();
#if VID_CPU_MHZ
  cpu_clk_restore(A);
#endif
#if VID_CLK
  hs_clk(48000000u);
#endif
#if VID_CLKD
  if (fc_on) slow_clk();
#endif
#if VID_MODE == 2 && VID_LCD
  ln_start("vid lcd");
  ln_kv("dma", (int32_t)lcd_dma_n);
  ln_kv("spin", lcd_dma_n ? (int32_t)(lcd_dma_spin / lcd_dma_n) : 0);
  ln_kv("bad", lcd_dma_bad);
  ln_end();
#endif
#if VID_ARM == 1
  arm_show("DONE", "PLUG CABLE", "THEN PRESS UP");
  arm_key();
  arm_show("DONE", "", "");
#endif
  ln_start("vid end");
  ln_kv("rc", rc);
  ln_end();
  return rc;
}
