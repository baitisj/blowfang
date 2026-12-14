/* datv_core.h: Digital Fast-Scan Amateur TV (DATV-OFDM) demodulator + Extended Golay (24,12)
 * FEC + 4-color DXT1 RGB565 strip decoder for the UV-5R Mini (docs/uv5rmini-fstv-plan.md,
 * Section 10). Pure C, int32 only (zero int64_t: pi32_lint safe), no libc: built by both the
 * Mini RAM module (mod/datv.c, using the AC695N's 512-pt hardware JL_FFT at 0x102000) and the
 * host test (mod/host/datv_host.c, using the built-in 512-pt software FFT).
 *
 * Matches tools/pluto_datv.py bit-for-bit:
 *   - TX: 3.000 MS/s, N=256 IFFT, CP=32 -> 288 samples/sym (96.000 us), df = 11,718.75 Hz
 *   - RX: 6.000 MS/s tap (LO 1.500 MHz below carrier -> center at exact bin +128 of N=512 JL_FFT),
 *     CP=64 -> 576 tap words/sym (96.000 us), df = 11,718.75 Hz.
 *   - 192 active subcarriers (-96..-1, +1..+96): 16 comb pilots + 176 QPSK data subcarriers.
 *   - Packet: 14 symbols (STF + LTF + 12 data = 8,064 tap words = 1.344 ms) -> 4,224 coded bits
 *     -> 175 Golay (24,12) codewords -> 262 bytes (magic 0xD7 0xA5, strip_y 0..29, frame_id,
 *     32 x 8-byte DXT1 4x4 RGB565 blocks for one full-width 128x4 strip, CRC-16/CCITT).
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
static uint32_t dv_prof[4];
#define DV_PROF_MARK(v) uint32_t v = DV_PROF_NOW()
#define DV_PROF_ADD(k, v) (dv_prof[k] += (DV_PROF_NOW() - (v)) & DV_PROF_MASK)
#else
#define DV_PROF_MARK(v) (void)0
#define DV_PROF_ADD(k, v) (void)0
#endif

#ifndef DV_SMALL
#define DV_SMALL
#endif

#define DV_FS_RX 6000000
#define DV_IF_HZ 1500000
#define DV_N_RX 512
#define DV_LOG2_RX 9
#define DV_CP_RX 64
#define DV_SYM_RX (DV_N_RX + DV_CP_RX)       /* 576 tap words = 96.000 us */
#define DV_CENTER_BIN 128                    /* +1.500 MHz = fs/4 */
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
/* coded bit k goes to slot (k * DV_IL_MUL) mod 4,224: symbol = slot % 12, bit = slot / 12. A
   codeword's 24 bits then sit on 24 different subcarriers (8 bits apart) in all 12 symbols; the
   old map (bit = (k / 12) * 19 % 352) put each codeword on 2 subcarriers, so one subcarrier with a
   noisy channel estimate broke whole codewords (python reference at 10 dB: 18 of 32 CRC ok) */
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

/* ---- Pure int32 quarter-wave sine table (1024 steps/turn, Q15: +-32767) ---- */
static int16_t dv_sin_t[257];
static int8_t dv_ltf_pn[DV_N_ACTIVE];
static int8_t dv_pilot_pn[DV_N_PILOTS];
static int8_t dv_active_sc[DV_N_ACTIVE];     /* -96..-1, +1..+96 */
static uint8_t dv_is_pilot[DV_N_ACTIVE];     /* 1 if active index is a comb pilot */
static uint8_t dv_tables_ready;
static uint16_t dv_gp_lo[64], dv_gp_hi[64]; /* Golay parity of bits 0-5 and 6-11 (built by init) */
static uint32_t dv_rot[DV_N_RX];             /* per-packet CFO de-rotation: cos | sin << 16 (Q15) */
static int dv_kc_hint = 127;                 /* integer CFO of the last CRC-ok packet (127: none) */
static uint32_t dv_golay_parity(uint32_t x);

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
    dv_gp_lo[x] = (uint16_t)dv_golay_parity(x);
    dv_gp_hi[x] = (uint16_t)dv_golay_parity(x << 6);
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
  /* Scale inputs down to <= 2^19 so (num << 12) stays within signed int32 */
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

