/* pig16rx_core.h: the receiver of modem/pigfsk.py's 16-FSK (PigAlarm, Jeff 2026-12-15), in plain
   integer C for a Cortex-M0 module (c/k6/mod/pig16rx.c) and for the host's tests
   (tests/test_k6_pig16rx.py builds it as a shared library). docs/pigfsk.md has the format.

   Samples go in one at a time (pr_push), at the receiver's own rate fs (measured by the caller).
   For each of the 16 tones a phase accumulator runs on absolute time and its I and Q sums are
   cut every quarter symbol; the last four quarters add up to a symbol-long window, so four
   windows run side by side a quarter symbol apart (four timing phases; the worst case is an
   eighth of a symbol off). At the end of each window its loudest tone goes into that phase's
   top[] as 8 x log2 of the amplitude (0.75 dB steps), and the 16 tones go into its ring of the
   last 240 symbols as 3 bits each: 2 units (1.5 dB) a step below the top, 10.5 dB deep.

   Once a ring holds a packet's length, the three Costas arrays (symbols 0-15, 112-127, 224-239)
   score it: each sync symbol's expected tone against the mean of its 16, in those log units. Over
   PR_TH a decode follows on the best of this phase and the next three quarters': the data
   symbols' energies normalised per tone (each tone's mean over the data), max-log bit LLRs, the
   interleaver undone, a wrap-around Viterbi for the tail-biting K=7 rate 1/3 code (133 171 165)
   with a sliding traceback, and the CRC-16/CCITT-FALSE over the 30 bytes. A failed decode keeps
   the rings and waits two symbols; a good one empties them.

   The input level matters: keep the hiss well inside +-2047 (pig16rx.c: mean size about 100-190).
   Hard clipping of Gaussian hiss costs about 2 dB here. On the host, with white noise, packets
   decode at an Es/N0 of 7 dB (fast and slow, nearly all) and some at 6; modem/pigfsk.py's float
   decoder is about 0.7 dB better.

   No division (pr_udiv), no 64-bit arithmetic, no library calls, no writable statics.
   SPDX-License-Identifier: MIT */
#ifndef PIGRX_CORE_H
#define PIGRX_CORE_H
#include <stdint.h>

#define PR_M 16
#define PR_NSYM 240
#define PR_NDATA 192
#define PR_CODED 768
#define PR_INFO 256
#define PR_PAYLOAD 30
#define PR_WRAP 40                         /* the Viterbi's wrap-around on each side */
#define PR_STEPS (PR_INFO + 2 * PR_WRAP)
#ifndef PR_TH
#define PR_TH (48 * 16 * 5)                /* the sync score to try a decode: 5 log units (3.75 dB) a sync symbol */
#endif
#ifndef PR_LLR_SHIFT
#define PR_LLR_SHIFT 3
#endif
#define PR_PH 4                            /* timing phases: windows a quarter symbol apart */
#define PR_TB 40                           /* the Viterbi's traceback depth (its decisions kept: PR_DEC) */
#define PR_DEC 64
#define PR_ROW 6                           /* a ring row: 16 tones x 3 bits */

static const int16_t PR_COS[256] = {
    1023, 1023, 1022, 1020, 1018, 1015, 1012, 1008, 1003, 998,  992,  986,  979,  971,  963,  954,
    945,  935,  925,  914,  902,  890,  877,  864,  851,  836,  822,  806,  791,  775,  758,  741,
    723,  705,  687,  668,  649,  629,  609,  589,  568,  547,  526,  504,  482,  460,  437,  415,
    391,  368,  344,  321,  297,  273,  248,  224,  200,  175,  150,  125,  100,  75,   50,   25,
    0,    -25,  -50,  -75,  -100, -125, -150, -175, -200, -224, -248, -273, -297, -321, -344, -368,
    -391, -415, -437, -460, -482, -504, -526, -547, -568, -589, -609, -629, -649, -668, -687, -705,
    -723, -741, -758, -775, -791, -806, -822, -836, -851, -864, -877, -890, -902, -914, -925, -935,
    -945, -954, -963, -971, -979, -986, -992, -998, -1003, -1008, -1012, -1015, -1018, -1020, -1022, -1023,
    -1023, -1023, -1022, -1020, -1018, -1015, -1012, -1008, -1003, -998, -992, -986, -979, -971, -963, -954,
    -945, -935, -925, -914, -902, -890, -877, -864, -851, -836, -822, -806, -791, -775, -758, -741,
    -723, -705, -687, -668, -649, -629, -609, -589, -568, -547, -526, -504, -482, -460, -437, -415,
    -391, -368, -344, -321, -297, -273, -248, -224, -200, -175, -150, -125, -100, -75,  -50,  -25,
    0,    25,   50,   75,   100,  125,  150,  175,  200,  224,  248,  273,  297,  321,  344,  368,
    391,  415,  437,  460,  482,  504,  526,  547,  568,  589,  609,  629,  649,  668,  687,  705,
    723,  741,  758,  775,  791,  806,  822,  836,  851,  864,  877,  890,  902,  914,  925,  935,
    945,  954,  963,  971,  979,  986,  992,  998,  1003, 1008, 1012, 1015, 1018, 1020, 1022, 1023};
