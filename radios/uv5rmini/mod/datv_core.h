/* datv_core.h: Digital Fast-Scan Amateur TV (DATV-OFDM) demodulator + Soft-Decision Chase-2
 * Extended Golay (24,12) FEC + 4-color DXT1 RGB565 strip decoder for the UV-5R Mini
 * (docs/uv5rmini-fstv-plan.md, Section 10). Pure C, int32 only (zero int64_t: pi32_lint safe),
 * no libc: built by both the Mini RAM module (mod/datv.c, using the AC695N's 512-pt hardware
 * JL_FFT at 0x102000) and the host test (mod/host/datv_host.c, using the built-in 512-pt SW FFT).
 *
 * Matches tools/pluto_datv.py bit-for-bit:
 *   - TX: 3.000 MS/s, N=256 IFFT, CP=32 -> 288 samples/sym (96.000 us), df = 11,718.75 Hz
 *   - RX: 6.000 MS/s tap (LO 1.500 MHz below carrier -> center at exact bin +128 of N=512 JL_FFT),
 *     CP=64 -> 576 tap words/sym (96.000 us), df = 11,718.75 Hz.
 *   - 192 active subcarriers (-96..-1, +1..+96): 16 comb pilots + 176 QPSK data subcarriers.
 *   - Packet: 14 symbols (STF + LTF + 12 data = 8,064 tap words = 1.344 ms = exact 63 T2 ticks)
 *     -> 4,224 coded bits (DV_IL_MUL = 97 = 8*12 + 1) -> 175 Golay (24,12) codewords -> 262 bytes
 *     (magic 0xD7 0xA5, strip_y 0..29, frame_id, 32 x 8-byte DXT1 4x4 RGB565 blocks, CRC-16/CCITT).
 * SPDX-License-Identifier: MIT */
#ifndef DATV_CORE_H
#define DATV_CORE_H
#include <stdint.h>

/* Optional stage profile: define DV_PROF_NOW() (a free-running tick counter) before including;
   dv_prof[] then sums ticks in STF search, symbol FFTs (incl. derotation), CFO/channel/equalize,
   and de-interleave + Golay + CRC */
#ifdef DV_PROF_NOW
#ifndef DV_PROF_MASK
#define DV_PROF_MASK 0xFFFFFFFFu                /* a 16-bit counter: 0xFFFFu */
#endif
static uint32_t dv_prof[5];             /* [4]: the LTF + channel part of [2] */
#define DV_PROF_MARK(v) uint32_t v = DV_PROF_NOW()
#define DV_PROF_ADD(k, v) (dv_prof[k] += (DV_PROF_NOW() - (v)) & DV_PROF_MASK)
#else
#define DV_PROF_MARK(v) (void)0
#define DV_PROF_ADD(k, v) (void)0
#endif

#ifndef DV_SMALL
#define DV_SMALL
#endif
#ifndef DV_CHASE
#define DV_CHASE 1                           /* 1: soft-decision Chase-2 Golay rescue (+2..2.5 dB) */
#endif

#define DV_FS_RX 6000000
#define DV_IF_HZ 1500000
#define DV_N_RX 512
#define DV_LOG2_RX 9
#define DV_CP_RX 64
#define DV_SYM_RX (DV_N_RX + DV_CP_RX)       /* 576 tap words = 96.000 us */
#define DV_CENTER_BIN 128                    /* +1.500 MHz = fs/4 */
/* DV_DEC2 1: each symbol's 512 tap words are mixed down 1.5 MHz, half-band filtered
   [-1 0 9 16 9 0 -1] / 32 and halved to 256 at 3 MS/s, then mixed up fs/2, so a 256-point FFT
   puts subcarrier sc in the same bin 128 + sc (same 11.719 kHz bins) at about half the FFT
   cost. With x the tap at 6 MS/s, all of that is
     w[m] = (16 x[2m] + j (9 (x[2m-1] - x[2m+1]) + x[2m-3] - x[2m+3])) / 4
   The filter lets in some noise and image from outside +-1.5 MHz at the band edges (white noise:
   -0.36 dB at +-1.125 MHz, -0.04 dB on average) */
#ifndef DV_DEC2
#define DV_DEC2 0
#endif
#if DV_DEC2
#define DV_N_FFT 256
#define DV_LOG2_FFT 8
#else
#define DV_N_FFT 512
#define DV_LOG2_FFT 9
#endif
#define DV_N_DATA_SYMS 12
#define DV_PKT_SYMS (2 + DV_N_DATA_SYMS)     /* 14 symbols */
#define DV_PKT_WORDS (DV_PKT_SYMS * DV_SYM_RX) /* 8,064 tap words = 1.344 ms */

#define DV_SC_MAX 96
#define DV_N_ACTIVE 192
#define DV_N_PILOTS 16
#define DV_N_DATA 176
#define DV_BITS_PER_SYM (DV_N_DATA * 2)      /* 352 */
#define DV_BYTES_PER_SYM (DV_BITS_PER_SYM / 8) /* 44 */
#define DV_CODED_BITS (DV_N_DATA_SYMS * DV_BITS_PER_SYM) /* 4,224 */
/* coded bit k goes to slot (k * DV_IL_MUL) mod 4,224: symbol = slot % 12, bit = slot / 12.
   Because 97 = 8 * 12 + 1, stepping k -> k + 1 simply increments sym += 1 (mod 12) and
   pos += 8 (+1 on sym wrap, mod 352) with zero integer divisions across all 4,200 bits. */
#define DV_IL_MUL 97

#define DV_W 128
#define DV_H 120
#define DV_STRIPS 30                         /* 30 strips of 128 x 4 pixels */
#define DV_BLOCKS_PER_STRIP 32               /* 32 DXT1 4x4 blocks per strip */
#define DV_PAYLOAD_BYTES 256
#define DV_PKT_BYTES 262                     /* 4 hdr + 256 payload + 2 crc16 */
#define DV_GOLAY_WORDS 175
#define DV_MAGIC0 0xD7u
#define DV_MAGIC1 0xA5u

#define DV_SEED_STF 0x5A3C9617u
#define DV_SEED_LTF 0x13579BDFu
#define DV_SEED_PILOT 0x2468ACE1u

typedef void (*dv_fft512_fn)(int32_t *buf);

static inline int32_t dv_i(uint32_t w) { return (int32_t)(int16_t)(w & 0xFFFFu); }
static inline int32_t dv_q(uint32_t w) { return (int32_t)(int16_t)(w >> 16); }
static inline int32_t dv_abs(int32_t v) { return v < 0 ? -v : v; }

