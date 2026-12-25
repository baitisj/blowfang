/* mictones: the UV-21 Pro's own mic, cable out, heard through the level-2 base (radios/uv21/base/
   tx.c): the K6's micgp0 tone take (the same phone chord, 200 300 450 700 1000 Hz) for this radio.
   Jeff 2026-12-25: "Let's arm the UV-21 test".

   Armed (c/common/arm.h's rules on a radio whose module API has no screen or keys: this module
   drives the panel, the backlight and the key lines itself, as tonelvl.c does): tuned to 440.850,
   the screen says MIC TONES, UNPLUG CABLE, PLAY CHORD, PRESS ANY KEY, the backlight flashes, and it
   waits WAIT_S (30 minutes) for ONE action: any key on the face or the side, pressed and let go, or
   PTT held 300 ms (only once it has read high for a second, so pulling the cable is never a go).
   "ARM ready ..." goes out on the cable for the runner's arm step before the wait.

   After the go (1 s for the key's click to die away), KU_N key-ups on 440.850, each ending by 14 s (the
   base's limit is 15 s) and only onto a clear channel: keyed with the PA off (the mic converter runs
   only keyed; nothing but the chip's leak goes out), the CW ID (AG7EW, the PA keyed at the radio's
   own low power) at the start of the first and the end of the last, the mic gains as txcheck sets
   them, the mic opened, 800 ms to settle, one 400-sample read for the stream's rest level, then
   blocks of 1,600 samples (200 ms), less that rest and Hann-windowed (the bins sit off the
   5 Hz grid at the reader's true rate), through a Goertzel at each chord tone and at five
   bins between them that no product of the chord lands on (275 425 625 875 1525 Hz). Nothing of
   the sound is kept: only the bins' summed powers and each key-up's rest and AC level.

   Then the screen says DONE, PLUG CABLE IN, PRESS ANY KEY, the light flashes, and the lines below
   go out every 4 s (so the runner's logger has them as soon as the cable is back) until a key, or
   for at most DONE_S. In dB of a full-scale sine (UM_MIC_FS):

     mt ku=1 rest=-249 ac=-38.2 n=72000 fs=7962 short=0
                         (each key-up: rest, AC level, samples, the reader's measured rate)
     mt tone 200=-31.0 300=-29.4 450=-30.2 700=-28.8 1000=-27.5
     mt ref 275=-62.0 425=-61.7 625=-63.0 875=-62.9 1525=-64.1
     mt re1k 200=-3.5 300=-1.9 450=-2.7 700=-1.3      (each tone under 1 kHz)
     mt done ku=4 blocks=210

   Returns 0x77 when every key-up ran, -1 below level 2, -3 no go (timeout or the power switch),
   -4 a busy channel, -5 tx_on refused (its code on the "mt ku" line). MIT */
#include "uv21_mod.h"

#define BENCH_HZ 440850000u
#define RSSI_ON2 (-90 * 2)                /* a busy channel, dBm x 2 */
#define CW ".- --. --... . .--"           /* AG7EW */
#ifndef UNIT_US
#define UNIT_US 60000u                    /* 20 wpm: the ID takes about 3 s */
#endif
#ifndef SETTLE_MS
#define SETTLE_MS 800u                    /* the mic's bias (Tyler: 800 ms) */
#endif
#ifndef WAIT_S
#define WAIT_S 1800u                      /* the longest wait for the go (arm.h's ARM_WAIT_S) */
#endif
#ifndef DONE_S
#define DONE_S 900u                       /* the results go out this long at most, cable back or not */
#endif
#ifndef KU_N
#define KU_N 4                            /* key-ups */
#endif
#ifndef BLK_ID
#define BLK_ID 60                         /* blocks at most in a key-up with the ID, */
#endif
#ifndef BLK
#define BLK 80                            /* and without; fewer once the key-up's time is near */
#endif
#define KEYED_MAX_MS 14000u               /* each key-up ends by then (the base's limit is 15 s) */
#define ID_MS (50u * UNIT_US / 1000u + 300u)   /* the CW ID's 50 units and the 300 ms before it */
#ifndef GAP_MS
#define GAP_MS 1500u                      /* unkeyed between key-ups */
#endif
#define TX_MS 15000u
#define CHUNK 400
#define N_BLK 1600                        /* a block: 1,600 samples at 8 kHz, 5 Hz bins */
#define NB 10                             /* bins: the 5 tones, then the 5 between them */

