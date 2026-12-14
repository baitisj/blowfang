/* datv_host.c: host test for the Mini's JL_FFT OFDM Digital FSTV receiver (mod/datv_core.h).
 * Synthesizes complete 6.0 MS/s Mini-tap bursts (backwards in time, Q negated, carrier at
 * +1.5 MHz + large multi-bin CFO, -3 dB mirror, DC offset, AWGN) matching tools/pluto_datv.py
 * bit-for-bit, and verifies:
 *   1. dv_fft512_sw matches a direct DFT and hwfft_config(512,9,1,0,0) matches JieLi's value;
 *   2. dv_golay_decode12 corrects every 0/1/2/3-bit error pattern (2,601 cases);
 *   3. Full OFDM packet round-trip at +28 kHz (+2.4 bins), -35 kHz (-3.0 bins) and +200 Hz (copied,
 *      not de-rotated, under DV_DEROT_MIN) with noise
 *      recovers 100% bit-exact 262-byte DXT1 packets, exact CFO, and all 8 SMPTE color bars;
 *   4. Multi-packet 16,384-word burst decodes 2 back-to-back strips chronologically;
 *   5. Noise-only bursts reject cleanly (ok == 0).
 *
 * Build & run:
 *   cc -std=c99 -Wall -Wextra -Werror -O2 -fsanitize=address,undefined -I radios/uv5rmini/mod \
 *     radios/uv5rmini/mod/host/datv_host.c -lm -o /tmp/datv_host && /tmp/datv_host
 * SPDX-License-Identifier: MIT */