DV_SMALL static void dv_fft512_sw(int32_t *x) {
  if (!dv_tables_ready) dv_init_tables();
  for (uint16_t i = 0; i < DV_N_RX; i++) {
    uint16_t j = 0, v = i;
    for (int b = 0; b < DV_LOG2_RX; b++) j = (uint16_t)((j << 1) | (v & 1u)), v >>= 1;
    if (j > i) {
      int32_t t0 = x[2 * i], t1 = x[2 * i + 1];
      x[2 * i] = x[2 * j], x[2 * i + 1] = x[2 * j + 1];
      x[2 * j] = t0, x[2 * j + 1] = t1;
    }
  }
  for (int len = 2; len <= DV_N_RX; len <<= 1) {
    int half = len >> 1;
    uint32_t step = 1024u / (uint32_t)len;
    for (int k = 0; k < half; k++) {
      int32_t wr = dv_cos1024(step * (uint32_t)k), wi = -dv_sin1024(step * (uint32_t)k);
      for (int s = 0; s < DV_N_RX; s += len) {
        int32_t *a = x + 2 * (s + k), *b = x + 2 * (s + k + half);
        int32_t tr = dv_mulq15(b[0], wr) - dv_mulq15(b[1], wi);
        int32_t ti = dv_mulq15(b[0], wi) + dv_mulq15(b[1], wr);
        b[0] = a[0] - tr, b[1] = a[1] - ti;
        a[0] += tr, a[1] += ti;
      }
    }
  }
}

/* ---- CRC-16/CCITT (poly 0x1021, init 0xFFFF) ---- */
static const uint16_t dv_crc_nib[16] = {
    0x0000u,
    0x1021u,
    0x2042u,
    0x3063u,
    0x4084u,
    0x50A5u,
    0x60C6u,
    0x70E7u,
    0x8108u,
    0x9129u,
    0xA14Au,
    0xB16Bu,
    0xC18Cu,
    0xD1ADu,
    0xE1CEu,
    0xF1EFu,
};

/* A nibble at a time (16-entry table: 2 steps a byte instead of 8) */
static uint16_t dv_crc16(const uint8_t *data, int len) {
  uint32_t crc = 0xFFFFu;
  for (int i = 0; i < len; i++) {
    uint32_t d = data[i];
    crc = ((crc << 4) & 0xFFFFu) ^ dv_crc_nib[(crc >> 12) ^ (d >> 4)];
    crc = ((crc << 4) & 0xFFFFu) ^ dv_crc_nib[(crc >> 12) ^ (d & 15u)];
  }
  return (uint16_t)crc;
}

/* ---- Extended Golay (24, 12) exact 3-bit error-correcting decoder (d_min = 8) ---- */
static const uint16_t dv_golay_B[12] = {
    0xDC5u, 0xEE2u, 0xB71u, 0xDB8u, 0xADCu, 0x96Eu,
    0x8B7u, 0xC5Bu, 0xE2Du, 0xF16u, 0xB8Bu, 0x7FFu,
};

static uint32_t dv_golay_parity(uint32_t x) {
  uint32_t p = 0;
  for (int i = 0; i < 12; i++)
    if (x & (1u << i)) p ^= dv_golay_B[i];
  return p;
}

static inline int dv_popcnt12(uint32_t x) {
  x &= 0xFFFu;
  x = (x & 0x555u) + ((x >> 1) & 0x555u);
  x = (x & 0x333u) + ((x >> 2) & 0x333u);
  x = (x & 0x0F0Fu) + ((x >> 4) & 0x0F0Fu);
  return (int)((x + (x >> 8)) & 0xFu);
}

