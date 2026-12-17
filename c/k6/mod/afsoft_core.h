/* afsoft_core.h: Bell 202 AFSK (1200 baud, AX.25 frames) decoded in software from the FM
 * receiver's audio, for the K6's PA11 converter (pa11adc.h, about 7.4 to 8 kHz) or any other
 * integer sample stream. The chip's own FSK receiver (afskrx.h, aprsclk.c FSK_PLAIN) slices the
 * discriminator's sign at 4800 a second: it hears nothing once the carrier sits more than about
 * 300 Hz off (the tones' DC moves under its fixed threshold), and it gives no soft bits. This one
 * works on the audio after its coupling capacitor, so a carrier offset is only DC and gone, and
 * every bit carries a confidence:
 *
 *   two tone correlators (1200 and 2200 Hz, I and Q over a window of 1.25 bits), their sizes each
 *   scaled between the tone's own peak and valley (the twist of de-emphasis and of the senders
 *   gone), the difference is the soft bit;
 *   a digital PLL on that difference's sign changes (the bit's middle half a bit after a change);
 *   NRZI, the flags, the zero bits taken out after five ones, the FCS;
 *   a frame whose FCS fails is tried again with its weakest line bits flipped (one, then two of
 *   AFS_WEAK), before it is let go.
 *
 *   afs_init(s, fs)     all zero, the rate (Hz, measured: the caller may say it again later)
 *   afs_set_fs(s, fs)   a new rate: the oscillators' and the PLL's steps (phases kept)
 *   afs_push(s, x)      one sample (about +-2047): 1 when s->fr holds a frame with a good FCS
 *                       (s->len bytes, the FCS included; s->fix line bits flipped to get it)
 *
 * The flips cost tens of thousands of cycles at a frame's end (s->work says how many decodes):
 * the caller may count that time as silence. No division in the sample path (the Cortex-M0 has
 * none): afs_set_fs divides by shifting.
 * SPDX-License-Identifier: MIT */
#ifndef AFSOFT_CORE_H
#define AFSOFT_CORE_H
#include <stdint.h>

#ifndef AFS_MAXF
#define AFS_MAXF 120                  /* the longest frame kept, its FCS included */
#endif
#define AFS_MINF 18                   /* two addresses, control, PID, FCS: the shortest AX.25 UI */
#define AFS_MAXB (AFS_MAXF * 8 * 6 / 5 + 16)  /* line bits a frame may take, stuffing included */
#define AFS_LMAX 12                   /* the window's samples at most: fs up to about 11 kHz */
#ifndef AFS_WIN16
#define AFS_WIN16 20u                 /* the window: 1.25 bits (1.04 ms, near 1 / (2200 - 1200)),
                                         * in white noise some dB better than one bit's (tests) */
#endif
#define AFS_WEAK 8                    /* the weakest line bits a failed frame tries flipping */
#ifndef AFS_QFLIP
#define AFS_QFLIP 100                 /* and only when its bits' mean confidence is this (0..255):
                                         noise between two chance flags reads about 64, frames on
                                         the bench to their edge about 150 (afsw1, 12-17) */
#endif
#define AFS_ATT 1                     /* the sizes' peak and valley: a step toward a new extreme */
#define AFS_REL 10                    /* and back, a sample (2^-10: about 0.14 s at 7.4 kHz) */
#define AFS_NORM_EVERY 16u            /* samples between the scales' reciprocals */

typedef struct {
  /* the correlators */
  uint32_t ph_m, ph_s, inc_m, inc_s;
  int32_t rm_i[AFS_LMAX], rm_q[AFS_LMAX], rs_i[AFS_LMAX], rs_q[AFS_LMAX];
  int32_t sm_i, sm_q, ss_i, ss_q;
  uint32_t ri, L;
  /* the sizes' peaks and valleys (x 64) and their spans' reciprocals */
  int32_t pk_m, vl_m, pk_s, vl_s, k_m, k_s;
  uint32_t n;
  /* the PLL */
  int32_t pll, step, dprev;
  uint32_t trans;                     /* the last 16 changes: near the PLL's zero (1) or not */
  /* the line */
  uint8_t rprev, ones, inframe;
  uint32_t sr;                        /* data bits, the latest in bit 7 */
  uint8_t raw[(AFS_MAXB + 7) / 8];    /* line bits from the flag's last on, and how sure each is */
  uint8_t q[AFS_MAXB];
  uint32_t nb;
  /* the result */
  uint8_t fr[AFS_MAXF];
  int len, fix, work;
  uint32_t ok, fixed, bad, flags;
  int32_t qmean;                      /* the last good frame's mean bit confidence, 0..255 */
} afs_t;