/* ---- Pure int32 tables (built once at start) ---- */
static int16_t dv_sin_t[257];                /* quarter-wave sine, 1024 steps/turn, Q15 */
static int8_t dv_ltf_pn[DV_N_ACTIVE];
static int8_t dv_pilot_pn[DV_N_PILOTS];
static int8_t dv_active_sc[DV_N_ACTIVE];     /* -96..-1, +1..+96 */
static uint8_t dv_is_pilot[DV_N_ACTIVE];     /* 1 if active index is a comb pilot */
static uint8_t dv_data_i[DV_N_DATA];         /* active index of each data subcarrier, in order */
static uint8_t dv_pil_i[DV_N_PILOTS];        /* active index of each pilot, in order */
static int16_t dv_data_off[DV_N_DATA];       /* FFT word offset (2 * sc) of each data subcarrier */
static int16_t dv_pil_off[DV_N_PILOTS];      /* FFT word offset (2 * sc) of each pilot */
static uint16_t dv_gp_lo[64], dv_gp_hi[64];  /* 6-bit split Golay parity LUT (256 B) */
static uint8_t dv_pop6[64];                  /* 6-bit popcount LUT (64 B) */
static uint16_t dv_crc_nib[16];              /* 4-bit CRC-16/CCITT LUT (32 B) */
static uint8_t dv_tables_ready;

/* Verified symmetric self-dual Extended Golay (24, 12) parity matrix (d_min = 8) */
static const uint16_t dv_golay_B[12] = {
    0xDC5u, 0xEE2u, 0xB71u, 0xDB8u, 0xADCu, 0x96Eu,
    0x8B7u, 0xC5Bu, 0xE2Du, 0xF16u, 0xB8Bu, 0x7FFu,
};