#define REG(a) (*(volatile uint32_t *)(a))
#define GA 0x48000000u
#define GB 0x48000400u
#define GC 0x48000800u
#define GF 0x48001400u
#define HI(g, n) (REG((g) + 0x18) = 1u << (n))
#define LO(g, n) (REG((g) + 0x28) = 1u << (n))
#define COLS ((1u << 0) | (1u << 4) | (1u << 9) | (1u << 10) | (1u << 11))   /* PB0 PB4 PB9 PB10 PB11 */

/* the bins, Hz. Their Goertzel coefficients follow the samples' true rate, measured on the cycle
   counter around each read: the base's reader paces by a count of PB1 reads (per, set at the open
   from 10 ms of reads), so its 8 kHz is off by up to a few per cent, and a fixed 5 Hz bin would
   miss a tone by bins. */
static const uint16_t bin_hz[NB] = {200, 300, 450, 700, 1000, 275, 425, 625, 875, 1525};
#define SCLK 120000000u
#define CYC REG(0xE0001004u)
#define CPS16_NOM 240000u                 /* 16 x cycles a sample at 8 kHz */
#define W_K 943231700u                    /* 2 pi 2^30 / (16 SCLK), Q28: w (Q30) = Hz x cps16 x W_K >> 28 */
#define ONE (1 << 30)
#define HANN_C 1073733545                 /* cos, sin (2 pi / 1600), Q30 */
#define HANN_S 4216563
/* log2(1 + i / 32) in Q16 */
static const uint32_t lg[33] = {0, 2909, 5732, 8473, 11136, 13727, 16248, 18704, 21098, 23433, 25711,
                                27936, 30109, 32234, 34312, 36346, 38336, 40286, 42196, 44068, 45904,
                                47705, 49472, 51207, 52911, 54584, 56229, 57845, 59434, 60997, 62534,
                                64047, 65536};

typedef struct {
  char ln[64];
  int16_t buf[N_BLK];                     /* a whole block, read in one call (see feed) */
  int32_t s1[NB], s2[NB];
  int32_t c2[NB], sn[NB];
  int32_t hc, hs;                         /* the Hann window's cos / sin for the block's next sample, Q30 */                 /* 2 cos w, sin w in Q28 at this key-up's rate */
  uint32_t fs[KU_N];                      /* each key-up's measured rate, Hz (0: the counter read 0) */
  uint64_t pw[NB];                        /* each bin's block powers >> 8, summed */
  uint64_t ac[KU_N];                      /* each key-up's sum of (x - rest)^2 */
  int32_t rest[KU_N], n[KU_N], shortr[KU_N], on[KU_N];
  int32_t blocks, kus;
} mem_t;

/* ---- the radio's face: keys, PTT, the power switch, the light ---- */
static int keys_down(const um_api_t *api) {     /* any face or side key: every column low */
  REG(GB + 0x28) = COLS;
  api->delay_us(5);
  int down = (~REG(GC + 0x10) & (3u << 13)) || (~REG(GF + 0x10) & (1u << 6)) ||
             (~REG(GB + 0x10) & (1u << 14));
  REG(GB + 0x18) = COLS;
  return down;
}
static int ptt(void) { return !(REG(GA + 0x10) & (1u << 10)); }
static void light(int on) {
  if (on) HI(GF, 7);
  else LO(GF, 7);
}

/* the power switch (PA15 high: off) off for 200 ms: the latch (PA8) let go, as SURF does */
static void power(const um_api_t *api) {
  if (!(REG(GA + 0x10) & (1u << 15))) return;
  for (int i = 0; i < 10; i++) {
    api->delay_us(20000);
    if (!(REG(GA + 0x10) & (1u << 15))) return;
  }
  LO(GA, 8);
  for (;;) __asm volatile("wfi");
}

