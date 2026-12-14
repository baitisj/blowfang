/* surf.c: band surfing on the UV-5R Mini, as a RAM module. Receive only.
 *
 * This is the UV-21's SURF (radios/uv21/surf/uv21_surf.c: the K6's SURF turned on its side,
 * the frequency axis down the screen with the highest frequency at the top), on the Mini's
 * 128 x 128 glass. Jeff, 2026-12-07: "Since we only have up and down keys, the frequency axis
 * needs to run vertically here." The sweep, the floor, the carets, the jumps, the history
 * strip and every key's meaning are that file's, included below and not copied; what is the
 * Mini's own is here:
 *
 *   The screen. This panel's colour stripes lie above one another, blue on top, then green,
 *   then red (Jeff's eye and his macro photo, 2026-12-07, with mod/stripes.c), so a pixel row
 *   is three rows of stripes, and SURF draws on those:
 *     - A bin is two stripes, not the UV-21's two pixel rows: 127 bins (the UV-21 has 63) in
 *       85 pixel rows, twice the detail along the frequency axis on a smaller glass. A bar
 *       lights its two stripes and nothing else, so a bar's colour no longer says how strong
 *       it is (its length does) but where in its row it lies. Jeff picked this of three
 *       samples and said: "I'm willing to sacrifice color fidelity to gain resolution".
 *     - The history strip has the same 127 bins: a bin's two stripes are as bright as the
 *       signal was strong (his words: "multiply the pixel bin values to produce some degree
 *       of grayscale colors which represent the signal intensity and then can be drawn as a
 *       waterfall on the right"). A wide signal is grey to white; a narrow one takes the
 *       colour of its stripes.
 *     - The small text (the title, the bottom line, the axis's labels) is 32 letters a line
 *       as on the UV-21, by its means turned a quarter: the UV-21's 5 x 5 letters put their
 *       columns on its panel's stripes; here the rows go on the stripes, two a font row, and
 *       the columns are whole pixels: letters three dots wide in a cell of 4 x 6 pixels (his
 *       pick of three widths: "1 was still nice and readable").
 *   The frequency is in the tall digits.
 *
 *   The keys. The keypad's keys do what the UV-21's do (the list at the top of uv21_surf.c).
 *   The Mini has no three side keys but two PTT keys and one side key, and this image cannot
 *   transmit, so down the radio's side: the upper PTT jumps to the next peak up, the lower
 *   PTT is the next band (held: CUSTOM centred here), the side key jumps to the next peak
 *   down. The minus key in the top row is the next band too (where Jeff looked for it,
 *   2026-12-07). UP and DOWN repeat while held; # MENU, minus and the lower PTT have a long
 *   press (1 s).
 *
 *   The receiver. The image's tune (the only way a module may move the chip) takes 30 ms and
 *   switches the audio off each time, so a sweep is slower than the UV-21's (a bin about
 *   35 ms) and the audio is put back after a tune when SURF had it on. A quicker tune for
 *   modules is the image's to give, at its next flash.
 *
 *   The second receiver (-D SURF_FM=1; Jeff 2026-12-10: "Could any of this add to SURF?" ...
 *   "why not do it all?"): the AC695N's own FM receiver (mod/fm_rx.h: 65-189 MHz, 1.25 m on its
 *   LO's 3rd harmonic, a channel filter and a free-running power estimate we own), beside the
 *   BK4829 SURF sweeps with:
 *     - DUAL WATCH: it parks on a watch channel (FMW_KHZ, 145.750 by default) while SURF sweeps
 *       on; a signal there (FMW_DB over its floor for 50 ms) lights the mark right of the level
 *       (dark green: watching, red: active) and says "fmw on 145.7500 PW FLOOR" / "fmw off".
 *       Key 2 moves the watch to SURF's middle (when the FM receiver reaches it).
 *     - FM ZOOM (key 6, again or EXIT to leave; SURF waits meanwhile): a live view of 81 bins
 *       around SURF's middle (or the watch channel), bars on the left and a waterfall rolling
 *       right of them, +-100 kHz (2.5 kHz bins), +-500 kHz or +-2 MHz (all of 2 m, 50 kHz bins)
 *       with 1 / 3, UP / DOWN move it, 2 makes its middle the watch. ~20-25 sweeps a second.
 *     - I/Q PAN (-D SURF_IQ=1, in FM ZOOM's place on key 6; Jeff 2026-12-11: "a very useful pan
 *       adapter using hardware fft"): the receiver's complex I/Q, 512-point spectra by the chip's
 *       FFT block, +-50 kHz to +-2 MHz, bars and a coloured waterfall (below, mod/iqpan_core.h).
 *     - SURF FROM THE FFT (-D SURF_FFT=1, with SURF_IQ; Jeff 2026-12-11, of the pan: "this port
 *       is missing a lot of features"): SURF itself, every key, the strip and the carets its own,
 *       with its levels off the middle read from the receiver's spectra wherever it tunes
 *       directly (ff_level, below); the BK4829 stays on the middle and plays. No watch.
 *   The FM receiver's clocks stay changed until the radio resets, so this build ends by the
 *   watchdog's reset (its run: "expect": "hung"). Its lines: "fm ok", "fmw ...", "fz ...".
 *
 * It runs until the cable asks it to stop (BFMX) or the radio is switched off (built with
 * -D SURF_RUN_S=n, for n seconds), and returns the listening frequency in kHz. Lines on the cable are SURF's own ("surf 70cm 440.850 25k",
 * "sel ...", "wake ...", "end sw=N").
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "surf_fonts.h"

/* ---- the screen: 128 x 128 (uv21_surf.c says what each of these is) ---- */
#define SURF_LAYOUT
#define SCR_H 128
#define BH 1
#define TITLE_H 8
#define TITLE_CH 31
#define TITLE_PRE "SURF "
#define FREQ_Y 9
#define FREQ_H 21
#define FREQ_FONT 2
#define DBX 94
#define LVL_OFF "\ndBm"
#define LVL_ON "\nRX"
#define LBL_FONT 0
#define LBL_UP 3
#define BY 33
#define MSG_Y 120
#define MSG_H 8
#define TUNE_HINT "*-POINT #-ENTER DN-DEL EXIT-QUIT"

/* the bins: two colour stripes each, so three bins in two pixel rows. 127 of them take 254
   stripes, the 85 rows from BY. The scale's two tables for that many bins are from
   tools/surf_lens.py (fit 63 16; its check reads them here): the last bin on the span, bin
   16 on 20 kHz (20.5 at +-5 MHz, 21 at +-10, 19.5 at +-25). */
#define SF_BINS
#define NB 128
#define NV 127
#define C 63
#define KI 16
static const uint16_t LK[] = {39, 165, 246, 323, 420, 491, 560, 665};
static const uint16_t LG[] = {62591, 11597, 6668, 4334, 2742, 2050, 1601, 982};
#define SF_SUB_EVEN             /* (with twice the bins, twice as many are 20 to 40 kHz wide) */
#define BINS_H 85
#define BINY(i) (BY + 2 * (NV - 1 - (i)) / 3)   /* the row of bin i's first stripe */
#define SURF_OWN_ROWS

/* the image's 30 ms tune: a look at the listening frequency and at the wake channel cost a
   sweep more than they do on the UV-21, so they come less often */
#define CHK_MS 400
#define WAKE_MS 2000

/* -D SURF_FFT=1 (with SURF_IQ): SURF's bins from the FM receiver's I/Q spectra (ff_level,
   below) wherever it reaches directly (65-189 MHz), the BK4829 kept on the middle, playing */
#ifndef SURF_FFT
#define SURF_FFT 0
#endif
#if SURF_FFT
static uint8_t surf_hk;         /* the last read was ff_level's: dbm() gives surf_hk_dbm */
static int surf_hk_dbm;
static uint32_t surf_bk_lo;     /* where read_hz left the BK4829 (0: not known): the middle's
                                   reads with it there neither retune it nor hush the speaker */
static int ff_level(uint32_t hz, uint32_t us, int *d);
#define SURF_LEVEL_HOOK(hz, us, d) ff_level(hz, us, d)
/* no CW wake looks: each one took the BK4829 to 440.850 and back, a gap in the audio every
   1.5 s (Jeff 2026-12-11: "short periods of silence"); this module's wake did nothing anyway */
#define SR_NO_WAKE(s) 1
#endif
/* -D SURF_SQL=1 (default with SURF_FFT; Jeff 2026-12-11): a blue line across the bars where the
   squelch opens, and the minus key to move it: minus turns the arrows over to the squelch (each
   press 1 dB, the squelch then set, no longer automatic) and back to the frequency; minus held
   is the automatic squelch again (SQ_DB over the settled floor) */
#ifndef SURF_SQL
#define SURF_SQL SURF_FFT
#endif
#if SURF_SQL
static int sq_man;              /* the squelch as set, dBm (0: automatic) */
static uint8_t sq_keys;         /* 1: the arrows move the squelch */
#define SR_SQ(s) (sq_man ? sq_man : (s)->sfl + SQ_DB)
#define SR_SQ16(s, h) (sq_man ? (sq_man - (h)) * 16 : (s)->hnf + (SQ_DB - (h)) * 16)
#endif

/* -D SURF_SSB=1 (with SURF_FFT; Jeff 2026-12-13: "Right now we have DSB -- so let's remove that
   and instead add LSB and USB for 2m ... where we can actually receive SSB"): key 4 is FM, USB,
   LSB, AM, CW. USB and LSB play from the FM receiver's I/Q through the audio DAC (mod/ssb_core.h,
   ssb_tick below) wherever it reaches the middle directly (65-189 MHz); the BK4829 stays on the
   middle for its level and the squelch, its own audio off. Meanwhile the FM receiver stays tuned
   ~fs/4 under the sideband (ssb_tuning): its spectrum gives the reads within 200 kHz, and the BK4829, its audio off,
   reads the rest as SURF did before SURF_FFT. Each half is taken by the FM block's interrupt
   (IRQ 43, as mod/hsfm.c): a poll alone took about a third of them in SURF (run mini-surfssb-a) */
#ifndef SURF_SSB
#define SURF_SSB 0
#endif
#if SURF_SSB
static uint8_t ssb_on;          /* the DAC plays the FM receiver's sideband */
static uint32_t ssb_khz;        /* the FM receiver's tuning meanwhile (kHz) */
static void ssb_service(void);
static void ssb_tick(void);
#define SSB_SERVICE() ssb_service()
#else
#define SSB_SERVICE() ((void)0)
#endif

/* -D SURF_13CM=1 (with SURF_FFT; Jeff 2026-12-13: "let's add 13 cm to SURF"): a 13 cm band
   (2400-2450 MHz, +-25 MHz at once), every read of it, the middle's too, from the 2.4 GHz radio's
   own receiver with no Bluetooth stack (mod/bt13_rx.h, b13_level below; run mini-13cm-man-b).
   The BK4829 is left where it was, its audio off; with SURF_SSB, USB and LSB play from the
   2.4 GHz receiver (b13_listen below), FM and AM there not yet */
#ifndef SURF_13CM
#define SURF_13CM 0
#endif
#if SURF_13CM
#if !SURF_FFT
#error "SURF_13CM needs SURF_FFT (its level hook)"
#endif
#define B13_LO_HZ 2000000000u   /* reads from here up are the 2.4 GHz radio's */
#define SURF_MORE_BANDS {2400000000u, 2450000000u, 2425000000u, ST_25K, 7, 0, "13cm"},
#define SURF_N_MORE 1
#define SURF_HOOK_MID(hz) ((hz) >= B13_LO_HZ)
#endif
/* SURF_CPU_MHZ (48, 96 or 120): the CPU at that speed while SURF runs (mod/cpu_clk.h, set after
   the FM receiver's start, the image's 48 MHz back before SURF returns); 0 leaves the clock alone.
   Run mini-cpuclk-a: the BK4829's bus and RSSI the same at all three */
#ifndef SURF_CPU_MHZ
#define SURF_CPU_MHZ 0
#endif
#if SURF_CPU_MHZ
#include "cpu_clk.h"
#endif
static int bk_quiet(void);      /* the BK4829's audio kept off (USB, LSB, 13 cm) */

#include "../../uv21/surf/uv21_surf.c"

#define WAKE_HZ 440850000u      /* the bench's wake channel, as on the UV-21 and the K6 */
#define SCR_W 128
#define KEY_GAP_MS 8u           /* two scans this far apart and alike: a key's state */
#define LONG_MS 1000u
#define REPEAT_FIRST_MS 400u    /* UP and DOWN held, as the image's own screen repeats them */
#define REPEAT_MS 100u

static const mm_api_t *M;
static uint16_t af47 = 0x6040u; /* register 0x47 as SURF last wrote it */
#if MM_NEED_LEVEL < 2
static uint8_t spk;             /* the speaker as SURF last asked (image 4's tune switches it off) */
#endif

/* ---- the chip ---- */
static uint16_t u_fd_read(uint8_t reg) {
  SSB_SERVICE();
  return M->fd_read(reg);
}

static void u_fd_write(uint8_t reg, uint16_t v) {
  if (reg == 0x47u) af47 = v;
  if (reg == 0x47u && bk_quiet()) v = 0x6042u;   /* (the BK4829's audio off, the amplifier as asked) */
  M->fd_write(reg, v);
}

/* the image's switch sets its own FM audio word: SURF's (AM, DSB) goes back over it */
static void u_speaker(int on) {
#if MM_NEED_LEVEL < 2
  spk = (uint8_t)(on != 0);
#endif
  M->speaker(on);
#if SURF_SSB || SURF_13CM
  if (on) M->fd_write(0x47u, bk_quiet() ? 0x6042u : af47);
#else
  if (on) M->fd_write(0x47u, af47);
#endif
}

/* Built for image 5 (--level 2): a hop, which writes the frequency alone and leaves the audio
   as it is; SURF waits for the level itself. On image 4 the image's tune, which takes its
   30 ms and leaves the audio off: on again if SURF has it on. */
#ifdef FF_TRACE
static uint32_t ff_tunes;       /* the BK4829's tunes (the trace's "bt") */
#endif
static void u_tune(uint32_t hz, int wide) {
#if SURF_13CM
  if (hz >= B13_LO_HZ) return;  /* (13 cm: the BK4829 stays where it was) */
#endif
#ifdef FF_TRACE
  ff_tunes++;
#endif
#if MM_NEED_LEVEL >= 2
  (void)wide;
  M->hop(hz, 0);
#else
  M->tune(hz, wide);
  if (spk) u_speaker(1);
#endif
}

#if SURF_SSB
static void u_delay_us(uint32_t us) {   /* (in short steps, the sideband's halves taken meanwhile) */
  while (us > 300u) {
    M->delay_us(300u);
    us -= 300u;
    SSB_SERVICE();
  }
  M->delay_us(us);
  SSB_SERVICE();
}
#else
static void u_delay_us(uint32_t us) { M->delay_us(us); }
#endif
static uint32_t u_ms(void) { return M->ms(); }
static void u_say(const char *line) { M->say(line); }

/* -D SURF_RUN_S=n: it ends by itself after n seconds (a trial run through tools that wait for
   a module's end, and the simulator's) */
#ifndef SURF_FM
#define SURF_FM 0
#endif
#ifndef SURF_GO
#define SURF_GO 0               /* (FM ZOOM's go packet: below, with SURF_FM) */
#endif
#ifndef SURF_IQ
#define SURF_IQ 0               /* (the I/Q panadapter in FM ZOOM's place: below, with SURF_FM) */
#endif
#ifndef SURF_LISTEN
#define SURF_LISTEN SURF_IQ     /* (its key *: the middle heard through the audio DAC; links media.a:audio_dac.c.o) */
#endif
#if SURF_FM
static void fmw_tick(void);
static uint8_t fz_quit;         /* the cable asked to stop while the FM zoom had the screen */
#if SURF_SSB
#define FM_POLL() (fmw_tick(), ssb_tick(), fz_quit) ||
#else
#define FM_POLL() (fmw_tick(), fz_quit) ||
#endif
#else
#define FM_POLL()
#endif
#if SURF_13CM
static int b13_tick(void);
#define B13_POLL() b13_tick() ||
#else
#define B13_POLL()
#endif
#ifdef SURF_RUN_S
static uint32_t t_start;
static int u_poll(void) { return B13_POLL() FM_POLL() M->poll() || M->ms() - t_start >= 1000u * (SURF_RUN_S); }
#else
static int u_poll(void) { return B13_POLL() FM_POLL() M->poll(); }
#endif

static void u_wake(uint32_t hz, int dbm, int floor) { (void)hz, (void)dbm, (void)floor; }
static int u_front_end(int step) { (void)step; return 0; }
static void u_fill(int x, int y, int w, int h, uint16_t c) {
  SSB_SERVICE();
  M->fill(x, y, w, h, c);
}
static void u_px_begin(int x, int y, int w, int h) { M->px_begin(x, y, w, h); }
static void u_px_put(const uint16_t *px, int n) {
  SSB_SERVICE();
  M->px_put(px, n);
}
static void u_px_end(void) { M->px_end(); }

