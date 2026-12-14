/* fstv_host.c: the Mini's FSTV demodulator (mod/fstv_core.h) on the host, against fields made
 * here the way tools/fstv_card.py makes them (the same timing and levels; a simpler picture:
 * eight grey bars, 8-pixel stripes, a checkerboard), as the Mini's tap would give them: 6 MS/s
 * I/Q, the carrier FV_IF above the LO and a few kHz off, the mirror 3 dB down, a DC offset,
 * noise, small integers. Bursts start anywhere in the field; the checks: the sync found, the
 * V-sync numbering the lines rightly, the bars in order, the stripes and the checkerboard there.
 *
 *   cc -O2 -std=c11 -I radios/uv5rmini/mod radios/uv5rmini/mod/host/fstv_host.c -lm -o fstv_host
 *   ./fstv_host [--pgm OUT.pgm]           (the decoded test picture, for a look)
 *   ./fstv_host --words FILE [--fm] [--first N]   (a burst of raw tap words: decode it, print the
 *                                         sync and its rows; N the field line its first line is, when
 *                                         it holds no V-sync)
 * SPDX-License-Identifier: MIT */
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fstv_core.h"

#define SPL 381                          /* samples a line at 6 MS/s */
#define FIELD (SPL * FV_LINES)
#define BURST 12288

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint8_t card(int r, int c) {
  if (r < 30) return (uint8_t)(255 * (c / 16) / 7);
  if (r < 80) return (c / 4) % 2 ? 255 : 0;           /* 8-pixel stripes */
  return ((r - 80) / 8 + c / 8) % 2 ? 255 : 0;
}

/* the field's level (sync tip 1.0 .. white 0.15) at sample n (6 MS/s), sharp edged */
static double level(long n) {
  long ln = (n / SPL) % FV_LINES + 1, k = n % SPL;
  double t = k / 6.0, hl = 63.5 / 2;
  if (ln <= 3 || (ln >= 7 && ln <= 9)) return fmod(t, hl) < 2.3 ? 1.0 : 0.75;
  if (ln >= 4 && ln <= 6) return fmod(t, hl) < 27.05 ? 1.0 : 0.75;
  if (t < 4.7) return 1.0;
  if (ln < FV_FIRST || ln > FV_LAST || t < 9.4 || t >= 62.0) return 0.75;
  {
    int r = (int)(ln - FV_FIRST) / 2, c = (int)((t - 9.4) / 52.6 * 128);
    if (c > 127) c = 127;
    return 0.70 - 0.55 * card(r, c) / 255.0;
  }
}

static uint32_t rng = 12345;
static double gauss(void) {
  double u, v;
  rng = rng * 1664525u + 1013904223u;
  u = ((rng >> 8) + 1.0) / 16777217.0;
  rng = rng * 1664525u + 1013904223u;
  v = (rng >> 8) / 16777216.0;
  return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

/* a burst of tap words from sample `start` of the repeating field */
static void tap(uint32_t *w, int nw, long start, double amp, double noise, int fm, double off_hz) {
  static double v[BURST + 16];
  for (int i = 0; i < nw + 16; i++) {    /* the video, a 7-tap average (~0.9 MHz first null) */
    double s = 0;
    for (int k = -3; k <= 3; k++) s += level(start + i - 8 + k);
    v[i] = s / 7;
  }
  double ph = 0;
  for (int i = 0; i < nw; i++) {
    double a, re, im, n = (double)(start + i);
    double lev = v[i + 8];
    if (fm) {
      double dev = 1.25e6 * (1.0 - 2.0 * (lev - 0.15) / 0.85);
      ph += 2 * M_PI * (dev + FV_IF + off_hz) / FV_FS;
      a = amp;
    } else {
      ph = 2 * M_PI * (FV_IF + off_hz) * n / FV_FS;
      a = amp * lev;
    }
    re = a * cos(ph);
    im = a * sin(ph);
    /* the mirror 3 dB down, a DC offset, the noise */
    double mr = 0.7 * re, mi = -0.7 * im;
    int32_t I = (int32_t)lround(re + mr + 180 + noise * gauss());
    int32_t Q = (int32_t)lround(im + mi - 120 + noise * gauss());
    w[i] = fv_pack(I, Q);
  }
  fv_reverse(w, nw);                     /* as the Mini's tap writes it: backwards in time */
}

static uint32_t buf[BURST];
static uint32_t prof[FV_PROF];

typedef struct {
  int ok, vline, lines, rows, right;
  int32_t snr10, z10;
} result_t;

/* decode one burst into pic (rows found are blended in with weight 2^-k); first_line: the field
   line the burst starts in (to check the numbering) */
static result_t decode(uint8_t pic[FV_H][FV_W], long start, double amp, double noise, int fm, int k) {
  result_t r = {0};
  fv_sync_t s;
  uint8_t px[FV_W];
  tap(buf, BURST, start, amp, noise, fm, 23e3);
  fv_reverse(buf, BURST);
  int n = fv_front(buf, BURST, fm ? FV_FM : FV_AM);
  fv_sync((const uint16_t *)buf, n, &s, prof);
  r.ok = s.ok;
  r.vline = s.vline;
  r.lines = s.lines;
  r.snr10 = s.snr10;
  r.z10 = s.z10;
  if (!s.ok) return r;
  /* the true field line of burst line i: its sync edge's time, from the burst's first word */
  for (int i = 0; i < s.lines; i++) {
    long t = start + FV_HALF + (long)(((int64_t)(s.edge_q + i * FV_LINE_Q) * 2) / FV_Q);
    long truth = ((t + SPL / 2) / SPL) % FV_LINES + 1;
    int32_t ln = fv_field_line(&s, i, (int32_t)(((start + FV_HALF) / SPL) % FV_LINES) + 1);
    if (s.vline >= 0) r.right += ln == truth;
    if (ln < FV_FIRST || ln > FV_LAST) continue;
    fv_pixels((const uint16_t *)buf, n, &s, i, px);
    fv_blend(pic[(ln - FV_FIRST) / 2], px, k);
    r.rows++;
  }
  return r;
}

/* span: the least white-bar minus black-bar a picture must show (a weak AM picture is greyer: the
   noise lifts the envelope's mean most where the carrier is weakest, at white) */
static void check_picture(uint8_t pic[FV_H][FV_W], int r0, int r1, const char *what, int tol, int span) {
  int bars[8];
  for (int b = 0; b < 8; b++) {
    int s = 0, c = 0;
    for (int r = 4; r < 26; r++)
      if (r >= r0 && r < r1)
        for (int x = 16 * b + 5; x < 16 * b + 11; x++) s += pic[r][x], c++;
    bars[b] = c ? s / c : -1;
  }
  if (r0 < 26 && r1 > 4) {
    int mono = 1;
    for (int b = 1; b < 8; b++) mono &= bars[b] > bars[b - 1] - tol;
    CHECK(mono && bars[7] - bars[0] > span, "%s: bars %d %d %d %d %d %d %d %d", what, bars[0], bars[1], bars[2],
          bars[3], bars[4], bars[5], bars[6], bars[7]);
  }
  if (r0 < 70 && r1 > 40) {              /* stripes: dark and light columns apart */
    int on = 0, offc = 0, c = 0;
    for (int r = 40; r < 70; r++)
      if (r >= r0 && r < r1)
        for (int x = 8; x < 120; x += 8) on += pic[r][x + 5], offc += pic[r][x + 1], c++;
    CHECK(c && (on - offc) / c > 60, "%s: stripes %d vs %d", what, c ? on / c : 0, c ? offc / c : 0);
  }
}

static void write_pgm(const char *path, uint8_t pic[FV_H][FV_W]) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P5\n%d %d\n255\n", FV_W, FV_H);
  fwrite(pic, 1, FV_W * FV_H, f);
  fclose(f);
}

