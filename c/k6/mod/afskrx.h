/* afskrx.h: Bell 202 AFSK (1200 baud, AX.25 frames) received through the FD6818's plain FSK
 * receiver used as a sampler of the audio: blowfang's c/k6/mod/aprsclk.c FSK_PLAIN receiver
 * (aprsdfsk, docs/k6-aprs-clock.md: 137 of 140 clean bench packets), taken out of that module
 * as a service a caller runs between its own work, for pigrx.c -D PIG_AFSK=1 (PigAlarm's
 * cross-band repeater, 145.750 MHz). The slicer, the FIFO read by the chip's clock and the HDLC
 * decoder are aprsclk.c's, with its constants and its comments' reasons; what is left out: the
 * APRS clock, the screen, the ladder settings (DF_SET), the minute lines.
 *
 *   afr_start(api, s)   after the tune: the FSK set up, the first search for a sync word
 *   afr_poll(api, s)    one pass, no waiting (reads up to the FIFO's 8 words): 1 when s->fr holds
 *                       a frame with a good FCS (s->len bytes, the FCS included). Call it at
 *                       least every 10 ms while listening: the FIFO holds 27 ms.
 *   afr_seek(api, s)    the search started again (after the caller left it for longer)
 *   afr_stop(api, s)    the FSK registers back as afr_start found them
 *
 * State lives in the caller's afr_t (in the scratch: 330 bytes or so).
 * SPDX-License-Identifier: MIT */
#ifndef PIG_AFSKRX_H
#define PIG_AFSKRX_H
#include <stdint.h>

#define AFR_MAXF 120     /* the longest frame kept, the FCS included */
#define AFR_CFG 0x00E9u  /* REG_58: the plain FSK receiver */
#define AFR_CTRL 0x00F0u /* REG_59: REG_5A alone, a sync word of two bytes */
#define AFR_SYNC_SP 0xAAAAu /* 2200 Hz: flags whose long tone is the space */
#define AFR_SYNC_MK 0x3333u /* 1200 Hz: the others */
#define AFR_AGAIN 29u    /* ms a sync word's turn */
#define AFR_IDLE_BITS 40 /* line bits outside a frame: the packet is over (aprsclk's FSK_IDLE) */
#define AFR_LAG 3        /* words the reads stay behind the chip (its FIFO holds 8) */
#define AFR_WORD 190     /* a word in the slicer's units, about */
#define AFR_KQ 1352      /* units a 100 us tick, x 256 (44 units are 1/1200 s) */
#define AFR_KQD 68       /* and what is learnt kept within 5% */
#define AFR_CALW 96u     /* words into a packet: the FIFO read empty to learn the clock */
#define AFR_WORDS 1000u  /* the chip's packet is 1024 words */
#define AFR_T 44         /* a line bit, in the slicer's units */
#define AFR_SP 12        /* an interval of one sample: a half cycle of 2200 Hz */
#define AFR_MK 22        /* of two: a half cycle of 1200 Hz */
#define AFR_BIAS 3       /* added to a mark run and its space run, until the flags have said */
#define AFR_FLAGS 6      /* flags before their mean is the bias */
#define AFR_BIAS_MAX 9
#define AFR_TURN 3       /* a change of tone */
#define AFR_SIDLE 8      /* samples without a transition: no tone of Bell 202 */
#define AFR_QUIET 64     /* and this many: the packet is over */
#define AFR_DROPS 3u     /* reads that fell behind in a packet: more, and its clock is not kept */
#define AFR_MISS 8u      /* packets in a row without a frame: the clock learnt is forgotten */
#define AFR_NSV 9

static const uint8_t AFR_SAVED[AFR_NSV] = {
    0x58,
    0x59,
    0x5A,
    0x5B,
    0x5C,
    0x5D,
    0x5E,
    0x72,
    0x3F,
};