/* ---- the keys ---- */
/* what is down, as SURF's code (uv21_surf.h), 0 for nothing or for more than one thing */
static int key_now(void) {
  static const struct {
    uint8_t code, key;
  } MAP[] = {
      {0x00, 'X'}, {0x01, 'D'}, {0x02, 'U'}, {0x03, 'M'},
      {0x33, '1'}, {0x32, '2'}, {0x31, '3'}, {0x30, '*'},
      {0x23, '4'}, {0x22, '5'}, {0x21, '6'}, {0x20, '0'},
      {0x13, '7'}, {0x12, '8'}, {0x11, '9'}, {0x10, '#'},
      {0xD3, 'V'}, {0xD1, 'W'},
#if SURF_SQL
      {0xD2, 'Q'},                       /* minus: the arrows to the squelch and back; held: auto */
#else
      {0xD2, 'N'},                       /* minus: the next band, as the lower PTT (Jeff's guess) */
#endif
      {0xD0, 'B'},                       /* the side key: the next peak down */
  };
  uint32_t k = M->keys(), code = k & 0xFFu, ptt = k & (MM_PTT_A | MM_PTT_B);
  unsigned i;
  if (ptt) {
    if (code != MM_KEY_NONE) return 0;
    return ptt == MM_PTT_A ? 'A' : ptt == MM_PTT_B ? 'N' : 0;   /* peak up; the band */
  }
  for (i = 0; i < sizeof MAP / sizeof MAP[0]; i++)
    if (MAP[i].code == code) return MAP[i].key;
  return 0;
}

#if SURF_SQL
static int has_long(int k) { return k == '#' || k == 'M' || k == 'N' || k == 'Q'; }
#else
static int has_long(int k) { return k == '#' || k == 'M' || k == 'N'; }
#endif

/* the next key event: UP and DOWN on the press and while held; a key with a long press on its
   release, or once it has been down LONG_MS (its code | UV_LONG); the others on the press */
static int u_key(void) {
  static uint32_t t_scan, t_down, t_rep;
  static uint8_t seen, held, fired;
  uint32_t now = M->ms();
  int raw, was;
  if (now - t_scan < KEY_GAP_MS) return 0;
  t_scan = now;
  raw = key_now();
  if (raw != seen) {                      /* (once is not yet a state) */
    seen = (uint8_t)raw;
    return 0;
  }
  if (raw == held) {
    if (!held) return 0;
    if (held == 'U' || held == 'D') {
      if ((int32_t)(now - t_rep) < 0) return 0;
      t_rep = now + REPEAT_MS;
      return held;
    }
    if (has_long(held) && !fired && now - t_down >= LONG_MS) {
      fired = 1;
      return held | UV_LONG;
    }
    return 0;
  }
  was = held;
  if (was && raw) raw = 0, seen = 0;      /* (one key straight to another: a release between) */
  held = (uint8_t)raw;
  t_down = now;
  t_rep = now + REPEAT_FIRST_MS;
  if (was && has_long(was) && !fired) {   /* a short press of a key that has a long one */
    fired = 0;
    return was;
  }
  fired = 0;
  return raw && !has_long(raw) ? raw : 0;
}

/* ---- text ---- */
static uint32_t small_row(int c, int r) {
  uint64_t g = SF_SMALL[c >= 0x20 && c < 0x80 ? c - 0x20 : '?' - 0x20];
  uint32_t lo = (uint32_t)g, hi = (uint32_t)(g >> 32);
  int sh = 5 * r;
  uint32_t v = sh < 32 ? lo >> sh : hi >> (sh - 32);
  if (sh < 32 && sh > 27) v |= hi << (32 - sh);
  return (v & 0x1Fu) << 1;
}

static int index_of(const char *set, int c) {
  int i;
  for (i = 0; set[i]; i++)
    if (set[i] == c) return i;
  return -1;
}

/* row r of c's cell in font 1 (6 bits) or 2 (10), the highest bit the left column */
static uint32_t glyph_row(int font, int c, int r) {
  uint32_t s, v = 0;
  int i, col;
  if (font == 1) return small_row(c, r);
  if ((i = index_of(SF_TALL_CHARS, c)) >= 0) {
    r -= SF_TALL_TOP;
    return r >= 0 && r < SF_TALL_ROWS ? SF_TALL[i][r] : 0;
  }
  s = small_row(c, r / 2);                /* the small font doubled, its gap column cut */
  for (col = 0; col < 10; col++) v = v << 1 | ((s >> (5 - col / 2)) & 1u);
  return v;
}

/* n characters in one window at (x, y), every cell whole, cut at the glass's right edge */
static void text_run(int x, int y, const char *s, int n, int font, int cw, int ch, uint16_t fg, uint16_t bg) {
  uint16_t row[SCR_W];
  int w = n * cw, r, i;
  if (x < 0 || y < 0 || x >= SCR_W || y + ch > SCR_H) return;
  if (w > SCR_W - x) w = SCR_W - x;
  if (w <= 0) return;
  M->px_begin(x, y, w, ch);
  for (r = 0; r < ch; r++) {
    uint32_t bits = 0;
    for (i = 0; i < w; i++) {
      if (i % cw == 0) bits = glyph_row(font, (uint8_t)s[i / cw], r);
      row[i] = (bits >> (cw - 1 - i % cw)) & 1u ? fg : bg;
    }
    M->px_put(row, w);
  }
  M->px_end();
}

/* ---- the small text, its rows on the colour stripes ----
   A pixel is three stripes above one another, blue on top, then green, then red. A font row
   is two stripes, so a glyph's seven rows are fourteen stripes, 4 2/3 pixel rows, in a line
   of six pixels (18 stripes: two above the glyph, two below, where the filter spills). Each
   stripe's brightness is the 1-2-3-2-1 sum of the lit stripes around it (the UV-21's filter,
   radios/uv21/base/text.c and font55.h, and its table from the sum to a brightness), which keeps
   the three colours of any neighbourhood in balance: white letters and no colour fringes. */
#define SP_W 4                  /* a character: three dots and a gap */
#define SP_H 6

static void stripe_run(int x, int y, const char *s, int n, uint16_t fg, uint16_t bg) {
  /* five stripes' bits (the top one bit 0) to the filter's sum */
  static const uint8_t sum5[32] = {0, 1, 2, 3, 3, 4, 5, 6, 2, 3, 4, 5, 5, 6, 7, 8,
                                   1, 2, 3, 4, 4, 5, 6, 7, 3, 4, 5, 6, 6, 7, 8, 9};
  uint16_t row[SCR_W], top[10], mid[10], low[10];
  int w = n * SP_W, r, i, k;
  if (x < 0 || y < 0 || x >= SCR_W || y + SP_H > SCR_H) return;
  if (w > SCR_W - x) w = SCR_W - x;
  if (w <= 0) return;
  for (i = 0; i < 10; i++) {    /* each stripe's colour at each sum, between bg and fg */
    int a = SF_55_GAMMA[i];
    int b0 = bg & 31, g0 = (bg >> 5) & 63, r0 = bg >> 11;
    top[i] = (uint16_t)(b0 + ((fg & 31) - b0) * a / 255);
    mid[i] = (uint16_t)((g0 + (((fg >> 5) & 63) - g0) * a / 255) << 5);
    low[i] = (uint16_t)((r0 + ((fg >> 11) - r0) * a / 255) << 11);
  }
  M->px_begin(x, y, w, SP_H);
  for (r = 0; r < SP_H; r++) {
    for (i = 0; i < w; i++) {
      int c = (uint8_t)s[i / SP_W], col = i % SP_W;
      const uint8_t *g;
      uint32_t cov = 0;         /* the column's lit stripes, the line's top stripe bit 2 */
      if (c >= 'a' && c <= 'z') c -= 32;
      g = SF_N3[c >= 0x20 && c < 0x60 ? c - 0x20 : '?' - 0x20];
      if (col < 3)
        for (k = 0; k < 7; k++)
          if ((g[k] >> (2 - col)) & 1u) cov |= 3u << (4 + 2 * k);
      cov >>= 3 * r;            /* (bit 2 is now this pixel's blue stripe) */
      row[i] = (uint16_t)(top[sum5[cov & 31u]] | mid[sum5[(cov >> 1) & 31u]] | low[sum5[(cov >> 2) & 31u]]);
    }
    M->px_put(row, w);
  }
  M->px_end();
}

/* uv21_surf.h's text: font 0 the small capitals on the stripes (4 px a character, 6 rows),
   1 the 6 x 10 (a newline starts the next row), 2 the 10 x 20 */
static int u_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font) {
  int cw = font == 1 ? 6 : 10, ch = font == 1 ? 10 : 20, n, most, wide = 0;
  if (font != 1 && font != 2) {
    for (n = 0; s[n] && n < (SCR_W - x) / SP_W; n++) {}
    stripe_run(x, y, s, n, fg, bg);
    return n * SP_W;
  }
  most = (SCR_W - x) / cw;
  while (*s) {
    for (n = 0; s[n] && s[n] != '\n' && n < most; n++) {}
    text_run(x, y, s, n, font, cw, ch, fg, bg);
    if (n * cw > wide) wide = n * cw;
    s += n;
    if (*s != '\n') break;
    s++;
    y += ch + 1;
  }
  return wide;
}

/* ---- the bars and the history strip, two colour stripes a bin ----
   Stripe st of the bins' rows, counted from the top row's blue one, is stripe st % 3 of pixel
   row BY + st / 3 (blue, green, red) and belongs to bin NV - 1 - st / 2: the highest bin is
   at the top. A pixel is put together from the three stripes' bins, which are two bins. */

/* the bin on stripe st (-1: the last row's spare stripe) */
static int st_bin(int st) { return st < 2 * NV ? NV - 1 - st / 2 : -1; }

#if SURF_SQL
#define SQ_LINE_W 2             /* the squelch's line: this many columns, */
#define SQ_BLUE 0x041Fu         /* ... this blue (full blue, a little green: it reads as a line
                                   over the stripes, not as a bar's blue stripe) */
#define SQ_MIN (-135)
#define SQ_MAX (-30)
static sf_t *sq_s;              /* SURF's state, for the keys */
/* a bar's length for a level v (dBm + 174): 5/4 px a dB over the settled floor, the floor the
   squelch is set from (bar_len's is the bars' lower quartile, which the Mini's own spurs on 2 m
   hold ~9 dB higher: the line sat on the axis, run mini-surffft-g) */
static int sq_ref;              /* that floor as the bars are drawn on: it follows the settled
                                   floor once that is 2 dB away (+-1 dB wobble moved every bar) */
static int sq_bar(sf_t *s, int v) {
  int h;
  if (s->sfl - sq_ref >= 2 || sq_ref - s->sfl >= 2) sq_ref = s->sfl;
  h = (v - (sq_ref + 174) + 2) * 5 * BW / 400;
  return h < 1 ? 1 : h > BW ? BW : h;
}
/* the squelch's column: where a bar as loud as the level it opens at ends */
static int sq_line_x(sf_t *s) {
  int x = sq_bar(s, SR_SQ(s) + 174);
  return x > BW - SQ_LINE_W ? BW - SQ_LINE_W : x;
}
/* the bottom line while the arrows move the squelch: "ARROWS SQL -105 SET" / "... AUTO" */
static void sq_say(sf_t *s) {
  char *p = sint(put(s->msg, "ARROWS SQL "), SR_SQ(s));
  put(p, sq_man ? " SET" : " AUTO")[0] = 0;
  s->t_msg = s->now + MSG_MS;
}
/* the minus key and, while it has them, the arrows; 1 when the key was the squelch's */
static int sq_key(int k) {
  sf_t *s = sq_s;
  if (!s || s->ed) return 0;
  if (k == 'Q') {
    sq_keys ^= 1;
    if (sq_keys) sq_say(s);
    else note(s, "ARROWS TUNE");
  } else if (k == ('Q' | UV_LONG)) {
    sq_man = 0;
    sq_keys = 0;
    note(s, "SQL AUTO");
  } else if (sq_keys && (k == 'U' || k == 'D')) {
    int v = SR_SQ(s) + (k == 'U' ? 1 : -1);
    sq_man = v < SQ_MIN ? SQ_MIN : v > SQ_MAX ? SQ_MAX : v;
    sq_say(s);
  } else {
    return 0;
  }
  return 1;
}
#endif

/* the bars and their carets: a pixel row is drawn again, whole, when a bin on it changed */
#if SURF_FM
static sf_t *g_s;               /* SURF's state, for the FM zoom's return (a full redraw) */
#endif
static void rows_draw(sf_t *s, const uint8_t *top) {
  static const uint16_t CH[3] = {0x001Fu, 0x07E0u, 0xF800u};
#if SURF_FM
  g_s = s;
#endif
  const uv_api_t *api = s->api;
  uint16_t ns[NV], px[BEND - BX];   /* each bin now: its bar's length | its caret's x << 6 */
  int i, r, k, x;
#if SURF_SQL
  static int sq_x_was = -1;
  int sq_x = sq_line_x(s), all = sq_x != sq_x_was;   /* (the line moved: every row again) */
  sq_s = s;
  sq_x_was = sq_x;
  if (sq_keys) sq_say(s);                 /* (the bottom line says it while the arrows have it) */
#else
  enum { all = 0 };
#endif
  for (i = 0; i < NV; i++) {
    int len = heat_q(s, i) != HUNK ? bar_len(s, i) : 0, cx = 0;   /* (not read yet: no bar) */
#if SURF_SQL
    if (len) len = sq_bar(s, s->lvl[i]);
#endif
    if (top[i]) {
      cx = 1 + (int)((uint32_t)top[i] * (BW - CW - 2) / HMAX);
      if (cx < len + 2) cx = len + 2;         /* (it rides on its bar, never inside it) */
      if (cx > BW - CW) cx = BW - CW;
    }
#if SURF_SQL
    {                                         /* a bar 1 px off what's drawn, its caret where it
                                                 was: left as drawn (Jeff 2026-12-11: parts of the
                                                 screen redrawn when they needn't be) */
      int ol = s->srow[i] & 63, ocx = s->srow[i] >> 6;
      if (ocx == cx && len && ol && len - ol <= 1 && ol - len <= 1) len = ol;
    }
#endif
    ns[i] = (uint16_t)((unsigned)len | (unsigned)cx << 6);
  }
  for (r = 0; r < BINS_H; r++) {
    int b[3], same = !s->sdirty && !all;
    for (k = 0; k < 3; k++) {
      b[k] = st_bin(3 * r + k);
      if (b[k] >= 0 && ns[b[k]] != s->srow[b[k]]) same = 0;
    }
    if (same) continue;
    for (x = 0; x < BEND - BX; x++) {
      unsigned c = 0;
      for (k = 0; k < 3; k++) {
        int len, cx;
        if (b[k] < 0) continue;
        len = ns[b[k]] & 63;
        cx = ns[b[k]] >> 6;
        if (x < len || (cx && x >= cx && x < cx + CW)) c |= CH[k];
      }
#if SURF_SQL
      if (x >= sq_x && x < sq_x + SQ_LINE_W) c = SQ_BLUE;   /* the squelch's line over the bars */
#endif
      px[x] = (uint16_t)c;
    }
    api->px_begin(BX, BY + r, BEND - BX, 1);
    api->px_put(px, BEND - BX);
    api->px_end();
  }
  for (i = 0; i < NV; i++) s->srow[i] = ns[i];
  M->poll();                    /* (the image's watchdog is fed there) */
}

/* the strip (uv21_surf.c says what it keeps and how a column is put on the scale on screen):
   a column a window, each stripe as bright as its bin's level over the floor, 3 dB a step */
static void hist_draw(sf_t *s) {
  static const uint8_t LUM[16] = {2, 5, 8, 11, 14, 17, 20, 22, 24, 26, 27, 28, 29, 30, 31,
                                  0};       /* (none yet: dark) */
  const uv_api_t *api = s->api;
  uint8_t v[NV];
  uint16_t px[BINS_H];
  int c, k, r, j;
  (void)HEAT;                   /* (the UV-21's colours: a stripe has its own) */
  hist_sync(s);
  if (s->sdirty) api->fill(BEND, BY, 1, BINS_H, DIV);
  if (s->hcen != s->cen) s->hcen = s->cen, s->hdirty = 1;
  if (!s->hdirty && !s->sdirty) return;
  s->hdirty = 0;
  for (c = 0; c < HN; c++) {
    k = s->hhead - c;
    if (k < 0) k += HN;
    hist_col(s, k, v);
    for (r = 0; r < BINS_H; r++) {
      unsigned q[3];
      for (j = 0; j < 3; j++) {
        int b = st_bin(3 * r + j);
        q[j] = b < 0 ? 0u : LUM[v[b]];
      }
      px[r] = (uint16_t)(q[0] | (q[1] << 1 | q[1] >> 4) << 5 | q[2] << 11);
    }
    api->px_begin(HX + c, BY, 1, BINS_H);
    api->px_put(px, BINS_H);
    api->px_end();
    if ((c & 7) == 7) M->poll();            /* (a long draw: the image's watchdog is fed there) */
  }
}