/* ---- the screen: tonelvl.c's 3 x 5 letters, three times up, straight to the ST7735S on SPI2 ---- */
static void lcd(uint32_t b) {
  while (!(REG(0x40003808u) & 2u)) {}
  REG(0x4000380Cu) = b & 0xFF;
}
static void lcd_idle(void) { while (REG(0x40003808u) & 0x80u) {} }
static void lcd_cmd(uint32_t c) { LO(GC, 15); LO(GB, 12); lcd(c); lcd_idle(); HI(GB, 12); }
static void lcd_win(uint32_t c, uint32_t a, uint32_t b) {
  lcd_cmd(c);
  HI(GC, 15), LO(GB, 12);
  lcd(0), lcd(a), lcd(0), lcd(b);
  lcd_idle();
  HI(GB, 12);
}
static void box(int x, int y, int w, int h, uint32_t c) {
  lcd_win(0x2A, (uint32_t)x, (uint32_t)(x + w - 1));
  lcd_win(0x2B, (uint32_t)y, (uint32_t)(y + h - 1));
  lcd_cmd(0x2C);
  HI(GC, 15), LO(GB, 12);
  for (int i = w * h; i > 0; i--) lcd(c >> 8), lcd(c);
  lcd_idle();
  HI(GB, 12);
}
static const uint16_t font[36] = {
  0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
  0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79A7, 0x79A4, 0x796F, 0x5BED, 0x7497, 0x126F, 0x5BAD, 0x4927, 0x5FED,
  0x6B6D, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BAD, 0x79CF, 0x7492, 0x5B6F, 0x5B6A, 0x5BFD, 0x5AAD, 0x5BD2, 0x72A7};
static void text(int x, int y, const char *s, uint32_t c) {
  for (; *s; s++, x += 12) {
    int k = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : -1;
    box(x, y, 12, 15, 0);
    for (int i = 0; k >= 0 && i < 15; i++)
      if (font[k] >> (14 - i) & 1) box(x + 3 * (i % 3), y + 3 * (i / 3), 3, 3, c);
  }
}
static void screen(const char *a, const char *b, const char *c, const char *d, const char *e,
                   const char *f, const char *g) {
  box(0, 0, 128, 160, 0);
  text(4, 4, a, 0xFFE0);
  text(4, 30, b, 0xFFFF);
  text(4, 48, c, 0xFFFF);
  text(4, 74, d, 0xFFFF);
  text(4, 92, e, 0xFFFF);
  text(4, 118, f, 0x07E0);
  text(4, 136, g, 0x07E0);
}

/* ---- numbers ---- */
static int32_t db10(uint64_t x) {               /* 100 log10(x): tenths of a dB of 10 log10 */
  if (!x) return -9999;
  int e = 63 - __builtin_clzll(x);
  uint32_t m = e >= 31 ? (uint32_t)(x >> (e - 31)) : (uint32_t)(x << (31 - e));   /* 1.31 */
  uint32_t f = m & 0x7FFFFFFFu, i = f >> 26, r = (f >> 10) & 0xFFFFu;
  int32_t l = (int32_t)(lg[i] + (((lg[i + 1] - lg[i]) * r) >> 16)) + (e << 16);
  return (int32_t)(((int64_t)l * 1927) >> 22);
}
static char *put_db(char *p, int32_t t) {       /* tenths as "-31.0" */
  if (t < 0) *p++ = '-', t = -t;
  p = um_int(p, t / 10);
  *p++ = '.';
  *p++ = (char)('0' + t % 10);
  *p = 0;
  return p;
}
static int32_t tone_db(const mem_t *m, int b) { /* dB of a full-scale sine, tenths (+6.0: the Hann
                                                   window's coherent gain of 1/2) */
  if (!m->pw[b]) return -9990;
  return db10(m->pw[b]) + 241 + 60 - db10((uint64_t)(m->blocks ? m->blocks : 1)) - 1457;
}