static const uint8_t PR_COSTAS[16] = {2, 8, 9, 12, 4, 14, 10, 15, 13, 7, 6, 3, 11, 1, 5, 0};
static const uint8_t PR_LOGF[16] = {0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6, 6, 6, 7, 7, 7};
static const uint16_t PR_EXP4[4] = {65535, 55109, 46341, 38968};   /* 65536 x 2^(-k/4) */

typedef struct {
  /* the front end */
  uint32_t inc[PR_M], ph[PR_M];
  uint32_t inc_t[PR_M], part_t;            /* pr_push_t: a timer count's steps; a quarter in counts x 256 */
  int32_t hi[PR_M], hq[PR_M];              /* this quarter's sums */
  int32_t qi[PR_PH][PR_M], qq[PR_PH][PR_M];/* the last four quarters', / 4 */
  uint32_t acc, part;                      /* a quarter symbol in samples x 256 */
  uint32_t nq;
  uint8_t pq, hold;                        /* this quarter's phase; quarters to wait after a failed decode */
  uint8_t head[PR_PH], fill[PR_PH];
  /* the search */
  int32_t score, cand;                     /* this quarter's score; the pending candidate's, or -1 */
  uint8_t cand_p, cand_age, out_tab[128];
  /* results */
  uint32_t tries, good;
  int32_t snr_q8;                          /* the last decode's Es/N0 from its sync tones, x 256 */
  uint8_t pay[PR_PAYLOAD];
  uint8_t ser;                             /* the last good packet's raw symbol errors (of 240) */
  int8_t llr[PR_CODED];                    /* by interleaver slot */
  uint32_t dec[PR_DEC][2];                 /* the Viterbi's last decisions, a bit a state */
  uint8_t top[PR_PH][PR_NSYM];             /* each window's loudest tone, 8 x log2 amplitude */
  uint8_t ring[PR_PH][PR_NSYM][PR_ROW];    /* the 16 tones under it: 3 bits each, 2 units a step */
} pr_t;