#if SURF_FM
/* ---- the second receiver: the AC695N's FM receiver (mod/fm_rx.h) ---- */
#if SURF_13CM && !defined(FX_EARLY)
#define FX_EARLY 0              /* (JieLi's clk_early_init deafens the 2.4 GHz receiver: run mini-13cm-fmdiag-a) */
#endif
#include "fm_rx.h"
#ifndef FMW_KHZ
#define FMW_KHZ 145750u         /* the watch channel at start: the bench's 2 m test channel */
#endif
#ifndef FMW_DB
#define FMW_DB 13               /* a signal: this far over the watch's floor, 5 reads running (10 flickered on noise, run mini-surffm-a) */
#endif
#ifndef FZ_SETTLE_US
#define FZ_SETTLE_US 300u       /* the power estimate after a tune (run mini-fmmeter-a) */
#endif
static uint8_t fm_ok, fmw_on, fmw_hits;
static int fmw_floor = 127, fmw_pw;
static uint32_t fmw_khz = FMW_KHZ, fmw_t, fmw_tfl, fmw_toff, fmw_tdraw;

static char *fm_mhz(char *p, uint32_t khz) {
  uint32_t r = khz % 1000u;
  p = mm_int(p, (int32_t)(khz / 1000u));
  *p++ = '.';
  *p++ = (char)('0' + r / 100u);
  *p++ = (char)('0' + r / 10u % 10u);
  *p++ = (char)('0' + r % 10u);
  *p++ = '0';
  *p = 0;
  return p;
}

/* the watch's mark, right of the level: dark green watching, red a signal, grey nothing to watch */
static void fmw_mark(void) {
  uint16_t c = !fm_ok || !fmrx_reach(fmw_khz) ? 0x4208u : fmw_on ? 0xF800u : 0x0320u;
  M->fill(SCR_W - 4, FREQ_Y, 4, FREQ_H, c);
}

static void fmw_say(const char *what) {
  char t[48], *p = mm_put(t, "fmw ");
  p = mm_put(p, what);
  *p++ = ' ';
  p = fm_mhz(p, fmw_khz);
  p = mm_int(mm_put(p, " "), fmw_pw);
  mm_int(mm_put(p, " "), fmw_floor);
  M->say(t);
}

static void fmw_park(void) {
  uint32_t t = fmrx_reach(fmw_khz);
  if (t) fmrx_tune(t);
  fmw_floor = 127;
  fmw_hits = 0;
  fmw_on = 0;
  fmw_mark();
}

/* every 10 ms from SURF's poll: one read of the free-running estimate. The floor follows the
   quietest read down at once and creeps up 1 a second while nothing plays */
static void fmw_tick(void) {
  uint32_t now;
  if (!fm_ok || fz_quit || SURF_FFT) return;   /* (SURF_FFT: the receiver is SURF's, no watch) */
  now = M->ms();
  if (now - fmw_t < 10u) return;
  fmw_t = now;
  if (!fmrx_reach(fmw_khz)) return;
  fmw_pw = fmrx_pw();
  if (fmw_pw < fmw_floor) fmw_floor = fmw_pw;
  else if (!fmw_on && now - fmw_tfl >= 1000u) fmw_tfl = now, fmw_floor++;
  if (fmw_pw >= fmw_floor + FMW_DB) {
    fmw_toff = now;
    if (++fmw_hits >= 5 && !fmw_on) {
      fmw_on = 1;
      fmw_say("on");
      fmw_mark();
    }
  } else {
    fmw_hits = 0;
    if (fmw_on && now - fmw_toff >= 1000u) {
      fmw_on = 0;
      fmw_say("off");
      fmw_mark();
    }
  }
  if (now - fmw_tdraw >= 1000u) fmw_tdraw = now, fmw_mark();   /* (SURF's redraws cover it) */
}

#if !SURF_IQ
/* ---- FM ZOOM: 81 bins, the highest frequency at the top, bars left, a waterfall rolling right ---- */
#define FZ_N 81
#define FZ_Y 33
#define FZ_BW 40                /* the bars' width */
#define FZ_WX 42                /* the waterfall's first column */
#define FZ_WN (SCR_W - FZ_WX)
static const uint16_t FZ_STEP10[3] = {25, 125, 500};   /* a bin, 0.1 kHz: +-100 kHz, +-500 kHz, +-2 MHz */
static const char *const FZ_NAME[3] = {"+-100K", "+-500K", "+-2M"};

static void fz_head(uint32_t ckhz, int z) {
  char t[40], *p;
  M->fill(0, 0, SCR_W, FZ_Y, 0);
  p = mm_put(t, "FM ZOOM ");
  p = mm_put(p, FZ_NAME[z]);
  p = mm_put(p, " W ");
  fm_mhz(p, fmw_khz);
  u_text(2, 1, t, 0xFFFFu, 0, 0);
  fm_mhz(t, ckhz);
  u_text(2, FREQ_Y, t, 0xFFFFu, 0, 2);
}

#endif

#ifndef PAN_HANDS
#define PAN_HANDS 0             /* -D PAN_HANDS=1 (with SURF_IQ, SURF_GO): Jeff's cable-out listen. I/Q PAN
                                   by itself 3 s in, the bottom line "PULL CABLE, * = GO"; his * sends
                                   the go packet (the Pluto then sends) and starts LISTEN. No timeout */
#endif
#if SURF_SSB && (!SURF_FFT || !SURF_LISTEN)
#error "SURF_SSB needs SURF_FFT and SURF_LISTEN (the audio DAC)"
#endif
#if SURF_FFT && !SURF_IQ
#error "SURF_FFT needs SURF_IQ (and SURF_FM)"
#endif
#if SURF_SQL && !SURF_FM
#error "SURF_SQL needs SURF_FM (its keys go through u_key_fm)"
#endif
#if PAN_HANDS && !(SURF_IQ && SURF_GO && SURF_LISTEN)
#error "PAN_HANDS needs SURF_IQ, SURF_GO and SURF_LISTEN"
#endif
#ifndef FZ_AUTO_S
#define FZ_AUTO_S 0             /* bench runs without hands: the zoom by itself this many seconds in,
                                   12 s at each width, then back to SURF */
#endif
static uint32_t fz_t_start;

#if SURF_GO
/* -D SURF_GO=1 (built --level 3 on): the first FM ZOOM of a run sends one link packet, "FM GO",
 * on 440.850 (mod/link.h: plain FSK 2400, the image's guarded transmitter, AG7EW in Morse after
 * it) at power step SURF_GO_PA. It is the go key for a bench test with the cable out (Jeff
 * 2026-12-10: "trigger via FSK"): the Pluto waits for it (pluto_bench.py cue --fsk "FM GO") and
 * then sends. The receiver is set up again for SURF afterwards (tune, which hop follows). */
#include "link.h"
#ifndef SURF_GO_PA
#define SURF_GO_PA 104u         /* the amplifier just on: the Pluto on its stub reads it */
#endif
static link_t go_l;
static uint8_t go_sent;
static void fz_go(void) {
  static const uint8_t d[] = {'F', 'M', ' ', 'G', 'O'};
  char t[24];
  int r;
  if (go_sent) return;
  go_sent = 1;
  M->fill(0, MSG_Y, SCR_W, MSG_H, 0);
  u_text(2, MSG_Y + 1, "SENDING GO", 0xFFE0u, 0, 0);
  link_arm(M, &go_l);
  r = link_send(M, &go_l, ML_DATA, 1, d, (int)sizeof d, SURF_GO_PA);
  link_off(M, &go_l);
  M->tune(ML_HZ, 1);
  mm_int(mm_put(t, "go sent "), r);
  M->say(t);
  M->fill(0, MSG_Y, SCR_W, MSG_H, 0);
  u_text(2, MSG_Y + 1, r ? "GO NOT SENT" : "GO SENT", r ? 0xF800u : 0x07E0u, 0, 0);
}
#endif

#if !SURF_IQ
static void fz_run(uint32_t ckhz, int autoz) {
  static uint8_t lev[FZ_N];
  uint16_t px[FZ_BW > FZ_N ? FZ_BW : FZ_N];
  int z = 0, wx = 0, i, k, quit = 0;
  uint32_t sweeps = 0, sweeps_line = 0, t0 = M->ms(), tl = t0;
  M->fill(0, 0, SCR_W, SCR_H, 0);
  fz_head(ckhz, z);
  M->fill(FZ_BW + 1, FZ_Y + FZ_N / 2, 1, 1, 0xFFFFu);   /* the middle's tick */
  M->say("fz on");
#if SURF_GO
  fz_go();
#endif
  while (!quit) {
    int lo = 127, lo2 = 127, best = -1, bpw = -128;
    uint32_t c10 = ckhz * 10u;
    for (i = 0; i < FZ_N; i++) {               /* the sweep, bottom (lowest) bin first */
      uint32_t khz = (c10 + (uint32_t)(i - FZ_N / 2) * FZ_STEP10[z] + 5u) / 10u, t = fmrx_reach(khz);
      int pw = -128;
      if (t) {
        fmrx_tune(t);
        M->delay_us(FZ_SETTLE_US);
        pw = fmrx_pw();
        if (pw < lo) lo2 = lo, lo = pw;
        else if (pw < lo2) lo2 = pw;
        if (pw > bpw) bpw = pw, best = i;
      }
      lev[i] = (uint8_t)(pw + 128);
    }
    sweeps++;
    /* the bars: as long as each bin is over the floor (the second lowest read), 2 px a step */
    M->px_begin(0, FZ_Y, FZ_BW, FZ_N);
    for (k = FZ_N - 1; k >= 0; k--) {
      int d = lev[k] ? (int)lev[k] - 128 - lo2 : 0, len = d * 2;
      uint16_t c = d >= 20 ? 0xF800u : d >= 10 ? 0xFFE0u : 0x07E0u;
      if (len < 0) len = 0;
      if (len > FZ_BW) len = FZ_BW;
      for (i = 0; i < FZ_BW; i++) px[i] = i < len ? c : 0;
      M->px_put(px, FZ_BW);
    }
    M->px_end();
    /* the waterfall's next column, grey as loud (3 dB a step of 31), and the cursor after it */
    for (k = FZ_N - 1; k >= 0; k--) {
      int d = lev[k] ? (int)lev[k] - 128 - lo2 : 0, g = d <= 0 ? 0 : d * 31 / 24;
      if (g > 31) g = 31;
      px[FZ_N - 1 - k] = (uint16_t)(g << 11 | g << 6 | g);
    }
    M->px_begin(FZ_WX + wx, FZ_Y, 1, FZ_N);
    M->px_put(px, FZ_N);
    M->px_end();
    wx = (wx + 1) % FZ_WN;
    M->fill(FZ_WX + wx, FZ_Y, 1, FZ_N, 0x001Fu);
    /* the bottom line: the strongest bin, twice a second */
    if (M->ms() - tl >= 500u && best >= 0) {
      char t[40], *p = mm_put(t, "PK ");
      uint32_t khz = (c10 + (uint32_t)(best - FZ_N / 2) * FZ_STEP10[z] + 5u) / 10u;
      tl = M->ms();
      p = fm_mhz(p, khz);
      mm_int(mm_put(p, " +"), bpw - lo2);
      M->fill(0, MSG_Y, SCR_W, MSG_H, 0);
      u_text(2, MSG_Y + 1, t, 0xFFFFu, 0, 0);
    }
    if (M->ms() - t0 >= 1000u * (uint32_t)(sweeps_line + 1)) {   /* a line a second */
      char t[60], *p = mm_put(t, "fz pk ");
      uint32_t khz = (c10 + (uint32_t)(best - FZ_N / 2) * FZ_STEP10[z] + 5u) / 10u;
      sweeps_line++;
      p = fm_mhz(p, khz);
      p = mm_int(mm_put(p, " +"), bpw - lo2);
      p = mm_int(mm_put(p, " fl "), lo2);
      p = mm_put(mm_put(p, " "), FZ_NAME[z]);
      mm_int(mm_put(p, " sw "), (int32_t)sweeps);
      M->say(t);
    }
    if (autoz) {
      int want = (int)((M->ms() - t0) / 12000u);
      if (want > 2) quit = 1;
      else if (want != z) z = want, fz_head(ckhz, z);
    }
    if (M->poll()) fz_quit = 1, quit = 1;
    while ((k = u_key()) != 0 && !quit) {
      if (k == '6' || k == 'X') quit = 1;
      else if (k == '1' && z > 0) z--;
      else if (k == '3' && z < 2) z++;
      else if (k == 'U') ckhz += FZ_STEP10[z] * 8u / 10u;
      else if (k == 'D') ckhz -= FZ_STEP10[z] * 8u / 10u;
      else if (k == '2') fmw_khz = ckhz;
      else continue;
      if (!quit) fz_head(ckhz, z), M->fill(FZ_BW + 1, FZ_Y + FZ_N / 2, 1, 1, 0xFFFFu);
    }
  }
  {
    char t[48], *p = mm_int(mm_put(t, "fz off sweeps "), (int32_t)sweeps);
    mm_int(mm_put(p, " ms "), (int32_t)(M->ms() - t0));
    M->say(t);
  }
  fmw_park();
  if (g_s) g_s->sdirty = 1, g_s->hdirty = 1;   /* SURF's screen again, all of it */
}
#endif

#if SURF_IQ
/* ---- I/Q PAN (-D SURF_IQ=1, key 6): a panadapter on the FM receiver's complex output ----
 * Jeff 2026-12-11: "I assume we can now build a very useful pan adapter using hardware fft."
 * The FM receiver gives complex baseband I/Q (HF_CON1 bit 1, run mini-fmcorner-a): halves of 512
 * interleaved I, Q words at ~601.6 kS/s, 1,175 a second, and the chip has an FFT block
 * (mod/hw_fft.h). A half is a 512-point spectrum, 1,175 Hz a bin, +-300 kHz around the tuning;
 * wider spans are several tunings 400 kHz apart (mod/iqpan_core.h). The screen is FM ZOOM's: the
 * highest frequency at the top, bars left (1 px a dB over the floor), a waterfall rolling right
 * (a colour every 6 dB: blue, cyan, green, yellow, red, white).
 *   Keys: 1 / 3 the span (+-50K, +-100K, +-300K, +-1M, +-2M), UP / DOWN move an eighth of it,
 *   4 the rate (601.6 or 752 kS/s, +-376 kHz), 5 the channel filter (W our wide one, flat to
 *   240 kHz; S JieLi's 75 kHz; N our n5), 2 the watch here, * LISTEN / MON / off (the middle heard, below), 0 the DAC's way, 6 or EXIT back
 *   to SURF.
 * At start (lines "pan half", "pan fft", "pan dc"): which half the DMA has finished when HF_CON1
 * bit 5 flips, the FFT block against the software FFT (bin, level, speed; the software one is
 * used if the block disagrees or never answers), and the stream's own mean with nothing tuned in.
 * The I/Q stays on from the start to the module's end (the watchdog's reset): FM_BASE is our
 * 3,072-word buffer (both halves' I/Q, then the discriminator's), never JieLi's 1,024.
 * The layout (run mini-surfiq-c, words written each 150 us after a flip): bit 5 set = the DMA
 * on half 1 (I/Q words 1024-2047 with discriminator 2560-3071), half 0 (0-1023, 2048-2559)
 * finished; a half's I/Q and its discriminator are written together. */
#if SURF_LISTEN
static void au_service(void);
#define IQ_POLL() au_service()  /* (the audio's halves are polled: the spectrum's loops look too) */
#endif
#include "iqpan_core.h"
#include "hw_fft.h"
#define PAN_Y 33
#define PAN_BW 40
#define PAN_WX 42
#define PAN_WN (SCR_W - PAN_WX)
#define IQ_WORDS 3072u          /* HF_CON1 length 0x20 with bit 1: 2 x 1,024 I/Q + 2 x 512 discriminator */
#ifndef PAN_K
#define PAN_K 8                 /* spectra averaged a frame on one tuning (dB averaged) */
#endif
#ifndef PAN_DC
#define PAN_DC 1                /* the stream's own DC, learnt slowly and taken out: run mini-surfiq-b saw
                                   -3, -4 counts, 17 dB over the floor in bin 0; 0: kept */