static void results(const um_api_t *api, mem_t *m) {
  char *p;
  for (int k = 0; k < m->kus; k++) {
    p = um_int(um_put(m->ln, "mt ku="), k + 1);
    if (m->on[k]) {
      um_int(um_put(p, " on="), m->on[k]);
      api->say(m->ln);
      continue;
    }
    p = um_int(um_put(p, " rest="), m->rest[k]);
    p = put_db(um_put(p, " ac="), db10(m->ac[k]) - db10((uint64_t)(m->n[k] ? m->n[k] : 1)) - 846);
    p = um_int(um_put(p, " n="), m->n[k]);
    p = um_int(um_put(p, " fs="), (int32_t)m->fs[k]);
    um_int(um_put(p, " short="), m->shortr[k]);
    api->say(m->ln);
  }
  for (int half = 0; half < 2; half++) {
    p = um_put(m->ln, half ? "mt ref" : "mt tone");
    for (int b = half * 5; b < half * 5 + 5; b++) {
      *p++ = ' ';
      p = put_db(um_put(um_int(p, bin_hz[b]), "="), tone_db(m, b));
    }
    api->say(m->ln);
  }
  p = um_put(m->ln, "mt re1k");
  for (int b = 0; b < 4; b++) {
    *p++ = ' ';
    p = put_db(um_put(um_int(p, bin_hz[b]), "="), tone_db(m, b) - tone_db(m, 4));
  }
  api->say(m->ln);
  p = um_int(um_put(m->ln, "mt done ku="), m->kus);
  um_int(um_put(p, " blocks="), m->blocks);
  api->say(m->ln);
}

/* ONE action: a key pressed and let go (held 30 ms), or PTT held 300 ms after a second high; every
   key let go first. The light flashes 600 / 400 ms. tell: the results go out every 4 s meanwhile.
   1 on the action, 0 when wait_s runs out. */
static int wait_go(const um_api_t *api, mem_t *m, uint32_t wait_s, int tell) {
  uint32_t t0 = api->ms(), quiet = t0, said = t0, high = t0;
  int held = 0, clear = 0, armed_ptt = 0;
  for (;;) {
    uint32_t now = api->ms();                   /* (an unkeyed clock read: the base's deadman fed) */
    power(api);
    light((now - t0) % 1000u < 600u);
    int k = keys_down(api), p = ptt();
    if (!clear) {
      if (k || p) quiet = now;
      else if (now - quiet >= 300u) clear = 1, high = now;
    } else {
      if (!p && !armed_ptt && now - high >= 1000u) armed_ptt = 1;
      if (p) high = now;
      if (k) held++;
      else if (held >= 3) break;
      else held = 0;
      if (p && armed_ptt) {
        uint32_t td = now;
        while (ptt() && api->ms() - td < 300u) api->delay_us(2000);
        if (api->ms() - td >= 300u) {
          while (ptt()) api->delay_us(2000);
          break;
        }
      }
    }
    if (tell && now - said >= 4000u) {
      said = now;
      results(api, m);
    }
    if (now - t0 >= wait_s * 1000u) return 0;
    api->delay_us(10000);
  }
  light(1);
  return 1;
}

static void cw(const um_api_t *api) {
  for (const char *c = CW; *c; c++) {
    if (*c == ' ') {
      um_wait_us(api, 2u * UNIT_US);            /* 3 units between letters, 1 already waited */
      continue;
    }
    api->tx_pa(1);
    um_wait_us(api, *c == '-' ? 3u * UNIT_US : UNIT_US);
    api->tx_pa(0);
    um_wait_us(api, UNIT_US);
  }
}

static int32_t mulq(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 30); }

/* cos w and sin w, Q30, for 0 <= w < 1.4 rad (Q30): Taylor to w^10, error under 1e-6 there */
static void cos_sin_half(int32_t w, int32_t *c, int32_t *sn) {
  int32_t w2 = mulq(w, w), t;
  t = ONE - mulq(w2, 11930465);                 /* 1 / 90 */
  t = ONE - mulq(mulq(w2, 19173961), t);        /* 1 / 56 */
  t = ONE - mulq(mulq(w2, 35791394), t);        /* 1 / 30 */
  t = ONE - mulq(mulq(w2, 89478485), t);        /* 1 / 12 */
  *c = ONE - mulq(mulq(w2, 536870912), t);      /* 1 / 2 */
  t = ONE - mulq(w2, 9761289);                  /* 1 / 110 */
  t = ONE - mulq(mulq(w2, 14913081), t);        /* 1 / 72 */
  t = ONE - mulq(mulq(w2, 25565282), t);        /* 1 / 42 */
  t = ONE - mulq(mulq(w2, 53687091), t);        /* 1 / 20 */
  t = ONE - mulq(mulq(w2, 178956971), t);       /* 1 / 6 */
  *sn = mulq(w, t);
}