typedef struct {
  uint16_t sv[AFR_NSV];
  uint16_t fifo[8];
  uint8_t fr[AFR_MAXF];
  int len, ready;
  /* HDLC */
  uint32_t sr, bb, nbits;
  int in, idle, mlast;
  /* the slicer */
  int32_t dlast, dn, dtone, ddur, dmd, dclk, dhold, dbias, dacc, dnf, dct;
  /* the FIFO by the chip's clock */
  uint32_t prev, tseek, tk0, rn, sy, kq, ncal, kq0, ncal0, miss, got, eq, drop, ok0;
  int32_t off;
  int left, cald;
  uint32_t ok, bad, pre, fake;
} afr_t;

static int afr_crc_ok(const uint8_t *b, int n) {
  uint32_t c = 0xFFFF;
  for (int i = 0; i < n; i++) {
    c ^= b[i];
    for (int j = 0; j < 8; j++) c = (c >> 1) ^ (0x8408u & (0u - (c & 1)));
  }
  return c == 0xF0B8;
}

/* one bit out of the NRZI decoder; a good frame stays in fr[] (ready) until the caller takes it */
static void afr_hdlc(afr_t *s, uint32_t bit) {
  uint32_t sr = s->sr = (s->sr << 1) | bit;
  if ((sr & 0xFF) == 0x7E) {
    if (s->ready) { /* a frame waits for the caller: fr[] and len stay as they are */
      s->in = 0;
      return;
    }
    if (s->in && s->len >= 18) {
      if (afr_crc_ok(s->fr, s->len)) {
        s->ok++, s->ready = 1, s->in = 0;
        return;
      }
      s->bad++;
    }
    s->in = 1, s->len = 0, s->bb = 0x80, s->nbits = 0;
    return;
  }
  if ((sr & 0x7F) == 0x7F) {
    s->in = 0;
    return;
  }
  if (!s->in) return;
  s->nbits++;
  if ((sr & 0x3F) == 0x3E) return; /* a stuffed zero */
  if (bit) s->bb |= 0x100;
  if (s->bb & 1) {
    if (s->len >= AFR_MAXF) s->in = 0;
    else s->fr[s->len++] = (uint8_t)(s->bb >> 1);
    s->bb = 0x80;
  } else s->bb >>= 1;
}

static uint32_t afr_div(uint32_t n, uint32_t d) { /* the M0 has no divide */
  uint32_t q = 0, b = 1;
  if (!d) return 0;
  while (d < n && !(d & 0x80000000u)) d <<= 1, b <<= 1;
  while (b) {
    if (n >= d) n -= d, q |= b;
    d >>= 1, b >>= 1;
  }
  return q;
}

static void afr_bits(afr_t *s, int32_t tone, int32_t n) {
  while (n-- > 0) {
    afr_hdlc(s, (uint32_t)(tone == s->mlast));
    s->mlast = tone;
    s->idle = s->in ? 0 : s->idle + 1;
  }
}

/* a run of one tone ends: a space run goes out, and before it the mark run held back */
static void afr_end(afr_t *s) {
  int32_t ns, nm;
  if (s->dtone) {
    s->dmd = s->ddur;
    return;
  }
  ns = (int32_t)afr_div((uint32_t)s->ddur + AFR_T / 2, AFR_T);
  if (ns < 1) ns = 1;
  if (s->dmd >= 0) {
    int32_t tot = s->dmd + s->ddur;
    nm = (int32_t)afr_div((uint32_t)(tot + s->dbias) + AFR_T / 2, AFR_T) - ns;
    if (nm < 1) nm = 1;
    if (nm + ns == 8 && (ns == 7 || ns == 1)) { /* a flag */
      s->dacc += 8 * AFR_T - tot;
      if (++s->dnf >= AFR_FLAGS) {
        tot = s->dacc > 0 ? (int32_t)afr_div((uint32_t)s->dacc, (uint32_t)s->dnf) : 0;
        s->dbias = tot > AFR_BIAS_MAX ? AFR_BIAS_MAX : tot;
      }
    }
    afr_bits(s, 1, nm);
    s->dmd = -1;
  }
  afr_bits(s, 0, ns);
}

