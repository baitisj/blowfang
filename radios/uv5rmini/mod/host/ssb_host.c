/* ssb_host.c: ssb_core.h on the PC. A tone 1 kHz above / below the listening frequency, in
 * complex I/Q at 752 and 601.6 kS/s, through USB and LSB: the wanted sideband's 1 kHz comes out,
 * the other is at least 40 dB down (before the AGC, which lifts what is left); the AGC brings a weak and a strong signal to the same level;
 * a retune moves the tone. Exit status 0 when all pass.
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"   /* (the pan's screen parts) */
#include "iqpan_core.h"
#pragma GCC diagnostic pop
#include "ssb_core.h"

#define PI 3.14159265358979
#define NOUT 8000
static int16_t out[NOUT + 64];

/* the audio's level at f_hz (a Goertzel over the last 4000 points, after the AGC settles) */
static double level(const int16_t *x, int n, double f, double fs) {
  double w = 2 * PI * f / fs, c = 2 * cos(w), s1 = 0, s2 = 0;
  for (int i = n - 4000; i < n; i++) {
    double s0 = x[i] + c * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return 10 * log10((s1 * s1 + s2 * s2 - c * s1 * s2) / 4000.0 / 4000.0 + 1e-12);
}

/* run: carrier at off_hz + tone_hz from the I/Q's tuning, amplitude amp; audio points made */
static int run(ssb_t *s, uint32_t fs, double f, double amp, int16_t *o, int max) {
  static int32_t blk[2 * 512];
  int no = 0;
  double ph = 0;
  while (no < max) {
    for (int i = 0; i < 512; i++) {
      blk[2 * i] = (int32_t)lrint(amp * cos(ph) + ((rand() & 7) - 3.5));
      blk[2 * i + 1] = (int32_t)lrint(amp * sin(ph) + ((rand() & 7) - 3.5));
      ph += 2 * PI * f / fs;
    }
    no += ssb_block(s, blk, 512, o + no, max - no);
  }
  return no;
}

int main(void) {
  static const uint32_t FS[] = {
      752000u,
      601600u,
  };
  int bad = 0;
  double lw = 0, lu = 0;
  ssb_t s;
  iq_tables();
  for (int r = 0; r < 2; r++) {
    uint32_t fs = FS[r];
    double fo = fs >= 700000u ? fs / 94.0 : fs / 75.2;   /* the audio rate */
    for (int usb = 0; usb < 2; usb++) {
      for (int side = -1; side <= 1; side += 2) {
        /* the listening frequency from the I/Q's tuning: as ssb_tuning leaves it (the sideband's
           middle at fs/4), 345 Hz to spare for step 3 */
        int32_t off = (int32_t)(fs / 4u) - (usb ? 1500 : -1500) + 345;
        ssb_init(&s, off, usb, fs);
        int n = run(&s, fs, off + side * 1000.0, 600, out, NOUT);
        double l1 = level(out, n, 1000.0 * 8000.0 / fo, 8000.0) - 20 * log10(s.gain / 16.0);
        int want = (side > 0) == (usb != 0);
        printf("fs %u %s tone %+d kHz: 1 kHz at %.1f dB before the AGC%s\n", fs, usb ? "USB" : "LSB", side,
               l1, want ? " (wanted)" : "");
        if (want) lw = l1;
        else lu = l1;
      }
      if (lu > lw - 40) bad++, printf("  FAIL: the other sideband is not 40 dB down\n");
    }
    /* the AGC: 40 dB apart, within 3 dB out */
    {
      double a[2];
      for (int k = 0; k < 2; k++) {
        int32_t off = (int32_t)(fs / 4u) - 1500;
        ssb_init(&s, off, 1, fs);
        int n = run(&s, fs, off + 700.0, k ? 2000 : 20, out, NOUT);
        a[k] = level(out, n, 700.0 * 8000.0 / fo, 8000.0);
      }
      printf("fs %u AGC: weak %.1f dB, strong %.1f dB\n", fs, a[0], a[1]);
      if (fabs(a[0] - a[1]) > 3) bad++, printf("  FAIL: the AGC\n");
    }
    /* a retune by 500 Hz moves the tone from 1000 to 500 Hz */
    /* and ssb_tuning: the sideband's middle within 500 Hz of fs/4 */
    for (int usb = 0; usb < 2; usb++) {
      uint32_t hz = 145749000u, k = ssb_tuning(hz, usb, fs);
      int32_t rest = ssb_rest((int32_t)(hz - k * 1000u), usb, fs);
      if (rest < -500 || rest > 500) bad++, printf("  FAIL: ssb_tuning %u -> %u kHz, rest %d\n", hz, k, rest);
    }
    {
      int32_t off = (int32_t)(fs / 4u) - 1500;
      ssb_init(&s, off, 1, fs);
      run(&s, fs, off + 1000.0, 600, out, NOUT);
      ssb_retune(&s, off + 500);
      int n = run(&s, fs, off + 1000.0, 600, out, NOUT);
      double l5 = level(out, n, 500.0 * 8000.0 / fo, 8000.0), l10 = level(out, n, 1000.0 * 8000.0 / fo, 8000.0);
      printf("fs %u retune +500: 500 Hz %.1f dB, 1 kHz %.1f dB\n", fs, l5, l10);
      if (l5 < l10 + 20) bad++, printf("  FAIL: the retune\n");
    }
  }
  printf(bad ? "ssb_host: %d FAILED\n" : "ssb_host: all pass\n", bad);
  return bad != 0;
}