#include <math.h>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DV_DEROT_MIN 2048 /* as datv.c with its AFC: small CFOs are copied, not de-rotated */
#include "datv_core.h"
#include "hw_fft.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static uint32_t rng = 0x12345678u;
static double gauss(void) {
  rng = rng * 1664525u + 1013904223u;
  double u = ((rng >> 8) + 1.0) / 16777217.0;
  rng = rng * 1664525u + 1013904223u;
  double v = (rng >> 8) / 16777216.0;
  return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

static uint32_t pack_iq(int32_t i, int32_t q) {
  if (i > 32767) i = 32767; else if (i < -32768) i = -32768;
  if (q > 32767) q = 32767; else if (q < -32768) q = -32768;
  return (uint32_t)(uint16_t)i | ((uint32_t)(uint16_t)q << 16);
}

/* Reverse burst and negate Q, matching the Mini's 2.4 GHz tap */
static void tap_reverse(uint32_t *w, int n) {
  for (int a = 0, b = n - 1; a <= b; a++, b--) {
    uint32_t x = w[a], y = w[b];
    w[a] = pack_iq(dv_i(y), -dv_q(y));
    w[b] = pack_iq(dv_i(x), -dv_q(x));
  }
}

/* Reference double-precision inverse DFT of 512 bins -> 576 samples (CP=64 + N=512) at 6 MS/s */
static void make_sym_6m(const double fr[DV_N_RX], const double fi[DV_N_RX], double tr[DV_SYM_RX], double ti[DV_SYM_RX]) {
  double ur[DV_N_RX], ui[DV_N_RX];
  double scale = 1.0 / sqrt((double)DV_N_RX);
  for (int n = 0; n < DV_N_RX; n++) {
    double sr = 0, si = 0;
    for (int k = 0; k < DV_N_RX; k++) {
      if (fr[k] == 0.0 && fi[k] == 0.0) continue;
      double a = 2.0 * M_PI * k * n / DV_N_RX;
      double c = cos(a), s = sin(a);
      sr += fr[k] * c - fi[k] * s;
      si += fr[k] * s + fi[k] * c;
    }
    ur[n] = sr * scale;
    ui[n] = si * scale;
  }
  for (int n = 0; n < DV_CP_RX; n++) tr[n] = ur[DV_N_RX - DV_CP_RX + n], ti[n] = ui[DV_N_RX - DV_CP_RX + n];
  for (int n = 0; n < DV_N_RX; n++) tr[DV_CP_RX + n] = ur[n], ti[DV_CP_RX + n] = ui[n];
}

/* Synthesize one complete 8,064-sample baseband packet at 6.0 MS/s matching tools/pluto_datv.py */
static void synth_packet(const uint8_t pkt[DV_PKT_BYTES], double out_r[DV_PKT_WORDS], double out_i[DV_PKT_WORDS]) {
  double fr[DV_N_RX], fi[DV_N_RX];
  /* 0. STF (even active subcarriers, sqrt(2) * PN) */
  memset(fr, 0, sizeof fr);
  memset(fi, 0, sizeof fi);
  uint32_t s = DV_SEED_STF;
  for (int sc = -DV_SC_MAX; sc <= DV_SC_MAX; sc += 2) {
    if (sc == 0) continue;
    s = s * 1664525u + 1013904223u;
    fr[sc & (DV_N_RX - 1)] = (s & 0x80000000u) ? -sqrt(2.0) : sqrt(2.0);
  }
  make_sym_6m(fr, fi, out_r, out_i);

  /* 1. LTF (all 192 active subcarriers) */
  memset(fr, 0, sizeof fr);
  memset(fi, 0, sizeof fi);
  for (int i = 0; i < DV_N_ACTIVE; i++) fr[dv_active_sc[i] & (DV_N_RX - 1)] = (double)dv_ltf_pn[i];
  make_sym_6m(fr, fi, out_r + DV_SYM_RX, out_i + DV_SYM_RX);

  /* 2. Golay (24,12) encode + interleave */
  uint8_t coded[DV_CODED_BITS];
  memset(coded, 0, sizeof coded);
  for (int cw = 0; cw < DV_GOLAY_WORDS; cw++) {
    uint32_t d = 0;
    for (int b = 0; b < 12; b++) {
      int bi = cw * 12 + b;
      if (bi < DV_PKT_BYTES * 8 && ((pkt[bi >> 3] >> (bi & 7)) & 1u)) d |= 1u << b;
    }
    uint32_t w24 = d | (dv_golay_parity(d) << 12);
    for (int b = 0; b < 24; b++) coded[cw * 24 + b] = (uint8_t)((w24 >> b) & 1u);
  }
  uint8_t mat[DV_N_DATA_SYMS][DV_BITS_PER_SYM];
  memset(mat, 0, sizeof mat);
  for (int k = 0; k < DV_CODED_BITS; k++) {
    int slot = (int)(((uint32_t)k * DV_IL_MUL) % DV_CODED_BITS);
    int sym = slot % DV_N_DATA_SYMS;
    int pos = slot / DV_N_DATA_SYMS;
    mat[sym][pos] = coded[k];
  }

  /* 3. 12 QPSK data symbols */
  double inv_s2 = 1.0 / sqrt(2.0);
  for (int sym = 0; sym < DV_N_DATA_SYMS; sym++) {
    memset(fr, 0, sizeof fr);
    memset(fi, 0, sizeof fi);
    int pidx = 0, bpos = 0;
    for (int i = 0; i < DV_N_ACTIVE; i++) {
      int bin = dv_active_sc[i] & (DV_N_RX - 1);
      if (dv_is_pilot[i]) {
        fr[bin] = (double)dv_pilot_pn[pidx++];
      } else {
        fr[bin] = mat[sym][bpos++] ? -inv_s2 : inv_s2;
        fi[bin] = mat[sym][bpos++] ? -inv_s2 : inv_s2;
      }
    }
    make_sym_6m(fr, fi, out_r + (2 + sym) * DV_SYM_RX, out_i + (2 + sym) * DV_SYM_RX);
  }
  /* Soft-clip at 3.2x RMS and normalize peak to 1.0 (matching tools/pluto_datv.py) */
  double pwr = 0;
  for (int n = 0; n < DV_PKT_WORDS; n++) pwr += out_r[n] * out_r[n] + out_i[n] * out_i[n];
  double clip = 3.2 * sqrt(pwr / DV_PKT_WORDS), peak = 1e-12;
  for (int n = 0; n < DV_PKT_WORDS; n++) {
    double m = hypot(out_r[n], out_i[n]);
    if (m > clip) out_r[n] *= clip / m, out_i[n] *= clip / m, m = clip;
    if (m > peak) peak = m;
  }
  for (int n = 0; n < DV_PKT_WORDS; n++) out_r[n] /= peak, out_i[n] /= peak;
}

/* Build an SMPTE 8-color-bar DXT1 strip packet (32 blocks: 4 blocks per bar) */
static void make_smpte_packet(uint8_t strip_y, uint8_t frame_id, uint8_t pkt[DV_PKT_BYTES]) {
  static const uint8_t smpte[8][3] = {
      {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
      {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0},
  };
  pkt[0] = DV_MAGIC0;
  pkt[1] = DV_MAGIC1;
  pkt[2] = strip_y;
  pkt[3] = frame_id;
  for (int bx = 0; bx < DV_BLOCKS_PER_STRIP; bx++) {
    int b8 = bx / 4;
    uint16_t c0 = (uint16_t)(((smpte[b8][0] & 0xF8u) << 8) | ((smpte[b8][1] & 0xFCu) << 3) | (smpte[b8][2] >> 3));
    uint16_t c1 = (uint16_t)(c0 ^ 0x0821u); /* slightly perturbed second endpoint; mask=0 picks c0 */
    uint8_t *p = pkt + 4 + bx * 8;
    p[0] = (uint8_t)(c0 & 0xFFu);
    p[1] = (uint8_t)(c0 >> 8);
    p[2] = (uint8_t)(c1 & 0xFFu);
    p[3] = (uint8_t)(c1 >> 8);
    p[4] = p[5] = p[6] = p[7] = 0;          /* all 16 pixels select pal[0] == c0 */
  }
  uint16_t crc = dv_crc16(pkt, DV_PKT_BYTES - 2);
  pkt[DV_PKT_BYTES - 2] = (uint8_t)(crc >> 8);
  pkt[DV_PKT_BYTES - 1] = (uint8_t)(crc & 0xFFu);
}

int main(void) {
  static int32_t fft_buf[2 * DV_N_RX];
  dv_init_tables();

  /* 1. JL_FFT config word & software 512-pt FFT tone accuracy */
  CHECK(hwfft_config(DV_N_RX, DV_LOG2_RX, 1, 0, 0) == (512u << 16 | 0x870u | 1u), "hwfft_config 512 mismatch");
  for (int n = 0; n < DV_N_RX; n++) {
    double a = 2.0 * M_PI * 165.0 * n / DV_N_RX;
    fft_buf[2 * n] = (int32_t)lround(1000.0 * cos(a));
    fft_buf[2 * n + 1] = (int32_t)lround(1000.0 * sin(a));
  }
  dv_fft512_sw(fft_buf);
  int best = 0;
  int32_t bm = -1;
  for (int k = 0; k < DV_N_RX; k++) {
    int32_t m = dv_abs(fft_buf[2 * k]) + dv_abs(fft_buf[2 * k + 1]);
    if (m > bm) bm = m, best = k;
  }
  CHECK(best == 165 && abs(fft_buf[2 * 165] - 512000) < 2000, "dv_fft512_sw bin %d val %d", best, fft_buf[2 * 165]);

  /* 2. Exhaustive 0/1/2/3-bit error correction check on Extended Golay (24,12) */
  {
    uint32_t d0 = 0xA5Cu, cw = d0 | (dv_golay_parity(d0) << 12);
    CHECK(dv_golay_decode12(cw & 0xFFFu, cw >> 12) == (int)d0, "golay 0-err");
    for (int e1 = 0; e1 < 24; e1++)
      for (int e2 = e1; e2 < 24; e2++)
        for (int e3 = e2; e3 < 24; e3++) {
          uint32_t r = cw ^ (1u << e1) ^ (1u << e2) ^ (1u << e3);
          if (dv_golay_decode12(r & 0xFFFu, r >> 12) != (int)d0) {
            CHECK(0, "golay failed at (%d,%d,%d)", e1, e2, e3);
            goto golay_done;
          }
        }
  golay_done:
    printf("golay (24,12): all 2,601 (0/1/2/3-bit) error patterns corrected\n");
#if DV_CHASE
    /* 2b. Chase-2 soft-decision rescues 4-bit and 5-bit errors when weak bits carry the errors */
    uint8_t rel[24];
    for (int b = 0; b < 24; b++) rel[b] = 200;
    rel[2] = 5; rel[9] = 12; rel[17] = 18;
    uint32_t r4 = cw ^ (1u << 2) ^ (1u << 9) ^ (1u << 17) ^ (1u << 21);
    CHECK(dv_golay_decode12(r4 & 0xFFFu, r4 >> 12) == -1, "4-err should fail hard golay");
    CHECK(dv_golay_chase2(r4, rel) == (int)d0, "chase2 failed 4-bit rescue");
    uint32_t r5 = r4 ^ (1u << 5);
    CHECK(dv_golay_chase2(r5, rel) == (int)d0, "chase2 failed 5-bit rescue");
    printf("golay chase-2: 4-bit and 5-bit soft-decision rescue verified\n");
#endif
  }

  /* 3. Multi-packet 16,384-word Mini-tap burst at +28 kHz (+2.4 bins) and -35 kHz (-3.0 bins) */
  static uint32_t burst[16384];
  static double p0r[DV_PKT_WORDS], p0i[DV_PKT_WORDS], p1r[DV_PKT_WORDS], p1i[DV_PKT_WORDS];
  static uint8_t pkt0[DV_PKT_BYTES], pkt1[DV_PKT_BYTES];
  make_smpte_packet(5, 42, pkt0);
  make_smpte_packet(6, 42, pkt1);
  synth_packet(pkt0, p0r, p0i);
  synth_packet(pkt1, p1r, p1i);

  /* +200 Hz: under DV_DEROT_MIN, the symbols are copied without de-rotation (an AFC'd LO) */
  const double cfos[3] = {28000.0, -35000.0, 200.0};
  const double noises[3] = {18.0, 24.0, 24.0}; /* amp=220 (RMS ~68) -> ~8-11 dB SNR in 6 MHz */
  for (int tc = 0; tc < 3; tc++) {
    int lead = 123;
    for (int n = 0; n < 16384; n++) {
      double sr = 0, si = 0;
      if (n >= lead && n < lead + DV_PKT_WORDS) sr = p0r[n - lead], si = p0i[n - lead];
      else if (n >= lead + DV_PKT_WORDS && n < lead + 2 * DV_PKT_WORDS)
        sr = p1r[n - lead - DV_PKT_WORDS], si = p1i[n - lead - DV_PKT_WORDS];
      double ph = 2.0 * M_PI * (DV_IF_HZ + cfos[tc]) * n / DV_FS_RX + 0.7;
      double c = cos(ph), s = sin(ph);
      double re = 220.0 * (sr * c - si * s);
      double im = 220.0 * (sr * s + si * c);
      /* -3 dB mirror, DC offset, AWGN */
      double mr = 0.7 * re, mi = -0.7 * im;
      burst[n] = pack_iq((int32_t)lround(re + mr + 180.0 + noises[tc] * gauss()),
                         (int32_t)lround(im + mi - 120.0 + noises[tc] * gauss()));
    }
    tap_reverse(burst, 16384);
    dv_rx_t rx;
    int got = 0, t_cur = 0;
    while (t_cur <= 16384 - DV_PKT_WORDS + DV_CP_RX) {
      int ok = dv_demod_packet(burst, 16384, t_cur, fft_buf, dv_fft_sw, &rx);
      if (ok) {
        const uint8_t *exp = got == 0 ? pkt0 : pkt1;
        CHECK(!memcmp(rx.pkt, exp, DV_PKT_BYTES), "cfo %.0f pkt %d payload mismatch", cfos[tc], got);
        CHECK(abs(rx.cfo_hz - (int32_t)cfos[tc]) < 500, "cfo %.0f got %d", cfos[tc], rx.cfo_hz);
        if (got == 0 && tc == 0) {
          /* Verify DXT1 RGB565 decode on all 8 SMPTE color bars */
          static uint16_t px[4 * DV_W];
          dv_dxt1_decode_strip(rx.pkt + 4, px, 0);
          static const uint8_t smpte[8][3] = {
              {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
              {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0},
          };
          for (int b8 = 0; b8 < 8; b8++) {
            uint16_t p = px[2 * DV_W + b8 * 16 + 8];
            int R = ((p >> 11) & 31) * 255 / 31;
            int G = ((p >> 5) & 63) * 255 / 63;
            int B = (p & 31) * 255 / 31;
            CHECK(abs(R - smpte[b8][0]) <= 8 && abs(G - smpte[b8][1]) <= 8 && abs(B - smpte[b8][2]) <= 8,
                  "dxt1 bar %d: (%d,%d,%d)", b8, R, G, B);
          }
        }
        got++;
        t_cur = rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else if (rx.stf_found) {
        t_cur = rx.stf_pos + DV_PKT_WORDS - DV_CP_RX;
      } else {
        break;
      }
    }
    CHECK(got == 2, "cfo %.0f: decoded %d of 2 packets", cfos[tc], got);
    printf("OFDM + Golay + DXT1 (cfo %+.0f Hz, noise %.0f): %d/2 pkts CRC-ok, est cfo %+d Hz (k=%d), m=%d%%, hb=%d/%d/%d\n",
           cfos[tc], noises[tc], got, rx.cfo_hz, rx.k_cfo, rx.stf_m100,
           rx.h_band[0], rx.h_band[1], rx.h_band[2]);
  }

  /* 3b. Flywheel narrowed window (8,576-word grab, 448-word STF search, kc +- 1 hint, continuous TX) */
  {
    const int fw_n = 8576, lead = 224;
    for (int n = 0; n < fw_n; n++) {
      double sr, si;
      if (n < lead) sr = p1r[DV_PKT_WORDS - lead + n], si = p1i[DV_PKT_WORDS - lead + n];
      else if (n < lead + DV_PKT_WORDS) sr = p0r[n - lead], si = p0i[n - lead];
      else sr = p1r[n - lead - DV_PKT_WORDS], si = p1i[n - lead - DV_PKT_WORDS];
      double ph = 2.0 * M_PI * (DV_IF_HZ + 28000.0) * n / DV_FS_RX + 1.1;
      double c = cos(ph), s = sin(ph);
      double re = 220.0 * (sr * c - si * s), im = 220.0 * (sr * s + si * c);
      burst[n] = pack_iq((int32_t)lround(re + 0.7 * re + 180.0 + 20.0 * gauss()),
                         (int32_t)lround(im - 0.7 * im - 120.0 + 20.0 * gauss()));
    }
    tap_reverse(burst, fw_n);
    dv_hint_t hint = {1, 2, 0};
    dv_rx_t rx_fw;
    int ok = dv_demod_packet_ex(burst, fw_n, 0, 448, &hint, fft_buf, dv_fft_sw, &rx_fw);
    CHECK(ok == 1, "flywheel narrow burst failed to decode");
    CHECK(!memcmp(rx_fw.pkt, pkt0, DV_PKT_BYTES), "flywheel payload mismatch");
    CHECK(rx_fw.h_band[0] > 0 && rx_fw.h_band[1] > 0 && rx_fw.h_band[2] > 0, "h_band zero");
    printf("flywheel 8576w narrow (t_end=448, kc_hint=2): ok=%d stf=%d cfo=%+d hb=%d/%d/%d\n",
           ok, rx_fw.stf_pos, rx_fw.cfo_hz, rx_fw.h_band[0], rx_fw.h_band[1], rx_fw.h_band[2]);
  }

  /* 3c. Harsh-noise threshold benchmark (20 continuous bursts at noise=34, amp=220 -> ~run d3a cliff) */
  {
    const int fw_n = 8576, lead = 224, trials = 20;
    int crc_n = 0, ch_n = 0, bad_n = 0;
    rng = 0xCAFEBABEu;
    for (int tr = 0; tr < trials; tr++) {
      for (int n = 0; n < fw_n; n++) {
        double sr, si;
        if (n < lead) sr = p1r[DV_PKT_WORDS - lead + n], si = p1i[DV_PKT_WORDS - lead + n];
        else if (n < lead + DV_PKT_WORDS) sr = p0r[n - lead], si = p0i[n - lead];
        else sr = p1r[n - lead - DV_PKT_WORDS], si = p1i[n - lead - DV_PKT_WORDS];
        double ph = 2.0 * M_PI * (DV_IF_HZ + 28000.0) * n / DV_FS_RX + 0.3 * tr;
        double c = cos(ph), s = sin(ph);
        double re = 220.0 * (sr * c - si * s), im = 220.0 * (sr * s + si * c);
        burst[n] = pack_iq((int32_t)lround(re + 0.7 * re + 180.0 + 34.0 * gauss()),
                           (int32_t)lround(im - 0.7 * im - 120.0 + 34.0 * gauss()));
      }
      tap_reverse(burst, fw_n);
      dv_hint_t hint = {1, 2, 0};
      dv_rx_t rxt;
      int ok = dv_demod_packet_ex(burst, fw_n, 0, 448, &hint, fft_buf, dv_fft_sw, &rxt);
      if (ok) {
        CHECK(!memcmp(rxt.pkt, pkt0, DV_PKT_BYTES), "noisy trial %d payload mismatch", tr);
        crc_n++;
      }
      ch_n += rxt.chase_ok;
      bad_n += rxt.golay_bad;
    }
#if DV_CHASE
    CHECK(crc_n >= 16 && ch_n > 0, "chase2 noisy trials: only %d/%d ok (ch=%d)", crc_n, trials, ch_n);
#endif
    printf("threshold noise=34 (DV_CHASE=%d): %d/%d pkts CRC-ok, chase_ok=%d, golay_bad=%d\n",
           DV_CHASE, crc_n, trials, ch_n, bad_n);
  }

  /* 3d. AFC-locked low-CFO (+120 Hz) + adaptive skip_rel=1 fast path (exercises 4x DV_DEC2 + fast eq) */
  {
    const int fw_n = 8576, lead = 224;
    for (int n = 0; n < fw_n; n++) {
      double sr, si;
      if (n < lead) sr = p1r[DV_PKT_WORDS - lead + n], si = p1i[DV_PKT_WORDS - lead + n];
      else if (n < lead + DV_PKT_WORDS) sr = p0r[n - lead], si = p0i[n - lead];
      else sr = p1r[n - lead - DV_PKT_WORDS], si = p1i[n - lead - DV_PKT_WORDS];
      double ph = 2.0 * M_PI * (DV_IF_HZ + 120.0) * n / DV_FS_RX + 0.5;
      double c = cos(ph), s = sin(ph);
      double re = 220.0 * (sr * c - si * s), im = 220.0 * (sr * s + si * c);
      burst[n] = pack_iq((int32_t)lround(re + 0.7 * re + 180.0 + 18.0 * gauss()),
                         (int32_t)lround(im - 0.7 * im - 120.0 + 18.0 * gauss()));
    }
    tap_reverse(burst, fw_n);
    dv_hint_t hint = {1, 0, 1};
    dv_rx_t rx_fast;
    int ok = dv_demod_packet_ex(burst, fw_n, 0, 448, &hint, fft_buf, dv_fft_sw, &rx_fast);
    CHECK(ok == 1, "low-cfo skip_rel fast path failed to decode");
    CHECK(!memcmp(rx_fast.pkt, pkt0, DV_PKT_BYTES), "low-cfo fast path payload mismatch");
    CHECK(rx_fast.chase_ok == 0 && rx_fast.golay_bad == 0, "low-cfo fast path unexpected errors");
    printf("afc fast path (cfo +120 Hz, skip_rel=1, DV_DEC2=%d): ok=%d cfo=%+d\n",
           DV_DEC2, ok, rx_fast.cfo_hz);
  }

  /* 4. Noise-only burst must decode 0 packets */
  for (int n = 0; n < 16384; n++)
    burst[n] = pack_iq((int32_t)lround(20.0 * gauss()), (int32_t)lround(20.0 * gauss()));
  dv_rx_t rx_n;
  int nok = dv_demod_packet(burst, 16384, 0, fft_buf, dv_fft_sw, &rx_n);
  CHECK(!nok, "noise burst falsely passed CRC");
  printf("noise only: ok=%d stf=%d m=%d%%\n", nok, rx_n.stf_found, rx_n.stf_m100);

  printf(fails ? "datv_host: %d FAILED\n" : "datv_host: all passed\n", fails);
  return fails != 0;
}