static uint32_t afs_udiv(uint32_t n, uint32_t d) {
  uint32_t q = 0, r = 0;
  int i;
  if (!d) return 0xFFFFFFFFu;
  for (i = 31; i >= 0; i--) {
    r = (r << 1) | ((n >> i) & 1u);
    if (r >= d) {
      r -= d;
      q |= 1u << i;
    }
  }
  return q;
}

/* a cycle in 64 steps, x 127 */
static const int8_t AFS_SIN[64] = {
    0,
    12,
    25,
    37,
    49,
    60,
    71,
    81,
    90,
    98,
    106,
    112,
    117,
    122,
    125,
    126,
    127,
    126,
    125,
    122,
    117,
    112,
    106,
    98,
    90,
    81,
    71,
    60,
    49,
    37,
    25,
    12,
    0,
    -12,
    -25,
    -37,
    -49,
    -60,
    -71,
    -81,
    -90,
    -98,
    -106,
    -112,
    -117,
    -122,
    -125,
    -126,
    -127,
    -126,
    -125,
    -122,
    -117,
    -112,
    -106,
    -98,
    -90,
    -81,
    -71,
    -60,
    -49,
    -37,
    -25,
    -12,
};

static void afs_set_fs(afs_t *s, uint32_t fs) {
  uint32_t L;
  if (fs < 4800u) fs = 4800u;
  s->inc_m = afs_udiv(1200u << 20, fs) << 12;   /* 2^32 x tone / fs, to 1 part in 150,000 */
  s->inc_s = afs_udiv(2200u << 20, fs) << 12;
  s->step = (int32_t)s->inc_m;                  /* the PLL turns once a bit */
  L = afs_udiv(fs * AFS_WIN16 + 9600u, 1200u * 16u);
  if (L > AFS_LMAX) L = AFS_LMAX;
  if (L < 3) L = 3;
  if (L != s->L) {                              /* a new window: the sums start again */
    uint32_t i;
    for (i = 0; i < AFS_LMAX; i++) s->rm_i[i] = s->rm_q[i] = s->rs_i[i] = s->rs_q[i] = 0;
    s->sm_i = s->sm_q = s->ss_i = s->ss_q = 0;
    s->ri = 0;
    s->L = L;
  }
}

static void afs_init(afs_t *s, uint32_t fs) {
  uint32_t k;
  uint8_t *b = (uint8_t *)s;
  for (k = 0; k < sizeof(afs_t); k++) b[k] = 0;
  afs_set_fs(s, fs);
}

static int32_t afs_mag(int32_t i, int32_t q) {   /* |i + jq| to about 4%: the larger + 3/8 the smaller */
  if (i < 0) i = -i;
  if (q < 0) q = -q;
  return i > q ? i + ((3 * q) >> 3) : q + ((3 * i) >> 3);
}

/* the line bits raw[0 .. n-1] (raw[0]: the opening flag's last, NRZI's start) -> the frame in
   s->fr: its length if the FCS is good, 0 if not, -1 if it cannot be a frame */
static int afs_frame(afs_t *s, uint32_t n) {
  uint32_t i, ones = 0, nbit = 0, c = 0xFFFFu;
  uint8_t prev = s->raw[0] & 1u, byte = 0;
  for (i = 1; i < n; i++) {
    uint8_t r = (s->raw[i >> 3] >> (i & 7u)) & 1u, d = r == prev;
    prev = r;
    if (ones == 5) {                            /* a zero after five ones was stuffed: drop it */
      ones = 0;
      if (d) return -1;                         /* six ones: no frame */
      continue;
    }
    ones = d ? ones + 1 : 0;
    byte = (uint8_t)((byte >> 1) | (d << 7));
    if ((++nbit & 7u) == 0) {
      uint32_t k = (nbit >> 3) - 1;
      if (k >= AFS_MAXF) return -1;
      s->fr[k] = byte;
    }
  }
  if (nbit & 7u || (nbit >> 3) < AFS_MINF) return -1;
  n = nbit >> 3;
  for (i = 0; i < n; i++) {                     /* CRC-16/X.25 over all but the FCS, then compared */
    uint32_t j;
    if (i == n - 2) break;
    c ^= s->fr[i];
    for (j = 0; j < 8; j++) c = c & 1u ? (c >> 1) ^ 0x8408u : c >> 1;
  }
  c ^= 0xFFFFu;
  return (s->fr[n - 2] == (c & 0xFFu) && s->fr[n - 1] == (c >> 8)) ? (int)n : 0;
}

