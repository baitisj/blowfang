/* Synthesize unquantized 10 ms Sotto frames (sfrm_t) through the exact K6 fixed-point
 * synthesizer (sotto/c/fixed/sotto_fx_dec.c, -DFX_NARROW_MUL), comparing 100 fps (10 ms)
 * against 50 fps (20 ms synth_pair) oracle ceilings.
 *
 * Usage: sotto_synth_oracle [--mode 100fps|50fps|50fps-avg|50fps-uv50] [--postfilter]
 *                           [--uv-hz 50|100] [--wav] IN.sfrm OUT.raw|OUT.wav
 * SPDX-License-Identifier: MIT
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixed/sotto_fx_dec.c"
#include "sfrm.h"

static void write_wav_s16(const char *path, const int16_t *pcm, size_t n, int rate) {
  FILE *f = fopen(path, "wb");
  if (!f) { perror(path); exit(1); }
  uint32_t data_bytes = (uint32_t)(n * 2);
  uint32_t riff_size = 36 + data_bytes;
  uint16_t fmt = 1, ch = 1, align = 2, bits = 16;
  uint32_t sr = (uint32_t)rate, br = (uint32_t)(rate * 2), fmt_sz = 16;
  fwrite("RIFF", 1, 4, f); fwrite(&riff_size, 4, 1, f); fwrite("WAVE", 1, 4, f);
  fwrite("fmt ", 1, 4, f); fwrite(&fmt_sz, 4, 1, f); fwrite(&fmt, 2, 1, f);
  fwrite(&ch, 2, 1, f); fwrite(&sr, 4, 1, f); fwrite(&br, 4, 1, f);
  fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
  fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);
  fwrite(pcm, 2, n, f);
  fclose(f);
}

static uint32_t f0_to_wo(float f0_hz) {
  if (f0_hz < 50.0f) f0_hz = 50.0f;
  if (f0_hz > 500.0f) f0_hz = 500.0f;
  uint32_t wo = (uint32_t)llround((double)f0_hz / 8000.0 * 4294967296.0);
  return wo < WO_MIN ? WO_MIN : wo;
}

static int32_t db_to_q8(float db) {
  if (db < -80.0f) db = -80.0f;
  if (db > 90.0f) db = 90.0f;
  return (int32_t)llround((double)db * 256.0);
}

static void sfrm_to_dframe(const sfrm_t *even, const sfrm_t *odd, int avg_pair, int pf, dframe_t *df) {
  memset(df, 0, sizeof *df);
  df->v[0] = (int16_t)even->v;
  df->v[1] = (int16_t)(odd ? odd->v : even->v);
  /* Match Sotto's onset rule: when even is unvoiced and odd is voiced, carry odd's pitch */
  float f0 = (even->v == 0 && odd && odd->v != 0) ? odd->f0_hz : even->f0_hz;
  df->wo = f0_to_wo(f0);

  if (avg_pair && odd && even->v == odd->v) {
    df->en = db_to_q8(0.5f * (even->en_db + odd->en_db));
    for (int k = 0; k < K; k++) df->rk[k] = db_to_q8(0.5f * (even->rk[k] + odd->rk[k]));
  } else {
    df->en = db_to_q8(even->en_db);
    for (int k = 0; k < K; k++) df->rk[k] = db_to_q8(even->rk[k]);
  }
  if (pf) postfilter_rk(df->rk);
}

static void synth_pair_uv50(struct sotto_dec *d, const dframe_t *p, const dframe_t *n, short *out, uint32_t wo_uv) {
  int k;
  uint32_t wo0 = p->v[0] ? p->wo : wo_uv;
  synth(d, wo0, p->v[0], p->rk, p->en, p->g[0], out, 0);
  const dframe_t *q = n ? n : p;
  int32_t rk[K];
  uint32_t wo;
  int va = p->v[0], vi = p->v[1], vb = n ? n->v[0] : p->v[1];
  for (k = 0; k < K; k++) rk[k] = (p->rk[k] + q->rk[k]) >> 1;
  if (vi && va && vb) wo = (p->wo >> 1) + (q->wo >> 1) + (p->wo & q->wo & 1);
  else if (vi) wo = va ? p->wo : q->wo;
  else wo = wo_uv;
  synth(d, wo, vi, rk, (p->en + q->en) >> 1, p->g[1], out + NSAMP, 1);
}