/* one bit of the chip's */
static void afr_sample(afr_t *s, int32_t b) {
  int32_t t, d;
  if (b == s->dlast) {
    if (++s->dn > AFR_SIDLE) s->dclk += AFR_T / 4;
    if (s->dn == AFR_SIDLE) { /* silence: what is held goes out, a mark run by itself */
      s->dclk += AFR_SIDLE * (AFR_T / 4);
      if (s->dhold) afr_end(s), s->dtone = 0, s->ddur = AFR_SP, s->dhold = 0;
      afr_end(s);
      if (s->dmd >= 0) {
        d = (int32_t)afr_div((uint32_t)(s->dmd + s->dbias) + AFR_T / 2, AFR_T);
        afr_bits(s, 1, d < 1 ? 1 : d);
        s->dmd = -1;
      }
      s->dtone = 1, s->ddur = 0, s->dct = 1;
    }
    return;
  }
  if (s->dn < AFR_SIDLE) {
    t = s->dn >= 2;
    d = s->dn == 1 ? AFR_SP : s->dn == 2 ? AFR_MK : s->dn * (AFR_T / 4);
    s->dclk += d;
    if (t != s->dct) s->dct = t, s->dclk += AFR_TURN;
    if (s->dhold) { /* the sample held: the mark's if the mark goes on, else the space run's first */
      s->dhold = 0;
      if (t) s->ddur += AFR_MK;
      else afr_end(s), s->dtone = 0, s->ddur = AFR_SP;
    }
    if (t == s->dtone) s->ddur += d;
    else if (!t && s->ddur) s->dhold = 1;
    else afr_end(s), s->dtone = t, s->ddur = d;
  }
  s->dlast = b, s->dn = 1;
}

static void afr_word(afr_t *s, uint32_t v, uint32_t rn) {
  s->fifo[rn & 7] = (uint16_t)v;
  for (uint32_t i = 16; i--;) afr_sample(s, (int32_t)((v >> i) & 1));
}

static void afr_arm(const k6_api_t *api) {
  api->fd_write(0x59, AFR_CTRL | 0x4000);
  api->fd_write(0x59, AFR_CTRL | 0x1000);
  api->fd_write(0x02, 0);
}

/* the search for a sync word started again, with the other one (the modem off and on: arming
   alone does not end a packet the chip is in) */
static void afr_seek(const k6_api_t *api, afr_t *s) {
  uint32_t w = 0;
  s->sy ^= 1;
  api->fd_write(0x5A, s->sy ? AFR_SYNC_MK : AFR_SYNC_SP);
  api->fd_write(0x59, 0);
  api->fd_write(0x58, 0);
  api->fd_write(0x58, AFR_CFG);
  afr_arm(api);
  api->delay_us(2000);
  afr_arm(api);
  for (int i = 0; i < 8; i++) w = api->fd_read(0x5F);
  s->prev = (w & 0xFF) << 8 | w >> 8;     /* what the FIFO gives when empty */
  s->left = 0;
  s->tseek = api->ms();
}

static void afr_start(const k6_api_t *api, afr_t *s) {
  uint8_t *z = (uint8_t *)s;
  for (unsigned i = 0; i < sizeof *s; i++) z[i] = 0;
  for (int i = 0; i < AFR_NSV; i++) s->sv[i] = (uint16_t)api->fd_read(AFR_SAVED[i]);
  s->sy = 1, s->kq = s->kq0 = AFR_KQ;
  api->fd_write(0x3F, 0);
  api->fd_write(0x59, 0);
  api->fd_write(0x58, 0);
  api->fd_write(0x5B, 0xAAAA);  /* no part of a sync word of two bytes */
  api->fd_write(0x72, 0xC195);  /* 4800 baud x 10.32444 */
  api->fd_write(0x5C, 0x5625);  /* no CRC of the chip's */
  api->fd_write(0x5D, 0xFFE0);  /* 2048 bytes */
  api->fd_write(0x5E, 0x0204);
  afr_seek(api, s);
}

static void afr_stop(const k6_api_t *api, afr_t *s) {
  for (int i = 0; i < AFR_NSV; i++) api->fd_write(AFR_SAVED[i], s->sv[i]);
  api->fd_write(0x02, 0);
}

