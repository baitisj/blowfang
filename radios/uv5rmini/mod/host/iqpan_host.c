/* iqpan_host.c: checks for SURF's I/Q panadapter arithmetic (mod/iqpan_core.h) on the PC.
 *
 * - the sine table is within 2 LSB of sin() (Q15);
 * - the software FFT matches a double-precision DFT within 0.1 % of the peak, on a tone, two
 *   tones and noise;
 * - a tone at +f lands in bin round(f / 1175), -f in 512 - that, and iq_db8 reads it within
 *   1 dB of 20 log10 |X|; a block 64 times bigger reads the same after its shift;
 * - iq_prep takes out a DC offset 100 times the tone (the receiver's own offset);
 * - the rows of every span put a tone in the row its frequency names, for one tuning and for
 *   the stitched spans' tunings;
 * - the FFT block's config words are those JieLi's hw_fft_config makes (read from its bitcode).
 * Prints the numbers; exits 1 on a failed check.
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../iqpan_core.h"
#include "../hw_fft.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int bad;

static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) bad = 1;
}

static int32_t x[2 * IQ_N], y[2 * IQ_N];
static double dr[IQ_N], di[IQ_N];

/* a tone of amplitude a at frequency f Hz (from the tuning), phase p, added to x */
static void tone(double a, double f, double p) {
  for (int n = 0; n < IQ_N; n++) {
    double ph = 2 * M_PI * f * n / iq_fs_hz + p;
    x[2 * n] += (int32_t)lrint(a * cos(ph));
    x[2 * n + 1] += (int32_t)lrint(a * sin(ph));
  }
}

static void dft(const int32_t *v) {
  for (int k = 0; k < IQ_N; k++) {
    double sr = 0, si = 0;
    for (int n = 0; n < IQ_N; n++) {
      double c = cos(2 * M_PI * k * n / IQ_N), s = -sin(2 * M_PI * k * n / IQ_N);
      sr += v[2 * n] * c - v[2 * n + 1] * s;
      si += v[2 * n] * s + v[2 * n + 1] * c;
    }
    dr[k] = sr;
    di[k] = si;
  }
}

static double fft_err(void) {     /* the software FFT of y against the DFT, relative to the peak */
  double peak = 0, err = 0;
  int32_t z[2 * IQ_N];
  for (int i = 0; i < 2 * IQ_N; i++) z[i] = y[i];
  dft(z);
  iq_fft_sw(z);
  for (int k = 0; k < IQ_N; k++) {
    double m = hypot(dr[k], di[k]), e = hypot(z[2 * k] - dr[k], z[2 * k + 1] - di[k]);
    if (m > peak) peak = m;
    if (e > err) err = e;
  }
  return err / peak;
}

static int peak_bin(const int16_t *db) {
  int b = 0;
  for (int k = 1; k < IQ_N; k++)
    if (db[k] > db[b]) b = k;
  return b;
}

static int32_t dc_i, dc_q, m_i, m_q;
static void spectrum(int16_t *db) {
  int sh = iq_prep(x, y, dc_i, dc_q, &m_i, &m_q);
  iq_fft_sw(y);
  for (int k = 0; k < IQ_N; k++) db[k] = iq_db8(y[2 * k], y[2 * k + 1], sh);
}