#endif
static int32_t iq_dma[IQ_WORDS + 64] __attribute__((aligned(16)));   /* (+64: a margin past the length) */
static int32_t iq_w[2 * IQ_N] __attribute__((aligned(16)));
static int16_t iq_db[IQ_N], pan_row[IQ_NR];
static int32_t iq_acc[IQ_N];
static int32_t iq_dci, iq_dcq, iq_dc8i, iq_dc8q;
static uint8_t hw_ok, hw_flip, half_inv, pan_filt;
#ifndef PAN_FAST
#define PAN_FAST 0              /* 1: start at 752 kS/s (+-376 kHz); key 4 switches 601.6 / 752 */
#endif
static uint8_t pan_fast = PAN_FAST;
/* a tuning, at the rate pan_fast says: fmrx_tune leaves fs 1 (ADC_CON bits 3-2 = 01, 601.6 kS/s);
   00 is the same 2143 kHz IF at 752 kS/s (Jeff 2026-12-11, run mini-fmrange4-a, PR #467) */
static int pan_tune(uint32_t khz) {
  int r = fmrx_tune(khz);
  if (pan_fast) {
    FX_ADC_CON &= ~0xCu;
    delay(10);
  }
  iq_set_fs(pan_fast ? IQ_FS_FAST_HZ : IQ_FS_HZ);
  return r;
}
#if SURF_FFT
static uint32_t ff_khz, ff_t;   /* SURF's spectrum: its chunk (kHz), when */
#ifdef FF_TRACE
static uint32_t ff_caps, ff_tline, ff_bins;
#define FF_COUNT(x) ((x)++)
#else
#define FF_COUNT(x) ((void)0)
#endif
static int16_t ff_db[IQ_N];
#endif
static int16_t hw_off8;         /* eighths of a dB the FFT block's levels are put up by */
static const char FILT_CH[3] = {
    'W',
    'S',
    'N',
};

/* the channel filters, taps 0-31 two a word (the hardware mirrors them: 64 symmetric taps) */
static const uint32_t pan_cs_w[16] = {      /* W: remez 64, pass 240 / stop 295 kHz at 601.6 kS/s, DC gain as JieLi's */
    0xFFFE0001u,
    0xFFF90004u,
    0xFFF1000Bu,
    0xFFF00011u,
    0x00070008u,
    0x0042FFE0u,
    0x0090FF97u,
    0x00B5FF53u,
    0x005AFF63u,
    0xFF41001Bu,
    0xFD9A018Au,
    0xFC360334u,
    0xFC7603F9u,
    0x00300240u,
    0x0B2AFBBBu,
    0x5666E6C8u,
};
static const uint32_t pan_cs_s[16] = {      /* S: JieLi's cs75_coeff (fm_init.c.o), -3 dB at 78 kHz */
    0xFFF4FFFAu,
    0x001EFFF9u,
    0x00F30073u,
    0x01A70171u,
    0x00820158u,
    0xFEC3FF78u,
    0xFFCCFEDCu,
    0x01C1010Cu,
    0xFFBB0148u,
    0xFD71FE07u,
    0x0152FEB5u,
    0x03B6039Fu,
    0xFC3600D2u,
    0xFA22F8E4u,
    0x0D84017Eu,
    0x21F81A06u,
};
static const uint32_t *const pan_cs[3] = {
    pan_cs_w,
    pan_cs_s,
    fx_cs_n5,                   /* N: fm_rx.h's n5 */
};

/* fm_hw_init's order with filter f and our buffer, then the I/Q on (bit 1 after JieLi's 0x2000,
   which a re-init clears), then the tune again */
static void pan_load(int f, uint32_t tune_khz) {
  FX_CON = 0x4001u;
  delay(10);
  FX_CON |= 9u;
  delay(10);
  FX_ADC_CON1 |= 0x80000000u;
  for (int i = 0; i < 16; i++) {
    FX_HF_CRAM = pan_cs[f][i];
    delay(2);
  }
  FX_ADC_CON = 30u;
  delay(10);
  FX_ADC_CON1 = 0x8007F9FEu;
  delay(10);
  FX_BASE = (uint32_t)iq_dma;
  delay(10);
  FX_HF_CON1 = 1u;
  delay(10);
  FX_HF_CON1 |= 0x2000u;
  delay(10);
  FX_HF_CON1 |= 2u;
  delay(10);
  FX_ADC_CON |= 1u;
  FX_CON |= 16u;
  delay(10);
  FX_CON |= 1u;
  delay(10);
  FX_ADC_CON |= 16u;
  delay(10);
  fm_agc();
  if (tune_khz) pan_tune(tune_khz);
  M->delay_us(20000);
  pan_filt = (uint8_t)f;
}

#if SURF_LISTEN
/* ---- LISTEN (key * in I/Q PAN; Jeff 2026-12-10: "KEY * = listen", "or you could do squelch") ----
 * The receiver stays on the middle (a span of one tuning); its discriminator (the words after the
 * I/Q in our buffer) becomes 8 kHz audio as mod/hsfm.c makes it (means of 75.2 words, the
 * carrier's offset out, 750 us de-emphasis, gain), gated by hsfm's noise squelch (the mean step
 * between words: hiss is wide, a voice's audio is not), and goes to the audio DAC (mod/dac_play.h)
 * and the speaker, the BK4829's own audio muted. The halves are taken by polling (no interrupt
 * outside a Bluetooth run): every wait for a half, and every row the screen draws, looks once.
 * * again: MON (the squelch open), again: off. 0: the DAC's way to the speaker (1 left, 2 right,
 * 3 both, 4 opposite: dacprobe's question, not answered yet). The speaker needs the cable out.
 * Lines: "pan au ..." each second while it plays in a bench run (FZ_AUTO_S), and one at the end. */
#include "dac_play.h"
#ifndef LISTEN_GAIN
#define LISTEN_GAIN 16
#endif
#ifndef LISTEN_WAY
#define LISTEN_WAY 4            /* opposite phase: heard on a left, a right or a two-wire speaker feed */
#endif
#ifndef LISTEN_FILT
#define LISTEN_FILT 2           /* n5 while listening: ~8-9 dB more on narrow FM (run mini-fmcf-b). The I/Q
                                   comes after the channel filter (run mini-surfiq-b: each filter's
                                   shape in the noise), so the panadapter shows n5's +-15 kHz meanwhile */
#endif
#define SQ_FLOOR 16000u         /* (x16) hsfm's FH_NZ_FLOOR: the hiss reference never decays under this */
static uint8_t au_mode, au_way = LISTEN_WAY, au_b = 0xFFu, sq_open, sq_low;
static int32_t au_acc, au_dc8, au_de4;
static int au_n, au_k;
static uint32_t nz_s, nz_ref = SQ_FLOOR, au_halves, au_t_noisy, au_t_decay, au_sq_halves;
static uint32_t au_sum2, au_cnt2, au_pk;    /* this second: the sum of squares / 256, points, peak */
static uint32_t au_nzhi, au_nzlo = 0xFFFFFFFFu;  /* this second: the squelch step's range */

static void au_sample(int32_t x, int16_t *out, int *no) {
  int32_t y;
  au_dc8 += ((x << 8) - au_dc8) >> 10;      /* the carrier's offset, ~128 ms */
  y = x - (au_dc8 >> 8);
  au_de4 += (((y << 4) - au_de4) * 5) >> 5; /* one pole: 750 us at 8 kHz */
  y = (au_de4 >> 4) * LISTEN_GAIN;
  if (y > 32767) y = 32767;
  if (y < -32768) y = -32768;
  if (!sq_open && au_mode != 2) y = 0;
  au_sum2 += (uint32_t)((y >> 4) * (y >> 4)) >> 8;
  au_cnt2++;
  if ((uint32_t)(y < 0 ? -y : y) > au_pk) au_pk = (uint32_t)(y < 0 ? -y : y);
  out[(*no)++] = (int16_t)y;
}

/* one finished half of the discriminator: the squelch's step, ~7 points to the DAC */
static void au_half(const int32_t *src) {
  int16_t out[8];
  int no = 0;
  int32_t prev = src[0];
  uint32_t nz = 0, ms;
  for (int i = 0; i < 512; i++) {
    int32_t x = src[i], d = x - prev;
    nz += (uint32_t)(d < 0 ? -d : d) >> 4;
    prev = x;
    au_acc += x >> 2;
    if (++au_n >= (pan_fast ? 94 : au_k == 4 ? 76 : 75)) {  /* 75, 75, 75, 75, 76: 75.2 words a point; 94 at 752 kS/s */
      int32_t m = (au_acc / au_n) * 4;
      if (m > 32767) m = 32767;
      if (m < -32768) m = -32768;
      if (no < 8) au_sample(m, out, &no);
      au_acc = 0;
      au_n = 0;
      au_k = au_k == 4 ? 0 : au_k + 1;
    }
  }
  au_halves++;
  /* the squelch (hsfm's, a step a half): x16 the mean step; the hiss reference follows it up
     slowly (~55 ms) to at most 4 x its floor, and decays 1.5 % a second; open under a quarter of
     it for 6 halves, shut 250 ms after it rises over a third of it. (Run mini-surfiq-c: with n5
     hiss ~860-930 /16, a carrier 60-75; the reference followed a keying click up to 6,700 at
     once, and hiss at 0.55 of it kept dipping under the old half-way mark: never shut) */
  nz = (nz >> 5) * 16u;                     /* (the sum was of steps / 16: / 512 words, x 16) */
  nz_s = (uint32_t)((int32_t)nz_s + (((int32_t)nz - (int32_t)nz_s) >> 3));
  if (nz_s > nz_ref) nz_ref += (nz_s - nz_ref) >> 6;
  if (nz_ref > 4u * SQ_FLOOR) nz_ref = 4u * SQ_FLOOR;
  if (nz_s > au_nzhi) au_nzhi = nz_s;
  if (nz_s < au_nzlo) au_nzlo = nz_s;
  ms = M->ms();
  if (ms - au_t_decay >= 1000u) {
    au_t_decay = ms;
    nz_ref -= nz_ref >> 6;
    if (nz_ref < SQ_FLOOR) nz_ref = SQ_FLOOR;
  }
  if (nz_s * 4u < nz_ref) {
    if (++sq_low >= 6) sq_open = 1;
  } else {
    sq_low = 0;
  }
  if (nz_s * 3u < nz_ref) au_t_noisy = ms;  /* (the last time it was quiet) */
  else if (sq_open && ms - au_t_noisy >= 250u) sq_open = 0;
  if (sq_open) au_sq_halves++;
  dp_push(out, (uint32_t)no, au_way);
}

/* a look at the half flag: a new finished half's audio (each wait and each drawn row call it) */
static void au_service(void) {
  uint32_t now;
  if (!au_mode) return;
  now = FX_HF_CON1 & 0x20u;
  if (now == au_b) return;
  au_b = (uint8_t)now;
  au_half(iq_dma + 2048u + 512u * (((now ? 0u : 1u) ^ half_inv) ? 1u : 0u));
}

static uint16_t af47_was;
static uint8_t au_filt_was;
static void au_set(int mode, uint32_t tuned) {
  if (mode && !au_mode) {
    dp_start(M);
    dp_push(0, 256, 0);                     /* 32 ms of silence ahead */
    au_filt_was = pan_filt;
    if (pan_filt != LISTEN_FILT) pan_load(LISTEN_FILT, tuned);
    af47_was = af47;
    M->speaker(1);
    M->fd_write(0x47, 0x6042);              /* the BK4829's own audio off, the amplifier on (dacprobe) */
    au_b = 0xFFu;
    sq_open = 0;
    nz_s = 0;
  } else if (!mode && au_mode) {
    dp_push(0, 64, 0);
    M->fd_write(0x47, af47_was);
    M->speaker(0);
    if (au_filt_was != pan_filt) pan_load(au_filt_was, tuned);
  }
  au_mode = (uint8_t)mode;
}

static void au_line(const char *what) {
  char t[128], *p = mm_put(mm_put(t, "pan au "), what);
  p = mm_int(mm_put(p, " hv "), (int32_t)au_halves);
  p = mm_int(mm_put(p, " sq "), (int32_t)au_sq_halves);
  p = mm_int(mm_put(p, " pts "), (int32_t)dp_points);
  p = mm_int(mm_put(p, " short "), (int32_t)dp_short);
  p = mm_int(mm_put(p, " nz "), (int32_t)(nz_s / 16u));
  p = mm_int(mm_put(p, " "), (int32_t)(au_nzlo == 0xFFFFFFFFu ? 0u : au_nzlo / 16u));
  p = mm_int(mm_put(p, "-"), (int32_t)(au_nzhi / 16u));
  p = mm_int(mm_put(p, " ref "), (int32_t)(nz_ref / 16u));
  p = mm_int(mm_put(p, " ms2 "), (int32_t)(au_cnt2 ? au_sum2 / au_cnt2 : 0u));
  mm_int(mm_put(p, " pk "), (int32_t)au_pk);
  M->say(t);
  au_halves = au_sq_halves = dp_points = dp_short = 0;
  au_sum2 = au_cnt2 = au_pk = au_nzhi = 0;
  au_nzlo = 0xFFFFFFFFu;
}
static int au_on(void) { return au_mode != 0; }
#else
#define au_service() ((void)0)
#define au_on() 0
#endif

/* the next half switch; the finished half's I/Q copied to dst. 0: no switch for ~30 ms */
static int iq_take(int32_t *dst) {
  uint32_t b = FX_HF_CON1 & 0x20u, now, spin = 0;
  while ((now = FX_HF_CON1 & 0x20u) == b && ++spin < 400000u) {
    au_service();
    SSB_SERVICE();
  }
  if (now == b) return 0;
  au_service();
  SSB_SERVICE();
  memcpy(dst, iq_dma + (((now ? 0u : 1u) ^ half_inv) ? 1024u : 0u), 4u * 2u * IQ_N);
  return 1;
}

/* which half is finished when bit 5 flips: right after a flip, a sum over each half now and
   again 300 us later; the finished half has not changed. 8 tries, the majority wins */
static uint32_t half_sum(const int32_t *p) {
  uint32_t s = 0;
  for (int i = 0; i < 1024; i++) s = s * 31u + (uint32_t)p[i];
  return s;
}
static void pan_halfcheck(void) {
  int ok = 0, inv = 0, odd = 0;
  char t[64], *p;
  for (int k = 0; k < 8; k++) {
    uint32_t b = FX_HF_CON1 & 0x20u, now, spin = 0, a0, a1;
    while ((now = FX_HF_CON1 & 0x20u) == b && ++spin < 400000u) {}
    a0 = half_sum(iq_dma);
    a1 = half_sum(iq_dma + 1024);
    M->delay_us(300);
    int s0 = half_sum(iq_dma) == a0, s1 = half_sum(iq_dma + 1024) == a1;
    int done = now ? 0 : 1;   /* (the guess: bit 5 set = the DMA on half 1, half 0 finished) */
    if (s0 != s1 && (done == 0 ? s0 : s1)) ok++;
    else if (s0 != s1) inv++;
    else odd++;
  }
  half_inv = (uint8_t)(inv > ok);
  p = mm_int(mm_put(t, "pan half ok "), ok);
  p = mm_int(mm_put(p, " inv "), inv);
  mm_int(mm_put(p, " odd "), odd);
  M->say(t);
}

/* a test block: tone A at bin 37, a second 1/64 as strong at bin 300 */
static void fft_test_block(int32_t a) {
  for (int n = 0; n < IQ_N; n++) {
    uint32_t k1 = (uint32_t)(37 * n * 2), k2 = (uint32_t)(300 * n * 2);   /* (the table is 1024 a turn) */
    iq_w[2 * n] = iq_mulq15(a, iq_cos(k1)) + iq_mulq15(a / 64, iq_cos(k2));
    iq_w[2 * n + 1] = iq_mulq15(a, iq_sin(k1)) + iq_mulq15(a / 64, iq_sin(k2));
  }
}
static int db_at(int k, int flip) {
  int j = flip ? (IQ_N - k) & (IQ_N - 1) : k;
  return iq_db8(iq_w[2 * j], iq_w[2 * j + 1], 0);
}

/* the FFT block against the software FFT: the same block through both; the block is used when
   its strongest bin is 37 (or 512 - 37: its sign the other way) and the second tone stands as
   far under it (within 2 dB). Then the speed of each, 64 runs */