DV_SMALL static void dv_init_tables(void) {
  if (dv_tables_ready) return;
  for (uint32_t k = 0; k <= 256u; k++) {
    uint32_t x = (k * 205887u + 512u) >> 10; /* 2*pi*k/1024 in Q15 */
    uint32_t x2 = (x * x) >> 15, a, s;
    a = 32768u - x2 / 72u;
    a = 32768u - ((x2 * a) >> 15) / 42u;
    a = 32768u - ((x2 * a) >> 15) / 20u;
    a = 32768u - ((x2 * a) >> 15) / 6u;
    s = (x * a) >> 15;
    dv_sin_t[k] = (int16_t)(s > 32767u ? 32767u : s);
  }
  uint32_t s = DV_SEED_LTF;
  int idx = 0;
  for (int sc = -DV_SC_MAX; sc <= DV_SC_MAX; sc++) {
    if (sc == 0) continue;
    s = s * 1664525u + 1013904223u;
    dv_ltf_pn[idx] = (s & 0x80000000u) ? -1 : 1;
    dv_active_sc[idx] = (int8_t)sc;
    int a = sc < 0 ? -sc : sc;
    dv_is_pilot[idx] = (uint8_t)(a >= 6 && a <= 90 && ((a - 6) % 12) == 0);
    idx++;
  }
  s = DV_SEED_PILOT;
  for (int p = 0; p < DV_N_PILOTS; p++) {
    s = s * 1664525u + 1013904223u;
    dv_pilot_pn[p] = (s & 0x80000000u) ? -1 : 1;
  }
  for (uint32_t x = 0; x < 64u; x++) {
    uint32_t plo = 0, phi = 0, pc = 0;
    for (int i = 0; i < 6; i++) {
      if (x & (1u << i)) {
        plo ^= dv_golay_B[i];
        phi ^= dv_golay_B[i + 6];
        pc++;
      }
    }
    dv_gp_lo[x] = (uint16_t)plo;
    dv_gp_hi[x] = (uint16_t)phi;
    dv_pop6[x] = (uint8_t)pc;
  }
  for (uint32_t n = 0; n < 16u; n++) {
    uint32_t c = n << 12;
    for (int b = 0; b < 4; b++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
    dv_crc_nib[n] = (uint16_t)c;
  }
  for (int i = 0, nd = 0, np = 0; i < DV_N_ACTIVE; i++) {
    if (dv_is_pilot[i]) {
      dv_pil_i[np] = (uint8_t)i;
      dv_pil_off[np++] = (int16_t)(2 * dv_active_sc[i]);
    } else {
      dv_data_i[nd] = (uint8_t)i;
      dv_data_off[nd++] = (int16_t)(2 * dv_active_sc[i]);
    }
  }
  dv_tables_ready = 1;
}

static inline int32_t dv_sin1024(uint32_t k) {
  k &= 1023u;
  if (k <= 256u) return dv_sin_t[k];
  if (k <= 512u) return dv_sin_t[512u - k];
  if (k <= 768u) return -dv_sin_t[k - 512u];
  return -dv_sin_t[1024u - k];
}
static inline int32_t dv_cos1024(uint32_t k) { return dv_sin1024(k + 256u); }

/* Pure int32 atan2 in 1/4096 of a half turn (-4096..4096 = -pi..pi), ~0.3 deg accuracy */
DV_SMALL static int32_t dv_atan2(int32_t y, int32_t x) {
  int32_t ax = dv_abs(x), ay = dv_abs(y), a, t;
  if (!ax && !ay) return 0;
  while ((ax | ay) > 0x7FFFF) ax >>= 1, ay >>= 1;
  if (!ax && !ay) return 0;
  if (ax >= ay) {
    t = (ay << 12) / ax;
    a = (t >> 2) + ((356 * ((t * (4096 - t)) >> 12)) >> 12);
  } else {
    t = (ax << 12) / ay;
    a = 2048 - ((t >> 2) + ((356 * ((t * (4096 - t)) >> 12)) >> 12));
  }
  if (x < 0) a = 4096 - a;
  return y < 0 ? -a : a;
}

/* ---- Pure int32 512-point software forward complex FFT (matches JL_FFT with flip=0) ---- */
static inline int32_t dv_mulq15(int32_t a, int32_t w) {
  int32_t hi = a >> 15, lo = a & 0x7FFF;
  return hi * w + ((lo * w) >> 15);
}

DV_SMALL static void dv_fft_sw_n(int32_t *x, int n, int log2n) {
  if (!dv_tables_ready) dv_init_tables();
  for (uint16_t i = 0; i < (uint16_t)n; i++) {
    uint16_t j = 0, v = i;
    for (int b = 0; b < log2n; b++) j = (uint16_t)((j << 1) | (v & 1u)), v >>= 1;
    if (j > i) {
      int32_t t0 = x[2 * i], t1 = x[2 * i + 1];
      x[2 * i] = x[2 * j], x[2 * i + 1] = x[2 * j + 1];
      x[2 * j] = t0, x[2 * j + 1] = t1;
    }
  }
  for (int len = 2; len <= n; len <<= 1) {
    int half = len >> 1;
    uint32_t step = 1024u / (uint32_t)len;
    for (int k = 0; k < half; k++) {
      int32_t wr = dv_cos1024(step * (uint32_t)k), wi = -dv_sin1024(step * (uint32_t)k);
      for (int s = 0; s < n; s += len) {
        int32_t *a = x + 2 * (s + k), *b = x + 2 * (s + k + half);
        int32_t tr = dv_mulq15(b[0], wr) - dv_mulq15(b[1], wi);
        int32_t ti = dv_mulq15(b[0], wi) + dv_mulq15(b[1], wr);
        b[0] = a[0] - tr, b[1] = a[1] - ti;
        a[0] += tr, a[1] += ti;
      }
    }
  }
}

__attribute__((unused)) static void dv_fft512_sw(int32_t *x) { dv_fft_sw_n(x, 512, 9); }
/* the receiver's FFT (DV_N_FFT points) in software */
static void dv_fft_sw(int32_t *x) { dv_fft_sw_n(x, DV_N_FFT, DV_LOG2_FFT); }

/* ---- Nibble-table CRC-16/CCITT (poly 0x1021, init 0xFFFF) ---- */
static uint16_t dv_crc16(const uint8_t *data, int len) {
  if (!dv_tables_ready) dv_init_tables();
  uint32_t crc = 0xFFFFu;
  for (int i = 0; i < len; i++) {
    uint32_t b = data[i];
    crc = ((crc << 4) ^ dv_crc_nib[((crc >> 12) ^ (b >> 4)) & 15u]) & 0xFFFFu;
    crc = ((crc << 4) ^ dv_crc_nib[((crc >> 12) ^ b) & 15u]) & 0xFFFFu;
  }
  return (uint16_t)crc;
}

/* ---- Fast LUT Extended Golay (24, 12) + Soft-Decision Chase-2 Decoder ---- */
static inline uint32_t dv_golay_parity(uint32_t x) {
  return (uint32_t)(dv_gp_lo[x & 63u] ^ dv_gp_hi[(x >> 6) & 63u]);
}

static inline int dv_popcnt12(uint32_t x) {
  return (int)dv_pop6[x & 63u] + (int)dv_pop6[(x >> 6) & 63u];
}

/* Exact hard 3-bit error-correcting decoder; returns 12-bit data word or -1 if >= 4 errors */
static int dv_golay_decode12(uint32_t d, uint32_t p) {
  uint32_t s = p ^ dv_golay_parity(d);
  if (!s || dv_popcnt12(s) <= 3) return (int)d;
  for (int i = 0; i < 12; i++)
    if (dv_popcnt12(s ^ dv_golay_B[i]) <= 2) return (int)(d ^ (1u << i));
  uint32_t sb = dv_golay_parity(s);
  if (dv_popcnt12(sb) <= 3) return (int)(d ^ sb);
  for (int i = 0; i < 12; i++)
    if (dv_popcnt12(sb ^ dv_golay_B[i]) <= 2) return (int)(d ^ sb ^ dv_golay_B[i]);
  return -1;
}

#if DV_CHASE
/* Soft-decision Chase-2 rescue (p = 4 least-reliable bit positions, 16 test patterns including
   fm=0 hard candidate): invoked when hard dv_golay_decode12 fails (4-bit error) or flips 3 bits
   (which can be a 5-bit error miscorrected to a neighbor at d=3). Picks the valid codeword with
   minimum soft-reliability disagreement (~0.15 ms/pkt at threshold, ~+2.5-3.0 dB coding gain). */
__attribute__((noinline)) static int dv_golay_chase2(uint32_t w24, const uint8_t rel[24]) {
  int idx[4] = {0, 1, 2, 3};
  uint32_t rv[4] = {256u, 256u, 256u, 256u};
  for (int b = 0; b < 24; b++) {
    uint32_t r = rel[b];
    if (r < rv[3]) {
      int j = 3;
      while (j > 0 && r < rv[j - 1]) rv[j] = rv[j - 1], idx[j] = idx[j - 1], j--;
      rv[j] = r;
      idx[j] = b;
    }
  }
  uint32_t masks[4] = {1u << idx[0], 1u << idx[1], 1u << idx[2], 1u << idx[3]};
  int best_dec = -1;
  uint32_t best_pen = 0xFFFFFFFFu;
  for (int fm = 0; fm < 16; fm++) {
    uint32_t flip = ((fm & 1) ? masks[0] : 0u) | ((fm & 2) ? masks[1] : 0u) |
                    ((fm & 4) ? masks[2] : 0u) | ((fm & 8) ? masks[3] : 0u);
    uint32_t wt = w24 ^ flip;
    int dec = dv_golay_decode12(wt & 0xFFFu, wt >> 12);
    if (dec < 0) continue;
    uint32_t cw_c = (uint32_t)dec | (dv_golay_parity((uint32_t)dec) << 12);
    uint32_t diff = cw_c ^ w24;
    uint32_t pen = 0;
    for (int b = 0; diff; b++, diff >>= 1)
      if (diff & 1u) pen += rel[b];
    if (pen < best_pen) best_pen = pen, best_dec = dec;
  }
  return best_dec;
}
#endif

/* ---- 4-color DXT1 4x4 RGB565 strip decoder (256 B -> 128 x 4 pixels, native or BE RGB565) ---- */
static inline uint16_t dv_bswap16(uint16_t c) { return (uint16_t)((c >> 8) | ((c & 0xFFu) << 8)); }

static void dv_dxt1_decode_strip(const uint8_t *src, uint16_t *dst, int big_endian) {
  for (int bx = 0; bx < DV_BLOCKS_PER_STRIP; bx++) {
    const uint8_t *p = src + bx * 8;
    uint16_t c0 = (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
    uint16_t c1 = (uint16_t)((uint32_t)p[2] | ((uint32_t)p[3] << 8));
    uint32_t bits = (uint32_t)p[4] | ((uint32_t)p[5] << 8) | ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
    uint32_t r0 = (c0 >> 11) & 31u, g0 = (c0 >> 5) & 63u, b0 = c0 & 31u;
    uint32_t r1 = (c1 >> 11) & 31u, g1 = (c1 >> 5) & 63u, b1 = c1 & 31u;
    /* / 3 via exact multiply-shift for 0..189: (v * 10923) >> 15 */
    uint16_t c2 = (uint16_t)(((((2u * r0 + r1 + 1u) * 10923u) >> 15) << 11) |
                             ((((2u * g0 + g1 + 1u) * 10923u) >> 15) << 5) |
                             (((2u * b0 + b1 + 1u) * 10923u) >> 15));
    uint16_t c3 = (uint16_t)(((((r0 + 2u * r1 + 1u) * 10923u) >> 15) << 11) |
                             ((((g0 + 2u * g1 + 1u) * 10923u) >> 15) << 5) |
                             (((b0 + 2u * b1 + 1u) * 10923u) >> 15));
    uint16_t pal[4];
    if (big_endian) {
      pal[0] = dv_bswap16(c0);
      pal[1] = dv_bswap16(c1);
      pal[2] = dv_bswap16(c2);
      pal[3] = dv_bswap16(c3);
    } else {
      pal[0] = c0;
      pal[1] = c1;
      pal[2] = c2;
      pal[3] = c3;
    }
    int x0 = bx * 4;
    for (int r = 0; r < 4; r++) {
      uint16_t *row = dst + r * DV_W + x0;
      row[0] = pal[bits & 3u];
      row[1] = pal[(bits >> 2) & 3u];
      row[2] = pal[(bits >> 4) & 3u];
      row[3] = pal[(bits >> 6) & 3u];
      bits >>= 8;
    }
  }
}

/* ---- OFDM Packet Demodulator State, Hints & Scratch ---- */
typedef struct {
  int have_kc;                           /* 1: narrow integer CFO search to kc +- 1 (4.3x faster) */
  int kc;
  int skip_rel;                          /* 1: link is clean/high-SNR, skip 4,224 dv_crel writes */
} dv_hint_t;

typedef struct {
  int ok;                                /* 1: valid packet decoded (magic + CRC-16 ok) */
  int stf_found;                         /* 1: Schmidl-Cox STF preamble triggered */
  int stf_pos;                           /* forward-time tap index of STF plateau midpoint */
  int stf_m100;                          /* peak Schmidl-Cox metric x100 (0..100) */
  int k_cfo;                             /* integer CFO in FFT bins (-6..+6) */
  int32_t dph_frac;                      /* fractional CFO per tap sample (2^25 per turn) */
  int32_t cfo_hz;                        /* total estimated CFO in Hz */
  int golay_bad;                         /* uncorrectable Golay (24,12) codewords */
  int chase_ok;                          /* codewords rescued by soft Chase-2 Golay */
  int32_t h_band[3];                     /* mean |H| in low/mid/high thirds of 192 subcarriers */
  uint8_t strip_y;                       /* 0..29 (LCD row = 4 * strip_y) */
  uint8_t frame_id;                      /* 0..255 */
  uint8_t pkt[DV_PKT_BYTES];             /* decoded 262-byte packet */
} dv_rx_t;

#if DV_CHASE
/* 8-bit soft reliability per coded QPSK bit (4,224 B static, keeps stack tiny on pi32v2) */
static uint8_t dv_crel[DV_CODED_BITS];      /* each coded bit's reliability, in coded-bit order */
#endif

/* 4-tap baseband boxcar at backwards tap pointer q = wp - t (exact DC=0, mirror=0) */
static inline void dv_bb4(const uint32_t *q, int32_t *ur, int32_t *ui) {
  uint32_t a = q[0], b = q[-1], c = q[-2], d = q[-3];
  int32_t r = ((dv_i(a) - dv_i(c)) + (dv_q(d) - dv_q(b))) >> 3;
  int32_t j = ((dv_q(c) - dv_q(a)) + (dv_i(d) - dv_i(b))) >> 3;
  if (r > 1024) r = 1024; else if (r < -1024) r = -1024;
  if (j > 1024) j = 1024; else if (j < -1024) j = -1024;
  *ur = r;
  *ui = j;
}

static inline int32_t dv_metric_q10(int32_t pr, int32_t pi, int32_t rr) {
  if (rr <= 0) return 0;
  int32_t ar = dv_abs(pr), ai = dv_abs(pi), mx = rr;
  if (ar > mx) mx = ar;
  if (ai > mx) mx = ai;
  int sh = 0;
  while ((mx >> sh) > 4095) sh++;
  pr >>= sh;
  pi >>= sh;
  rr >>= sh;
  if (rr <= 0) return 0;
  uint32_t num = (uint32_t)(pr * pr + pi * pi);
  uint32_t den = (uint32_t)(rr * rr);
  if (den < 1u) return 0;
  if (num >= den) return 1024;
  uint32_t d6 = den >> 6;
  return (int32_t)(d6 ? ((num >> 6) * 1024u) / d6 : (num * 1024u) / den);
}

/* Single-pass Schmidl-Cox STF search over forward-time tap window [t_start .. t_limit].
   Keeps a 64-entry history ring of (q, pr, pi) so plateau midpoint refinement requires ZERO
   extra dv_bb4() recomputations (~50x faster in flywheel mode, ~3x faster in full scan). */
/* A receiver that demodulates while its tap is still filling the burst (datv.c DATV_STREAM)
   defines this to wait until forward-time samples 0..t-1 are in; the host test has the whole burst */
#ifndef DV_NEED
#define DV_NEED(t) ((void)0)
#endif

__attribute__((noinline)) static int dv_find_stf(const uint32_t *w, int nw, int t_start, int t_limit,
                                                 int *stf_pos, int32_t *dph_frac, int *m100) {
  const uint32_t *wp = w + nw - 1;
  int m0 = (t_start < 0 ? 0 : t_start) >> 2;
  int m_end = t_limit >> 2;
  if (m_end + 128 > (nw >> 2)) m_end = (nw >> 2) - 128;
  if (m_end <= m0) return 0;
  DV_NEED((m0 + 128) << 2);              /* the first window; the rest as the loop reaches it */
  int16_t br[128], bi[128];
  int16_t rq[64];
  int32_t rpr[64], rpi[64];
  int32_t pr = 0, pi = 0, rr = 0;
  for (int j = 0; j < 128; j++) {
    int32_t u, v;
    dv_bb4(wp - ((m0 + j) << 2), &u, &v);
    br[(m0 + j) & 127] = (int16_t)u;
    bi[(m0 + j) & 127] = (int16_t)v;
  }
  for (int j = 0; j < 64; j++) {
    int i0 = (m0 + j) & 127, i1 = (m0 + j + 64) & 127;
    int32_t a0 = br[i0], b0 = bi[i0], a1 = br[i1], b1 = bi[i1];
    pr += a0 * a1 + b0 * b1;
    pi += a0 * b1 - b0 * a1;
    rr += (a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
  }
  int best_m = m0, best_q = dv_metric_q10(pr, pi, rr);
  int32_t best_pr = pr, best_pi = pi;
  rq[m0 & 63] = (int16_t)best_q;
  rpr[m0 & 63] = pr >> 6;
  rpi[m0 & 63] = pi >> 6;
  int cap_done = 0, cap_mid = m0;
  int32_t cap_pr = pr, cap_pi = pi;
  for (int m = m0 + 1; m < m_end; m++) {
    if (!(m & 15)) DV_NEED((m + 144) << 2);
    int i0 = (m - 1) & 127, i1 = (m + 63) & 127, i2 = (m + 127) & 127;
    int32_t a0 = br[i0], b0 = bi[i0], a1 = br[i1], b1 = bi[i1];
    pr -= a0 * a1 + b0 * b1;
    pi -= a0 * b1 - b0 * a1;
    rr -= (a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
    int32_t u, v;
    dv_bb4(wp - ((m + 127) << 2), &u, &v);
    br[i2] = (int16_t)u;
    bi[i2] = (int16_t)v;
    pr += a1 * u + b1 * v;
    pi += a1 * v - b1 * u;
    rr += (a1 * a1 + b1 * b1 + u * u + v * v) >> 1;
    /* The exact metric (shifts + a divide) only where |P| >= 0.4 R: |P| ~ max + 3/8 min is at least
       0.97 |P|, so a skipped place has M < 0.17, under both the 0.25 detection bar and the
       plateau's 0.8 x best (|P| <= 2^27: 5 x |P| cannot overflow) */
    int32_t pa = dv_abs(pr), pb = dv_abs(pi);
    int32_t pm = pa > pb ? pa + ((3 * pb) >> 3) : pb + ((3 * pa) >> 3);
    int q = 5 * pm >= 2 * rr ? dv_metric_q10(pr, pi, rr) : 0;
    rq[m & 63] = (int16_t)q;
    rpr[m & 63] = pr >> 6;
    rpi[m & 63] = pi >> 6;
    if (q > best_q) {
      best_q = q, best_m = m, best_pr = pr, best_pi = pi;
      cap_done = 0;
    } else if (!cap_done && best_q >= 256 && m == best_m + 20) {
      int lo = best_m - 16 < m0 ? m0 : best_m - 16;
      int hi = best_m + 16;
      int thr = (best_q * 4) / 5, sum_m = 0, cnt_m = 0;
      int32_t spr = 0, spi = 0;
      for (int k = lo; k <= hi; k++) {
        if (rq[k & 63] >= thr) sum_m += k, cnt_m++, spr += rpr[k & 63], spi += rpi[k & 63];
      }
      cap_mid = cnt_m ? (sum_m + cnt_m / 2) / cnt_m : best_m;
      cap_pr = cnt_m ? spr : best_pr;
      cap_pi = cnt_m ? spi : best_pi;
      cap_done = 1;
      /* A strong plateau (0.5 or more) measured 20 places on: the STF is found, and the rest of
         the window (and its samples' wait on a streaming tap) is not needed */
      if (best_q >= 512) break;
    }
  }
  *m100 = (best_q * 100) >> 10;
  if (best_q < 256) return 0;            /* < 0.25: no STF preamble */
  if (!cap_done) {
    int lo = best_m - 16 < m0 ? m0 : best_m - 16;
    int hi = best_m + 16 >= m_end ? m_end - 1 : best_m + 16;
    int thr = (best_q * 4) / 5, sum_m = 0, cnt_m = 0;
    int32_t spr = 0, spi = 0;
    for (int k = lo; k <= hi; k++) {
      if (rq[k & 63] >= thr) sum_m += k, cnt_m++, spr += rpr[k & 63], spi += rpi[k & 63];
    }
    cap_mid = cnt_m ? (sum_m + cnt_m / 2) / cnt_m : best_m;
    cap_pr = cnt_m ? spr : best_pr;
    cap_pi = cnt_m ? spi : best_pi;
  }
  int32_t ang = dv_atan2(cap_pi, cap_pr);
  *stf_pos = cap_mid << 2;
  *dph_frac = ang * 16;                  /* 2^25 per turn: +-4096 -> +-65536 = +-1.0 FFT bin */
  return 1;
}

/* Load 512 forward-time tap samples at t0, de-rotate by fractional CFO (4-sample block phasor:
   < 1 deg max error even at +-1.0 bin CFO, 4x fewer trig lookups), and run 512-pt JL_FFT. */
/* A fractional CFO under this (2^16 = 1 bin = 11,719 Hz) is left in: the symbols are copied, not
   de-rotated (the phase each symbol starts at is common to its subcarriers, and the pilots' CPE
   takes it out). 0: always de-rotate. A receiver that steers its LO onto the carrier (datv.c
   DATV_AFC) sets it: 2,048 = 366 Hz leaks at most (pi x 0.031)^2 / 3 = -25 dB between carriers */
#ifndef DV_DEROT_MIN
#define DV_DEROT_MIN 0
#endif

static void dv_sym_fft(const uint32_t *wp, int t0, uint32_t ph_start, int32_t dph_frac,
                       int32_t *fft_buf, dv_fft512_fn fft512) {
  const uint32_t *q = wp - t0;
  DV_NEED(t0 + DV_N_RX + 2 * DV_DEC2);
#if DV_DEC2
  if (dph_frac > -DV_DEROT_MIN && dph_frac < DV_DEROT_MIN) {
    /* 4x unrolled half-band decimate-by-2: odd samples rotate across (a,b,c,e) with zero moves */
    int32_t ar = dv_i(q[3]), ai = -dv_q(q[3]), br = dv_i(q[1]), bi = -dv_q(q[1]);
    int32_t cr = dv_i(q[-1]), ci = -dv_q(q[-1]);
    int32_t *d = fft_buf;
    for (int m = 0; m < DV_N_FFT; m += 4, q -= 8, d += 8) {
      uint32_t w0 = q[0], w3 = q[-3];
      int32_t er = dv_i(w3), ei = -dv_q(w3);
      d[0] = (16 * dv_i(w0) - (9 * (bi - ci) + ai - ei)) >> 2;
      d[1] = (-16 * dv_q(w0) + (9 * (br - cr) + ar - er)) >> 2;

      w0 = q[-2], w3 = q[-5];
      ar = dv_i(w3), ai = -dv_q(w3);
      d[2] = (16 * dv_i(w0) - (9 * (ci - ei) + bi - ai)) >> 2;
      d[3] = (-16 * dv_q(w0) + (9 * (cr - er) + br - ar)) >> 2;

      w0 = q[-4], w3 = q[-7];
      br = dv_i(w3), bi = -dv_q(w3);
      d[4] = (16 * dv_i(w0) - (9 * (ei - ai) + ci - bi)) >> 2;
      d[5] = (-16 * dv_q(w0) + (9 * (er - ar) + cr - br)) >> 2;

      w0 = q[-6], w3 = q[-9];
      cr = dv_i(w3), ci = -dv_q(w3);
      d[6] = (16 * dv_i(w0) - (9 * (ai - bi) + ei - ci)) >> 2;
      d[7] = (-16 * dv_q(w0) + (9 * (ar - br) + er - cr)) >> 2;
    }
    fft512(fft_buf);
    return;
  }
#else
  if (dph_frac > -DV_DEROT_MIN && dph_frac < DV_DEROT_MIN) {
    int32_t *d = fft_buf;
    for (int n = 0; n < DV_N_RX; n += 4, q -= 4, d += 8) {
      uint32_t w0 = q[0], w1 = q[-1], w2 = q[-2], w3 = q[-3];
      d[0] = dv_i(w0);
      d[1] = -dv_q(w0);                 /* forward time: Q negated from backwards tap */
      d[2] = dv_i(w1);
      d[3] = -dv_q(w1);
      d[4] = dv_i(w2);
      d[5] = -dv_q(w2);
      d[6] = dv_i(w3);
      d[7] = -dv_q(w3);
    }
    fft512(fft_buf);
    return;
  }
#endif
  uint32_t step = (uint32_t)dph_frac;
  uint32_t ph = ph_start + step + ((uint32_t)(dph_frac >> 1));
  uint32_t step4 = step << 2;
  int32_t *dst = fft_buf;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
  for (int n = 0; n < DV_N_RX; n += 4, q -= 4, dst += 8) {
    uint32_t ia = (ph >> 15) & 1023u;
    int32_t co = dv_cos1024(ia), sn = dv_sin1024(ia);
    uint32_t w0 = q[0], w1 = q[-1], w2 = q[-2], w3 = q[-3];
    int32_t i0 = dv_i(w0), j0 = -dv_q(w0);
    int32_t i1 = dv_i(w1), j1 = -dv_q(w1);
    int32_t i2 = dv_i(w2), j2 = -dv_q(w2);
    int32_t i3 = dv_i(w3), j3 = -dv_q(w3);
    dst[0] = (i0 * co + j0 * sn) >> 15;
    dst[1] = (j0 * co - i0 * sn) >> 15;
    dst[2] = (i1 * co + j1 * sn) >> 15;
    dst[3] = (j1 * co - i1 * sn) >> 15;
    dst[4] = (i2 * co + j2 * sn) >> 15;
    dst[5] = (j2 * co - i2 * sn) >> 15;
    dst[6] = (i3 * co + j3 * sn) >> 15;
    dst[7] = (j3 * co - i3 * sn) >> 15;
    ph += step4;
  }
#if DV_DEC2
  {
    /* x[-3], x[-1] de-rotated with the first block's phasor and x[513] with the last one's
       (a few samples' phase step off: under 3 degrees); in place, the odd samples in registers
       (slot m is written after every read of slots <= 2m + 3) */
    uint32_t ia = ((ph_start + step + ((uint32_t)(dph_frac >> 1))) >> 15) & 1023u;
    int32_t co = dv_cos1024(ia), sn = dv_sin1024(ia);
    int32_t i0 = dv_i(wp[3 - t0]), j0 = -dv_q(wp[3 - t0]);
    int32_t ar = (i0 * co + j0 * sn) >> 15, ai = (j0 * co - i0 * sn) >> 15;
    i0 = dv_i(wp[1 - t0]), j0 = -dv_q(wp[1 - t0]);
    int32_t br = (i0 * co + j0 * sn) >> 15, bi = (j0 * co - i0 * sn) >> 15;
    int32_t cr = fft_buf[2], ci = fft_buf[3];
    ia = ((ph - step4) >> 15) & 1023u;
    co = dv_cos1024(ia), sn = dv_sin1024(ia);
    i0 = dv_i(wp[-t0 - 513]), j0 = -dv_q(wp[-t0 - 513]);
    int32_t zr = (i0 * co + j0 * sn) >> 15, zi = (j0 * co - i0 * sn) >> 15;
    for (int m = 0; m < DV_N_FFT; m++) {
      int32_t er, ei;
      if (m < DV_N_FFT - 1) er = fft_buf[4 * m + 6], ei = fft_buf[4 * m + 7];
      else er = zr, ei = zi;
      int32_t xr = fft_buf[4 * m], xi = fft_buf[4 * m + 1];
      fft_buf[2 * m] = (16 * xr - (9 * (bi - ci) + ai - ei)) >> 2;
      fft_buf[2 * m + 1] = (16 * xi + (9 * (br - cr) + ar - er)) >> 2;
      ar = br, ai = bi, br = cr, bi = ci, cr = er, ci = ei;
    }
  }
#endif
  fft512(fft_buf);
}

/* Demodulate one complete DATV-OFDM packet from backwards tap burst w[0..nw-1] searching STF in
   forward-time range [t_search .. t_end]. hint (optional) narrows integer CFO search to kc +- 1.
   fft_buf must be 1,024 aligned int32_t words (4 KB, for JL_FFT). Returns 1 on CRC-valid packet. */
/* LTF timing correlation at integer CFO kc: sum of v[i] conj(v[i-1]) over adjacent active bins
   (PN removed), and the bins' energy on the same scale. When raw_r/raw_i are non-NULL (the common
   hint->kc fast path), caches the shifted/de-signed LTF bins so step 2 avoids a second FFT read. */
static void dv_ltf_corr(const int32_t *fft_buf, int kc, int h_sh, int32_t *c_r, int32_t *c_i,
                        int32_t *e, int16_t *raw_r, int16_t *raw_i) {
  const int32_t *f = fft_buf + 2 * (DV_CENTER_BIN + kc);   /* bins 26..230: no wrap */
  int32_t cr = 0, ci = 0, en = 0, pr = 0, pi = 0;
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int sc = dv_active_sc[i];
    int32_t sgn = dv_ltf_pn[i];
    int32_t vr = (f[2 * sc] * sgn) >> h_sh;
    int32_t vi = (f[2 * sc + 1] * sgn) >> h_sh;
    if (raw_r) raw_r[i] = (int16_t)vr, raw_i[i] = (int16_t)vi;
    /* Skip the 2-bin gap across DC (sc = -1 -> +1) so timing phase slope is uniform */
    if (i > 0 && sc != 1) {
      cr += (vr * pr + vi * pi) >> 8;
      ci += (vi * pr - vr * pi) >> 8;
    }
    en += (vr * vr + vi * vi) >> 8;
    pr = vr;
    pi = vi;
  }
  *c_r = cr;
  *c_i = ci;
  *e = en;
}

static inline int32_t dv_mag_approx(int32_t cr, int32_t ci) {
  int32_t ar = dv_abs(cr), ai = dv_abs(ci);
  return ar > ai ? ar + ((3 * ai) >> 3) : ai + ((3 * ar) >> 3);
}

__attribute__((noinline)) static int dv_demod_packet_ex(const uint32_t *w, int nw, int t_search, int t_end,
                                                        const dv_hint_t *hint, int32_t *fft_buf,
                                                        dv_fft512_fn fft512, dv_rx_t *rx) {
  if (!dv_tables_ready) dv_init_tables();
  rx->ok = 0;
  rx->stf_found = 0;
  rx->golay_bad = 0;
  rx->chase_ok = 0;
  int t_limit = nw - DV_PKT_WORDS + DV_CP_RX;
  if (t_end > 0 && t_end < t_limit) t_limit = t_end;
  if (t_limit <= t_search) return 0;
  if (t_limit > t_search + DV_PKT_WORDS) t_limit = t_search + DV_PKT_WORDS;
  DV_PROF_MARK(p_stf);
  int got_stf = dv_find_stf(w, nw, t_search, t_limit, &rx->stf_pos, &rx->dph_frac, &rx->stf_m100);
  DV_PROF_ADD(0, p_stf);
  if (!got_stf) return 0;
  rx->stf_found = 1;
  int t_ltf = rx->stf_pos + DV_SYM_RX;   /* dead center of LTF's CP (+-32 tap samples margin) */
  if (t_ltf + (1 + DV_N_DATA_SYMS) * DV_SYM_RX - DV_CP_RX > nw) return 0;

  const uint32_t *wp = w + nw - 1;
  /* 1. LTF FFT + integer CFO search (-6..+6 bins, or hint->kc fast path) */
  DV_PROF_MARK(p_f0);
  dv_sym_fft(wp, t_ltf, 0u, rx->dph_frac, fft_buf, fft512);
  DV_PROF_ADD(1, p_f0);
  DV_PROF_MARK(p_eq);
  int32_t ltf_max = 1;
  for (int k = 20; k < 240; k++) {
    int32_t ar = dv_abs(fft_buf[2 * k]), ai = dv_abs(fft_buf[2 * k + 1]);
    if (ar > ltf_max) ltf_max = ar;
    if (ai > ltf_max) ltf_max = ai;
  }
  int h_sh = 0;
  while ((ltf_max >> h_sh) > 2048) h_sh++;

  /* With a hint (the last clean packet's kc), try it alone first and cache its raw bins; keep it
     if it correlates at a quarter of the LTF's energy or more (a wrong kc gives about 7%) */
  int16_t raw_r[DV_N_ACTIVE], raw_i[DV_N_ACTIVE];
  int best_kc = 0, have_raw = 0;
  int32_t best_score = -1, best_cr = 1, best_ci = 0, best_en = 0;
  int kc_lo = -6, kc_hi = 6;
  if (hint && hint->have_kc) {
    int32_t cr, ci, en;
    dv_ltf_corr(fft_buf, hint->kc, h_sh, &cr, &ci, &en, raw_r, raw_i);
    best_score = dv_mag_approx(cr, ci), best_kc = hint->kc, best_cr = cr, best_ci = ci, best_en = en;
    have_raw = 1;
    kc_lo = hint->kc - 1 < -6 ? -6 : hint->kc - 1;
    kc_hi = hint->kc + 1 > 6 ? 6 : hint->kc + 1;
  }
  if (best_score < (best_en >> 2)) {
    for (int kc = kc_lo; kc <= kc_hi; kc++) {
      if (hint && hint->have_kc && kc == hint->kc) continue;
      int32_t cr, ci, en;
      dv_ltf_corr(fft_buf, kc, h_sh, &cr, &ci, &en, 0, 0);
      int32_t sc = dv_mag_approx(cr, ci);
      if (sc > best_score) best_score = sc, best_kc = kc, best_cr = cr, best_ci = ci, have_raw = 0;
    }
  }
  rx->k_cfo = best_kc;
  rx->cfo_hz = ((rx->dph_frac >> 4) * 11719) / 4096 + best_kc * 11719;

  /* 2. Complex channel estimate H[192], de-ramped by timing slope, 5-bin smoothed (zero divides),
     and re-ramped (+2.2 dB SNR), plus 3-band mean |H| for IF-tilt diagnostics */
  const int32_t *f0 = fft_buf + 2 * (DV_CENTER_BIN + best_kc);   /* subcarrier 0; bins never wrap */
  int16_t hr[DV_N_ACTIVE], hi[DV_N_ACTIVE];
  int16_t fr_h[DV_N_ACTIVE], fi_h[DV_N_ACTIVE];
  int16_t sc_co[DV_N_ACTIVE], sc_sn[DV_N_ACTIVE];
  int32_t slope = dv_atan2(best_ci, best_cr);
  int32_t ang = slope * (-DV_SC_MAX);
  int32_t hb0 = 0, hb1 = 0, hb2 = 0;
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int32_t vr, vi;
    if (have_raw) {
      vr = raw_r[i];
      vi = raw_i[i];
    } else {
      int sc = dv_active_sc[i];
      int32_t sgn = dv_ltf_pn[i];
      vr = (f0[2 * sc] * sgn) >> h_sh;
      vi = (f0[2 * sc + 1] * sgn) >> h_sh;
    }
    int32_t am = dv_abs(vr) + dv_abs(vi);
    if (i < 64) hb0 += am;
    else if (i < 128) hb1 += am;
    else hb2 += am;
    uint32_t a = (uint32_t)(ang >> 3) & 1023u;
    ang += slope;
    if (i == DV_SC_MAX - 1) ang += slope;        /* jump sc = -1 -> +1 */
    int32_t co = dv_cos1024(a), sn = dv_sin1024(a);
    sc_co[i] = (int16_t)co;
    sc_sn[i] = (int16_t)sn;
    fr_h[i] = (int16_t)((vr * co + vi * sn) >> 15);
    fi_h[i] = (int16_t)((vi * co - vr * sn) >> 15);
  }
  rx->h_band[0] = hb0 >> 6;
  rx->h_band[1] = hb1 >> 6;
  rx->h_band[2] = hb2 >> 6;
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int32_t sr, si;
    if (i >= 2 && i < DV_N_ACTIVE - 2) {
      sr = ((fr_h[i - 2] + fr_h[i - 1] + fr_h[i] + fr_h[i + 1] + fr_h[i + 2]) * 6554) >> 15;
      si = ((fi_h[i - 2] + fi_h[i - 1] + fi_h[i] + fi_h[i + 1] + fi_h[i + 2]) * 6554) >> 15;
    } else {
      int j0 = i - 2 < 0 ? 0 : i - 2, j1 = i + 2 >= DV_N_ACTIVE ? DV_N_ACTIVE - 1 : i + 2;
      int32_t tr = 0, ti = 0, cnt = j1 - j0 + 1;
      for (int j = j0; j <= j1; j++) tr += fr_h[j], ti += fi_h[j];
      sr = tr / cnt;
      si = ti / cnt;
    }
    int32_t co = sc_co[i], sn = sc_sn[i];
    hr[i] = (int16_t)((sr * co - si * sn) >> 15);
    hi[i] = (int16_t)((sr * sn + si * co) >> 15);
  }

  /* Pack data and pilot channel estimates into single 32-bit words (low=hr, high=hi) for 1 load */
  uint32_t hd[DV_N_DATA], hp[DV_N_PILOTS];
  for (int d = 0; d < DV_N_DATA; d++) {
    int i = dv_data_i[d];
    hd[d] = (uint32_t)(uint16_t)hr[i] | ((uint32_t)(uint16_t)hi[i] << 16);
  }
  for (int p = 0; p < DV_N_PILOTS; p++) {
    int i = dv_pil_i[p];
    hp[p] = (uint32_t)(uint16_t)hr[i] | ((uint32_t)(uint16_t)hi[i] << 16);
  }
  DV_PROF_ADD(4, p_eq);                  /* LTF + channel estimate (also counted in eq) */

  /* 3. Demodulate 12 QPSK data symbols using JL_FFT + 16-pilot CPE tracking. Hard bits (and
     optionally soft reliabilities) go straight to their place in the coded (Golay) bit stream:
     bit p of symbol s sits in slot 12 p + s, coded bit k = slot * 3,745 mod 4,224 */
  int use_chase = DV_CHASE && !(hint && hint->skip_rel);
  uint32_t cbits[(DV_CODED_BITS + 31) / 32];
  for (int i = 0; i < (DV_CODED_BITS + 31) / 32; i++) cbits[i] = 0;
  uint32_t k_sym = 0;
  for (int s = 0; s < DV_N_DATA_SYMS; s++) {
    int t_sym = t_ltf + (1 + s) * DV_SYM_RX;
    uint32_t ph_s = (uint32_t)((1 + s) * DV_SYM_RX) * (uint32_t)rx->dph_frac;
    DV_PROF_MARK(p_f1);
    dv_sym_fft(wp, t_sym, ph_s, rx->dph_frac, fft_buf, fft512);
    DV_PROF_ADD(1, p_f1);
#ifdef DV_PROF_NOW
    p_eq += (DV_PROF_NOW() - p_f1) & DV_PROF_MASK;       /* the FFT's time is not equalizer time */
#endif
    /* Common phase error from the 16 comb pilots */
    int32_t psum_r = 0, psum_i = 0;
    for (int p = 0; p < DV_N_PILOTS; p++) {
      const int32_t *y = f0 + dv_pil_off[p];
      uint32_t h = hp[p];
      int32_t yr = y[0] >> h_sh, yi = y[1] >> h_sh, h_r = dv_i(h), h_i = dv_q(h);
      int32_t eqr = (yr * h_r + yi * h_i) >> 10;
      int32_t eqi = (yi * h_r - yr * h_i) >> 10;
      int32_t sgn = dv_pilot_pn[p];
      psum_r += eqr * sgn;
      psum_i += eqi * sgn;
    }
    int32_t ar = dv_abs(psum_r), ai = dv_abs(psum_i);
    int32_t mag = ar > ai ? ar + ((3 * ai) >> 3) : ai + ((3 * ar) >> 3);
    int32_t cpe_r = 1024, cpe_i = 0;
    if (mag > 0) {
      while (mag > 0x7FFFF) psum_r >>= 1, psum_i >>= 1, mag >>= 1;
      cpe_r = (psum_r * 1024) / mag;
      cpe_i = -(psum_i * 1024) / mag;
    }
    /* 3-multiply Gauss CPE rotation constants (bit-exact, 2,112 fewer muls/packet) */
    int32_t cpe_a = cpe_r + cpe_i, cpe_s = cpe_i - cpe_r;
    /* Equalize 176 data subcarriers -> 352 QPSK bits */
    uint32_t k = k_sym;
    if (use_chase) {
#if DV_CHASE
      for (int d = 0; d < DV_N_DATA; d++) {
        const int32_t *y = f0 + dv_data_off[d];
        uint32_t h = hd[d];
        int32_t yr = y[0] >> h_sh, yi = y[1] >> h_sh, h_r = dv_i(h), h_i = dv_q(h);
        int32_t eqr = (yr * h_r + yi * h_i) >> 10;
        int32_t eqi = (yi * h_r - yr * h_i) >> 10;
        int32_t t = cpe_r * (eqr + eqi);
        int32_t xr = t - eqi * cpe_a;
        int32_t xi = t + eqr * cpe_s;
        if (xr < 0) cbits[k >> 5] |= 1u << (k & 31u);
        int32_t r = dv_abs(xr) >> 13;
        dv_crel[k] = (uint8_t)(r > 255 ? 255 : r);
        k += 2700u;
        if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
        if (xi < 0) cbits[k >> 5] |= 1u << (k & 31u);
        r = dv_abs(xi) >> 13;
        dv_crel[k] = (uint8_t)(r > 255 ? 255 : r);
        k += 2700u;
        if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
      }
#endif
    } else {
      for (int d = 0; d < DV_N_DATA; d++) {
        const int32_t *y = f0 + dv_data_off[d];
        uint32_t h = hd[d];
        int32_t yr = y[0] >> h_sh, yi = y[1] >> h_sh, h_r = dv_i(h), h_i = dv_q(h);
        int32_t eqr = (yr * h_r + yi * h_i) >> 10;
        int32_t eqi = (yi * h_r - yr * h_i) >> 10;
        int32_t t = cpe_r * (eqr + eqi);
        int32_t xr = t - eqi * cpe_a;
        int32_t xi = t + eqr * cpe_s;
        if (xr < 0) cbits[k >> 5] |= 1u << (k & 31u);
        k += 2700u;
        if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
        if (xi < 0) cbits[k >> 5] |= 1u << (k & 31u);
        k += 2700u;
        if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
      }
    }
    k_sym += 3745u;
    if (k_sym >= DV_CODED_BITS) k_sym -= DV_CODED_BITS;
  }

  DV_PROF_ADD(2, p_eq);
  DV_PROF_MARK(p_fec);
  /* 4. Golay (24,12) on 24 consecutive coded bits (LUT parity, Chase-2 soft rescue) -> 262 bytes,
     LSB first. A zero syndrome (the usual case) costs one parity lookup */
  int out = 0, nacc = 0;
  uint32_t acc = 0;
  for (int cw = 0; cw < DV_GOLAY_WORDS; cw++) {
    uint32_t b0 = (uint32_t)cw * 24u, wi = b0 >> 5, sh = b0 & 31u;
    uint32_t w24 = cbits[wi] >> sh;
    if (sh > 8u) w24 |= cbits[wi + 1] << (32u - sh);
    w24 &= 0xFFFFFFu;
    int dec = (int)(w24 & 0xFFFu);
    if ((w24 >> 12) != dv_golay_parity(w24 & 0xFFFu)) {
      dec = dv_golay_decode12(w24 & 0xFFFu, w24 >> 12);
#if DV_CHASE
      if (use_chase) {
        const uint8_t *rel24 = dv_crel + b0;
        if (dec < 0) {
          dec = dv_golay_chase2(w24, rel24);
          if (dec >= 0) rx->chase_ok++;
          else {
            rx->golay_bad++;
            dec = (int)(w24 & 0xFFFu);
          }
        } else {
          uint32_t diff = ((uint32_t)dec | (dv_golay_parity((uint32_t)dec) << 12)) ^ w24;
          if (dv_popcnt12(diff & 0xFFFu) + dv_popcnt12(diff >> 12) >= 3) {
            int cdec = dv_golay_chase2(w24, rel24);
            if (cdec >= 0 && cdec != dec) {
              dec = cdec;
              rx->chase_ok++;
            }
          }
        }
      } else
#endif
      if (dec < 0) {
        rx->golay_bad++;
        dec = (int)(w24 & 0xFFFu);
      }
    }
    acc |= (uint32_t)dec << nacc;
    nacc += 12;
    while (nacc >= 8 && out < DV_PKT_BYTES) {
      rx->pkt[out++] = (uint8_t)acc;
      acc >>= 8;
      nacc -= 8;
    }
  }

  /* 5. Validate magic, strip index, and CRC-16/CCITT */
  if (rx->pkt[0] != DV_MAGIC0 || rx->pkt[1] != DV_MAGIC1 || rx->pkt[2] >= DV_STRIPS) {
    DV_PROF_ADD(3, p_fec);
    return 0;
  }
  uint16_t got_crc = (uint16_t)(((uint32_t)rx->pkt[DV_PKT_BYTES - 2] << 8) | rx->pkt[DV_PKT_BYTES - 1]);
  int crc_bad = dv_crc16(rx->pkt, DV_PKT_BYTES - 2) != got_crc;
  DV_PROF_ADD(3, p_fec);
  if (crc_bad) return 0;
  rx->strip_y = rx->pkt[2];
  rx->frame_id = rx->pkt[3];
  rx->ok = 1;
  return 1;
}

/* Backwards-compatible full-window wrapper */
static inline int dv_demod_packet(const uint32_t *w, int nw, int t_search,
                                  int32_t *fft_buf, dv_fft512_fn fft512, dv_rx_t *rx) {
  return dv_demod_packet_ex(w, nw, t_search, 0, 0, fft_buf, fft512, rx);
}
#endif