static int words_file(const char *path, int fm, int first) {
  FILE *f = fopen(path, "rb");
  static uint32_t w[65536];
  static uint8_t px[FV_W];
  fv_sync_t s;
  int nw;
  if (!f) return 2;
  nw = (int)fread(w, 4, 65536, f);
  fclose(f);
  int n = fv_front(w, nw, fm ? FV_FM : FV_AM);
  fv_sync((const uint16_t *)w, n, &s, prof);
  printf("words %d env %d ok %d edge_q %d tip %d blank %d noise %d snr10 %d lines %d vline %d\n", nw, n, s.ok,
         s.edge_q, s.tip, s.blank, s.noise, s.snr10, s.lines, s.vline);
  for (int i = 0; i < s.lines; i++) {
    fv_pixels((const uint16_t *)w, n, &s, i, px);
    printf("row %d line %d:", i, fv_field_line(&s, i, first));
    for (int p = 0; p < FV_W; p++) printf("%02x", px[p]);
    printf("\n");
  }
  return 0;
}

/* --sim AMP NOISE BURSTS K [PGM]: BURSTS bursts from random places, integrated with weight 2^-K
   both ways: clipped pixels (fv_pixels + fv_blend) and unclipped (fv_raw + fv_acc + fv_levels),
   as the live module would: how weak a picture comes out (the bars, the stripes' contrast) */
static void measure(uint8_t pic[FV_H][FV_W], int bars[8], int *on, int *offc) {
  int c = 0;
  *on = *offc = 0;
  for (int b = 0; b < 8; b++) {
    int s2 = 0, n2 = 0;
    for (int r = 4; r < 26; r++)
      for (int x = 16 * b + 5; x < 16 * b + 11; x++) s2 += pic[r][x], n2++;
    bars[b] = s2 / n2;
  }
  for (int r = 40; r < 70; r++)
    for (int x = 8; x < 120; x += 8) *on += pic[r][x + 5], *offc += pic[r][x + 1], c++;
  *on /= c;
  *offc /= c;
}