/* a frame that can be AX.25: addresses of capitals, digits and spaces (shifted), their last byte
   marked, at most two digipeaters; strict (a frame mended by flips): a UI frame with no layer 3
   (control 03, PID F0), as APRS and PigAlarm send. The FCS alone lets a chance 1 in 65,536
   through, and the flips try 37 of them a frame */
static int afs_ax25(const uint8_t *f, int n, int strict) {
  int i, a;
  for (a = 0; a < 4; a++) {
    for (i = 0; i < 6; i++) {
      uint8_t c = f[7 * a + i];
      if (c & 1u) return 0;
      c >>= 1;
      if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ')) return 0;
    }
    if (f[7 * a + 6] & 1u) break;
    if (7 * (a + 2) + 2 > n - 2) return 0;
  }
  if (a == 0 || a == 4) return 0;
  i = 7 * (a + 1);
  return !strict || (f[i] == 0x03 && f[i + 1] == 0xF0);
}

static void afs_flip(afs_t *s, uint32_t i) { s->raw[i >> 3] ^= (uint8_t)(1u << (i & 7u)); }

/* a closing flag after n line bits (its own 8 among them): the frame, its FCS, and the flips */
static int afs_close(afs_t *s, uint32_t n) {
  uint32_t m = n - 8, i, j, w[AFS_WEAK], nw = 0, sum = 0;
  int r;
  s->work = 1;
  s->fix = 0;
  if (m < 1 + AFS_MINF * 8) return 0;
  for (i = 1; i < m; i++) sum += s->q[i];
  s->qmean = (int32_t)afs_udiv(sum, m - 1);
  r = afs_frame(s, m);
  if (r > 0 && !afs_ax25(s->fr, r, 0)) r = 0;
  if (r <= 0 && s->qmean >= AFS_QFLIP) {
    /* the AFS_WEAK least sure line bits (not raw[0], which is the flag's) */
    for (i = 1; i < m; i++) {
      uint32_t k = nw < AFS_WEAK ? nw++ : AFS_WEAK - 1;
      if (k == AFS_WEAK - 1 && nw == AFS_WEAK && s->q[i] >= s->q[w[k]]) continue;
      while (k > 0 && s->q[w[k - 1]] > s->q[i]) {
        w[k] = w[k - 1];
        k--;
      }
      w[k] = i;
    }
    for (i = 0; i < nw && r <= 0; i++) {
      afs_flip(s, w[i]);
      s->work++;
      r = afs_frame(s, m);
      if (r > 0 && afs_ax25(s->fr, r, 1)) s->fix = 1;
      else afs_flip(s, w[i]), r = 0;
    }
    for (i = 0; i < nw && r <= 0; i++)
      for (j = i + 1; j < nw && r <= 0; j++) {
        afs_flip(s, w[i]);
        afs_flip(s, w[j]);
        s->work++;
        r = afs_frame(s, m);
        if (r > 0 && afs_ax25(s->fr, r, 1)) s->fix = 2;
        else afs_flip(s, w[i]), afs_flip(s, w[j]), r = 0;
      }
  }
  if (r <= 0) {
    s->bad++;
    return 0;
  }
  s->len = r;
  s->ok++;
  if (s->fix) s->fixed++;
  return 1;
}

/* one line bit: r (1 mark) and how sure (0..255) */
static int afs_bit(afs_t *s, uint8_t r, uint8_t q) {
  uint8_t d = r == s->rprev;
  int got = 0;
  s->rprev = r;
  s->sr = (s->sr >> 1) | ((uint32_t)d << 7);
  if (s->inframe) {
    if (s->nb < AFS_MAXB) {
      if (r) s->raw[s->nb >> 3] |= (uint8_t)(1u << (s->nb & 7u));
      else s->raw[s->nb >> 3] &= (uint8_t)~(1u << (s->nb & 7u));
      s->q[s->nb] = q;
      s->nb++;
    } else {
      s->inframe = 0;                           /* too long for a frame of ours */
    }
  }
  if (d) {
    if (++s->ones >= 7) s->inframe = 0;         /* seven ones: an abort, or no signal */
  } else {
    s->ones = 0;
  }
  if ((s->sr & 0xFFu) == 0x7Eu) {               /* a flag */
    s->flags++;
    if (s->inframe && s->nb > 8u + 1u) got = afs_close(s, s->nb);
    s->inframe = 1;                             /* the next frame starts from this flag's last bit */
    s->raw[0] = r;
    s->q[0] = 255;
    s->nb = 1;
  }
  return got;
}