static void pan_fftcheck(void) {
  static const int32_t AMP[2] = {
      8192,
      256,
  };
  int sw37[2], sw300[2], hw37[2] = {0, 0}, hw300[2] = {0, 0}, agree = 1, flip = 0, r = 0;
  uint32_t cfg = hwfft_config(IQ_N, IQ_LOG2, 1, 0, 0), t0, ms_hw = 0, ms_sw;
  char t[96], *p;
  for (int i = 0; i < 2; i++) {
    fft_test_block(AMP[i]);
    iq_fft_sw(iq_w);
    sw37[i] = db_at(37, 0);
    sw300[i] = db_at(300, 0);
    fft_test_block(AMP[i]);
    r = hwfft_run(cfg, iq_w, iq_w);
    if (r) {
      agree = 0;
      break;
    }
    {
      int best = 0;
      for (int k = 1; k < IQ_N; k++)
        if (db_at(k, 0) > db_at(best, 0)) best = k;
      if (best == IQ_N - 37) flip = 1;
      else if (best != 37) agree = 0;
    }
    hw37[i] = db_at(37, flip);
    hw300[i] = db_at(300, flip);
    {
      int d = (hw37[i] - hw300[i]) - (sw37[i] - sw300[i]);
      if (d > 16 || d < -16) agree = 0;
    }
    p = mm_int(mm_put(t, "pan fft a "), AMP[i]);
    p = mm_int(mm_put(p, " sw "), sw37[i] / 8);
    p = mm_int(mm_put(p, " "), sw300[i] / 8);
    p = mm_int(mm_put(p, " hw "), hw37[i] / 8);
    p = mm_int(mm_put(p, " "), hw300[i] / 8);
    mm_int(mm_put(p, " flip "), flip);
    M->say(t);
    M->poll();
  }
  if (!r) {
    t0 = M->ms();
    for (int i = 0; i < 64 && !r; i++) r = hwfft_run(cfg, iq_w, iq_w);
    ms_hw = M->ms() - t0;
  }
  t0 = M->ms();
  for (int i = 0; i < 16; i++) iq_fft_sw(iq_w);
  ms_sw = (M->ms() - t0) * 4u;
  hw_ok = (uint8_t)(agree && !r);
  hw_flip = (uint8_t)flip;
  hw_off8 = (int16_t)(hw_ok ? sw37[0] - hw37[0] : 0);
  p = mm_int(mm_put(t, "pan fft hw "), hw_ok);
  p = mm_int(mm_put(p, " run "), r);
  p = mm_int(mm_put(p, " off8 "), hw_off8);
  p = mm_int(mm_put(p, " ms64 hw "), (int32_t)ms_hw);
  mm_int(mm_put(p, " sw "), (int32_t)ms_sw);
  M->say(t);
}

/* one spectrum of the finished half into iq_db (eighths of a dB, the software FFT's scale);
   mirrored for 1.25 m (the LO's 3rd harmonic sits above the signal: its offsets run backwards) */
static int iq_spectrum(int mirror) {
  int32_t mi, mq;
  int sh, fl;
  if (!iq_take(iq_w)) return 0;
  sh = iq_prep(iq_w, iq_w, iq_dci, iq_dcq, &mi, &mq);
#if PAN_DC
  iq_dc8i += mi - iq_dc8i / 256;                  /* (x256: a 256-spectrum average) */
  iq_dc8q += mq - iq_dc8q / 256;
  iq_dci = iq_dc8i / 256;
  iq_dcq = iq_dc8q / 256;
#else
  (void)mi, (void)mq;
#endif
  if (hw_ok && hwfft_run(hwfft_config(IQ_N, IQ_LOG2, 1, 0, 0), iq_w, iq_w)) {
    hw_ok = 0;                  /* (the block stopped answering: this half is lost, the next one by software) */
    M->say("pan fft hw lost");
    if (!iq_take(iq_w)) return 0;
    sh = iq_prep(iq_w, iq_w, iq_dci, iq_dcq, &mi, &mq);
  }
  if (!hw_ok) iq_fft_sw(iq_w);
  fl = (hw_ok ? hw_flip : 0) ^ (mirror != 0);
  for (int k = 0; k < IQ_N; k++) {
    int j = fl ? (IQ_N - k) & (IQ_N - 1) : k;
    if ((k & 31) == 31) au_service();
    iq_db[k] = (int16_t)(iq_db8(iq_w[2 * j], iq_w[2 * j + 1], sh) + (hw_ok ? hw_off8 : 0));
  }
  return 1;
}

/* K spectra averaged into iq_db; 0 if the stream stopped */
static int iq_average(int k, int mirror) {
  int got = 0;
  for (int i = 0; i < IQ_N; i++) iq_acc[i] = 0;
  for (int n = 0; n < k; n++) {
    if (!iq_spectrum(mirror)) break;
    for (int i = 0; i < IQ_N; i++) iq_acc[i] += iq_db[i];
    au_service();
    got++;
  }
  if (!got) return 0;
  for (int i = 0; i < IQ_N; i++) iq_db[i] = (int16_t)(iq_acc[i] / got);
  return 1;
}

static int pan_mirror(uint32_t khz) { return khz >= 220000u && khz <= 226000u; }

/* the stream's own mean with the tuning on a quiet place (the line "pan dc") */
static void pan_dcline(void) {
  int32_t si = 0, sq = 0, mi, mq;
  char t[48], *p;
  for (int n = 0; n < 16; n++) {
    if (!iq_take(iq_w)) break;
    iq_prep(iq_w, iq_w, 0, 0, &mi, &mq);
    si += mi / 16;
    sq += mq / 16;
  }
  p = mm_int(mm_put(t, "pan dc "), si);
  mm_int(mm_put(p, " "), sq);
  M->say(t);
  iq_dci = si;                                     /* (the slow DC's start) */
  iq_dcq = sq;
  iq_dc8i = si * 256;
  iq_dc8q = sq * 256;
}

static void pan_head(uint32_t ckhz, int z) {
  char t[40], *p;
  M->fill(0, 0, SCR_W, PAN_Y, 0);
  p = mm_put(t, "IQ PAN ");
  p = mm_put(p, IQ_SPANS[z].name);
  *p++ = ' ';
  *p++ = FILT_CH[pan_filt];
  p = mm_put(p, hw_ok ? " HW" : " SW");
  p = mm_put(p, pan_fast ? " 752K" : " 602K");
  *p = 0;
  u_text(2, 1, t, 0xFFFFu, 0, 0);
  fm_mhz(t, ckhz);
  u_text(2, FREQ_Y, t, 0xFFFFu, 0, 2);
  M->fill(PAN_BW + 1, PAN_Y + (IQ_NR - 1 - IQ_MID), 1, 1, 0xFFFFu);   /* the middle's tick */
}

/* one frame of span z around ckhz into pan_row; the receiver ends tuned where *tuned says */
static int pan_frame(uint32_t ckhz, int z, uint32_t *tuned) {
  const iq_span_t *sp = &IQ_SPANS[z];
  int any = 0;
  for (int r = 0; r < IQ_NR; r++) pan_row[r] = -32768;
  for (int t = 0; t < sp->tunes; t++) {
    uint32_t khz = (uint32_t)((int32_t)ckhz + iq_tune_off(sp, t) / 1000), tk = fmrx_reach(khz);
    if (!tk) continue;
    if (tk != *tuned) {
      pan_tune(tk);
      *tuned = tk;
      iq_take(iq_w);              /* (two halves to settle: the filter's and the meter's) */
      iq_take(iq_w);
    }
    if (!iq_average(sp->tunes > 1 ? 2 : PAN_K, pan_mirror(khz))) return 0;
    iq_rows(sp, t, iq_db, pan_row);
    any = 1;
    if (sp->tunes > 1) M->poll();
  }
  return any;
}

static void pan_draw(int16_t fl8, int wx) {
  uint16_t px[PAN_BW > IQ_NR ? PAN_BW : IQ_NR];
  int k, i;
  M->px_begin(0, PAN_Y, PAN_BW, IQ_NR);
  for (k = IQ_NR - 1; k >= 0; k--) {
    int d = pan_row[k] == -32768 ? -1 : (pan_row[k] - fl8) / 8, len = d;
    uint16_t c = pan_row[k] == -32768 ? 0x4208u : d >= 30 ? 0xF800u : d >= 15 ? 0xFFE0u : 0x07E0u;
    if (pan_row[k] == -32768) len = 2;
    if (len < 0) len = 0;
    if (len > PAN_BW) len = PAN_BW;
    for (i = 0; i < PAN_BW; i++) px[i] = i < len ? c : 0;
    M->px_put(px, PAN_BW / 2);  /* (a row's pixels take about a half's time: a look between) */
    au_service();
    M->px_put(px + PAN_BW / 2, PAN_BW - PAN_BW / 2);
    au_service();
  }
  M->px_end();
  for (k = IQ_NR - 1; k >= 0; k--)
    px[IQ_NR - 1 - k] = pan_row[k] == -32768 ? 0x2104u : iq_heat((pan_row[k] - fl8) / 8);
  M->px_begin(PAN_WX + wx, PAN_Y, 1, IQ_NR);
  for (k = 0; k < IQ_NR; k += 17) {
    M->px_put(px + k, IQ_NR - k < 17 ? IQ_NR - k : 17);
    au_service();
  }
  M->px_end();
  M->fill(PAN_WX + (wx + 1) % PAN_WN, PAN_Y, 1, IQ_NR, 0x001Fu);
}

/* the strongest row: its frequency (kHz) and dB over the floor */
static int pan_peak(uint32_t ckhz, int z, int16_t fl8, uint32_t *khz) {
  int b = -1;
  for (int r = 0; r < IQ_NR; r++)
    if (pan_row[r] != -32768 && (b < 0 || pan_row[r] > pan_row[b])) b = r;
  if (b < 0) return -99;
  *khz = (uint32_t)((int32_t)ckhz + (b - IQ_MID) * IQ_SPANS[z].row_hz / 1000);
  return (pan_row[b] - fl8) / 8;
}

#ifndef PAN_RESP
#define PAN_RESP 1              /* -D PAN_RESP=0: a bench run (FZ_AUTO_S) without the response sweep */
#endif
#ifndef PAN_REF_KHZ
#define PAN_REF_KHZ 145750u     /* the response run's carrier (the Pluto, receive only here) */
#endif

/* the response run: the carrier at PAN_REF_KHZ seen from tunings OFF kHz below it (so at +OFF),
   each filter, -280 to +280 kHz in 20 kHz steps, 800 ms each (the Pluto keys T's: on half the
   time), the strongest spectrum at each bin kept: "pan rsp F OFF BIN DB AT8 FLOOR" = the
   strongest bin and its level (dB, the software FFT's scale), the level at the bin OFF names
   (eighths), the floor (the quarter-way bin of the kept spectrum) */
static int16_t pan_hold[IQ_N];
static void pan_resp(void) {
  static const uint8_t FS[3] = {
      0,
      1,
      2,
  };
  char t[80], *p;
  M->say("pan resp");
  for (int fi = 0; fi < 3 && !fz_quit; fi++) {
    pan_load(FS[fi], 0);
    for (int32_t off = pan_fast ? -360 : -280; off <= (pan_fast ? 360 : 280) && !fz_quit; off += pan_fast ? 40 : 20) {
      uint32_t tk = fmrx_reach((uint32_t)((int32_t)PAN_REF_KHZ - off)), t0;
      int best = 0, want = iq_bin(off * 1000);
      if (!tk) continue;
      pan_tune(tk);
      iq_take(iq_w);
      iq_take(iq_w);
      for (int k = 0; k < IQ_N; k++) pan_hold[k] = -32768;
      t0 = M->ms();
      while (M->ms() - t0 < 800u) {
        if (!iq_average(4, 0)) break;
        for (int k = 0; k < IQ_N; k++)
          if (iq_db[k] > pan_hold[k]) pan_hold[k] = iq_db[k];
      }
      for (int k = 1; k < IQ_N; k++)
        if (pan_hold[k] > pan_hold[best]) best = k;
      p = mm_put(t, "pan rsp ");
      *p++ = FILT_CH[FS[fi]];
      p = mm_int(mm_put(p, " "), off);
      p = mm_int(mm_put(p, " "), best >= IQ_N / 2 ? best - IQ_N : best);
      p = mm_int(mm_put(p, " "), pan_hold[best] / 8);
      p = mm_int(mm_put(p, " "), pan_hold[want]);
      mm_int(mm_put(p, " "), iq_floor(pan_hold, IQ_N) / 8);
      M->say(t);
      if (M->poll()) fz_quit = 1;
    }
  }
  pan_load(0, 0);
}

/* autoz: 0 by hand (key 6), 1 a bench run's schedule (FZ_AUTO_S), 2 Jeff's go (PAN_HANDS) */
static void pan_run(uint32_t ckhz, int autoz) {
  int z = 2, wx = 0, quit = 0, k, pk = -99, go_wait = autoz == 2;
  int16_t fl8 = 0;
  uint32_t frames = 0, t0 = M->ms(), tl = t0, tline = t0, tuned = 0, pkhz = 0, msg_was = 0;
  if (autoz == 1 && PAN_RESP) pan_resp();
  if (pan_filt != 0) pan_load(0, 0);
  M->fill(0, 0, SCR_W, SCR_H, 0);
  pan_head(ckhz, z);
  M->say("pan on");
  u_tune(ckhz * 1000u, 1);      /* the BK4829 on VHF too: the FM receiver hears ~7 dB more on 2 m
                                   with it there than on 70 cm (run mini-fmw26-a); SURF tunes it
                                   back to its middle after */
#if SURF_GO
  if (!go_wait) fz_go();
#endif
  if (go_wait) M->say("pan hands: * = go");
  t0 = M->ms();
  while (!quit && !fz_quit) {
    if (!pan_frame(ckhz, z, &tuned)) {
      M->say("pan stream stopped");
      break;
    }
    frames++;
    {
      int16_t f = iq_floor(pan_row, IQ_NR);
      fl8 = frames == 1 ? f : (int16_t)((fl8 * 3 + f) / 4);
    }
    pan_draw(fl8, wx);
    wx = (wx + 1) % PAN_WN;
    pk = pan_peak(ckhz, z, fl8, &pkhz);
    if (M->ms() - tl >= 500u && (pk > -99 || go_wait)) {
      char t[40], *p = mm_put(t, "PK ");
      uint16_t col = 0xFFFFu;
      tl = M->ms();
      if (go_wait) {                              /* (Jeff's run: what to do, until his key) */
        mm_put(t, "PULL CABLE, * = GO");
        col = 0xFFE0u;
      } else
#if SURF_LISTEN
      if (au_mode) {                              /* LISTEN or MON, the squelch, the DAC's way */
        p = mm_put(t, au_mode == 2 ? "MON " : sq_open ? "LISTEN OPEN " : "LISTEN SQ ");
        p = mm_int(mm_put(p, "WAY "), au_way);
        col = sq_open || au_mode == 2 ? 0x07E0u : 0xFFE0u;
      } else
#endif
      {
        p = fm_mhz(p, pkhz);
        mm_int(mm_put(p, " +"), pk);
      }
      {                                           /* (drawn only when it changes: text is slow) */
        uint32_t h = col;
        for (const char *q = t; *q; q++) h = h * 31u + (uint8_t)*q;
        if (h != msg_was) {
          msg_was = h;
          M->fill(0, MSG_Y, SCR_W, MSG_H, 0);
          u_text(2, MSG_Y + 1, t, col, 0, 0);
        }
      }
    }
#if SURF_LISTEN
    if (au_mode && M->ms() - tline >= 1000u) {   /* while it plays: no lines but a bench run's */
      if (autoz == 1) au_line(au_mode == 2 ? "mon" : "sq");
      tline = M->ms();
      frames = 0;
    }
#endif
    if (M->ms() - tline >= 1000u) {               /* a line a second */
      char t[80], *p = mm_put(t, "pan pk ");
      uint32_t el = M->ms() - tline;
      tline = M->ms();
      p = fm_mhz(p, pkhz);
      p = mm_int(mm_put(p, " +"), pk);
      p = mm_int(mm_put(p, " fl "), fl8 / 8);
      p = mm_put(mm_put(p, " "), IQ_SPANS[z].name);
      *p++ = ' ';
      *p++ = FILT_CH[pan_filt];
      p = mm_int(mm_put(p, " hw "), hw_ok);
      p = mm_int(mm_put(p, " ks "), pan_fast ? 752 : 602);
      p = mm_int(mm_put(p, " fps "), (int32_t)(frames * 1000u / (el ? el : 1u)));
      frames = 0;
      M->say(t);
    }
    if (autoz == 1) {                             /* every span 8 s, then each filter 6 s on +-300K */
      uint32_t s = (M->ms() - t0) / 1000u;
      int wz = s < 40u ? (int)(s / 8u) : 2, wf = s < 40u ? 0 : (int)((s - 40u) / 6u);
#if SURF_LISTEN
      if (s >= 58u) {                             /* then LISTEN 15 s, MON 8 s */
        int wm = s < 73u ? 1 : s < 81u ? 2 : 0;
        if (wm != au_mode) au_set(wm, tuned);
        if (!wm) quit = 1;
      } else
#endif
      if (wf > 2) quit = 1;
      else if (wz != z || wf != pan_filt) {
        if (wf != pan_filt) pan_load(wf, tuned);
        z = wz;
        pan_head(ckhz, z);
      }
    }
    if (M->poll()) fz_quit = 1, quit = 1;
    while ((k = u_key()) != 0 && !quit) {
      if (k == '6' || k == 'X') quit = 1;
      else if (k == '1' && z > 0) z--;
      else if (k == '3' && z < IQ_NSPANS - 1 && !(SURF_LISTEN && z >= 2 && au_on())) z++;
      else if (k == 'U') ckhz += (uint32_t)(IQ_SPANS[z].row_hz * IQ_NR / 8 / 1000);
      else if (k == 'D') ckhz -= (uint32_t)(IQ_SPANS[z].row_hz * IQ_NR / 8 / 1000);
      else if (k == '2') fmw_khz = ckhz;
      else if (k == '5') pan_load((pan_filt + 1) % 3, tuned);
      else if (k == '4') {                        /* 601.6 / 752 kS/s: tuned again in the next frame */
        pan_fast ^= 1u;
        tuned = 0;
        iq_set_fs(pan_fast ? IQ_FS_FAST_HZ : IQ_FS_HZ);
      }
#if SURF_LISTEN
      else if (k == '*') {                        /* off, LISTEN (squelched), MON, off */
#if SURF_GO
        if (go_wait) go_wait = 0, fz_go();        /* (Jeff's go: the packet, then LISTEN) */
#endif
        if (z > 2) z = 2;
        au_set((au_mode + 1) % 3, tuned);
      } else if (k == '0') au_way = (uint8_t)(au_way % 4 + 1);
#endif
      else continue;
      frames = 0;
      if (!quit) pan_head(ckhz, z);
    }
  }
#if SURF_LISTEN
  if (au_mode) au_set(0, tuned), au_line("end");
#endif
  {
    char t[48], *p = mm_int(mm_put(t, "pan off ms "), (int32_t)(M->ms() - t0));
    (void)p;
    M->say(t);
  }
#if SURF_FFT
  pan_load(0, 0);                                 /* W again for SURF's spectra */
  ff_khz = 0;
  surf_bk_lo = 0;                                 /* (the pan tuned the BK4829: SURF tunes it again) */
#else
  pan_load(2, 0);                                 /* n5 again for the watch */
  fmw_park();
#endif
  if (g_s) g_s->sdirty = 1, g_s->hdirty = 1, g_s->tuned = 0;
}