/* a packet of the chip's is over: what its clock taught kept or not (aprsclk.c's reasons) */
static void afr_over(afr_t *s) {
  if (s->ok == s->ok0 || s->drop > AFR_DROPS) s->kq = s->kq0, s->ncal = s->ncal0;
  if (s->ok != s->ok0) s->miss = 0;
  else if (s->got >= 40u && ++s->miss >= AFR_MISS) s->kq = s->kq0 = AFR_KQ, s->ncal = 0, s->miss = 0;
  if (s->got < 40u && s->ok == s->ok0) s->fake++;
  else s->pre++;
  s->left = 0;
}

static int afr_poll(const k6_api_t *api, afr_t *s) {
  uint32_t now = api->ms(), n = 8;
  int over = 0;
  if (s->ready) return 1;
  if (api->fd_read(0x02) & 0x3002) api->fd_write(0x02, 0);
  while (n-- && !over && !s->ready) {
    /* its low byte was on the air first, each byte's top bit first; the chip's clock since the
       packet's first word, in the slicer's units, against what the words taken so far took */
    uint32_t w, v;
    uint32_t tk = (api->ticks() - s->tk0) & 0xFFFF;
    int32_t el = (int32_t)((tk * s->kq) >> 8);
    if (s->left && el - s->dclk < s->off && (s->cald || s->got < AFR_CALW)) break;
    w = api->fd_read(0x5F), v = (w & 0xFF) << 8 | w >> 8;
    if (!s->left) {
      if (v == s->prev) break;        /* a look: the empty FIFO gives the same word again */
      s->left = 1, s->got = 0, s->eq = 0, s->drop = 0, s->rn = 0, s->ok0 = s->ok;
      s->tk0 = api->ticks(), s->off = (AFR_LAG - 1) * AFR_WORD;
      s->cald = s->ncal >= 4 && (s->pre & 7), s->kq0 = s->kq, s->ncal0 = s->ncal;
      s->in = 0, s->sr = 0, s->idle = 0;
      s->dlast = 0, s->dn = AFR_SIDLE, s->dtone = 1, s->ddur = 0, s->dmd = -1, s->dclk = 0;
      s->dhold = 0, s->dbias = AFR_BIAS, s->dacc = 0, s->dnf = 0, s->dct = 1;
    } else {
      /* a word that is the one eight before: the empty FIFO's, or a real one like it. Read
         again: the same is the empty FIFO; anything else is the next word */
      uint32_t w2 = ~w;
      while (s->rn >= 8 && v == s->fifo[s->rn & 7]) {
        w2 = api->fd_read(0x5F);
        s->eq++;
        if (w2 == w) break;
        afr_word(s, v, s->rn++);
        s->got++;
        w = w2, v = (w & 0xFF) << 8 | w >> 8, w2 = ~w;
      }
      if (w2 == w) {
        /* the chip has made the words taken: the MCU's clock against the chip's */
        s->drop++, s->cald = 1;
        if (s->got >= AFR_CALW - 32 && s->in) {
          uint32_t m = afr_div((uint32_t)(s->dclk - AFR_WORD / 2) << 8, tk + 10);
          if (m < AFR_KQ - AFR_KQD) m = AFR_KQ - AFR_KQD;
          if (m > AFR_KQ + AFR_KQD) m = AFR_KQ + AFR_KQD;
          s->kq = s->ncal++ ? (s->kq + m) >> 1 : m;
          el = (int32_t)((tk * s->kq) >> 8);
        }
        s->off = el - s->dclk + AFR_LAG * AFR_WORD;
        break;
      }
    }
    afr_word(s, v, s->rn++);
    s->prev = v, s->got++;
    over = s->idle >= AFR_IDLE_BITS || s->dn >= AFR_QUIET || s->got >= AFR_WORDS;
  }
  if (s->left && (over || s->ready)) {
    afr_over(s);
    afr_seek(api, s);
  } else if (!s->left && now - s->tseek >= AFR_AGAIN) {
    afr_seek(api, s);
  }
  return s->ready;
}
#endif