static int sim_bars[8], sim_on, sim_off;
static int sim_mode = FV_AM;
static int sim_direct = 0;
static int sim_hints, sim_fallbacks;
static int sim(double amp, double noise, int bursts, int k, const char *pgm) {
  static uint8_t pic[FV_H][FV_W], pic2[FV_H][FV_W];
  static int16_t acc[FV_H][FV_W], x[FV_W];
  int ok = 0, bars[8], on, offc;
  memset(pic, 128, sizeof pic);
  for (int r = 0; r < FV_H; r++) acc[r][0] = -32768;
  fv_carr_t carr = {0, 0, 0};
  for (int b = 0; b < bursts; b++) {
    fv_sync_t sy;
    uint8_t px[FV_W];
    rng = rng * 1664525u + 1013904223u;
    long start = (long)((rng >> 4) % FIELD);
    tap(buf, BURST, start, amp, noise, 0, 23e3);
    if (sim_direct) {
      long off = (SPL - (start + FV_HALF) % SPL) % SPL;
      int hint = ((int)(off / 2) + 2 + (int)((rng >> 8) % 9) - 4) % (FV_PROF - 1);
      if (hint < 0) hint += FV_PROF - 1;
      sim_hints++;
      if (fv_direct_sync(buf, BURST, hint, &sy, prof, &carr)) {
        ok++;
        static int16_t r0b[FV_W] __attribute__((aligned(4)));
        int pend_r = -1;
        for (int i = 0; i < sy.lines; i++) {
          long t = start + FV_HALF + (long)(((int64_t)(sy.edge_q + i * FV_LINE_Q) * 2) / FV_Q);
          long ln = ((t + SPL / 2) / SPL) % FV_LINES + 1;
          if (ln < FV_FIRST || ln > FV_LAST) continue;
          int r = (int)(ln - FV_FIRST) / 2;
          if (pend_r == r) {
            if (fv_direct_line_acc(buf, BURST, &carr, &sy, i, r0b, acc[r], k, acc[r][0] == -32768)) {
              pend_r = -1;
              continue;
            }
          }
          if (pend_r >= 0) {
            fv_acc_one(acc[pend_r], r0b, k, acc[pend_r][0] == -32768);
            pend_r = -1;
          }
          if (fv_direct_line(buf, BURST, &carr, &sy, i, r0b)) pend_r = r;
        }
        if (pend_r >= 0) fv_acc_one(acc[pend_r], r0b, k, acc[pend_r][0] == -32768);
        continue;
      }
      sim_fallbacks++;
      int n = fv_front(buf, BURST, FV_AMFX);
      fv_sync((const uint16_t *)buf, n, &sy, prof);
      if (!sy.ok) continue;
      ok++;
      for (int i = 0; i < sy.lines; i++) {
        long t = start + FV_HALF + (long)(((int64_t)(sy.edge_q + i * FV_LINE_Q) * 2) / FV_Q);
        long ln = ((t + SPL / 2) / SPL) % FV_LINES + 1;
        if (ln < FV_FIRST || ln > FV_LAST) continue;
        int r = (int)(ln - FV_FIRST) / 2;
        fv_raw_acc((const uint16_t *)buf, n, &sy, i, acc[r], k, acc[r][0] == -32768);
      }
      continue;
    }
    if (sim_mode != FV_AMFX) fv_reverse(buf, BURST);   /* FV_AMFX reads it as the tap wrote it */
    int n = fv_front(buf, BURST, sim_mode);
    fv_sync((const uint16_t *)buf, n, &sy, prof);
    if (!sy.ok) continue;
    ok++;
    {                                    /* fv_sync_at hinted as the radio hints it (from the field's timing, a
                                            few samples off): the same sync when it answers, else it says so */
      static uint32_t prof2[FV_PROF];
      fv_sync_t s2;
      long off = (SPL - (start + FV_HALF) % SPL) % SPL;              /* 6 MS/s samples to the first edge */
      int hint = (int)(off / 2) + 2 + (int)((rng >> 8) % 9) - 4;     /* the box starts ~2 after the edge */
      sim_hints++;
      if (fv_sync_at((const uint16_t *)buf, n, &s2, prof2, hint % (FV_PROF - 1))) {
        CHECK(s2.edge_q == sy.edge_q && s2.tip == sy.tip && s2.blank == sy.blank && s2.vline == sy.vline,
              "fv_sync_at hint %d: edge %d tip %d blank %d vs full %d %d %d", hint, s2.edge_q, s2.tip, s2.blank,
              sy.edge_q, sy.tip, sy.blank);
      } else {
        sim_fallbacks++;
      }
    }
    for (int i = 0; i < sy.lines; i++) {   /* the lines' true numbers: this checks the pixels only */
      long t = start + FV_HALF + (long)(((int64_t)(sy.edge_q + i * FV_LINE_Q) * 2) / FV_Q);
      long ln = ((t + SPL / 2) / SPL) % FV_LINES + 1;
      if (ln < FV_FIRST || ln > FV_LAST) continue;
      int r = (int)(ln - FV_FIRST) / 2;
      fv_pixels((const uint16_t *)buf, n, &sy, i, px);
      fv_blend(pic[r], px, k);
      fv_raw((const uint16_t *)buf, n, &sy, i, x);
      for (int p = 0; p < FV_W; p++) {   /* fv_raw's fast path gives what fv_at gives */
        int32_t q = sy.edge_q + i * FV_LINE_Q + FV_ACT_Q + (int32_t)(((int64_t)(2 * p + 1) * FV_ACT_LEN_Q) / (2 * FV_W));
        int32_t v = (fv_at((const uint16_t *)buf, n, q - 80) + fv_at((const uint16_t *)buf, n, q + 80)) >> 1;
        int32_t g = (sy.blank - v) * 4;
        g = g < -32767 ? -32767 : g > 32767 ? 32767 : g;
        CHECK(x[p] == g, "fv_raw line %d px %d: %d vs %d", i, p, x[p], g);
        if (x[p] != g) break;
      }
      {                                  /* fv_raw_acc (the radio's one pass) = fv_raw then fv_acc */
        int16_t ref[FV_W], one[FV_W];
        int first = acc[r][0] == -32768;
        memcpy(ref, acc[r], sizeof ref);
        if (first) memcpy(ref, x, sizeof x);
        else fv_acc(ref, x, k);
        memcpy(one, acc[r], sizeof one);
        fv_raw_acc((const uint16_t *)buf, n, &sy, i, one, k, first);
        CHECK(FV_PX_SMOOTH == 0 || !memcmp(one, ref, sizeof ref), "fv_raw_acc differs from fv_raw + fv_acc, line %d", i);
        memcpy(acc[r], FV_PX_SMOOTH ? ref : one, sizeof ref);
      }
    }
  }
  int32_t lo, hi;
  fv_levels(&acc[0][0], FV_H * FV_W, &lo, &hi);
  {                                      /* the 32-bit levels the radio uses agree to a few % of the range */
    int32_t lo2, hi2, tol = (hi - lo) / 25 + 2;
    fv_levels32(&acc[0][0], FV_H * FV_W, &lo2, &hi2);
    CHECK(abs(lo2 - lo) <= tol && abs(hi2 - hi) <= tol, "fv_levels32 %d..%d vs fv_levels %d..%d", lo2, hi2, lo, hi);
    int32_t lo3, hi3, tol3 = (hi - lo) / 10 + 4;
    fv_levels32_fast(&acc[0][0], FV_H * FV_W, &lo3, &hi3);
    CHECK(abs(lo3 - lo) <= tol3 && abs(hi3 - hi) <= tol3, "fv_levels32_fast %d..%d vs fv_levels %d..%d", lo3, hi3, lo, hi);
  }
  for (int r = 0; r < FV_H; r++)
    for (int p = 0; p < FV_W; p++) pic2[r][p] = acc[r][0] == -32768 ? 0 : fv_grey(acc[r][p], lo, hi);
  for (int x = lo - 50; x < hi + 50; x += 7)     /* the divide-once grey agrees with fv_grey */
    CHECK(abs(fv_grey(x, lo, hi) - fv_grey_q(x, lo, hi, fv_grey_k(lo, hi))) <= 1, "grey %d: %d vs %d", x, fv_grey(x, lo, hi),
          fv_grey_q(x, lo, hi, fv_grey_k(lo, hi)));
  measure(pic, bars, &on, &offc);
  printf("  %s: %d of %d hinted syncs fell back to the whole line\n",
         sim_direct ? "fv_direct_sync" : "fv_sync_at", sim_fallbacks, sim_hints);
  printf("sim amp %.0f noise %.0f k %d: %d of %d bursts synced\n  clipped:   bars %d %d %d %d %d %d %d %d; stripes %d vs %d\n",
         amp, noise, k, ok, bursts, bars[0], bars[1], bars[2], bars[3], bars[4], bars[5], bars[6], bars[7], on, offc);
  measure(pic2, bars, &on, &offc);
  memcpy(sim_bars, bars, sizeof bars);
  sim_on = on, sim_off = offc;
  printf("  unclipped: bars %d %d %d %d %d %d %d %d; stripes %d vs %d (levels %d..%d)\n", bars[0], bars[1], bars[2],
         bars[3], bars[4], bars[5], bars[6], bars[7], on, offc, lo, hi);
  if (pgm) write_pgm(pgm, pic2);
  return 0;
}