#if SURF_FFT
/* ---- SURF from the FFT (Jeff 2026-12-11: the pan "is missing a lot of features": SURF's
 * scrolling strip, steps, keys and peak carets) ----
 * Every read SURF makes off its middle comes here first (uv21_surf.c's SURF_LEVEL_HOOK). A
 * frequency the FM receiver tunes directly is read from a spectrum of the chunk around it
 * (FF_CHUNK_HZ apart, +-100 kHz each: within ~4 dB of the middle's response, run
 * mini-surfiq-c), taken once and kept FF_MAX_MS, so a whole sweep costs a few spectra, not a
 * 30 ms tune a bin; the BK4829 stays on SURF's middle and plays. The level is the strongest
 * FFT bin within a window that widens with the distance from the middle (SURF's bins do),
 * in dBm by FF_DBM_OFF: the W filter's floor ~55 dB and a Pluto at -30 ~100 dB (run
 * mini-surfiq-c) against the BK4829's -119.5 floor and ~-73 for the same Pluto (UHF,
 * mini-levels-1). Elsewhere (70 cm, 1.25 m) SURF hops the BK4829 as before. */
#ifndef FF_CHUNK_HZ
#define FF_CHUNK_HZ 200000u
#endif
#ifndef FF_MAX_MS
#define FF_MAX_MS 200u          /* a spectrum serves this long */
#endif
#ifndef FF_K
#define FF_K 4                  /* spectra averaged a chunk (2 left noise carets, mini-surffft-c) */
#endif
#define FF_GRID_OFF 4000u       /* the chunks' middles this far off the 200 kHz grid (whole kHz:
                                   the receiver's), 1 kHz or more off any 2.5, 5, 6.25 or 12.5 kHz
                                   channel, so the middle's own DC line (blanked: it made carets
                                   at 145.207 and 145.409 in run c) is never a station's bin */
#ifndef FF_DBM_OFF
#define FF_DBM_OFF 184          /* (channel power: ~9 dB over the old window's second bin; run mini-surffft-f) */
#endif
#ifndef FF_CH_HZ
#define FF_CH_HZ 6000           /* a read: the channel's power, this far each side */
#endif

/* the power of n FFT bins (eighths of a dB each) summed, in eighths of a dB: each bin over
   the loudest's power by a table of 10^(-k/80) (k eighths of a dB under it), 30 dB at most */
static int ff_sum8(const int16_t *db, int b, int n) {
  static uint16_t pw[80];       /* 10^(-k/80) x 65535 */
  uint32_t sum = 0;
  int16_t top = -32768;
  int i, k;
  if (!pw[0]) {
    uint32_t v = 65535u;
    for (k = 0; k < 80; k++, v = (v * 63676u) >> 16) pw[k] = (uint16_t)v;   /* (x 10^(-1/80)) */
  }
  for (i = 0; i < n; i++)
    if (db[(b + i) & (IQ_N - 1)] > top) top = db[(b + i) & (IQ_N - 1)];
  for (i = 0; i < n; i++) {
    k = top - db[(b + i) & (IQ_N - 1)];
    if (k < 80) sum += pw[k];
    else if (k < 160) sum += pw[k - 80] / 10u;
    else if (k < 240) sum += pw[k - 160] / 100u;
  }
  /* 10 log10(sum / 65535) in eighths: log2 Q8 x 80 log10(2) / 256 = x 6165 / 65536 */
  return top + (int)(((iq_log2q8(sum) - iq_log2q8(65535u)) * 6165) >> 16);
}

#if SURF_13CM
static int b13_level(uint32_t hz, uint32_t us, int *d);
#endif
static int ff_level(uint32_t hz, uint32_t us, int *d) {
  uint32_t c, khz;
  int32_t off;
  int b, e, best;
#if SURF_13CM
  if (hz >= B13_LO_HZ) return b13_level(hz, us, d);
#endif
  if (!fm_ok || hz < 64000000u || hz > 190000000u) return 0;
  c = (hz - FF_GRID_OFF + FF_CHUNK_HZ / 2u) / FF_CHUNK_HZ * FF_CHUNK_HZ + FF_GRID_OFF;
#if SURF_SSB
  if (ssb_on) {                 /* the receiver stays on the sideband's tuning: its spectrum near it, the BK4829 further */
    c = ssb_khz * 1000u;
    if ((hz > c ? hz - c : c - hz) > FF_CHUNK_HZ) return 0;
  }
#endif
  khz = c / 1000u;
  if (fmrx_reach(khz) != khz) return 0;
  /* a spectrum serves FF_MAX_MS; a settled read (a peak's confirm, the floor) takes a fresh one,
     so a noise bump in one spectrum isn't confirmed by itself */
  if (khz != ff_khz || M->ms() - ff_t > FF_MAX_MS || us >= CHECK_US) {
    if (khz != ff_khz) {
      pan_tune(khz);
      iq_take(iq_w);              /* (two halves to settle) */
      iq_take(iq_w);
    }
    if (!iq_average(FF_K, 0)) {
      ff_khz = 0;
      return 0;
    }
    memcpy(ff_db, iq_db, sizeof ff_db);
    {                             /* the DC line and its window's lobes (+-2 bins) out */
      int16_t lo = ff_db[3] < ff_db[IQ_N - 3] ? ff_db[3] : ff_db[IQ_N - 3];
      ff_db[0] = ff_db[1] = ff_db[2] = ff_db[IQ_N - 1] = ff_db[IQ_N - 2] = lo;
    }
    ff_khz = khz;
    ff_t = M->ms();
    FF_COUNT(ff_caps);
  }
  /* the channel's power, +-FF_CH_HZ: what the BK4829's own level reads (its wide filter), so a
     noise bin can't make a peak on its own (the strongest bin in a window did: carets on noise,
     bumped every sweep, Jeff 2026-12-11) */
  off = (int32_t)(hz - c);
  b = iq_bin(off - FF_CH_HZ);
  e = iq_bin(off + FF_CH_HZ);
  best = ff_sum8(ff_db, b, ((e - b) & (IQ_N - 1)) + 1);
  *d = best / 8 - FF_DBM_OFF;
  FF_COUNT(ff_bins);
#ifdef FF_TRACE
  if (g_s && M->ms() - ff_tline >= 2000u) {     /* a bench run's line: "ff CAPS BINS sfl bk fl bt qf mid sq x top F DBM ca F F F" */
    char t[128], *p = mm_put(t, "ff ");
    ff_tline = M->ms();
    p = mm_int(p, (int32_t)ff_caps);
    p = mm_int(mm_put(p, " "), (int32_t)ff_bins);
    p = mm_int(mm_put(p, " sfl "), g_s->sfl);
    p = mm_int(mm_put(p, " bk "), g_s->sel_dbm);
    p = mm_int(mm_put(p, " fl "), iq_floor(ff_db, IQ_N) / 8);
    p = mm_int(mm_put(p, " bt "), (int32_t)ff_tunes);
    p = mm_int(mm_put(p, " qf "), (int32_t)g_s->qfl - 174);
    p = mm_int(mm_put(p, " mid "), (int32_t)g_s->lvl[C] - 174);
#if SURF_SQL
    p = mm_int(mm_put(p, " sq "), SR_SQ(g_s));
    p = mm_int(mm_put(p, " x "), sq_line_x(g_s));
#endif
    {                                           /* the loudest bar off the middle, the carets */
      int i, bi = -1, k, n = 0;
      for (i = 0; i < NV; i++)
        if (i != C && bin_hz(g_s, i) && (bi < 0 || g_s->lvl[i] > g_s->lvl[bi])) bi = i;
      if (bi >= 0) {
        p = mm_int(mm_put(p, " top "), (int32_t)(bin_hz(g_s, bi) / 1000u));
        p = mm_int(mm_put(p, " "), (int32_t)g_s->lvl[bi] - 174);
      }
      for (k = 0; k < g_s->npm && n < 3; k++)
        if (g_s->pm[k].h) p = mm_int(mm_put(p, n++ ? " " : " ca "), (int32_t)(g_s->pm[k].f / 1000u));
    }
    M->say(t);
    ff_caps = ff_bins = ff_tunes = 0;
  }
#endif
  return 1;
}
#endif

#if SURF_SSB
/* ---- USB and LSB (SURF_SSB): the middle's sideband out of the FM receiver's I/Q ---- */
#include "ssb_core.h"
static ssb_t ssb;
static volatile uint8_t ssb_b = 0xFFu;
static uint8_t ssb_md;
static uint32_t ssb_hz, ssb_isr_t, ssb_isr_n;
#ifdef FF_TRACE
static uint32_t ssb_t_line;
#endif
static volatile uint32_t ssb_pk, ssb_halves, ssb_pts, ssb_isrs, ssb_same;
static volatile uint8_t ssb_irq;          /* 1: the interrupt takes the halves; 0: the polls */
static uint8_t ssb_irq_gave_up;
/* a finished half (bit 5: the one being written now): its 512 points through the sideband filter,
   ~7 audio points to the DAC */
static void ssb_half(uint32_t now) {
  int16_t out[8];
  int no = ssb_block(&ssb, iq_dma + (((now ? 0u : 1u) ^ half_inv) ? 1024u : 0u), IQ_N, out, 8);
  for (int i = 0; i < no; i++) {
    uint32_t a = (uint32_t)(out[i] < 0 ? -out[i] : out[i]);
    if (a > ssb_pk) ssb_pk = a;
  }
  ssb_halves++;
  ssb_pts += (uint32_t)no;
  dp_push(out, (uint32_t)no, au_way);
}
#define SSB_ISR_BASE ((volatile uint32_t *)0x2BF00u)
#define SSB_IP_REG ((volatile uint32_t *)0x10F100u)
#define SSB_IRQ_IDX 43u                   /* JieLi's IRQ_FMRX_IDX */
#define SSB_IRQ_SH ((SSB_IRQ_IDX & 7u) * 4u)
static void ssb_irq_mask(int on) {        /* the FM block's interrupt on (priority 1) or off */
  volatile uint32_t *ip = &SSB_IP_REG[SSB_IRQ_IDX >> 3];
  *ip = (*ip & ~(15u << SSB_IRQ_SH)) | (on ? (1u << 1 | 1u) << SSB_IRQ_SH : 0u);
}
/* HF_CON1 bit 7: a half is full, bit 6 clears it. Off for good after 400 in a row on the same
   half (a pending bit that does not clear) */
__attribute__((interrupt(""))) static void ssb_isr(void) {
  uint32_t c = FX_HF_CON1;
  ssb_isrs++;
  if (!(c & 0x80u)) return;
  FX_HF_CON1 = c | 0x40u;
  if ((uint8_t)(c & 0x20u) == ssb_b) {
    if (++ssb_same > 400u) ssb_irq_mask(0), ssb_irq = 0, ssb_irq_gave_up = 1;
    return;
  }
  ssb_same = 0;
  ssb_b = (uint8_t)(c & 0x20u);
  ssb_half(c & 0x20u);
}
/* The CPU's interrupt gates (icfg bit 9, moved by cli/sti, and bit 8, by a write to icfg alone)
   are shut while a module runs (mod/bt/bt_irq.c): run mini-surfssb-b took no interrupt at all.
   As mod/ble.c does, every other interrupt is switched off and both gates opened while the
   sideband plays, and all of it put back after */