/* for 0 <= w < 2 rad: the half angle's, doubled */
static void cos_sin(int32_t w, int32_t *c, int32_t *sn) {
  int32_t ch, sh;
  cos_sin_half(w >> 1, &ch, &sh);
  *c = (mulq(ch, ch) - (ONE >> 1)) * 2;
  *sn = mulq(sh, ch) * 2;
}

/* the bins' coefficients for samples cps16 / 16 cycles apart (5,000 to 10,000 a second, else
   8,000; the radio's first take, 2026-12-25, measured 6,926) */
static void coefs(mem_t *m, uint32_t cps16) {
  if (cps16 < 192000u || cps16 > 384000u) cps16 = CPS16_NOM;
  for (int b = 0; b < NB; b++) {
    int32_t w = (int32_t)(((uint64_t)(bin_hz[b] * cps16) * W_K) >> 28), c, sn;
    cos_sin(w, &c, &sn);
    m->c2[b] = c >> 1;
    m->sn[b] = sn >> 2;
  }
}

/* n samples into the bins (and the key-up's AC sum around rest): a whole block in ONE read. Time
   runs on between two reads while the samples' count stands still, so a block read in pieces jumps
   in phase at each seam (the radio's
   second take, 2026-12-25, read 400 at a time: 450 Hz vanished into sidebands 17 Hz either side,
   the seams' rate, while 300, 700 and 1000 Hz, whole cycles across a seam, came through) */
static int feed(const um_api_t *api, mem_t *m, int ku, int n) {
  int got = api->mic(UM_MIC_READ, m->buf, n);
  if (got != n) m->shortr[ku]++;
  for (int i = 0; i < got; i++) {
    int32_t x = m->buf[i], d = x - m->rest[ku];
    m->ac[ku] += (uint64_t)((int64_t)d * d);
    d = mulq(d, (ONE - m->hc) >> 1);            /* Hann: 0.5 - 0.5 cos(2 pi n / 1600) */
    int32_t hc = mulq(m->hc, HANN_C) - mulq(m->hs, HANN_S);
    m->hs = mulq(m->hs, HANN_C) + mulq(m->hc, HANN_S);
    m->hc = hc;
    for (int b = 0; b < NB; b++) {
      int32_t s = d + (int32_t)(((int64_t)m->c2[b] * m->s1[b]) >> 28) - m->s2[b];
      m->s2[b] = m->s1[b];
      m->s1[b] = s;
    }
  }
  m->n[ku] += got;
  return got == n;
}

static void block_end(const um_api_t *api, mem_t *m) {
  (void)api;
  for (int b = 0; b < NB; b++) {
    int64_t re = m->s1[b] - (((int64_t)(m->c2[b] >> 1) * m->s2[b]) >> 28);
    int64_t im = ((int64_t)m->sn[b] * m->s2[b]) >> 28;
    m->pw[b] += (uint64_t)(re * re + im * im) >> 8;
    m->s1[b] = m->s2[b] = 0;
  }
  m->hc = ONE;
  m->hs = 0;
  m->blocks++;
}

static int clear_channel(const um_api_t *api) {  /* up to 20 s for a quiet 440.850 */
  for (int i = 0; i < 100; i++) {
    if (um_rssi2(api) <= RSSI_ON2) return 1;
    um_wait_us(api, 200000u);
  }
  return 0;
}