int main(int argc, char **argv) {
  static uint8_t pic[FV_H][FV_W];
  const char *pgm = 0;
  for (int a = 1; a < argc; a++) {
    if (!strcmp(argv[a], "--pgm") && a + 1 < argc) pgm = argv[++a];
    else if (!strcmp(argv[a], "--coh")) sim_mode = FV_AMC;
    else if (!strcmp(argv[a], "--fast")) sim_mode = FV_AMF;
    else if (!strcmp(argv[a], "--fuse")) sim_mode = FV_AMFX;
    else if (!strcmp(argv[a], "--direct")) sim_direct = 1;
    else if (!strcmp(argv[a], "--sim") && a + 4 < argc)
      return sim(atof(argv[a + 1]), atof(argv[a + 2]), atoi(argv[a + 3]), atoi(argv[a + 4]), a + 5 < argc ? argv[a + 5] : 0);
    else if (!strcmp(argv[a], "--words") && a + 1 < argc) {
      int fm = 0, first = 1;
      for (int b = a + 2; b < argc; b++) {
        if (!strcmp(argv[b], "--fm")) fm = 1;
        else if (!strcmp(argv[b], "--first") && b + 1 < argc) first = atoi(argv[++b]);
      }
      return words_file(argv[a + 1], fm, first);
    }
  }
  /* 1. strong AM, a burst from the field's start: V-sync seen, lines numbered, rows 0-6 */
  {
    result_t r = decode(pic, 0, 60, 2, 0, 0);
    CHECK(r.ok && r.vline >= 0 && r.right == r.lines, "am line 1: ok %d vline %d right %d of %d", r.ok, r.vline,
          r.right, r.lines);
    printf("am burst at line 1: snr %d.%d, vline %d, %d lines numbered right of %d, %d picture rows\n",
           r.snr10 / 10, r.snr10 % 10, r.vline, r.right, r.lines, r.rows);
  }
  /* 2. strong AM, the whole picture in 32-line strips, numbered from the true start line */
  memset(pic, 0, sizeof pic);
  for (int st = 18; st < 240; st += 30) {
    result_t r = decode(pic, (long)st * SPL + 77, 60, 2, 0, 0);
    CHECK(r.ok && r.rows > 20, "am strip %d: ok %d rows %d", st, r.ok, r.rows);
  }
  check_picture(pic, 0, FV_H, "am strong", 4, 200);
  if (pgm) write_pgm(pgm, pic);
  /* 3. weak AM: one strip of bars, eight bursts blended (the card is still) */
  {
    memset(pic, 0, sizeof pic);
    int ok = 0;
    result_t r = {0};
    for (int k = 0; k < 8; k++) {
      r = decode(pic, (long)18 * SPL + 1000 * k, 12, 10, 0, k ? 2 : 0);
      ok += r.ok;
    }
    printf("am weak (amp 12, noise 10 a sample): %d of 8 bursts synced, snr %d.%d, z %d.%d\n", ok, r.snr10 / 10,
           r.snr10 % 10, r.z10 / 10, r.z10 % 10);
    CHECK(ok >= 7, "am weak: %d of 8 synced", ok);
    check_picture(pic, 0, 30, "am weak, 8 blended", 12, 40);
  }
  /* 4. narrowband FM (+-1.25 MHz), moderate noise */
  {
    memset(pic, 0, sizeof pic);
    result_t r = decode(pic, 0, 40, 8, 1, 0);
    CHECK(r.ok && r.vline >= 0 && r.right == r.lines, "fm line 1: ok %d vline %d right %d of %d", r.ok, r.vline,
          r.right, r.lines);
    for (int st = 18; st < 240; st += 30) decode(pic, (long)st * SPL + 5, 40, 8, 1, 0);
    check_picture(pic, 0, FV_H, "fm", 6, 200);
    printf("fm: snr %d.%d, vline %d\n", r.snr10 / 10, r.snr10 % 10, r.vline);
  }
  /* 4b. FV_AMFR on a burst as the tap writes it = fv_reverse then FV_AMF, bit for bit */
  {
    static uint32_t a[BURST], b[BURST];
    tap(a, BURST, 5000, 30, 10, 0, 23e3);
    memcpy(b, a, sizeof a);
    fv_reverse(b, BURST);
    int na = fv_front(a, BURST, FV_AMFR), nb = fv_front(b, BURST, FV_AMF), diff = 0;
    for (int i = 0; i < na; i++) diff += ((uint16_t *)a)[i] != ((uint16_t *)b)[i];
    CHECK(na == nb && diff == 0, "FV_AMFR vs fv_reverse + FV_AMF: %d of %d samples differ", diff, na);
  }
  /* 4c. FV_AMFX (one pass, 11 taps) against FV_AMFR (19 taps) on the same tap burst: as many
     samples, the same centres (best lag 0), the same picture to the shorter filter's difference */
  {
    static uint32_t a[BURST], b[BURST];
    tap(a, BURST, 5000, 30, 10, 0, 23e3);
    memcpy(b, a, sizeof a);
    int na = fv_front(a, BURST, FV_AMFR), nb = fv_front(b, BURST, FV_AMFX);
    const uint16_t *ea = (const uint16_t *)a, *eb = (const uint16_t *)b;
    double best = -2, c0 = 0;
    int best_lag = 99;
    for (int lag = -3; lag <= 3; lag++) {
      double sa = 0, sb = 0, sab = 0, saa = 0, sbb = 0;
      int m = 0;
      for (int i = 20; i < na - 20; i++) {
        double x = ea[i], y = eb[i + lag];
        sa += x, sb += y, sab += x * y, saa += x * x, sbb += y * y, m++;
      }
      double c = (sab - sa * sb / m) / sqrt((saa - sa * sa / m) * (sbb - sb * sb / m));
      if (c > best) best = c, best_lag = lag;
      if (!lag) c0 = c;
    }
    double md = 0;
    for (int i = 0; i < na; i++) md += fabs((double)ea[i] - eb[i]);
    md /= na;
    CHECK(na == nb && best_lag == 0 && c0 > 0.97, "FV_AMFX vs FV_AMFR: n %d/%d, best lag %d, corr %.4f", na, nb,
          best_lag, c0);
    printf("FV_AMFX vs FV_AMFR: corr %.4f, mean |diff| %.1f (of 65536)\n", c0, md);
  }
  /* 4d. Direct active-only path (fv_direct_sync + fv_direct_line + fv_direct_line_acc):
     - clean burst at +23 kHz vs FV_AMFX + fv_raw: edge matches within 0.5 sample, corr > 0.99;
     - wide offset (-60 kHz, beyond FV_AMFX's 64-sample block limit): still locks cleanly and
       matches the ground-truth card;
     - fv_direct_line_acc equals fv_direct_line + fv_acc_pair bit for bit. */
  {
    static uint32_t a[BURST], b[BURST];
    static uint32_t p1[FV_PROF], p2[FV_PROF];
    static int16_t ra[FV_W] __attribute__((aligned(4))), rb[FV_W] __attribute__((aligned(4)));
    static int16_t r1[FV_W] __attribute__((aligned(4))), acc1[FV_W] __attribute__((aligned(4))),
        acc2[FV_W] __attribute__((aligned(4)));
    long st = 20 * SPL + 137;
    long off = (SPL - (st + FV_HALF) % SPL) % SPL;
    int hint = ((int)(off / 2) + 2 + 3) % (FV_PROF - 1);
    {
      tap(a, BURST, st, 40, 1, 0, 23e3);
      memcpy(b, a, sizeof a);
      fv_sync_t sa, sb;
      fv_carr_t carr = {0, 0, 0};
      int na = fv_front(a, BURST, FV_AMFX);
      fv_sync((const uint16_t *)a, na, &sa, p1);
      int dok = fv_direct_sync(b, BURST, hint, &sb, p2, &carr);
      int32_t true_edge_q = (int32_t)(off * FV_Q / 2);
      CHECK(dok && abs(sb.edge_q - true_edge_q) <= 128 && abs(sb.edge_q - sa.edge_q) <= 320,
            "direct sync +23k: dok %d edge %d vs true %d (AMFX %d)", dok, sb.edge_q, true_edge_q, sa.edge_q);
      double sx = 0, sy2 = 0, sxy = 0, sxx = 0, syy = 0;
      int cnt = 0;
      for (int i = 1; i < sa.lines - 1 && i < sb.lines - 1; i++) {
        fv_raw((const uint16_t *)a, na, &sa, i, ra);
        if (!fv_direct_line(b, BURST, &carr, &sb, i, rb)) continue;
        for (int p = 2; p < FV_W - 2; p++) {
          double x = ra[p], y = rb[p];
          sx += x, sy2 += y, sxy += x * y, sxx += x * x, syy += y * y, cnt++;
        }
      }
      double c = cnt ? (sxy - sx * sy2 / cnt) / sqrt((sxx - sx * sx / cnt) * (syy - sy2 * sy2 / cnt)) : 0;
      CHECK(cnt > 2000 && c > 0.99, "direct vs FV_AMFX +23k: cnt %d corr %.4f", cnt, c);
      printf("direct vs FV_AMFX (+23 kHz, clean): edge %d vs %d, tip %d/%d, blank %d/%d, corr %.4f\n",
             sb.edge_q, sa.edge_q, sb.tip, sa.tip, sb.blank, sa.blank, c);
      /* bit-exact check of fv_direct_line_acc vs fv_direct_line + fv_acc_pair */
      fv_direct_line(b, BURST, &carr, &sb, 2, rb);
      fv_direct_line(b, BURST, &carr, &sb, 3, r1);
      for (int first = 1; first >= 0; first--) {
        for (int p = 0; p < FV_W; p++) acc1[p] = acc2[p] = (int16_t)(p * 17 - 900);
        fv_acc_pair(acc1, rb, r1, 4, first);
        int ok2 = fv_direct_line_acc(b, BURST, &carr, &sb, 3, rb, acc2, 4, first);
        CHECK(ok2 && !memcmp(acc1, acc2, sizeof acc1), "fv_direct_line_acc mismatch (first=%d)", first);
      }
      /* wrap-boundary check: sync right near k = 0/189 (previously caused ~20% fallbacks) */
      for (int ws = 0; ws < 2; ws++) {
        long wst = 20 * SPL + (ws ? 360 : 5);
        long woff = (SPL - (wst + FV_HALF) % SPL) % SPL;
        int whint = ((int)(woff / 2) + 2) % (FV_PROF - 1);
        tap(b, BURST, wst, 40, 2, 0, 23e3);
        int wok = fv_direct_sync(b, BURST, whint, &sb, p2, &carr);
        int32_t wtrue = (int32_t)(woff * FV_Q / 2);
        int32_t werr = abs(sb.edge_q - wtrue);
        if (werr > (FV_PROF - 1) * FV_Q / 2) werr = (FV_PROF - 1) * FV_Q - werr;
        CHECK(wok && werr <= 256, "direct wrap %d (hint %d): ok %d edge %d vs true %d", ws, whint, wok, sb.edge_q, wtrue);
      }
    }
    {                                    /* -60 kHz offset: outside FV_AMFX's +-47 kHz range, inside direct's +-94 kHz */
      tap(b, BURST, st, 40, 4, 0, -60e3);
      fv_sync_t sb;
      fv_carr_t carr = {0, 0, 0};
      int dok = fv_direct_sync(b, BURST, hint, &sb, p2, &carr);
      CHECK(dok && sb.tip - sb.blank > 120, "direct -60k: dok %d span %d", dok, sb.tip - sb.blank);
      int bar_sum[8] = {0}, bar_n[8] = {0};
      for (int i = 1; i < sb.lines - 1; i++) {
        if (!fv_direct_line(b, BURST, &carr, &sb, i, rb)) continue;
        for (int b8 = 0; b8 < 8; b8++)
          for (int x = 16 * b8 + 5; x < 16 * b8 + 11; x++) bar_sum[b8] += rb[x], bar_n[b8]++;
      }
      int mono = 1;
      for (int b8 = 1; b8 < 8; b8++) mono &= (bar_sum[b8] / bar_n[b8]) > (bar_sum[b8 - 1] / bar_n[b8 - 1]);
      CHECK(mono, "direct -60k bars not monotonic");
      printf("direct (-60 kHz): edge %d, span %d, bars %d..%d\n", sb.edge_q, sb.tip - sb.blank,
             bar_sum[0] / bar_n[0], bar_sum[7] / bar_n[7]);
    }
  }
  /* 4e. Color I/Q line-sequential round-trip: 8 SMPTE color bars (White, Yellow, Cyan, Green,
     Magenta, Red, Blue, Black) modulated as I (negative AM Y) + j * Q (0 on sync/blanking,
     +0.70*Cb on even active lines, +0.70*Cr on odd active lines) with +23 kHz offset, 3 dB mirror,
     DC offset, and noise -> fv_direct_sync + fv_direct_color_ph + fv_direct_line[_acc]_color ->
     fv_yuv_rgb565[_be] recovers all 8 RGB bars cleanly, and B&W path sees clean Y! */
  {
    static const uint8_t smpte[8][3] = {
        {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
        {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0},
    };
    static uint32_t cb[BURST];
    static uint32_t pc[FV_PROF];
    static int16_t acc_y[FV_H][FV_W] __attribute__((aligned(4))), r0c[FV_W] __attribute__((aligned(4)));
    static int8_t acc_u[FV_H / 2][FV_W / 2], acc_v[FV_H / 2][FV_W / 2];
    static double vi[BURST + 16], vq[BURST + 16];
    long st = 20 * SPL + 137;
    for (int i = 0; i < BURST + 16; i++) {
      double si = 0, sq = 0;
      for (int k = -3; k <= 3; k++) {
        long n = st + i - 8 + k;
        long ln = (n / SPL) % FV_LINES + 1, col = n % SPL;
        double t = col / 6.0, hl = 63.5 / 2;
        double li = 0.75, lq = 0.0;
        if (ln <= 3 || (ln >= 7 && ln <= 9)) li = fmod(t, hl) < 2.3 ? 1.0 : 0.75;
        else if (ln >= 4 && ln <= 6) li = fmod(t, hl) < 27.05 ? 1.0 : 0.75;
        else if (t < 4.7) li = 1.0;
        else if (ln >= FV_FIRST && ln <= FV_LAST && t >= 9.4 && t < 62.0) {
          int c = (int)((t - 9.4) / 52.6 * 128);
          if (c > 127) c = 127;
          int b8 = c / 16;
          double R = smpte[b8][0], G = smpte[b8][1], B = smpte[b8][2];
          double Y = 0.299 * R + 0.587 * G + 0.114 * B;
          double Cb = (B - Y) / (1.772 * 255.0);
          double Cr = (R - Y) / (1.402 * 255.0);
          li = 0.70 - 0.55 * Y / 255.0;
          lq = 0.70 * (((ln - FV_FIRST) & 1) ? Cr : Cb);
        }
        si += li, sq += lq;
      }
      vi[i] = si / 7.0;
      vq[i] = sq / 7.0;
    }
    for (int i = 0; i < BURST; i++) {
      double n = (double)(st + i);
      double ph = 2 * M_PI * (FV_IF + 23e3) * n / FV_FS;
      double cph = cos(ph), sph = sin(ph);
      double li = 50.0 * vi[i + 8], lq = 50.0 * vq[i + 8];
      double re = li * cph - lq * sph;
      double im = li * sph + lq * cph;
      double mr = 0.7 * re, mi = -0.7 * im;
      int32_t I = (int32_t)lround(re + mr + 180 + 2.0 * gauss());
      int32_t Q = (int32_t)lround(im + mi - 120 + 2.0 * gauss());
      cb[i] = fv_pack(I, Q);
    }
    fv_reverse(cb, BURST);
    for (int r = 0; r < FV_H; r++) acc_y[r][0] = -32768;
    memset(acc_u, 0, sizeof acc_u);
    memset(acc_v, 0, sizeof acc_v);
    long off = (SPL - (st + FV_HALF) % SPL) % SPL;
    int hint = ((int)(off / 2) + 2 + 2) % (FV_PROF - 1);
    fv_sync_t sc;
    fv_carr_t cc = {0, 0, 0};
    int cok = fv_direct_sync(cb, BURST, hint, &sc, pc, &cc);
    CHECK(cok, "color direct sync failed");
    fv_direct_color_ph(cb, BURST, &sc, &cc);
    int pend_r = -1;
    for (int i = 0; i < sc.lines; i++) {
      long t = st + FV_HALF + (long)(((int64_t)(sc.edge_q + i * FV_LINE_Q) * 2) / FV_Q);
      long ln = ((t + SPL / 2) / SPL) % FV_LINES + 1;
      if (ln < FV_FIRST || ln > FV_LAST) continue;
      int r = (int)(ln - FV_FIRST) / 2;
      int8_t *cacc = ((ln - FV_FIRST) & 1) ? acc_v[r >> 1] : acc_u[r >> 1];
      int c_first = acc_y[r & ~1][0] == -32768 && acc_y[(r & ~1) + 1][0] == -32768;
      if (pend_r == r) {
        if (fv_direct_line_acc_color(cb, BURST, &cc, &sc, i, r0c, acc_y[r], 0, 1, cacc, 0, c_first)) {
          pend_r = -1;
          continue;
        }
      }
      if (pend_r >= 0) {
        fv_acc_one(acc_y[pend_r], r0c, 0, 1);
        pend_r = -1;
      }
      if (fv_direct_line_color(cb, BURST, &cc, &sc, i, r0c, cacc, 0, c_first)) pend_r = r;
    }
    if (pend_r >= 0) fv_acc_one(acc_y[pend_r], r0c, 0, 1);
    /* Calibrated Y mapping from sync height: black = 0.20*span, white = 2.40*span (in *4 units) */
    int32_t span = sc.tip - sc.blank;
    int32_t y_lo = (span * 4) / 5, y_hi = (span * 48) / 5;
    int32_t y_k = fv_grey_k(y_lo, y_hi);
    int bar_rgb[8][3] = {{0}};
    int bar_cnt[8] = {0};
    for (int r = 2; r < 12; r++) {
      if (acc_y[r][0] == -32768) continue;
      for (int b8 = 0; b8 < 8; b8++) {
        for (int x = 16 * b8 + 4; x < 16 * b8 + 12; x++) {
          int32_t y8 = fv_grey_q(acc_y[r][x], y_lo, y_hi, y_k);
          int32_t u = acc_u[r >> 1][x >> 1], v = acc_v[r >> 1][x >> 1];
          uint16_t p565 = fv_yuv_rgb565(y8, u, v);
          uint16_t pbe = fv_yuv_rgb565_be(y8, u, v);
          CHECK(pbe == (uint16_t)((p565 >> 8) | ((p565 & 0xFFu) << 8)), "rgb565_be swap mismatch");
          bar_rgb[b8][0] += ((p565 >> 11) & 31) * 255 / 31;
          bar_rgb[b8][1] += ((p565 >> 5) & 63) * 255 / 63;
          bar_rgb[b8][2] += (p565 & 31) * 255 / 31;
          bar_cnt[b8]++;
        }
      }
    }
    for (int b8 = 0; b8 < 8; b8++) {
      CHECK(bar_cnt[b8] > 20, "color bar %d empty", b8);
      int R = bar_rgb[b8][0] / bar_cnt[b8], G = bar_rgb[b8][1] / bar_cnt[b8], B = bar_rgb[b8][2] / bar_cnt[b8];
      int got[3] = {R, G, B};
      for (int ch = 0; ch < 3; ch++) {
        if (smpte[b8][ch] == 255) CHECK(got[ch] > 195, "color bar %d ch %d: got (%d,%d,%d)", b8, ch, R, G, B);
        else CHECK(got[ch] < 60, "color bar %d ch %d: got (%d,%d,%d)", b8, ch, R, G, B);
      }
    }
    printf("color I/Q 8-bar round-trip: W(%d,%d,%d) Y(%d,%d,%d) C(%d,%d,%d) G(%d,%d,%d) M(%d,%d,%d) R(%d,%d,%d) B(%d,%d,%d) K(%d,%d,%d)\n",
           bar_rgb[0][0] / bar_cnt[0], bar_rgb[0][1] / bar_cnt[0], bar_rgb[0][2] / bar_cnt[0],
           bar_rgb[1][0] / bar_cnt[1], bar_rgb[1][1] / bar_cnt[1], bar_rgb[1][2] / bar_cnt[1],
           bar_rgb[2][0] / bar_cnt[2], bar_rgb[2][1] / bar_cnt[2], bar_rgb[2][2] / bar_cnt[2],
           bar_rgb[3][0] / bar_cnt[3], bar_rgb[3][1] / bar_cnt[3], bar_rgb[3][2] / bar_cnt[3],
           bar_rgb[4][0] / bar_cnt[4], bar_rgb[4][1] / bar_cnt[4], bar_rgb[4][2] / bar_cnt[4],
           bar_rgb[5][0] / bar_cnt[5], bar_rgb[5][1] / bar_cnt[5], bar_rgb[5][2] / bar_cnt[5],
           bar_rgb[6][0] / bar_cnt[6], bar_rgb[6][1] / bar_cnt[6], bar_rgb[6][2] / bar_cnt[6],
           bar_rgb[7][0] / bar_cnt[7], bar_rgb[7][1] / bar_cnt[7], bar_rgb[7][2] / bar_cnt[7]);
  }
  /* 5. nothing but noise: no sync */
  {
    for (int i = 0; i < BURST; i++) buf[i] = fv_pack((int32_t)lround(10 * gauss()), (int32_t)lround(10 * gauss()));
    fv_sync_t s;
    int n = fv_front(buf, BURST, FV_AM);
    fv_sync((const uint16_t *)buf, n, &s, prof);
    CHECK(!s.ok, "noise synced (z10 %d)", s.z10);
    printf("noise only: z %d.%d, ok %d\n", s.z10 / 10, s.z10 % 10, s.ok);
  }
  {                                       /* the bench's level (mini-13cm-vid-e: carrier ~13 of noise
                                             ~20 a component), integrated unclipped over 600 bursts */
    sim(22, 20, 600, 4, 0);
    int mono = 1;
    for (int b = 1; b < 8; b++) mono &= sim_bars[b] > sim_bars[b - 1] - 12;
    CHECK(mono && sim_bars[7] - sim_bars[0] > 100, "weak unclipped bars %d .. %d", sim_bars[0], sim_bars[7]);
    CHECK(sim_on - sim_off > 50, "weak unclipped stripes %d vs %d", sim_on, sim_off);
  }
  {                                       /* same weak bench level through the direct active-only path */
    sim_direct = 1;
    sim_hints = sim_fallbacks = 0;
    sim(22, 20, 600, 4, 0);
    sim_direct = 0;
    int mono = 1;
    for (int b = 1; b < 8; b++) mono &= sim_bars[b] > sim_bars[b - 1] - 12;
    CHECK(mono && sim_bars[7] - sim_bars[0] > 140, "weak direct bars %d .. %d", sim_bars[0], sim_bars[7]);
    CHECK(sim_on - sim_off > 90, "weak direct stripes %d vs %d", sim_on, sim_off);
  }
  printf(fails ? "fstv_host: %d FAILED\n" : "fstv_host: all passed\n", fails);
  return fails != 0;
}