#define SSB_IPMASK (*(volatile uint32_t *)0x10F1A8u)
static uint32_t ssb_sv_ip[8], ssb_sv_isr, ssb_sv_icfg, ssb_sv_ipmask;
static uint8_t ssb_gates;
static inline uint32_t ssb_icfg(void) {
  uint32_t v;
  __asm__ volatile("%0 = icfg" : "=r"(v));
  return v;
}
static inline void ssb_icfg_set(uint32_t v) { __asm__ volatile("csync\n\ticfg = %0\n\tcsync" ::"r"(v) : "memory"); }
static void ssb_irq_start(void) {
  if (!ssb_gates) {
    ssb_sv_icfg = ssb_icfg();
    __asm__ volatile("cli" ::: "memory");
    ssb_sv_ipmask = SSB_IPMASK;
    for (int i = 0; i < 8; i++) ssb_sv_ip[i] = SSB_IP_REG[i], SSB_IP_REG[i] = 0;
    ssb_sv_isr = SSB_ISR_BASE[SSB_IRQ_IDX];
    SSB_IPMASK = 0;
    ssb_gates = 1;
  }
  SSB_ISR_BASE[SSB_IRQ_IDX] = (uint32_t)(uintptr_t)ssb_isr;
  FX_HF_CON1 |= 0x40u;                    /* a stale pending bit off first */
  ssb_b = (uint8_t)(FX_HF_CON1 & 0x20u);
  ssb_same = 0;
  ssb_irq = 1;
  ssb_irq_mask(1);
  ssb_icfg_set(ssb_icfg() | 0x100u);
  __asm__ volatile("sti" ::: "memory");
}
/* the gates, the other interrupts and the table as they were */
static void ssb_irq_stop(void) {
  ssb_irq = 0;
  if (!ssb_gates) return;
  __asm__ volatile("cli" ::: "memory");
  ssb_icfg_set((ssb_icfg() & ~0x300u) | (ssb_sv_icfg & 0x300u));
  for (int i = 0; i < 8; i++) SSB_IP_REG[i] = ssb_sv_ip[i];
  SSB_ISR_BASE[SSB_IRQ_IDX] = ssb_sv_isr;
  SSB_IPMASK = ssb_sv_ipmask;
  ssb_gates = 0;
}
static void ssb_service(void) {
  uint32_t now;
  if (!ssb_on || ssb_irq) return;
  now = FX_HF_CON1 & 0x20u;
  if (now == ssb_b) return;
  ssb_b = (uint8_t)now;
  ssb_half(now);
}
/* each poll: on, off, retuned as SURF's demodulator and middle go */
static void ssb_tick(void) {
  uint32_t hz, khz;
  int want;
  if (!g_s) return;
#ifdef SSB_TEST_S
  {                                         /* a bench run: USB, LSB in turn SSB_TEST_S s each, FM after 7 */
    static uint32_t t0;
    static int k = -1;
    int j;
    if (!t0) t0 = M->ms();
    j = (int)((M->ms() - t0) / (1000u * (SSB_TEST_S)));
    if (j != k) {
      k = j;
      g_s->md = (uint8_t)(j >= 7 ? MD_FM : (j & 1) ? MD_LSB : MD_USB);
      g_s->sdirty = 1;
    }
  }
#endif
  if (!fm_ok) return;
  hz = g_s->cen;
#ifdef SSB_TEST_OFF_HZ
  hz += SSB_TEST_OFF_HZ;                    /* (a bench run: the sideband this far off SURF's middle) */
#endif
  khz = ssb_tuning(hz, g_s->md == MD_USB, iq_fs_hz);   /* (the sideband's middle near fs/4) */
  want = MD_SSB(g_s->md) && hz >= 64000000u && hz <= 190000000u && fmrx_reach(khz) == khz;
  if (ssb_irq && (want ? khz != ssb_khz || g_s->md != ssb_md || hz != ssb_hz : 1))
    ssb_irq_mask(0);                         /* (the filter and the tuning not changed under it) */
  if (want && (!ssb_on || khz != ssb_khz)) {
    if (!ssb_on) {
      dp_start(M);
      dp_push(0, 256, 0);                    /* 32 ms of silence ahead */
      M->fd_write(0x47, 0x6042);             /* the BK4829's own audio off (u_fd_write keeps it so) */
    }
    if (khz != ssb_khz || !ssb_on) {
      pan_tune(khz);
      ff_khz = 0;                            /* (SURF's spectra: the new tuning's) */
    }
    ssb_khz = khz;
    ssb_on = 1;
    ssb_md = 0xFFu;                          /* (the filter set up afresh below) */
  } else if (!want && ssb_on) {
    ssb_irq_stop();
    dp_push(0, 64, 0);
    ssb_on = 0;
    M->fd_write(0x47, af47);
    return;
  }
  if (!ssb_on) return;
  if (g_s->md != ssb_md) {
    ssb_init(&ssb, (int32_t)(hz - ssb_khz * 1000u), g_s->md == MD_USB, iq_fs_hz);
    ssb_md = g_s->md;
    ssb_hz = hz;
  } else if (hz != ssb_hz) {
    ssb_retune(&ssb, (int32_t)(hz - ssb_khz * 1000u));
    ssb_hz = hz;
  }
  if (!ssb_irq && !ssb_irq_gave_up) {
    ssb_irq_start();
    ssb_isr_t = M->ms();
    ssb_isr_n = ssb_isrs;
  } else if (ssb_irq) {
    ssb_irq_mask(1);
    if (ssb_isrs != ssb_isr_n) ssb_isr_t = M->ms(), ssb_isr_n = ssb_isrs;
    else if (M->ms() - ssb_isr_t > 200u)     /* none in 200 ms: the polls */
      ssb_irq_mask(0), ssb_irq_stop(), ssb_irq_gave_up = 1;
  }
  ssb_service();
#ifdef FF_TRACE
  if (M->ms() - ssb_t_line >= 2000u) {      /* a bench run's line: "ssb USB F chunk K hv pts pk gain" */
    char t[96], *p = mm_put(mm_put(t, "ssb "), MD_NAME[g_s->md]);
    ssb_t_line = M->ms();
    p = mm_int(mm_put(p, " "), (int32_t)(hz / 100u));
    p = mm_int(mm_put(p, " chunk "), (int32_t)ssb_khz);
    p = mm_int(mm_put(p, " hv "), (int32_t)ssb_halves);
    p = mm_int(mm_put(p, " pts "), (int32_t)ssb_pts);
    p = mm_int(mm_put(p, " pk "), (int32_t)ssb_pk);
    p = mm_int(mm_put(p, " g16 "), ssb.gain);
    p = mm_int(mm_put(p, " irq "), ssb_irq + 2 * ssb_irq_gave_up);
    mm_int(mm_put(p, " isr "), (int32_t)ssb_isrs);
    M->say(t);
    ssb_halves = ssb_pts = ssb_pk = 0;
    ssb_isrs = 0;
    ssb_isr_n = 0;
  }
#endif
}
#endif

/* at start, with the FM receiver up: the I/Q on into our buffer, then the checks */
static void pan_start(void) {
  iq_tables();
  pan_filt = 2;                 /* (fmrx_init loaded n5) */
  FX_BASE = (uint32_t)iq_dma;
  delay(10);
  FX_HF_CON1 |= 2u;
  M->delay_us(20000);
  pan_halfcheck();
  pan_fftcheck();
  pan_dcline();
}
#endif

#if SURF_IQ
#define FZ_RUN pan_run
#else
#define FZ_RUN fz_run
#endif

/* SURF's keys, with the FM receiver's two: 6 the zoom (I/Q PAN with SURF_IQ), 2 the watch here */
static int u_key_fm(void) {
  static uint8_t auto_done;
  int k = u_key();
  uint32_t mid;
#if SURF_SQL
  if (k && sq_key(k)) return 0;
#endif
  if ((FZ_AUTO_S || PAN_HANDS) && fm_ok && !auto_done &&
      M->ms() - fz_t_start >= 1000u * (FZ_AUTO_S ? FZ_AUTO_S : 3u)) {
    auto_done = 1;
    mid = g_s ? g_s->cen / 1000u : FMW_KHZ;
    FZ_RUN(fmrx_reach(mid) ? mid : fmw_khz, PAN_HANDS && !FZ_AUTO_S ? 2 : 1);
    return 0;
  }
  if (!fm_ok || (k != '6' && k != '2')) return k;
  mid = g_s ? g_s->cen / 1000u : FMW_KHZ;
  if (k == '2') {
    if (fmrx_reach(mid)) fmw_khz = mid, fmw_park(), fmw_say("watch");
    return 0;
  }
  FZ_RUN(fmrx_reach(mid) ? mid : fmw_khz, 0);
  return 0;
}
#endif

#if SURF_13CM
/* ---- 13 cm (SURF_13CM): the 2.4 GHz radio's I/Q, 6 MS/s, read as SURF asks ----
 * The band in B13_CHUNK chunks, each looked at twice, the LO B13_SEP apart: zero IF, and the
 * tap's image only 0-3 dB down (runs mini-13cm-man-b, mini-13cm-surf-e), so a signal shows at its
 * own frequency in both looks, but at the LO's mirror (folded at +-3 MHz) in each, and those
 * mirrors differ unless 2 x B13_SEP is a whole number of 6 MHz (looks 3 MHz apart let a carrier's
 * folded mirror land on the same bin in both, run mini-13cm-surf-e). The chunk sits B13_GAP and
 * more off each LO, so the DC line is outside both. A bin's level is the quieter look's; a read
 * is the loudest bin within a window of hz that widens away from SURF's middle. The FM receiver
 * is stopped while SURF is on 13 cm: with it running the tap heard nothing of the antenna (run
 * mini-13cm-surf-c, the same with it never started heard the Pluto, run mini-13cm-surf-e). */
#define B13_API M
#include "bt13_rx.h"
#define B13_BASE 2398000000u    /* the first chunk's first look */
#ifndef B13_SEP
#define B13_SEP 2625000u        /* the looks' LOs apart: 224 bins, a whole number of kHz */
#endif
#ifndef B13_GAP
#define B13_GAP 200000u         /* the chunk this far from either LO at least */
#endif
#define B13_CHUNK (B13_SEP - 2u * B13_GAP)
#ifndef B13_K
#define B13_K 2                 /* grabs (spectra) averaged a look */
#endif
#ifndef B13_DBM_OFF
#define B13_DBM_OFF 150         /* (a guess, near SURF's floor on 2 m) */
#endif
#define B13_BIN_HZ (B13_FS / IQ_N)   /* 11,718 Hz (11,718.75) */
#define B13_SHIFT ((int)(B13_SEP * IQ_N / B13_FS))
#if B13_SEP * IQ_N % B13_FS || B13_SEP % 1000u || (2u * B13_SEP) % B13_FS == 0u
#error "B13_SEP: a whole number of FFT bins and of kHz, and twice it not a multiple of 6 MHz"
#endif
static uint32_t b13_raw[IQ_N];
static int16_t b13_db[2][IQ_N];
static uint32_t b13_c, b13_t;
#ifdef FF_TRACE
static uint32_t b13_caps, b13_bad, b13_tline;
#define B13_COUNT(x) ((x)++)
#else
#define B13_COUNT(x) ((void)0)
#endif
/* one look: the LO to lo_hz, B13_K grabs, their spectra averaged into db; 0 if the tap failed */
static int b13_look(uint32_t lo_hz, int16_t *db) {
  int got = 0;
  if (b13_tune(lo_hz / 1000u)) B13_COUNT(b13_bad);   /* (not locked: still read, counted) */
  for (int i = 0; i < IQ_N; i++) iq_acc[i] = 0;
  for (int k = 0; k < B13_K; k++) {
    int32_t si = 0, sq = 0, mi, mq, sh, fl;
    if (!b13_grab(b13_raw, IQ_N)) continue;
    for (int n = 0; n < IQ_N; n++) {
      int32_t i = (int16_t)(b13_raw[n] & 0xFFFFu), q = (int16_t)(b13_raw[n] >> 16);
      iq_w[2 * n] = i;
      iq_w[2 * n + 1] = q;
      si += i;
      sq += q;
    }
    sh = iq_prep(iq_w, iq_w, si / IQ_N, sq / IQ_N, &mi, &mq);
    if (!hw_ok || hwfft_run(hwfft_config(IQ_N, IQ_LOG2, 1, 0, 0), iq_w, iq_w)) iq_fft_sw(iq_w);
    fl = hw_ok ? hw_flip : 0;
    for (int b = 0; b < IQ_N; b++) {
      int j = fl ? (IQ_N - b) & (IQ_N - 1) : b;
      iq_acc[b] += iq_db8(iq_w[2 * j], iq_w[2 * j + 1], sh) + (hw_ok ? hw_off8 : 0);
    }
    got++;
    SSB_SERVICE();
  }
  if (!got) return 0;
  for (int b = 0; b < IQ_N; b++) db[b] = (int16_t)(iq_acc[b] / got);
#ifdef B13_TRACE_HZ
  {                             /* a bench run's line for the chunk with B13_TRACE_HZ: "b13 look LO mad z pk BIN DB med DB" */
    static uint32_t tl;
    uint32_t t = M->ms(), lo = lo_hz / 1000u, mad = 0, z = 0;
    int pk = 0;
    int32_t sum = 0;
    if ((B13_TRACE_HZ) + 2750000u > lo_hz && (B13_TRACE_HZ) < lo_hz + 2750000u && t - tl >= 1000u) {
      char tx[120], *p;
      tl = t;
      for (int n = 0; n < IQ_N; n++) {
        int32_t i = (int16_t)(b13_raw[n] & 0xFFFFu), q = (int16_t)(b13_raw[n] >> 16);
        mad += (uint32_t)(i < 0 ? -i : i) + (uint32_t)(q < 0 ? -q : q);
        z += b13_raw[n] == 0u;
      }
      for (int b = 1; b < IQ_N; b++)
        if (db[b] > db[pk]) pk = b;
      for (int b = 0; b < IQ_N; b++) sum += db[b];
      p = mm_int(mm_put(tx, "b13 look "), (int32_t)lo);
      p = mm_int(mm_put(p, " mad "), (int32_t)(mad / (2u * IQ_N)));
      p = mm_int(mm_put(p, " z "), (int32_t)z);
      p = mm_int(mm_put(p, " pk "), pk < IQ_N / 2 ? pk : pk - IQ_N);
      p = mm_int(mm_put(p, " "), db[pk] / 8);
      mm_int(mm_put(p, " mean "), sum / IQ_N / 8);
      M->say(tx);
    }
  }
#endif
  return 1;
}
/* the chunk's bins by look A's bin j (offset from its LO), the quieter of A's and B's there */
#define B13_J0 ((int)(B13_GAP * IQ_N / B13_FS))
#define B13_J1 (B13_SHIFT - B13_J0)
static int16_t b13_m[B13_J1 + 2];
static void b13_combine(void) {
  for (int j = B13_J0; j <= B13_J1 + 1; j++) {
    int16_t a = b13_db[0][j & (IQ_N - 1)], b = b13_db[1][(j - B13_SHIFT) & (IQ_N - 1)];
    b13_m[j] = a < b ? a : b;
  }
}
static int b13_j(int32_t off_hz) {         /* look A's bin for off_hz from its LO, in the chunk */
  int32_t j = (off_hz + (int32_t)B13_BIN_HZ / 2) / (int32_t)B13_BIN_HZ;
  return (int)(j < B13_J0 ? B13_J0 : j > B13_J1 + 1 ? B13_J1 + 1 : j);
}
/* the FM receiver left running (run mini-13cm-fmdiag-d: stopping it and clearing CLK_CON1 bits
   23-22 deafens the 2.4 GHz receiver; with FX_EARLY 0 the two run side by side). The VCO is
   shared, so the FM receiver is loaded and tuned again on the way back to 2 m */
static void b13_enter(void) {
  iq_tables();                  /* (the window and sine tables: pan_start's, which an FM-less start skips) */
  b13_open();
}
static void b13_leave(void) {
  b13_close();
  if (fm_ok) {
    pan_load(0, 0);
    ff_khz = 0;
  }
}
/* a read: the loudest bin within w of hz (a carrier is one or two bins wide, 11.7 kHz each, and
   a channel's power over SURF's wide outer windows buried it: run mini-13cm-surf-a) */
static int b13_level(uint32_t hz, uint32_t us, int *d) {
  uint32_t lo = B13_BASE + (hz - B13_BASE - B13_GAP) / B13_CHUNK * B13_CHUNK, w;
  int b, e, top = -32768;
  if (!b13_up) b13_enter();
  if (lo != b13_c || M->ms() - b13_t > FF_MAX_MS || us >= CHECK_US) {
    if (!b13_look(lo, b13_db[0]) || !b13_look(lo + B13_SEP, b13_db[1])) {
      b13_c = 0;
      *d = -140;
      return 1;
    }
    b13_combine();
    b13_c = lo;
    b13_t = M->ms();
    B13_COUNT(b13_caps);
  }
  /* the window: +-FF_CH_HZ near the middle, wider out where SURF's bins are far apart */
  w = g_s ? (hz > g_s->cen ? hz - g_s->cen : g_s->cen - hz) / 48u : 0u;
  if (w < FF_CH_HZ) w = FF_CH_HZ;
  if (w > 150000u) w = 150000u;
  b = b13_j((int32_t)(hz - lo) - (int32_t)w);
  e = b13_j((int32_t)(hz - lo) + (int32_t)w);
  for (int i = b; i <= e; i++)
    if (b13_m[i] > top) top = b13_m[i];
  *d = top / 8 - B13_DBM_OFF;
#ifdef FF_TRACE
  if (g_s && M->ms() - b13_tline >= 2000u) {     /* a bench run's line: "b13 caps bad sfl mid top F DBM" */
    char t[96], *p = mm_put(t, "b13 ");
    int i, bi = -1;
    b13_tline = M->ms();
    p = mm_int(p, (int32_t)b13_caps);
    p = mm_int(mm_put(p, " "), (int32_t)b13_bad);
    p = mm_int(mm_put(p, " sfl "), g_s->sfl);
    p = mm_int(mm_put(p, " mid "), (int32_t)g_s->lvl[C] - 174);
    for (i = 0; i < NV; i++)
      if (bin_hz(g_s, i) && (bi < 0 || g_s->lvl[i] > g_s->lvl[bi])) bi = i;
    if (bi >= 0) {
      p = mm_int(mm_put(p, " top "), (int32_t)(bin_hz(g_s, bi) / 1000u));
      p = mm_int(mm_put(p, " "), (int32_t)g_s->lvl[bi] - 174);
    }
    M->say(t);
    b13_caps = b13_bad = 0;
  }
#endif
  return 1;
}
#if SURF_SSB
/* ---- USB and LSB on 13 cm (SURF_13CM with SURF_SSB) ----
 * The tap's grabs back to back make an unbroken stream (mod/b13ssb.c, run mini-13cm-ssb-b);
 * each 375-word grab (62.5 us) summed, every 5th word, is one 16 kHz point. Near its LO this
 * receiver has no image rejection (a carrier 600 Hz off and its mirror equal: run
 * mini-13cm-ssb-c), and further out, where it has a little, the grabs' re-arm jitter (~1 us)
 * scrambles the phase (run mini-13cm-ssb-e), so it is tuned off to one side instead: the LO 4 kHz
 * under the sideband's middle for USB, over it for LSB. The receiver's image of the passband then
 * falls 5.15-7.85 kHz beyond the dial on the far side, not on the other sideband (run
 * mini-13cm-ssb-g2, Pluto carrier: USB heard 1 kHz under it and not 1 kHz over it, LSB the other
 * way, neither 10 kHz off). (-j)^n or j^n brings the middle to 0 Hz, 1 3 3 1 and every other
 * point make 8 kHz, a phase accumulator turns it by what the kHz tuning left, and ssb_point
 * (mod/ssb_core.h) does the rest, into the DAC.
 * Listening takes the processor whole: SURF's screen waits while it plays. Any key ends it for
 * the key's own work, and B13_HOLD_MS later it plays again where SURF then is. Nothing may stop
 * the stream for longer than the slack of a point (a gap turns a carrier's phase: clicks, and the
 * other sideband back), so the keys are read by hand (below). */
