/* cvsd_host.c: checks for the headset link's CVSD (mod/bt/cvsd.c) on the PC.
 *
 * - silence codes as the idle pattern (bits alternating) and decodes to near silence;
 * - all ones climb, all zeros fall (a 1 steps up), and the step grows to its most on a run;
 * - tones of 300 Hz and 1 kHz at -10 dBFS come back with at least 30 dB SNR, 2.5 kHz with
 *   at least 12 dB (CVSD at 64 kbit/s cannot follow a loud high tone: slope overload);
 * - the test talker of mod/hsenc_core.h comes back with at least 7 dB (the filters' 7.9-sample
 *   delay is not a whole sample, which alone holds a wideband waveform match near there).
 * Prints the numbers; exits 1 on a failed check.
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "../bt/cvsd.c"
#include "../hsenc_core.h"

#define N 16000

static int16_t x[N], y[N];
static uint8_t air[N];
static int bad;

static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) bad = 1;
}

/* the best SNR over whole-sample delays 0..20 and a gain fit, from sample 1000 on */
static double snr(const int16_t *a, const int16_t *b, int n) {
  double best = -99;
  int d, i;
  for (d = 0; d <= 20; d++) {
    double sab = 0, sbb = 0, saa = 0, err = 0, g;
    for (i = 1000; i + d < n; i++) {
      sab += (double)a[i] * b[i + d];
      sbb += (double)b[i + d] * b[i + d];
      saa += (double)a[i] * a[i];
    }
    if (sbb <= 0) continue;
    g = sab / sbb;
    for (i = 1000; i + d < n; i++) {
      double r = a[i] - g * b[i + d];
      err += r * r;
    }
    if (err > 0 && 10 * log10(saa / err) > best) best = 10 * log10(saa / err);
  }
  return best;
}

static double round_trip(void) {
  cvsd_enc_t e;
  cvsd_dec_t d;
  cvsd_enc_init(&e);
  cvsd_dec_init(&d);
  cvsd_encode(&e, x, air, N);
  cvsd_decode(&d, air, y, N);
  return snr(x, y, N);
}

int main(void) {
  static const double tone[] = {
    300,
    1000,
    2500,
  };
  static const double need[] = {
    30,
    30,
    12,
  };
  char what[96];
  int i, k, idle = 1, peak = 0;
  cvsd_dec_t d;
  hs_gen_t g;
  double s;

  /* silence */
  for (i = 0; i < N; i++) x[i] = 0;
  round_trip();
  for (i = 100; i < N; i++) idle &= air[i] == 0x55 || air[i] == 0xAA;
  for (i = 100; i < N; i++) peak = abs(y[i]) > peak ? abs(y[i]) : peak;
  snprintf(what, sizeof what, "silence: idle pattern on the air, decoded peak %d", peak);
  check(idle && peak < 64, what);

  /* runs: a 1 steps up, and a long run reaches the most step */
  cvsd_dec_init(&d);
  for (i = 0; i < 64; i++) air[i] = 0xFF;
  cvsd_decode(&d, air, y, 64);
  snprintf(what, sizeof what, "all ones climb: %d, step %d", y[63], (int)(d.c.step >> 10));
  check(y[63] > 20000 && d.c.step >> 10 == 1280, what);
  cvsd_dec_init(&d);
  for (i = 0; i < 64; i++) air[i] = 0x00;
  cvsd_decode(&d, air, y, 64);
  snprintf(what, sizeof what, "all zeros fall: %d", y[63]);
  check(y[63] < -20000, what);

  /* tones at -10 dBFS */
  for (k = 0; k < 3; k++) {
    for (i = 0; i < N; i++) x[i] = (int16_t)lrint(10362 * sin(2 * 3.14159265358979 * tone[k] * i / 8000.0));
    s = round_trip();
    snprintf(what, sizeof what, "%4.0f Hz at -10 dBFS: SNR %.1f dB (need %.0f)", tone[k], s, need[k]);
    check(s >= need[k], what);
  }

  /* the test talker */
  hs_gen_init(&g);
  hs_gen(&g, x, N);
  s = round_trip();
  snprintf(what, sizeof what, "test talker: SNR %.1f dB (need 7)", s);
  check(s >= 7, what);
  return bad;
}