int main(int argc, char **argv) {
  const char *mode = "50fps";
  int pf = 0;
  int as_wav = 0;
  float uv_hz = 100.0f;
  int uv_hz_set = 0;
  int pos = 1;
  while (pos < argc && argv[pos][0] == '-') {
    if (!strcmp(argv[pos], "--mode") && pos + 1 < argc) { mode = argv[pos + 1]; pos += 2; }
    else if (!strcmp(argv[pos], "--postfilter")) { pf = 1; pos++; }
    else if (!strcmp(argv[pos], "--wav")) { as_wav = 1; pos++; }
    else if (!strcmp(argv[pos], "--uv-hz") && pos + 1 < argc) { uv_hz = (float)atof(argv[pos + 1]); uv_hz_set = 1; pos += 2; }
    else { fprintf(stderr, "unknown option: %s\n", argv[pos]); return 2; }
  }
  if (argc - pos != 2) {
    fprintf(stderr, "usage: %s [--mode 100fps|50fps|50fps-avg|50fps-uv50] [--postfilter] [--uv-hz HZ] [--wav] IN.sfrm OUT\n", argv[0]);
    return 2;
  }
  const char *in_path = argv[pos];
  const char *out_path = argv[pos + 1];
  if (!as_wav && strlen(out_path) > 4 && !strcmp(out_path + strlen(out_path) - 4, ".wav")) as_wav = 1;

  FILE *in = fopen(in_path, "rb");
  if (!in) { perror(in_path); return 1; }
  fseek(in, 0, SEEK_END);
  long sz = ftell(in);
  fseek(in, 0, SEEK_SET);
  size_t n_frames = (size_t)sz / sizeof(sfrm_t);
  sfrm_t *frames = malloc(n_frames * sizeof(sfrm_t));
  if (n_frames && fread(frames, sizeof(sfrm_t), n_frames, in) != n_frames) { perror("fread"); return 1; }
  fclose(in);

  struct sotto_dec *d = sotto_dec_create();
  size_t max_samp = (n_frames + 2) * NSAMP;
  int16_t *pcm = calloc(max_samp, sizeof(int16_t));
  size_t n_samp = 0;

  if (!strcmp(mode, "100fps")) {
    uint32_t wo_uv = uv_hz_set ? f0_to_wo(uv_hz) : WO_MIN;
    for (size_t t = 0; t < n_frames; t++) {
      int32_t rk[K];
      for (int k = 0; k < K; k++) rk[k] = db_to_q8(frames[t].rk[k]);
      if (pf) postfilter_rk(rk);
      uint32_t wo = frames[t].v ? f0_to_wo(frames[t].f0_hz) : wo_uv;
      int32_t en = db_to_q8(frames[t].en_db);
      synth(d, wo, frames[t].v, rk, en, 0, pcm + n_samp, (int)(t & 1));
      n_samp += NSAMP;
    }
  } else {
    int avg_pair = !strcmp(mode, "50fps-avg");
    int uv50 = !strcmp(mode, "50fps-uv50");
    uint32_t wo_uv = uv_hz_set ? f0_to_wo(uv_hz) : (uv50 ? WO_MIN : WO_UV);
    size_t n_pairs = (n_frames + 1) / 2;
    dframe_t *pairs = calloc(n_pairs, sizeof(dframe_t));
    for (size_t p = 0; p < n_pairs; p++) {
      const sfrm_t *even = &frames[2 * p];
      const sfrm_t *odd = (2 * p + 1 < n_frames) ? &frames[2 * p + 1] : NULL;
      sfrm_to_dframe(even, odd, avg_pair, pf, &pairs[p]);
    }
    for (size_t p = 0; p < n_pairs; p++) {
      const dframe_t *nxt = (p + 1 < n_pairs) ? &pairs[p + 1] : NULL;
      if (uv50 || uv_hz_set) synth_pair_uv50(d, &pairs[p], nxt, pcm + n_samp, wo_uv);
      else synth_pair(d, &pairs[p], nxt, pcm + n_samp);
      n_samp += 2 * NSAMP;
    }
    free(pairs);
  }

  if (as_wav) {
    write_wav_s16(out_path, pcm, n_samp, 8000);
  } else {
    FILE *out = fopen(out_path, "wb");
    if (!out) { perror(out_path); return 1; }
    fwrite(pcm, sizeof(int16_t), n_samp, out);
    fclose(out);
  }

  sotto_dec_destroy(d);
  free(pcm);
  free(frames);
  return 0;
}