static uint32_t pr_udiv(uint32_t n, uint32_t d) {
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

/* tone k of a profile: 600 Hz + k x 8000 / n (n = 320 fast, 640 slow, 1280 slower), at fs Hz.
   The increments come from tone x 16 (6.25 Hz steps stay whole). Also later, as the caller
   measures fs again: the rings and the phases stay */
static void pr_set_fs(pr_t *s, uint32_t n, uint32_t fs) {
  uint32_t k;
  for (k = 0; k < PR_M; k++) {
    uint32_t f16 = 9600u + pr_udiv(k * 128000u, n);                /* (600 + k x 8000 / n) x 16 */
    s->inc[k] = pr_udiv(f16 << 16, fs) << 12;
  }
  s->part = pr_udiv(n * fs * 32u, 1000u * PR_PH);                    /* n / PR_PH x fs / 8000 x 256 */
}

/* the tones' steps a count of a timer that runs cps counts a second (pr_push_t), and a quarter
   symbol in its counts x 256 */
__attribute__((unused)) static void pr_set_cps(pr_t *s, uint32_t n, uint32_t cps) {
  uint32_t k;
  for (k = 0; k < PR_M; k++) {
    uint32_t f16 = 9600u + pr_udiv(k * 128000u, n);
    s->inc_t[k] = pr_udiv(f16 << 16, cps >> 6) << 6;               /* 2^28 x f16 / cps */
  }
  s->part_t = n * pr_udiv(cps, 125u);                                /* n / 32000 s x cps x 256 */
}

static void pr_init(pr_t *s, uint32_t n, uint32_t fs) {
  uint32_t k, r;
  uint8_t *b = (uint8_t *)s;
  for (k = 0; k < sizeof(pr_t); k++) b[k] = 0;
  pr_set_fs(s, n, fs);
  for (r = 0; r < 128; r++) {
    static const uint8_t G[3] = {0133, 0171, 0165};
    uint32_t j, o = 0;
    for (j = 0; j < 3; j++) {
      uint32_t v = r & G[j];               /* parity by folding (a bit loop can become __popcountsi2) */
      v ^= v >> 4;
      v ^= v >> 2;
      v ^= v >> 1;
      o |= (v & 1u) << j;
    }
    s->out_tab[r] = (uint8_t)o;
  }
  s->cand = -1;
}

static uint8_t pr_log(uint32_t a) {
  uint32_t e = 0, t = a;
  if (a < 2) return 0;
  /* the leading one by halves (a shift loop becomes __clzsi2 in some clangs: no runtime here) */
  if (t >> 16) {
    t >>= 16;
    e += 16;
  }
  if (t >> 8) {
    t >>= 8;
    e += 8;
  }
  if (t >> 4) {
    t >>= 4;
    e += 4;
  }
  if (t >> 2) {
    t >>= 2;
    e += 2;
  }
  if (t >> 1) e++;
  /* the 4 bits under the leading one */
  t = e >= 4 ? (a >> (e - 4)) & 15u : (a << (4 - e)) & 15u;
  return (uint8_t)(8u * e + PR_LOGF[t]);
}

static uint32_t pr_umod(uint32_t n, uint32_t d) { return n - d * pr_udiv(n, d); }

/* (a + b) mod PR_NSYM for a, b < PR_NSYM */
static uint32_t pr_ring(uint32_t a, uint32_t b) { return a + b >= PR_NSYM ? a + b - PR_NSYM : a + b; }

static uint32_t pr_lin(int v) { return v >= 68 ? 0 : (uint32_t)PR_EXP4[v & 3] >> (v >> 2); }

static int pr_tone_bit(uint32_t t, int b) {
  uint32_t v = t ^ (t >> 1) ^ (t >> 2) ^ (t >> 3);                  /* Gray -> value */
  return (int)((v >> (3 - b)) & 1u);
}

static int pr_data_pos(int d) { return d < 96 ? 16 + d : 32 + d; }

/* row j of phase p's ring (0 the oldest) as 16 values in 8 x log2 amplitude units */
static void pr_row(const pr_t *s, int p, uint32_t j, uint8_t *L) {
  uint32_t i = pr_ring(s->head[p], j), k, t = s->top[p][i];
  const uint8_t *r = s->ring[p][i];
  for (k = 0; k < PR_M; k++) {
    uint32_t b = 3u * k, w = r[b >> 3], v;
    if ((b & 7u) > 5u) w |= (uint32_t)r[(b >> 3) + 1u] << 8;
    v = 2u * ((w >> (b & 7u)) & 7u);
    L[k] = (uint8_t)(t > v ? t - v : 0);
  }
}

/* the sync score of phase p's ring as it stands (it holds a whole packet) */
static int32_t pr_score(const pr_t *s, int p) {
  int32_t sc = 0;
  int i, j, k;
  uint8_t L[PR_M];
  for (i = 0; i < 3; i++) {
    for (j = 0; j < 16; j++) {
      int32_t sum = 0;
      pr_row(s, p, (uint32_t)(i * 112 + j), L);
      for (k = 0; k < PR_M; k++) sum += L[k];
      sc += 16 * L[PR_COSTAS[j]] - sum;
    }
  }
  return sc;
}

static uint16_t pr_crc16(const uint8_t *d, int n) {
  uint32_t c = 0xFFFF;
  int i, b;
  for (i = 0; i < n; i++) {
    c ^= (uint32_t)d[i] << 8;
    for (b = 0; b < 8; b++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
  }
  return (uint16_t)c;
}

/* decode the packet that ends at phase p's newest symbol: 1 good (s->pay), 0 not */
static int pr_decode(pr_t *s, int p) {
  uint32_t sum[PR_M], en[PR_M], inv[PR_M];
  int32_t pm[2][64];
  uint8_t info[PR_INFO / 8 + 2], L[PR_M];
  int lmax = 0, d, k, b, i, st, cur = 0;
  uint32_t snr = 0;
  s->tries++;
  for (i = 0; i < PR_NSYM; i++)
    if (s->top[p][i] > lmax) lmax = s->top[p][i];
  for (k = 0; k < PR_M; k++) sum[k] = 1;
  for (d = 0; d < PR_NDATA; d++) {
    pr_row(s, p, (uint32_t)pr_data_pos(d), L);
    for (k = 0; k < PR_M; k++) sum[k] += pr_lin(lmax - L[k]);
  }
  /* each tone's 49152 / sum, x 65536 (a data symbol's lin is one of its sum's terms, so
     lin x inv stays under 2^32) */
  for (k = 0; k < PR_M; k++) inv[k] = pr_udiv(0xC0000000u, sum[k]);
  /* each data symbol: en = lin / (the tone's mean), x 256; max-log LLRs, + = 0 */
  for (d = 0; d < PR_NDATA; d++) {
    pr_row(s, p, (uint32_t)pr_data_pos(d), L);
    for (k = 0; k < PR_M; k++) en[k] = (pr_lin(lmax - L[k]) * inv[k]) >> 16;
    for (b = 0; b < 4; b++) {
      uint32_t m0 = 0, m1 = 0;
      int32_t l;
      for (k = 0; k < PR_M; k++) {
        if (pr_tone_bit((uint32_t)k, b)) {
          if (en[k] > m1) m1 = en[k];
        } else if (en[k] > m0) {
          m0 = en[k];
        }
      }
      l = ((int32_t)m0 - (int32_t)m1) >> PR_LLR_SHIFT;
      s->llr[d * 4 + b] = (int8_t)(l > 127 ? 127 : l < -127 ? -127 : l);
    }
  }
  /* Es/N0 from the sync tones: their mean en - 1 */
  for (i = 0; i < 48; i++) {
    pr_row(s, p, (uint32_t)((i >> 4) * 112 + (i & 15)), L);
    k = PR_COSTAS[i & 15];
    snr += pr_udiv(pr_lin(lmax - L[k]) * 49152u, sum[k]);
  }
  s->snr_q8 = (int32_t)pr_udiv(snr, 48) - 256;
  /* the Viterbi, around the circle: step i decodes info bit (i - PR_WRAP) mod 256; each step
     from PR_TB on traces back PR_TB steps from the best state and keeps that step's bit */
  for (k = 0; k < (int)sizeof(info); k++) info[k] = 0;
  for (st = 0; st < 64; st++) pm[0][st] = 0;
  for (i = 0; i < PR_STEPS; i++) {
    int n = (i + PR_INFO - PR_WRAP) & (PR_INFO - 1), j, best = 0;
    int32_t l[3];
    uint32_t d0 = 0, d1 = 0;
    for (j = 0; j < 3; j++) l[j] = s->llr[pr_umod((uint32_t)(n * 3 + j) * 467u, PR_CODED)];
    for (st = 0; st < 64; st++) {
      int p0 = st >> 1, p1 = (st >> 1) | 32;
      uint32_t o0 = s->out_tab[((p0 << 1) | (st & 1)) & 127], o1 = s->out_tab[((p1 << 1) | (st & 1)) & 127];
      int32_t c0 = pm[cur][p0], c1 = pm[cur][p1];
      for (j = 0; j < 3; j++) {
        c0 += (o0 >> j) & 1u ? -l[j] : l[j];
        c1 += (o1 >> j) & 1u ? -l[j] : l[j];
      }
      if (c1 > c0) {
        pm[cur ^ 1][st] = c1;
        if (st < 32) d0 |= 1u << st;
        else d1 |= 1u << (st - 32);
      } else {
        pm[cur ^ 1][st] = c0;
      }
      if (pm[cur ^ 1][st] > pm[cur ^ 1][best]) best = st;
    }
    s->dec[i & (PR_DEC - 1)][0] = d0;
    s->dec[i & (PR_DEC - 1)][1] = d1;
    cur ^= 1;
    if (i >= PR_TB) {
      int t = i, jb = i - PR_TB;
      st = best;
      for (; t > jb; t--) {
        const uint32_t *dd = s->dec[t & (PR_DEC - 1)];
        int ch = (int)((st < 32 ? dd[0] >> st : dd[1] >> (st - 32)) & 1u);
        st = ch ? (st >> 1) | 32 : st >> 1;
      }
      if (jb >= PR_WRAP && jb < PR_WRAP + PR_INFO) {
        int nb = jb - PR_WRAP;
        info[nb >> 3] |= (uint8_t)((st & 1) << (7 - (nb & 7)));
      }
    }
  }
  s->cand = -1;
  if (pr_crc16(info, PR_PAYLOAD) != (uint16_t)((info[30] << 8) | info[31])) {
    s->hold = 2 * PR_PH;                   /* not the same packet again at once */
    return 0;
  }
  for (k = 0; k < PR_PH; k++) s->fill[k] = 0;  /* a good one: its rings are spent */
  for (k = 0; k < PR_PAYLOAD; k++) s->pay[k] = info[k];
  s->good++;
  return 1;
}

/* the end of a quarter: one more window for phase p = the quarter's number mod 4, the sum of the
   last four quarters */
static int pr_window(pr_t *s) {
  int p = s->pq, k, j, r = 0;
  uint32_t a[PR_M], top = 0, h = s->head[p];
  uint8_t *row = s->ring[p][h];
  for (k = 0; k < PR_M; k++) {
    int32_t i, q;
    s->qi[p][k] = s->hi[k] >> 2;
    s->qq[p][k] = s->hq[k] >> 2;
    s->hi[k] = s->hq[k] = 0;
    for (i = q = 0, j = 0; j < PR_PH; j++) {
      i += s->qi[j][k];
      q += s->qq[j][k];
    }
    {
      uint32_t x = (uint32_t)(i < 0 ? -i : i), y = (uint32_t)(q < 0 ? -q : q);
      uint32_t mx = x > y ? x : y, mn = x > y ? y : x;
      a[k] = pr_log(mx + ((3u * mn) >> 3));
    }
    if (a[k] > top) top = a[k];
  }
  s->top[p][h] = (uint8_t)top;
  for (k = 0; k < PR_ROW; k++) row[k] = 0;
  for (k = 0; k < PR_M; k++) {
    uint32_t v = (top - a[k] + 1u) >> 1, b = 3u * (uint32_t)k;
    if (v > 7u) v = 7u;
    row[b >> 3] |= (uint8_t)(v << (b & 7u));
    if ((b & 7u) > 5u) row[(b >> 3) + 1u] |= (uint8_t)(v >> (8u - (b & 7u)));
  }
  s->head[p] = (uint8_t)pr_ring(h, 1);
  if (s->fill[p] < PR_NSYM) s->fill[p]++;
  s->nq++;
  s->pq = (uint8_t)(p == PR_PH - 1 ? 0 : p + 1);
  s->score = s->fill[p] >= PR_NSYM ? pr_score(s, p) : -1000000;
  if (s->hold) {
    s->hold--;
  } else if (s->cand >= 0) {               /* a candidate: the best of the next three quarters too */
    if (s->score > s->cand) {
      s->cand = s->score;
      s->cand_p = (uint8_t)p;
    }
    if (++s->cand_age >= PR_PH - 1) r = pr_decode(s, s->cand_p) ? 1 : -1;
  } else if (s->score > PR_TH) {
    s->cand = s->score;
    s->cand_p = (uint8_t)p;
    s->cand_age = 0;
  }
  return r;
}

/* one sample: 1 a packet decoded (s->pay), -1 a decode failed, 0 nothing yet */
static int pr_push(pr_t *s, int32_t x) {
  int k;
  for (k = 0; k < PR_M; k++) {
    uint32_t ph = s->ph[k] += s->inc[k], i = ph >> 24;
    s->hi[k] += x * PR_COS[i];
    s->hq[k] -= x * PR_COS[(i - 64u) & 255u];
  }
  s->acc += 256;
  if (s->acc < s->part) return 0;
  s->acc -= s->part;
  return pr_window(s);
}


/* one sample dt timer counts after the last (pr_set_cps first): the tones' phases and the
   quarters follow the timer, so a pause between two samples (the windows' own work, a decode, a
   serial line) costs that time's signal but no phase */
__attribute__((unused)) static int pr_push_t(pr_t *s, int32_t x, uint32_t dt) {
  int k;
  for (k = 0; k < PR_M; k++) {
    uint32_t ph = s->ph[k] += s->inc_t[k] * dt, i = ph >> 24;
    s->hi[k] += x * PR_COS[i];
    s->hq[k] -= x * PR_COS[(i - 64u) & 255u];
  }
  s->acc += 256u * dt;
  if (s->acc < s->part_t) return 0;
  s->acc -= s->part_t;                     /* (after a pause longer than a quarter the next samples */
  return pr_window(s);                     /* close a window each until the quarters catch up) */
}

#endif