#define B13_SW 375u             /* words a grab: 16 kHz points */
/* The keys without the image's scan (0.54 ms, run mini-13cm-ssb-j: a break that long while a
   carrier plays put the other sideband back at -12 dB, run mini-13cm-ssb-i): all four columns of
   the matrix (PA6-PA9) low at once and the rows (PC2-PC5) read a few ms later, between points,
   with the PTTs (PA4, PA12): any key ends the listening (system/main.c's key_scan, facts) */
#define B13_PA_OUT (*(volatile uint32_t *)0x1E5000u)
#define B13_PA_IN (*(volatile uint32_t *)0x1E5004u)
#define B13_PC_IN (*(volatile uint32_t *)0x1E5084u)
#define B13_KEY_COLS (0xFu << 6)
#ifndef B13_SSTRIDE
#define B13_SSTRIDE 5u          /* (every 3rd word made every grab late: run mini-13cm-ssb-f) */
#endif
_Static_assert(B13_SW % (5u * B13_SSTRIDE) == 0u, "the sum takes five words at a time");
#ifndef B13_HOLD_MS
#define B13_HOLD_MS 1500u
#endif
/* The image's poll (the watchdog, the cable) also scans the keys when the module has not asked
   for them for 100 ms (system/arena.c api_poll): 0.54 ms, a late grab, a click. So the watchdog
   is cleared here by hand (P33 WDT_CON |= 0x40, platform/p33.c) and the poll left for every
   B13_POLL_MS: a cable's stop waits that long while listening */
#ifndef B13_POLL_MS
#define B13_POLL_MS 5000u
#endif
#ifndef B13_TRACE_MS
#define B13_TRACE_MS 2000u
#endif
#define B13_P33_CON (*(volatile uint32_t *)0x1E3E08u)
#define B13_P33_DAT (*(volatile uint32_t *)0x1E3E0Cu)
static void b13_p33(uint32_t b) {
  B13_P33_DAT = b & 0xFFu;
  B13_P33_CON |= 0x10u;
  for (uint32_t k = 0; (B13_P33_CON & 0x02u) && k < 100000u; k++) {}
}
static void b13_wdt(void) {
  B13_P33_CON &= ~0x100u;
  B13_P33_CON |= 0x01u;
  b13_p33(0x20u);                           /* OR, P3_WDT_CON 0x80 |= WDT_CLEAR 0x40 */
  b13_p33(0x80u);
  b13_p33(0x40u);
  B13_P33_CON &= ~0x101u;
}
static uint32_t b13_sb[2][B13_SW + 16u];
static ssb_t b13_ssb;
static uint32_t b13_lt;                    /* when listening last ended */
#ifdef B13_LISTEN_S
static uint32_t b13_lt0;
#endif
#ifdef B13_TEST_TRACK
/* a bench run's carrier, from the lag-1 product's angle (8000 Hz a turn): CORDIC, 14 steps */
static int32_t b13_car;
static int32_t b13_hz(int32_t x, int32_t y) {
  static const uint32_t at[14] = {
      536870912u,
      316933406u,
      167458907u,
      85004756u,
      42667331u,
      21354465u,
      10679838u,
      5340245u,
      2670163u,
      1335087u,
      667544u,
      333772u,
      166886u,
      83443u,
  };
  uint32_t a = 0;
  x >>= 2, y >>= 2;
  if (x < 0) {                              /* (into the right half first: a half turn) */
    x = -x, y = -y;
    a = 0x80000000u;
  }
  for (int i = 0; i < 14; i++) {
    int32_t dx = x >> i, dy = y >> i;
    if (y > 0) x += dy, y -= dx, a += at[i];
    else x -= dy, y += dx, a -= at[i];
  }
  return (int32_t)a / 65536 * 8000 / 65536;
}
#endif
static int b13_listen(void) {
  uint32_t dial = g_s->cen, q = 0, cur = 0, n = 0, late = 0, chore = 0, ph, step, khz, lohz, tk, tl;
  int usb = g_s->md == MD_USB, quit = 0, nout = 0;
  int32_t dci = 0, dcq = 0, h[6] = {0, 0, 0, 0, 0, 0}, rest;
  int16_t out[17];
#ifdef FF_TRACE
  /* a bench run's view of the slack: the lates by what the loop did just before (0 a point, 1 the
     DAC's push, 2 the keys, 3 the time, 4 the cable's poll, 5 this line), the least wait of a grab
     against a whole one's, and the loudest tone's place (the 8 kHz points' lag-1 product, its
     angle worked out on the host: 8000 Hz a turn from the sideband's middle) */
  uint32_t lat[6] = {0, 0, 0, 0, 0, 0}, wh = 0, smin = 0xFFFFFFFFu, sfull = 0;
  int32_t lr = 0, li = 0, pyi = 0, pyq = 0;
#endif
#ifdef B13_TEST_OFF_HZ
  dial += B13_TEST_OFF_HZ;                  /* (a bench run: the dial this far off SURF's middle) */
#endif
#ifdef B13_TEST_TRACK
  if (b13_car) dial = (uint32_t)(b13_car + B13_TEST_TRACK);   /* (a bench run: the dial this far from the carrier) */
#endif
  lohz = usb ? dial + 1500u - 4000u : dial - 1500u + 4000u;
  khz = (lohz + 500u) / 1000u;
  rest = (int32_t)lohz - (int32_t)(khz * 1000u);   /* the middle above where it lands */
  step = ssb_step(-rest, SSB_RATE);
  ph = 0;
  b13_tune(khz);
  b13_c = 0;                                /* (SURF's next read looks afresh) */
  ssb_init(&b13_ssb, 0, usb, 601600u);      /* (only ssb_point is used) */
  dp_start(M);
  dp_push(0, 256, 0);                       /* 32 ms of silence ahead */
  tk = tl = M->ms();
#ifdef B13_LISTEN_S
  b13_lt0 = tk;
#endif
  B13_DST = (uint32_t)(uintptr_t)b13_sb[0];
  B13_TAP = (B13_SW << 16) | 1u;
  for (;;) {
    uint32_t spin = 0, nx = cur ^ 1u;
    const uint32_t *w = b13_sb[cur];
    int32_t si = 0, sq = 0, ri, rq;
    while (B13_TAP > 0xFFFFu && ++spin < 200000u) {}
    B13_DST = (uint32_t)(uintptr_t)b13_sb[nx];
    B13_TAP = (B13_SW << 16) | 1u;          /* the next grab fills while this one is summed */
    late += spin == 0u;
#ifdef FF_TRACE
    if (!sfull) sfull = spin;               /* (the first: a whole grab's wait) */
    else if (!spin) lat[wh]++;
    else if (spin < smin) smin = spin;
    wh = 0;
#endif
    for (const uint32_t *e = w + B13_SW; w < e; w += 5u * B13_SSTRIDE) {   /* (five at a time) */
      int32_t w0 = (int32_t)w[0], w1 = (int32_t)w[B13_SSTRIDE], w2 = (int32_t)w[2u * B13_SSTRIDE];
      int32_t w3 = (int32_t)w[3u * B13_SSTRIDE], w4 = (int32_t)w[4u * B13_SSTRIDE];
      si += (int16_t)w0 + (int16_t)w1 + (int16_t)w2 + (int16_t)w3 + (int16_t)w4;
      sq += (w0 >> 16) + (w1 >> 16) + (w2 >> 16) + (w3 >> 16) + (w4 >> 16);
    }
    cur = nx;
    dci += (si * 16 - dci) >> 8;             /* (the zero-IF offset, ~16 ms) */
    dcq += (sq * 16 - dcq) >> 8;
    si -= dci >> 4;
    sq -= dcq >> 4;
    switch (q & 3u) {                        /* x (-j)^n for USB, x j^n for LSB */
    case 0: ri = si, rq = sq; break;
    case 1: ri = usb ? sq : -sq, rq = usb ? -si : si; break;
    case 2: ri = -si, rq = -sq; break;
    default: ri = usb ? -sq : sq, rq = usb ? si : -si; break;
    }
    q++;
    {
      int32_t yi = ri + 3 * h[0] + 3 * h[2] + h[4], yq = rq + 3 * h[1] + 3 * h[3] + h[5];
      h[4] = h[2], h[5] = h[3], h[2] = h[0], h[3] = h[1], h[0] = ri, h[1] = rq;
      if (q & 1u) {
        /* every other grab makes no point: the slack for the chores, one at a time (a grab that
           also made a point has almost none left: run mini-13cm-ssb-h5, the time read every 64 ms
           after one made every such grab late) */
        if (!chore) continue;
        if (chore & 1u) {                    /* every 32 ms: the key matrix's columns all low... */
          chore &= ~1u;
          B13_PA_OUT &= ~B13_KEY_COLS;
        } else if (chore & 2u) {             /* ...4 ms later its rows (and the direct keys, PTTs) */
          uint32_t rows = ~(B13_PC_IN >> 2) & 0xFu, ptt = ~B13_PA_IN & ((1u << 4) | (1u << 12));
          chore &= ~2u;
          B13_PA_OUT |= B13_KEY_COLS;
#ifdef FF_TRACE
          wh = 2;
#endif
          if (rows || ptt) break;            /* a key: SURF's own scan reads which */
        } else if (chore & 8u) {             /* now and then the cable's stop */
          chore = 0;
#ifdef FF_TRACE
          wh = 4;
#endif
          if (M->poll()) {
            quit = 1;
            break;
          }
        } else {                             /* every 64 ms: the time */
          uint32_t t = M->ms();
          chore = 0;
#ifdef FF_TRACE
          wh = 3;
#endif
#ifdef SURF_RUN_S
          if (t - t_start >= 1000u * (SURF_RUN_S)) break;
#endif
#ifdef B13_LISTEN_S
          if (t - b13_lt0 >= 1000u * (B13_LISTEN_S)) break;   /* (a bench run: SSB_TEST_S's turns seen) */
#endif
          b13_wdt();                         /* (the image's watchdog, 4 s) */
          if (t - tk >= B13_POLL_MS) tk = t, chore |= 8u;   /* (the cable's poll: a grab of its own) */
#ifdef FF_TRACE
          else if (t - tl >= B13_TRACE_MS) { /* a bench run's line */
            char tx[168], *p = mm_put(mm_put(tx, "b13 ssb "), usb ? "USB " : "LSB ");
            p = mm_int(p, (int32_t)(dial / 100u));
            p = mm_int(mm_put(p, " pts "), (int32_t)(n * 1000u / (t - tl)));
            p = mm_int(mm_put(p, " late "), (int32_t)late);
            p = mm_int(mm_put(p, " g16 "), b13_ssb.gain);
            p = mm_int(mm_put(p, " pk "), b13_ssb.pk);
            p = mm_int(mm_put(p, " free "), (int32_t)DP_FREE);
            for (int i = 0; i < 6; i++) p = mm_int(mm_put(p, i ? " " : " lat "), (int32_t)lat[i]);
            p = mm_int(mm_put(p, " sp "), (int32_t)(smin == 0xFFFFFFFFu ? 0u : smin));
            p = mm_int(mm_put(p, " "), (int32_t)sfull);
            p = mm_int(mm_put(p, " lag "), lr);
            mm_int(mm_put(p, " "), li);
            M->say(tx);
#ifdef B13_TEST_TRACK
            if ((lr < 0 ? -lr : lr) + (li < 0 ? -li : li) > 100000) b13_car = (int32_t)(usb ? dial + 1500u : dial - 1500u) + b13_hz(lr, li);
#endif
            n = late = 0;
            for (int i = 0; i < 6; i++) lat[i] = 0;
            smin = 0xFFFFFFFFu, lr = li = 0;
            wh = 5;
            tl = M->ms();
          }
#endif
        }
        continue;
      }
      yi = yi >> 4;
      yi = yi > 32767 ? 32767 : yi < -32767 ? -32767 : yi;
      yq = yq >> 4;
      yq = yq > 32767 ? 32767 : yq < -32767 ? -32767 : yq;
#ifdef FF_TRACE
      lr += ((yi >> 4) * pyi + (yq >> 4) * pyq) >> 10;   /* z conj(z before) */
      li += ((yq >> 4) * pyi - (yi >> 4) * pyq) >> 10;
      pyi = yi >> 4, pyq = yq >> 4;
#endif
      {
        int32_t co = SSB_COS(ph), sn = SSB_SIN(ph);
        ph += step;
        out[nout++] = ssb_point(&b13_ssb, (yi * co - yq * sn) >> 15, (yi * sn + yq * co) >> 15);
      }
    }
    if (nout < 16) continue;
    /* the grabs come a little slower than 16 kHz (~1 us a re-arm): the DAC's ring kept near half
       full by a point said twice when it runs low */
    if (DP_FREE > 3u * DP_LEN / 4u) out[16] = out[15], nout = 17;
    dp_push(out, (uint32_t)nout, au_way);
    nout = 0;
    n += 16u;
#ifdef FF_TRACE
    wh = 1;
#endif
    if ((n & 255u) == 0u) chore |= 1u;       /* the chores, for the grabs without a point */
    if ((n & 255u) == 32u) chore |= 2u;
    if ((n & 511u) == 0u) chore |= 4u;
  }
  B13_PA_OUT |= B13_KEY_COLS;               /* (the columns high again, as the image keeps them) */
  while (B13_TAP > 0xFFFFu) {}
  dp_push(0, 64, 0);
  (void)late, (void)tl;
  b13_lt = M->ms();
  return quit;
}
#endif
/* off 13 cm: the 2.4 GHz radio down again (its clocks back for the FM receiver); on it with USB
   or LSB, the sideband played */
static int b13_tick(void) {
  if (b13_up && g_s && g_s->cen < B13_LO_HZ) b13_leave();
#if SURF_SSB
  if (b13_up && g_s && g_s->cen >= B13_LO_HZ && MD_SSB(g_s->md) && M->ms() - b13_lt >= B13_HOLD_MS)
    return b13_listen();
#endif
  return 0;
}
#endif
static int bk_quiet(void) {
#if SURF_SSB
  if (ssb_on) return 1;
#endif
#if SURF_13CM
  if (g_s && g_s->cen >= B13_LO_HZ) return 1;
#endif
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  uv_api_t u;
  uint32_t hz;
  M = api;
  u.fd_read = u_fd_read;
  u.fd_write = u_fd_write;
  u.tune = u_tune;
  u.delay_us = u_delay_us;
  u.ms = u_ms;
#if SURF_FM
  u.key = u_key_fm;
#else
  u.key = u_key;
#endif
  u.speaker = u_speaker;
  u.say = u_say;
  u.fill = u_fill;
  u.text = u_text;
  u.poll = u_poll;
  u.wake = u_wake;
  u.front_end = u_front_end;
  u.px_begin = u_px_begin;
  u.px_put = u_px_put;
  u.px_end = u_px_end;
  u.wake_hz = WAKE_HZ;
  u.start_hz = api->rx_hz();
#ifdef SURF_START_HZ
  u.start_hz = SURF_START_HZ;   /* (a bench run: SURF starts here, e.g. 2 m) */
#endif
#ifdef SURF_RUN_S
  t_start = api->ms();
#endif
#if SURF_FM
#ifdef B13_NO_FM
  fm_ok = 0;                    /* (a bench run: 13 cm with the FM receiver never started) */
  (void)fmrx_init;
#else
  fm_ok = (uint8_t)fmrx_init(api);
#endif
  fz_t_start = api->ms();
  api->say(fm_ok ? "fm ok" : "fm none");
#if SURF_IQ
  if (fm_ok) pan_start();
#endif
#if SURF_FFT
  if (fm_ok) pan_load(0, 0);    /* W: flat to +-240 kHz, SURF's spectra */
#else
  fmw_park();
#endif
#endif
#if SURF_CPU_MHZ
  {
    char t[24];
    mm_int(mm_put(t, "surf cpu mhz="), cpu_clk_set(api, SURF_CPU_MHZ));
    api->say(t);
  }
#endif
  hz = uv21_surf(&u, ram, ram_len);
#if SURF_SSB
  ssb_irq_mask(0);
  ssb_irq_stop();
#endif
#if SURF_13CM
  b13_close();
#endif
#if SURF_FM
  fmrx_end();
#endif
#if SURF_CPU_MHZ
  cpu_clk_restore(api);
#endif
  return hz ? (int)(hz / 1000u) : -1;     /* (-1: no room for its state) */
}