/* Parity by two 64-entry tables (dv_init_tables) */
static inline uint32_t dv_golay_par_t(uint32_t x) { return (uint32_t)(dv_gp_lo[x & 63u] ^ dv_gp_hi[(x >> 6) & 63u]); }

/* Returns corrected 12-bit data word, or -1 if >= 4 bit errors detected */
static int dv_golay_decode12(uint32_t d, uint32_t p) {
  if (!dv_tables_ready) dv_init_tables();
  uint32_t s = p ^ dv_golay_par_t(d);
  if (!s) return (int)d;
  if (dv_popcnt12(s) <= 3) return (int)d;
  for (int i = 0; i < 12; i++)
    if (dv_popcnt12(s ^ dv_golay_B[i]) <= 2) return (int)(d ^ (1u << i));
  uint32_t sb = dv_golay_par_t(s);
  if (dv_popcnt12(sb) <= 3) return (int)(d ^ sb);
  for (int i = 0; i < 12; i++)
    if (dv_popcnt12(sb ^ dv_golay_B[i]) <= 2) return (int)(d ^ sb ^ dv_golay_B[i]);
  return -1;
}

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
    uint16_t c2 = (uint16_t)((((2u * r0 + r1 + 1u) / 3u) << 11) |
                             (((2u * g0 + g1 + 1u) / 3u) << 5) |
                             ((2u * b0 + b1 + 1u) / 3u));
    uint16_t c3 = (uint16_t)((((r0 + 2u * r1 + 1u) / 3u) << 11) |
                             (((g0 + 2u * g1 + 1u) / 3u) << 5) |
                             ((b0 + 2u * b1 + 1u) / 3u));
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

/* ---- OFDM Packet Demodulator State & Scratch ---- */
typedef struct {
  int ok;                                /* 1: valid packet decoded (magic + CRC-16 ok) */
  int stf_found;                         /* 1: Schmidl-Cox STF preamble triggered */
  int stf_pos;                           /* forward-time tap index of STF plateau midpoint */
  int stf_m100;                          /* peak Schmidl-Cox metric x100 (0..100) */
  int k_cfo;                             /* integer CFO in FFT bins (-6..+6) */
  int32_t dph_frac;                      /* fractional CFO per tap sample (2^25 per turn) */
  int32_t cfo_hz;                        /* total estimated CFO in Hz */
  int golay_bad;                         /* uncorrectable Golay (24,12) codewords */
  uint8_t strip_y;                       /* 0..29 (LCD row = 4 * strip_y) */
  uint8_t frame_id;                      /* 0..255 */
  uint8_t pkt[DV_PKT_BYTES];             /* decoded 262-byte packet */
} dv_rx_t;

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
  /* Return 1024 * |P|^2 / R^2 (clamped to 1024), avoiding overflow by dividing den if needed */
  if (den < 1u) return 0;
  if (num >= den) return 1024;
  uint32_t d6 = den >> 6;
  return (int32_t)(d6 ? ((num >> 6) * 1024u) / d6 : (num * 1024u) / den);
}

/* Search forward-time tap window [t_start .. t_limit] for Schmidl-Cox STF preamble (L = 256 tap
   samples = 64 decimated-by-4 bb4 samples). Returns 1 if found with M >= 0.25. */