static int key_up(const um_api_t *api, mem_t *m, int ku, uint16_t r18, uint16_t r7d) {
  int first = ku == 0, last = ku == KU_N - 1, blk = first || last ? BLK_ID : BLK;
  char t[7] = {(char)('1' + ku), ' ', 'O', 'F', ' ', (char)('0' + KU_N), 0};
  text(4, 74, t, 0xFFFF);
  m->kus = ku + 1;
  if (!clear_channel(api)) {
    m->on[ku] = -4;
    return -4;
  }
  int rc = api->tx_on(TX_MS);
  if (rc) {
    m->on[ku] = rc;
    return -5;
  }
  uint32_t t_key = api->ms();
  api->tx_pa(0);
  um_wait_us(api, 300000u);
  if (first) cw(api);
  api->fd_write(0x18, (uint16_t)(r18 | 0xF807u));
  api->fd_write(0x7D, (uint16_t)((r7d & ~0x001Fu) | 31u));
  if (api->mic(UM_MIC_OPEN, 0, 0) == UM_MIC_GP0) {
    um_wait_us(api, SETTLE_MS * 1000u);
    uint32_t c0 = CYC;
    int got = api->mic(UM_MIC_READ, m->buf, CHUNK);
    uint32_t cyc = CYC - c0;
    int32_t sum = 0;
    for (int i = 0; i < got; i++) sum += m->buf[i];
    m->rest[ku] = got ? sum / got : 0;
    uint32_t cps16 = got == CHUNK ? cyc / (CHUNK / 16) : 0;
    m->fs[ku] = cps16 ? 16u * SCLK / cps16 : 0;
    coefs(m, cps16);
    m->hc = ONE;
    m->hs = 0;
    uint32_t blk_ms = 1000u * N_BLK / (m->fs[ku] >= 5000u && m->fs[ku] <= 10000u ? m->fs[ku] : 8000u) + 20u;
    for (int k = 0; k < blk; k++) {
      if (api->ms() - t_key + blk_ms + (last ? ID_MS : 0u) > KEYED_MAX_MS) break;
      int ok = 1;
      ok = feed(api, m, ku, N_BLK);
      if (!ok) {                                /* keyed down early: this block is not whole */
        for (int b = 0; b < NB; b++) m->s1[b] = m->s2[b] = 0;
        m->hc = ONE;
        m->hs = 0;
        break;
      }
      block_end(api, m);
    }
  } else {
    m->on[ku] = -6;
  }
  api->mic(UM_MIC_CLOSE, 0, 0);
  api->fd_write(0x18, r18);
  api->fd_write(0x7D, r7d);
  if (last && api->tx_pa(0) == 0) {
    um_wait_us(api, 300000u);
    cw(api);
  }
  api->tx_off();
  return 0;
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  mem_t *m = (mem_t *)ram;
  char *p;
  if (ram_len < sizeof(mem_t)) return 1;
  if (api->level < 2) {
    api->say("mt below level 2");
    return -1;
  }
  REG(0xE000EDFCu) |= 1u << 24;                /* the cycle counter, as tonelvl.c starts it */
  REG(0xE0001000u) |= 1u;
  api->tune(BENCH_HZ, 1);
  um_wait_us(api, 200000u);
  p = um_int(um_put(m->ln, "mt start level="), (int32_t)api->level);
  p = um_int(um_put(p, " hz="), (int32_t)BENCH_HZ);
  um_half_db(um_put(p, " rssi="), um_rssi2(api));
  api->say(m->ln);
  light(1);
  screen("MIC TONES", "1 UNPLUG", "  CABLE", "2 PLAY", "  CHORD", "3 PRESS", "  ANY KEY");
  um_int(um_put(m->ln, "ARM ready name=UV21_MIC_TONES go=ANY dtmf=-1 cue=0 wait_s="), (int32_t)WAIT_S);
  api->say(m->ln);
  uint32_t t_arm = api->ms();
  if (!wait_go(api, m, WAIT_S, 0)) {
    api->say("ARM no via=timeout");
    screen("MIC TONES", "NO GO", "", "NOTHING", "SENT", "", "");
    return -3;
  }
  um_int(um_put(m->ln, "ARM go via=key s="), (int32_t)((api->ms() - t_arm) / 1000u));
  api->say(m->ln);
  screen("MIC TONES", "TAKING", "", "", "", "KEEP", "PLAYING");
  um_wait_us(api, 1000000u);                    /* the key's click dies away */
  uint16_t r18 = api->fd_read(0x18), r7d = api->fd_read(0x7D);
  int rc = 0;
  for (int ku = 0; ku < KU_N && !rc; ku++) {
    if (ku) {
      uint32_t t = api->ms();
      while (api->ms() - t < GAP_MS) api->delay_us(10000);
    }
    rc = key_up(api, m, ku, r18, r7d);
  }
  screen("MIC TONES", rc ? "STOPPED" : "DONE", "", "PLUG CABLE", "BACK IN", "THEN PRESS", "ANY KEY");
  results(api, m);
  wait_go(api, m, DONE_S, 1);
  um_wait_us(api, 1500000u);                    /* the cable settled */
  results(api, m);
  screen("MIC TONES", "DONE", "", "", "", "", "");
  return rc ? rc : 0x77;
}