static int afs_push(afs_t *s, int32_t x) {
  int32_t a_m, a_s, d, c, sn;
  uint32_t ri = s->ri;
  int got = 0, prev;
  s->work = 0;
  /* the correlators: x by each tone's cos and sin, summed over the last L samples */
  c = AFS_SIN[((s->ph_m >> 26) + 16u) & 63u];
  sn = AFS_SIN[s->ph_m >> 26];
  s->sm_i += x * c - s->rm_i[ri];
  s->sm_q += x * sn - s->rm_q[ri];
  s->rm_i[ri] = x * c;
  s->rm_q[ri] = x * sn;
  c = AFS_SIN[((s->ph_s >> 26) + 16u) & 63u];
  sn = AFS_SIN[s->ph_s >> 26];
  s->ss_i += x * c - s->rs_i[ri];
  s->ss_q += x * sn - s->rs_q[ri];
  s->rs_i[ri] = x * c;
  s->rs_q[ri] = x * sn;
  s->ri = ri + 1 >= s->L ? 0 : ri + 1;
  s->ph_m += s->inc_m;
  s->ph_s += s->inc_s;
  /* the sizes (x 2^-6), each between its own valley and peak */
  a_m = afs_mag(s->sm_i, s->sm_q) >> 6;
  a_s = afs_mag(s->ss_i, s->ss_q) >> 6;
  if (s->n == 0) s->pk_m = s->vl_m = a_m << 6, s->pk_s = s->vl_s = a_s << 6;
#define AFS_TRACK(pk, vl, a)                                                     \
  do {                                                                           \
    int32_t a6 = (a) << 6;                                                       \
    pk += a6 > pk ? (a6 - pk) >> AFS_ATT : -((pk - a6) >> AFS_REL);            \
    vl += a6 < vl ? -((vl - a6) >> AFS_ATT) : (a6 - vl) >> AFS_REL;             \
  } while (0)
  AFS_TRACK(s->pk_m, s->vl_m, a_m);
  AFS_TRACK(s->pk_s, s->vl_s, a_s);
#undef AFS_TRACK
  if ((s->n++ & (AFS_NORM_EVERY - 1u)) == 0) {  /* 2^18 / span: a size's share of it in 1/4096 */
    int32_t sp_m = (s->pk_m - s->vl_m) >> 6, sp_s = (s->pk_s - s->vl_s) >> 6;
    s->k_m = (int32_t)afs_udiv(1u << 18, (uint32_t)(sp_m > 0 ? sp_m : 1));
    s->k_s = (int32_t)afs_udiv(1u << 18, (uint32_t)(sp_s > 0 ? sp_s : 1));
  }
  d = (((a_m - (s->vl_m >> 6)) * s->k_m) >> 6) - (((a_s - (s->vl_s >> 6)) * s->k_s) >> 6);
  /* the PLL: a change of sign pulls its phase toward zero; it samples where it wraps */
  if ((d > 0) != (s->dprev > 0)) {
    int32_t p = s->pll;
    uint32_t near = (uint32_t)(p < 0 ? -p : p) < 0x40000000u;  /* within a quarter bit */
    s->trans = (s->trans << 1) | near;
    /* locked (12 of the last 16 changes near): a gentle pull; else halfway at once */
    uint32_t v = s->trans & 0xFFFFu;           /* (folded: a builtin popcount is a libgcc call) */
    v = v - ((v >> 1) & 0x5555u);
    v = (v & 0x3333u) + ((v >> 2) & 0x3333u);
    v = (v + (v >> 4)) & 0x0F0Fu;
    v = (v + (v >> 8)) & 0x1Fu;
    if (v >= 12u) s->pll = p - (p >> 2);
    else s->pll = p >> 1;
  }
  s->dprev = d;
  prev = s->pll;
  s->pll = (int32_t)((uint32_t)s->pll + (uint32_t)s->step);
  if (prev > 0 && s->pll < 0) {
    int32_t m = d < 0 ? -d : d;
    got = afs_bit(s, d > 0, (uint8_t)(m >> 4 > 255 ? 255 : m >> 4));
  }
  return got;
}
#endif