__attribute__((noinline)) static int dv_find_stf(const uint32_t *w, int nw, int t_start, int t_limit,
                                                 int *stf_pos, int32_t *dph_frac, int *m100) {
  const uint32_t *wp = w + nw - 1;
  int m0 = (t_start < 0 ? 0 : t_start) >> 2;
  int m_end = t_limit >> 2;
  if (m_end + 128 > (nw >> 2)) m_end = (nw >> 2) - 128;
  if (m_end <= m0) return 0;
  /* Circular ring of 128 decimated-by-4 baseband samples (1 KB on stack) */
  int16_t br[128], bi[128];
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
  for (int m = m0 + 1; m < m_end; m++) {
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
    /* The exact metric (shifts + a divide) only where |P| >= 0.4375 R: |P| ~ max + 3/8 min is at
       least 0.97 |P|, so every M >= 0.25 is still measured exactly (|P| <= 2^27, no overflow) */
    int32_t ar = dv_abs(pr), ai = dv_abs(pi);
    int32_t mag = ar > ai ? ar + ((3 * ai) >> 3) : ai + ((3 * ar) >> 3);
    if (2 * mag >= rr - (rr >> 3)) {
      int q = dv_metric_q10(pr, pi, rr);
      if (q > best_q) best_q = q, best_m = m, best_pr = pr, best_pi = pi;
    } else if (best_q >= 512 && m > best_m + 40) {
      break;                             /* a strong STF's plateau (17 samples) is long gone */
    }
  }
  *m100 = (best_q * 100) >> 10;
  if (best_q < 256) return 0;            /* < 0.25: no STF preamble */
  /* Plateau midpoint refinement around best_m (+-16 bb4 samples = +-64 tap samples) */
  int lo = best_m - 16, hi = best_m + 16;
  if (lo < m0) lo = m0;
  if (hi >= m_end) hi = m_end - 1;
  int thr = (best_q * 4) / 5;
  int sum_m = 0, cnt_m = 0;
  int32_t sum_pr = 0, sum_pi = 0;
  /* The window sums slide one bb4 sample a step (exact: integers, bb4 clamped to +-1024): the
     plateau needs bb4 at lo .. hi + 127 once, not 128 of them for each of its 33 positions */
  int16_t pr4[33 + 128], pi4[33 + 128];
  for (int j = 0; j < hi - lo + 128; j++) {
    int32_t u, v;
    dv_bb4(wp - ((lo + j) << 2), &u, &v);
    pr4[j] = (int16_t)u;
    pi4[j] = (int16_t)v;
  }
  int32_t r2 = 0, p2r = 0, p2i = 0;
  for (int j = 0; j < 64; j++) {
    int32_t a0 = pr4[j], b0 = pi4[j], a1 = pr4[j + 64], b1 = pi4[j + 64];
    p2r += a0 * a1 + b0 * b1;
    p2i += a0 * b1 - b0 * a1;
    r2 += (a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
  }
  for (int m = lo; m <= hi; m++) {
    if (m > lo) {
      int k = m - lo - 1;
      int32_t a0 = pr4[k], b0 = pi4[k], a1 = pr4[k + 64], b1 = pi4[k + 64];
      p2r -= a0 * a1 + b0 * b1;
      p2i -= a0 * b1 - b0 * a1;
      r2 -= (a0 * a0 + b0 * b0 + a1 * a1 + b1 * b1) >> 1;
      int32_t u = pr4[k + 128], v = pi4[k + 128];
      p2r += a1 * u + b1 * v;
      p2i += a1 * v - b1 * u;
      r2 += (a1 * a1 + b1 * b1 + u * u + v * v) >> 1;
    }
    if (dv_metric_q10(p2r, p2i, r2) >= thr) {
      sum_m += m;
      cnt_m++;
      sum_pr += p2r >> 6;
      sum_pi += p2i >> 6;
    }
  }
  int mid_m = cnt_m ? (sum_m + cnt_m / 2) / cnt_m : best_m;
  int32_t ang = dv_atan2(cnt_m ? sum_pi : best_pi, cnt_m ? sum_pr : best_pr);
  *stf_pos = mid_m << 2;
  *dph_frac = ang * 16;                  /* 2^25 per turn: +-4096 -> +-65536 = +-1.0 FFT bin */
  return 1;
}

/* De-rotation table for one packet: exp(j * n * dph_frac), n = 0..511 (2^25 per turn). Every
   symbol uses it from phase 0: the phase each symbol really starts at is common to all its
   subcarriers, and the LTF's channel estimate + each data symbol's pilot CPE take it out */
static void dv_rot_table(int32_t dph_frac) {
  uint32_t ph = 0, step = (uint32_t)dph_frac;
  for (int n = 0; n < DV_N_RX; n++, ph += step) {
    uint32_t ia = (ph >> 15) & 1023u;    /* 2^25/turn -> 1024/turn */
    dv_rot[n] = (uint32_t)(uint16_t)dv_cos1024(ia) | ((uint32_t)(uint16_t)dv_sin1024(ia) << 16);
  }
}

/* Load 512 forward-time tap samples at t0, de-rotate by dv_rot[], and run 512-pt FFT */
static void dv_sym_fft(const uint32_t *wp, int t0, int32_t *fft_buf, dv_fft512_fn fft512) {
  const uint32_t *q = wp - t0;
  for (int n = 0; n < DV_N_RX; n++) {
    uint32_t wv = q[-n], r = dv_rot[n];
    int32_t i = dv_i(wv), j = -dv_q(wv); /* forward time: Q negated from backwards tap */
    int32_t co = dv_i(r), sn = dv_q(r);
    fft_buf[2 * n] = (i * co + j * sn) >> 15;
    fft_buf[2 * n + 1] = (j * co - i * sn) >> 15;
  }
  fft512(fft_buf);
}

/* LTF timing correlation at integer CFO kc: sum of v[i] conj(v[i-1]) over adjacent active bins
   (PN removed), and the bins' energy on the same scale */
static void dv_ltf_corr(const int32_t *fft_buf, int kc, int h_sh, int32_t *c_r, int32_t *c_i, int32_t *e) {
  const int32_t *f = fft_buf + 2 * (DV_CENTER_BIN + kc);   /* bins 26..230: no wrap */
  int32_t cr = 0, ci = 0, en = 0, pr = 0, pi = 0;
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int sc = dv_active_sc[i];
    int32_t sgn = dv_ltf_pn[i];
    int32_t vr = (f[2 * sc] * sgn) >> h_sh;
    int32_t vi = (f[2 * sc + 1] * sgn) >> h_sh;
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

/* Demodulate one complete DATV-OFDM packet from backwards tap burst w[0..nw-1] starting search
   at forward-time index t_search. fft_buf must be 1,024 aligned int32_t words (4 KB, for JL_FFT).
   Returns 1 if a CRC-valid packet was decoded (result in *rx). */
__attribute__((noinline)) static int dv_demod_packet(const uint32_t *w, int nw, int t_search,
                                                     int32_t *fft_buf, dv_fft512_fn fft512, dv_rx_t *rx) {
  if (!dv_tables_ready) dv_init_tables();
  rx->ok = 0;
  rx->stf_found = 0;
  rx->golay_bad = 0;
  int t_limit = nw - DV_PKT_WORDS + DV_CP_RX;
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
  /* 1. LTF 512-pt FFT + integer CFO search (-6..+6 bins = +-70 kHz) */
  DV_PROF_MARK(p_f0);
  dv_rot_table(rx->dph_frac);
  dv_sym_fft(wp, t_ltf, fft_buf, fft512);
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

  /* The offset barely moves between packets: try the last good kc +-1 first, and search all 13
     only when none of those correlates at a quarter of the LTF's energy (a wrong kc gives ~7%) */
  int best_kc = 0;
  int32_t best_score = -1, best_cr = 1, best_ci = 0, en = 0;
  int kc_lo = -6, kc_hi = 6;
  if (dv_kc_hint >= -6 && dv_kc_hint <= 6) {
    kc_lo = dv_kc_hint > -6 ? dv_kc_hint - 1 : -6;
    kc_hi = dv_kc_hint < 6 ? dv_kc_hint + 1 : 6;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int kc = kc_lo; kc <= kc_hi; kc++) {
      int32_t cr, ci, e;
      dv_ltf_corr(fft_buf, kc, h_sh, &cr, &ci, &e);
      int32_t sc = dv_mag_approx(cr, ci);
      if (sc > best_score) best_score = sc, best_kc = kc, best_cr = cr, best_ci = ci, en = e;
    }
    if (kc_lo == -6 && kc_hi == 6) break;
    if (best_score >= (en >> 2)) break;
    kc_lo = -6, kc_hi = 6;               /* hint failed: full search (repeats 3 kc, rarely) */
  }
  rx->k_cfo = best_kc;
  /* Total CFO in Hz: frac = dph_frac * 6e6 / 2^25 ~= dph_frac * 11719 / 65536 */
  rx->cfo_hz = ((rx->dph_frac >> 4) * 11719) / 4096 + best_kc * 11719;

  /* 2. Complex channel estimate H[192], de-ramped by timing slope (best_cr, best_ci), smoothed
     over 5 adjacent bins (5x less LTF noise = +2.2 dB SNR), then re-ramped (+-2048 int16) */
  const int32_t *f = fft_buf + 2 * (DV_CENTER_BIN + best_kc);   /* bin of sc 0; no wrap */
  int16_t hr[DV_N_ACTIVE], hi[DV_N_ACTIVE];
  int16_t fr_h[DV_N_ACTIVE], fi_h[DV_N_ACTIVE];
  int32_t slope = dv_atan2(best_ci, best_cr); /* per-bin timing phase step, 8192 = 2*pi */
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int sc = dv_active_sc[i];
    int32_t sgn = dv_ltf_pn[i];
    int32_t vr = (f[2 * sc] * sgn) >> h_sh;
    int32_t vi = (f[2 * sc + 1] * sgn) >> h_sh;
    /* De-ramp by exp(-j * slope * sc): angle in 1024/turn = (slope * sc) >> 3 */
    uint32_t a = (uint32_t)((slope * (int32_t)sc) >> 3) & 1023u;
    int32_t co = dv_cos1024(a), sn = dv_sin1024(a);
    fr_h[i] = (int16_t)((vr * co + vi * sn) >> 15);
    fi_h[i] = (int16_t)((vi * co - vr * sn) >> 15);
  }
  for (int i = 0; i < DV_N_ACTIVE; i++) {
    int j0 = i - 2 < 0 ? 0 : i - 2, j1 = i + 2 >= DV_N_ACTIVE ? DV_N_ACTIVE - 1 : i + 2;
    int32_t sr = 0, si = 0, cnt = j1 - j0 + 1;
    for (int j = j0; j <= j1; j++) sr += fr_h[j], si += fi_h[j];
    sr /= cnt;
    si /= cnt;
    /* Re-ramp by exp(+j * slope * sc) */
    uint32_t a = (uint32_t)((slope * (int32_t)dv_active_sc[i]) >> 3) & 1023u;
    int32_t co = dv_cos1024(a), sn = dv_sin1024(a);
    hr[i] = (int16_t)((sr * co - si * sn) >> 15);
    hi[i] = (int16_t)((sr * sn + si * co) >> 15);
  }

  /* 3. Demodulate 12 QPSK data symbols using JL_FFT + 16-pilot CPE tracking. Hard bits go
     straight to their place in the coded (Golay) bit stream: bit p of symbol s sits in slot
     12 p + s, which coded bit k = slot * 97^-1 mod 4,224 (97^-1 = 3,745) was sent in, so k starts
     at s * 3,745 and steps 12 * 3,745 mod 4,224 = 2,700 a bit */
  uint32_t cbits[(DV_CODED_BITS + 31) / 32];
  for (int i = 0; i < (DV_CODED_BITS + 31) / 32; i++) cbits[i] = 0;
  uint32_t k_sym = 0;
  for (int s = 0; s < DV_N_DATA_SYMS; s++) {
    int t_sym = t_ltf + (1 + s) * DV_SYM_RX;
    DV_PROF_MARK(p_f1);
    dv_sym_fft(wp, t_sym, fft_buf, fft512);
    DV_PROF_ADD(1, p_f1);
#ifdef DV_PROF_NOW
    p_eq += (DV_PROF_NOW() - p_f1) & DV_PROF_MASK;       /* the FFT's time is not equalizer time */
#endif
    /* Common phase error from 16 comb pilots */
    int32_t psum_r = 0, psum_i = 0;
    int pidx = 0;
    for (int i = 0; i < DV_N_ACTIVE; i++) {
      if (!dv_is_pilot[i]) continue;
      int sc = dv_active_sc[i];
      int32_t yr = f[2 * sc] >> h_sh, yi = f[2 * sc + 1] >> h_sh;
      int32_t eqr = (yr * hr[i] + yi * hi[i]) >> 10;
      int32_t eqi = (yi * hr[i] - yr * hi[i]) >> 10;
      int32_t sgn = dv_pilot_pn[pidx++];
      psum_r += eqr * sgn;
      psum_i += eqi * sgn;
    }
    int32_t mag = dv_mag_approx(psum_r, psum_i);
    int32_t cpe_r = 1024, cpe_i = 0;
    if (mag > 0) {
      while (mag > 0x7FFFF) psum_r >>= 1, psum_i >>= 1, mag >>= 1;
      cpe_r = (psum_r * 1024) / mag;
      cpe_i = -(psum_i * 1024) / mag;     /* conjugate of pilot phase */
    }
    /* Equalize 176 data subcarriers -> 352 QPSK bits */
    uint32_t k = k_sym;
    for (int i = 0; i < DV_N_ACTIVE; i++) {
      if (dv_is_pilot[i]) continue;
      int sc = dv_active_sc[i];
      int32_t yr = f[2 * sc] >> h_sh, yi = f[2 * sc + 1] >> h_sh;
      int32_t eqr = (yr * hr[i] + yi * hi[i]) >> 10;
      int32_t eqi = (yi * hr[i] - yr * hi[i]) >> 10;
      int32_t xr = eqr * cpe_r - eqi * cpe_i;
      int32_t xi = eqr * cpe_i + eqi * cpe_r;
      if (xr < 0) cbits[k >> 5] |= 1u << (k & 31u);
      k += 2700u;
      if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
      if (xi < 0) cbits[k >> 5] |= 1u << (k & 31u);
      k += 2700u;
      if (k >= DV_CODED_BITS) k -= DV_CODED_BITS;
    }
    k_sym += 3745u;
    if (k_sym >= DV_CODED_BITS) k_sym -= DV_CODED_BITS;
  }

  DV_PROF_ADD(2, p_eq);
  /* 4. Extended Golay (24,12) decode of 24 consecutive coded bits -> 262 bytes, LSB first */
  DV_PROF_MARK(p_fec);
  int out = 0, nacc = 0;
  uint32_t acc = 0;
  for (int cw = 0; cw < DV_GOLAY_WORDS; cw++) {
    uint32_t b0 = (uint32_t)cw * 24u, wi = b0 >> 5, sh = b0 & 31u;
    uint32_t w24 = cbits[wi] >> sh;
    if (sh > 8u) w24 |= cbits[wi + 1] << (32u - sh);
    w24 &= 0xFFFFFFu;
    int dec = dv_golay_decode12(w24 & 0xFFFu, w24 >> 12);
    if (dec < 0) {
      rx->golay_bad++;
      dec = (int)(w24 & 0xFFFu);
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
    dv_kc_hint = 127;
    return 0;
  }
  uint16_t got_crc = (uint16_t)(((uint32_t)rx->pkt[DV_PKT_BYTES - 2] << 8) | rx->pkt[DV_PKT_BYTES - 1]);
  int crc_bad = dv_crc16(rx->pkt, DV_PKT_BYTES - 2) != got_crc;
  DV_PROF_ADD(3, p_fec);
  dv_kc_hint = crc_bad ? 127 : best_kc;
  if (crc_bad) return 0;
  rx->strip_y = rx->pkt[2];
  rx->frame_id = rx->pkt[3];
  rx->ok = 1;
  return 1;
}
#endif
