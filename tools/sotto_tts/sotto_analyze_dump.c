/* Dump unquantized 10 ms Sotto analysis frames (sfrm_t) from 8 kHz 16-bit mono PCM or WAV.
 * Uses sotto/c/sotto.c's exact Viterbi pitch tracker, sub-harmonic folding, voicing classifier,
 * and rate-K mel envelope extractor without modifying the sotto submodule.
 *
 * Usage: sotto_analyze_dump IN.raw|IN.wav OUT.sfrm
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sotto.c"
#include "sfrm.h"

static void emit_sfrm(struct sotto_enc *e, long t, int k, FILE *out) {
  frame_t *f = R(e, t);
  double wd = fold_step(e, t, k ? f->cand[k - 1] : f->wo0, k > 0);
  float wo = (float)wd;
  sotto_model m;
  memset(&m, 0, sizeof m);
  amplitudes(f->Sw, wd, &m);

  float s = 0.0f;
  for (int h = 1; h <= m.L; h++) s += m.A[h] * m.A[h];
  double en_raw = 10.0f * log10f(s + 1e-9f);

  e->ehist[t % (TAIL_HOLD + 1)] = en_raw;
  int cls = k > 0;
  if (cls) {
    double emax = -1e300;
    for (long u = t - TAIL_HOLD < 0 ? 0 : t - TAIL_HOLD; u <= t; u++)
      if (e->ehist[u % (TAIL_HOLD + 1)] > emax) emax = e->ehist[u % (TAIL_HOLD + 1)];
    double snr = low_snr(f->Sw, e->W, wo);
    if (en_raw < emax - TAIL_DROP && snr < TAIL_SNR) cls = 0;
    else if (snr < MIXED_SNR) cls = MIXED;
  }

  double rk[K], mean = 0.0;
  to_rate_k(&m, rk);
  for (int i = 0; i < K; i++) mean += rk[i];
  mean /= K;

  /* Energy of from_rate_k(m, rk), matching SottoV36/v3.7 decoder's gain normalization */
  double en = en_raw;
  if (SOTTO_ENERGY_RK) {
    float s2 = 0.0f;
    for (int h = 1; h <= m.L; h++) {
      float a = (float)pow(10.0, interp(h * (double)m.Wo * FS / (2.0 * PI_D), kfreq, rk, K) / 20.0);
      s2 += a * a;
    }
    en = 10.0f * log10f(s2 + 1e-9f);
  }

  sfrm_t rec;
  rec.f0_hz = (float)(wd * FS / (2.0 * PI_D));
  rec.en_db = (float)en;
  rec.v = (int32_t)cls;
  for (int i = 0; i < K; i++) rec.rk[i] = (float)(rk[i] - mean);
  if (fwrite(&rec, sizeof rec, 1, out) != 1) {
    perror("fwrite");
    exit(1);
  }
}

static void decide_sfrm(struct sotto_enc *e, long t, long last, FILE *out) {
  frame_t *f = R(e, last);
  int k = 0;
  for (int j = 1; j <= f->nc; j++)
    if (f->D[j] < f->D[k]) k = j;
  for (long u = last; u > t; u--) k = R(e, u)->back[k];
  emit_sfrm(e, t, k, out);
}

static void step_10ms(struct sotto_enc *e, const short *x, FILE *out) {
  sotto_model m;
  float pitch;
  memmove(e->Sn, e->Sn + NSAMP, (MPITCH - NSAMP) * sizeof(float));
  for (int i = 0; i < NSAMP; i++) e->Sn[MPITCH - NSAMP + i] = x[i];
  for (int i = 0; i < NSAMP; i++) e->xh[(e->n_an * NSAMP + i) % XH] = x[i];
  sm_nlp(e->nlp, e->Sn, &pitch, &e->prev_f0);
  m.Wo = SM_TWO_PI / pitch;
  sm_dft_speech(e->fft, e->Sw, e->Sn, e->w);
  sm_refine_pitch(&m, e->Sw);
  sm_amplitudes(&m, e->Sw);
  sm_voicing(&m, e->Sw, e->W);
  long a = e->n_an++;
  frame_t *f = R(e, a);
  f->wo0 = m.Wo;
  f->v0 = m.voiced;
  memcpy(f->Sw, e->Sw, sizeof f->Sw);
  if (a >= 1) {
    frame_costs(e, a - 1, 1);
    viterbi_step(e, a - 1);
    if (a - 1 - LAG >= 0) decide_sfrm(e, e->n_dec++, a - 1, out);
  }
}

static int skip_wav_header(FILE *f) {
  unsigned char hdr[12];
  if (fread(hdr, 1, 12, f) != 12) return -1;
  if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
    fseek(f, 0, SEEK_SET);
    return 0;
  }
  unsigned char ch[8];
  while (fread(ch, 1, 8, f) == 8) {
    uint32_t sz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) |
                  ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
    if (memcmp(ch, "data", 4) == 0) return 0;
    if (fseek(f, (long)(sz + (sz & 1u)), SEEK_CUR) != 0) return -1;
  }
  return -1;
}

int main(int argc, char **argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: %s IN.raw|IN.wav OUT.sfrm\n", argv[0]);
    return 2;
  }
  FILE *in = fopen(argv[1], "rb");
  if (!in) { perror(argv[1]); return 1; }
  if (skip_wav_header(in) != 0) {
    fprintf(stderr, "bad wav header: %s\n", argv[1]);
    return 1;
  }
  FILE *out = fopen(argv[2], "wb");
  if (!out) { perror(argv[2]); return 1; }

  struct sotto_enc *e = sotto_enc_create();
  short buf[NSAMP];
  size_t got;
  while ((got = fread(buf, sizeof(short), NSAMP, in)) > 0) {
    if (got < NSAMP) memset(buf + got, 0, (NSAMP - got) * sizeof(short));
    step_10ms(e, buf, out);
  }
  if (e->n_an > 0) {
    long n = e->n_an;
    frame_costs(e, n - 1, 0);
    viterbi_step(e, n - 1);
    while (e->n_dec < n) decide_sfrm(e, e->n_dec++, n - 1, out);
  }

  sotto_enc_destroy(e);
  fclose(in);
  fclose(out);
  return 0;
}