int main(void) {
  char t[160];
  int16_t db[IQ_N], db2[IQ_N], row[IQ_NR];
  int worst = 0;
  iq_tables();

  for (int k = 0; k < 1024; k++) {
    int e = abs(iq_sin((uint32_t)k) - (int)lrint(32767 * sin(2 * M_PI * k / 1024)));
    if (e > worst) worst = e;
  }
  snprintf(t, sizeof t, "sine table within %d LSB", worst);
  check(worst <= 2, t);

  /* the FFT against a DFT */
  for (int i = 0; i < 2 * IQ_N; i++) x[i] = 0;
  tone(12000, 37 * 1175.0, 0.3);
  for (int i = 0; i < 2 * IQ_N; i++) y[i] = x[i];
  snprintf(t, sizeof t, "FFT of a tone matches a DFT (%.5f of the peak)", fft_err());
  check(fft_err() < 1e-3, t);
  for (int i = 0; i < 2 * IQ_N; i++) x[i] = 0;
  tone(9000, -123456, 1.0);
  tone(3000, 201000, 2.0);
  for (int i = 0; i < 2 * IQ_N; i++) y[i] = x[i];
  snprintf(t, sizeof t, "FFT of two tones matches a DFT (%.5f)", fft_err());
  check(fft_err() < 1e-3, t);
  srand(7);
  for (int i = 0; i < 2 * IQ_N; i++) y[i] = rand() % 32001 - 16000;
  snprintf(t, sizeof t, "FFT of noise matches a DFT (%.5f)", fft_err());
  check(fft_err() < 1e-3, t);

  /* tones to bins, levels, scale, DC */
  {
    static const double F[] = {
        0,
        1175,
        47000,
        -47000,
        150000,
        -150000,
        290000,
        -290000,
    };
    for (unsigned i = 0; i < sizeof F / sizeof F[0]; i++) {
      int want = (int)lrint(F[i] / (IQ_FS_HZ / 512.0)) & (IQ_N - 1), got;
      for (int n = 0; n < 2 * IQ_N; n++) x[n] = 0;
      tone(600, F[i], 0.5);
      spectrum(db);
      got = peak_bin(db);
      snprintf(t, sizeof t, "a tone at %+.0f Hz peaks in bin %d (want %d)", F[i], got, want);
      check(got == want, t);
    }
  }
  {
    double want;
    for (int n = 0; n < 2 * IQ_N; n++) x[n] = 0;
    tone(600, 40 * (IQ_FS_HZ / 512.0), 0);
    spectrum(db);
    want = 20 * log10(600.0 * 512 / 2);                 /* the window's coherent gain is 1/2 */
    snprintf(t, sizeof t, "level %.2f dB, want %.2f", db[40] / 8.0, want);
    check(fabs(db[40] / 8.0 - want) < 1.0, t);
    for (int n = 0; n < 2 * IQ_N; n++) x[n] *= 64;
    spectrum(db2);
    snprintf(t, sizeof t, "64 x the block reads 36.1 dB more (%.2f)", (db2[40] - db[40]) / 8.0);
    check(fabs((db2[40] - db[40]) / 8.0 - 36.12) < 0.5, t);
    for (int n = 0; n < 2 * IQ_N; n++) x[n] = 0;
    tone(600, 40 * (IQ_FS_HZ / 512.0), 0);
    for (int n = 0; n < IQ_N; n++) x[2 * n] += 60000, x[2 * n + 1] -= 60000;
    spectrum(db2);
    snprintf(t, sizeof t, "a DC 100 x the tone, kept: bin 0 the peak, means %d %d", m_i, m_q);
    check(peak_bin(db2) == 0 && abs(m_i - 60000) < 8 && abs(m_q + 60000) < 8, t);
    dc_i = m_i, dc_q = m_q;
    spectrum(db2);
    dc_i = dc_q = 0;
    snprintf(t, sizeof t, "the same, taken out: the tone reads %.2f dB, bin 0 %.2f", db2[40] / 8.0, db2[0] / 8.0);
    check(peak_bin(db2) == 40 && abs(db2[40] - db[40]) < 16, t);
    /* noise: the floor 30 dB under a tone it carries */
    for (int n = 0; n < 2 * IQ_N; n++) x[n] = rand() % 41 - 20;
    tone(600, -100 * (IQ_FS_HZ / 512.0), 0);
    spectrum(db);
    iq_rows(&IQ_SPANS[2], 0, db, row);
    snprintf(t, sizeof t, "a tone in noise: %.1f dB over the floor", (db[412] - iq_floor(row, IQ_NR)) / 8.0);
    check(db[412] - iq_floor(row, IQ_NR) > 8 * 30, t);
  }

  /* every span puts a tone in its row, at both rates (752 kS/s: the third span +-370K) */
  for (int s = 0; s < 2 * IQ_NSPANS; s++) {
    iq_set_fs(s < IQ_NSPANS ? IQ_FS_HZ : IQ_FS_FAST_HZ);
    if (s >= IQ_NSPANS && s % IQ_NSPANS != 2) continue;   /* (the others do not change) */
    const iq_span_t *sp = &IQ_SPANS[s % IQ_NSPANS];
    int okrows = 1;
    for (int rr = 3; rr < IQ_NR; rr += 9) {
      int32_t f = (rr - IQ_MID) * sp->row_hz;
      for (int i = 0; i < IQ_NR; i++) row[i] = -32768;
      for (int tu = 0; tu < sp->tunes; tu++) {
        int32_t off = f - iq_tune_off(sp, tu);
        for (int n = 0; n < 2 * IQ_N; n++) x[n] = rand() % 21 - 10;
        if (off > -(int32_t)(iq_fs_hz / 2) + 2000 && off < (int32_t)(iq_fs_hz / 2) - 2000) tone(800, off, 0);
        spectrum(db);
        iq_rows(sp, tu, db, row);
      }
      {
        int b = 0;
        for (int i = 1; i < IQ_NR; i++)
          if (row[i] > row[b]) b = i;
        for (int i = 0; i < IQ_NR; i++)
          if (row[i] == -32768) b = -1;               /* (a row no tuning filled) */
        if (b != rr) {
          printf("     span %s: a tone at %+d Hz in row %d, want %d\n", sp->name, f, b, rr);
          okrows = 0;
        }
      }
    }
    snprintf(t, sizeof t, "span %s: tones in their rows, every row filled", sp->name);
    check(okrows, t);
  }
  iq_set_fs(IQ_FS_HZ);
  check(iq_bin(300000) == 255 && (iq_set_fs(IQ_FS_FAST_HZ), iq_bin(300000)) == 204 && iq_bin(-360000) == 512 - 245,
        "bins at 601.6 and 752 kS/s");
  iq_set_fs(IQ_FS_HZ);

  /* JieLi's hw_fft_config (media.a hw_fft.c.o): the values its code gives */
  check(hwfft_config(512, 9, 1, 0, 0) == (512u << 16 | 0x870u | 1u), "FFT config, 512 complex forward in place");
  check(hwfft_config(128, 7, 1, 0, 1) == (128u << 16 | 0x540u | 2u | 1u), "FFT config, 128 real forward in place");
  check(hwfft_config(128, 7, 1, 1, 0) == (128u << 16 | 0x634u | 1u), "FFT config, 128 complex inverse");
  check(hwfft_config(128, 7, 0, 1, 1) == (128u << 16 | 0x524u | 2u), "FFT config, 128 real inverse");

  /* the colours run dark to white */
  check(iq_heat(0) == 0 && iq_heat(60) == 0xFFFFu && iq_heat(24) != 0, "waterfall colours");
  printf(bad ? "FAILED\n" : "all passed\n");
  return bad;
}
