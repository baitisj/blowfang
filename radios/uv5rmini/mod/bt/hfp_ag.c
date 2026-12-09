/* bt/hfp_ag.c: the headset host (bt/hfp_ag.h has the calls and what it does).
 * One file, no allocation, a few kilobytes of state. Written here from the specifications named
 * in hfp_ag.h.
 * SPDX-License-Identifier: MIT */
#include <string.h>
#include "hfp_ag.h"

#define HAG_NAME "BLOWFANG MINI"
#define HAG_COD 0x400204u                         /* telephony service, phone, cellular */
#define HAG_LAP 0x9E8B33u                         /* the general inquiry access code */
#define HAG_INQ_LEN 4                             /* x 1.28 s */
#define HAG_AG_FEAT_S "4"                         /* +BRSF: voice recognition (bit 2) */
#define HAG_SDP_FEAT 0x0004u                      /* the record's features: voice recognition */
#define HAG_CHAN 2                                /* our RFCOMM server channel (AG record) */
#define HAG_MTU 672u                              /* L2CAP, the least every device takes */
#define HAG_N1 127u                               /* RFCOMM frame size we offer */
#define HAG_OB 224                                /* the longest answer (+CIND=? and OK) */
#define HAG_CREDITS 7u                            /* RFCOMM credits we hand out at a time */
#define HAG_STEP_MS 20000u                        /* the most a step may take */
#define HAG_PAGE_MS 12000u
#define HAG_GRACE_MS 1500u                        /* a headset that called us may open HFP itself */
#define HAG_BYE_MS 2000u                          /* after the peer closes RFCOMM, it may end the link */
#ifndef HAG_DIAL_BACK
#define HAG_DIAL_BACK 1                           /* 0: never SDP/RFCOMM to a device that called us */
#endif
#define HAG_RETRY_MS 5000u
#define HAG_ESCO_LEN 240                          /* the most air bytes taken at once */
#ifndef HAG_BEEP_MS                               /* a talk's voice link: a 1 kHz beep in the earpiece */
#define HAG_BEEP_MS 120                           /* when the headset's first packet comes (0: none): */
#endif                                            /* its microphone is on from then, about 0.8 s after */
#define NONE 0xFFFFu

enum { CH_FREE, CH_WAIT, CH_CONF, CH_OPEN };
enum { L_SDP_OUT, L_RFCOMM, L_SDP_IN, L_N };
enum { RF_OFF, RF_MUX, RF_PN, RF_DLC, RF_OPEN };

typedef struct {
  uint8_t st, cfg_out, cfg_in, out;               /* out: we asked for it */
  uint16_t psm, lcid, rcid, rmtu;
} hag_ch_t;

static const hag_ctrl_t *C;
static const uint8_t *own_addr;
static struct {
  uint8_t st, have_key, bond[6], key[16];
  uint8_t peer[6], called, encrypted;            /* called: the headset made the link */
  uint16_t h, sco;
  uint32_t t_st, t_grace, t_bye;                 /* t_bye: the peer hung up; drop the link then */
  /* inquiry: the strongest audio device heard */
  uint8_t best[6], best_psrm, have_best;
  int8_t best_rssi;
  uint16_t best_clk;
  /* L2CAP */
  uint8_t ident;
  hag_ch_t ch[L_N];
  uint8_t rx[HAG_MTU + 8];
  uint16_t rx_n, rx_want;
  /* SDP */
  uint16_t sdp_tid;
  uint8_t sdp_cont[17], hf_chan;
  uint16_t hf_feat_sdp;
  uint8_t sdp_acc[256];
  uint16_t sdp_acc_n;
  /* RFCOMM */
  uint8_t rf, rf_init, rf_dlci, rf_msc_out, rf_msc_in, rf_tx_cred, rf_rx_cred;
  uint16_t rf_n1;
  /* HFP */
  char at[80], ob[HAG_OB];                        /* a line in; the answer going out */
  uint8_t at_n, slc, ob_n, pend_n;
  uint8_t talking;                                 /* a TALK event given, its STOP not yet */
  char pend[HAG_OB];                              /* what waits for credits */
  uint32_t hf_feat;
  /* to the module */
  uint8_t evq[8], ev_h, ev_t;
  /* audio */
  cvsd_dec_t dec;
  int16_t pcm[HAG_PCM_N];
  uint32_t pcm_h, pcm_t, esco_in, esco_lost, n_esco;
  uint8_t idle[HAG_ESCO_LEN];
#ifdef HAG_TONE
  cvsd_enc_t tone_enc;                             /* the test tone the radio sends back */
  uint8_t tone_ph;
#endif
#if HAG_BEEP_MS > 0
  cvsd_enc_t beep_enc;
  uint16_t beep_n;                                 /* samples of the beep still to go */
  uint8_t beep_ph, beep_air[HAG_ESCO_LEN];
#endif
#ifdef HAG_PLAY
  cvsd_enc_t enc;                                  /* the module's audio to the headset (hag_play) */
  int16_t out[HAG_OUT_N];
  uint32_t out_h, out_t, out_under;
  uint8_t playing, play_air[HAG_ESCO_LEN];
#endif
} S;

/* ---- small helpers ---- */
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wbe16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }

static void say(const char *s) { if (C->say) C->say(s); }
static void sayx(const char *s, uint32_t v) {      /* "s" and v in hex */
  char b[48];
  unsigned n = 0, i;
  while (s[n] && n < 36) { b[n] = s[n]; n++; }
  for (i = 0; i < 8; i++) b[n + i] = "0123456789ABCDEF"[v >> (28 - 4 * i) & 15u];
  b[n + 8] = 0;
  say(b);
}
static void ev(uint8_t e) {
  if (e == HAG_EV_TALK) S.talking = 1;
  if (e == HAG_EV_STOP) S.talking = 0;
  if ((uint8_t)(S.ev_h + 1u) % 8u == S.ev_t) return;
  S.evq[S.ev_h] = e;
  S.ev_h = (uint8_t)((S.ev_h + 1u) % 8u);
}
static void set_st(uint8_t st) {
  if (S.st != st) sayx("hag st=", st);
  S.st = st;
  S.t_st = C->now_ms();
}

/* ---- L2CAP ---- */
static void acl_send(uint16_t cid, const uint8_t *d, int n) {
  uint8_t *p;
  if (S.h == NONE || !C->get_tx_packet_buffer) return;
  p = C->get_tx_packet_buffer(n + 8);
  if (!p) { say("hag tx full"); return; }
  wr16(p, (uint16_t)(S.h | 0x2000u));             /* PB 10: first, flushable */
  wr16(p + 2, (uint16_t)(n + 4));
  wr16(p + 4, (uint16_t)n);
  wr16(p + 6, cid);
  memcpy(p + 8, d, (unsigned)n);
  C->send_packet(p, n + 8);
}
static void sig(uint8_t code, uint8_t id, const uint8_t *d, int n) {
  uint8_t b[24];
  b[0] = code;
  b[1] = id;
  wr16(b + 2, (uint16_t)n);
  if (n) memcpy(b + 4, d, (unsigned)n);
  acl_send(1, b, n + 4);
}
static uint8_t next_ident(void) {
  if (!++S.ident) S.ident = 1;
  return S.ident;
}
static hag_ch_t *ch_lcid(uint16_t lcid) {
  for (int i = 0; i < L_N; i++)
    if (S.ch[i].st != CH_FREE && S.ch[i].lcid == lcid) return &S.ch[i];
  return 0;
}
static void ch_config(hag_ch_t *c) {             /* our configure request: our MTU */
  uint8_t d[8];
  wr16(d, c->rcid);
  wr16(d + 2, 0);
  d[4] = 1; d[5] = 2;
  wr16(d + 6, HAG_MTU);
  sig(0x04, next_ident(), d, 8);
  c->cfg_out = 1;
}
static void l2_open(int which, uint16_t psm) {
  hag_ch_t *c = &S.ch[which];
  uint8_t d[4];
  memset(c, 0, sizeof *c);
  c->st = CH_WAIT;
  c->out = 1;
  c->psm = psm;
  c->lcid = (uint16_t)(0x40 + which);
  c->rmtu = 672;
  wr16(d, psm);
  wr16(d + 2, c->lcid);
  sig(0x02, next_ident(), d, 4);
}
static void l2_close(int which) {
  hag_ch_t *c = &S.ch[which];
  uint8_t d[4];
  if (c->st == CH_FREE) return;
  wr16(d, c->rcid);
  wr16(d + 2, c->lcid);
  sig(0x06, next_ident(), d, 4);
  c->st = CH_FREE;
}
static void ch_up(hag_ch_t *c);
static void hung_up(void);
static void sig_in(const uint8_t *p, int n) {
  while (n >= 4) {
    uint8_t code = p[0], id = p[1], r[16];
    uint16_t len = rd16(p + 2);
    const uint8_t *d = p + 4;
    hag_ch_t *c;
    if (len + 4 > n) return;
    switch (code) {
      case 0x02: {                                 /* connection request */
        uint16_t psm = rd16(d), scid = rd16(d + 2);
        int which = psm == 1 ? L_SDP_IN : psm == 3 ? L_RFCOMM : -1;
        wr16(r + 2, scid);
        wr16(r + 6, 0);
        if (which < 0 || S.ch[which].st != CH_FREE) {
          wr16(r, 0);
          wr16(r + 4, which < 0 ? 2 : 4);          /* PSM not supported / no resources */
          sig(0x03, id, r, 8);
          break;
        }
        c = &S.ch[which];
        memset(c, 0, sizeof *c);
        c->st = CH_CONF;
        c->psm = psm;
        c->lcid = (uint16_t)(0x40 + which);
        c->rcid = scid;
        c->rmtu = 672;
        wr16(r, c->lcid);
        wr16(r + 4, 0);
        sig(0x03, id, r, 8);
        ch_config(c);
        break;
      }
      case 0x03:                                   /* connection response */
        c = ch_lcid(rd16(d + 2));
        if (!c || c->st != CH_WAIT) break;
        if (rd16(d + 4) == 1) break;               /* pending */
        if (rd16(d + 4) != 0) { c->st = CH_FREE; sayx("hag l2 refused psm=", c->psm); break; }
        c->rcid = rd16(d);
        c->st = CH_CONF;
        ch_config(c);
        break;
      case 0x04: {                                 /* configure request: take all, note MTU */
        int k = 4;
        c = ch_lcid(rd16(d));
        if (!c) break;
        while (k + 2 <= len) {
          uint8_t t = d[k] & 0x7Fu, l = d[k + 1];
          if (t == 1 && l == 2) c->rmtu = rd16(d + k + 2);
          k += 2 + l;
        }
        wr16(r, c->rcid);
        wr16(r + 2, 0);
        wr16(r + 4, 0);
        sig(0x05, id, r, 6);
        c->cfg_in = 1;
        if (c->cfg_out == 2) ch_up(c);
        break;
      }
      case 0x05:                                   /* configure response */
        c = ch_lcid(rd16(d));
        if (!c) break;
        c->cfg_out = 2;
        if (c->cfg_in) ch_up(c);
        break;
      case 0x06:                                   /* disconnection request */
        wr16(r, rd16(d));
        wr16(r + 2, rd16(d + 2));
        sig(0x07, id, r, 4);
        c = ch_lcid(rd16(d));
        if (c) {
          c->st = CH_FREE;
          if (c == &S.ch[L_RFCOMM]) hung_up();
        }
        break;
      case 0x08:                                   /* echo */
        sig(0x09, id, 0, 0);
        break;
      case 0x0A: {                                 /* information request */
        uint16_t t = rd16(d);
        memset(r, 0, sizeof r);
        wr16(r, t);
        if (t == 2) { sig(0x0B, id, r, 8); break; }              /* no extended features */
        if (t == 3) { r[4] = 2; sig(0x0B, id, r, 12); break; }   /* signalling channel only */
        wr16(r + 2, 1);
        sig(0x0B, id, r, 4);
        break;
      }
      default:
        break;
    }
    p += 4 + len;
    n -= 4 + len;
  }
}

/* ---- SDP: our Audio Gateway record, and the client for the headset's ---- */
static const uint8_t ag_rec[] = {
  0x09, 0x00, 0x00, 0x0A, 0x00, 0x01, 0x00, 0x00,                           /* handle */
  0x09, 0x00, 0x01, 0x35, 0x06, 0x19, 0x11, 0x1F, 0x19, 0x12, 0x03,         /* AG, audio */
  0x09, 0x00, 0x04, 0x35, 0x0C, 0x35, 0x03, 0x19, 0x01, 0x00,               /* L2CAP */
  0x35, 0x05, 0x19, 0x00, 0x03, 0x08, HAG_CHAN,                             /* RFCOMM */
  0x09, 0x00, 0x05, 0x35, 0x03, 0x19, 0x10, 0x02,                           /* browse */
  0x09, 0x00, 0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x1E, 0x09, 0x01, 0x07,   /* HFP 1.7 */
  0x09, 0x01, 0x00, 0x25, 0x0D,                                             /* name */
  'V', 'o', 'i', 'c', 'e', ' ', 'g', 'a', 't', 'e', 'w', 'a', 'y',
  0x09, 0x03, 0x01, 0x08, 0x00,                                             /* network: none */
  0x09, 0x03, 0x11, 0x09, (uint8_t)(HAG_SDP_FEAT >> 8), (uint8_t)HAG_SDP_FEAT,
};
static const uint16_t ag_uuids[] = {
  0x111F,
  0x1203,
  0x0100,
  0x0003,
  0x1002,
  0x111E,
};

/* a data element's header: its whole size (header included) in *all, the body's start back */
static int de(const uint8_t *p, int n, int *all) {
  int sz = p[0] & 7, h = 1, body;
  if (n < 1) return -1;
  if (sz < 5) body = (p[0] >> 3) == 0 ? 0 : (1 << sz);
  else if (sz == 5 && n >= 2) { body = p[1]; h = 2; }
  else if (sz == 6 && n >= 3) { body = be16(p + 1); h = 3; }
  else return -1;
  *all = h + body;
  return *all <= n ? h : -1;
}
static uint16_t uuid16(const uint8_t *p) {       /* a UUID element as 16 bits (base UUIDs) */
  if (p[0] == 0x19) return be16(p + 1);
  if (p[0] == 0x1A) return be16(p + 3);
  if (p[0] == 0x1C) return be16(p + 3);
  return 0;
}
static int pattern_ok(const uint8_t *p, int n) { /* every UUID asked for is in our record */
  int all, h = de(p, n, &all), k, a2, found = 0;
  if (h < 0) return 0;
  for (k = h; k < all; k += a2) {
    uint16_t u;
    int i, hit = 0;
    if (de(p + k, all - k, &a2) < 0) return 0;
    u = uuid16(p + k);
    for (i = 0; i < (int)(sizeof ag_uuids / sizeof ag_uuids[0]); i++) hit |= ag_uuids[i] == u;
    if (!hit) return 0;
    found = 1;
  }
  return found;
}
/* our record's attributes inside the asked ranges, as a sequence, into o; its size back */
static int rec_attrs(const uint8_t *ids, int n, uint8_t *o) {
  int all, h = de(ids, n, &all), k = 0, i = 0;
  uint8_t tmp[sizeof ag_rec];
  if (h < 0) return -1;
  while (i < (int)sizeof ag_rec) {
    uint16_t id = be16(ag_rec + i + 1);
    int a2, len, j, want = 0;
    de(ag_rec + i + 3, (int)sizeof ag_rec - i - 3, &a2);
    len = 3 + a2;
    for (j = h; j < all;) {
      int b2;
      if (de(ids + j, all - j, &b2) < 0) return -1;
      if (ids[j] == 0x09) want |= be16(ids + j + 1) == id;
      if (ids[j] == 0x0A) want |= id >= be16(ids + j + 1) && id <= be16(ids + j + 3);
      j += b2;
    }
    if (want) { memcpy(tmp + k, ag_rec + i, (unsigned)len); k += len; }
    i += len;
  }
  o[0] = 0x35;
  o[1] = (uint8_t)k;
  memcpy(o + 2, tmp, (unsigned)k);
  return k + 2;
}
static void sdp_send(uint8_t pdu, uint16_t tid, const uint8_t *d, int n) {
  uint8_t b[200];
  if (n + 5 > (int)sizeof b) return;
  b[0] = pdu;
  wbe16(b + 1, tid);
  wbe16(b + 3, (uint16_t)n);
  memcpy(b + 5, d, (unsigned)n);
  acl_send(S.ch[L_SDP_IN].rcid, b, n + 5);
}
static void sdp_error(uint16_t tid, uint16_t code) {
  uint8_t d[2];
  wbe16(d, code);
  sdp_send(0x01, tid, d, 2);
}
/* answer bytes, cut to the client's maximum with our continuation state (offset, 2 bytes) */
static void sdp_answer(uint8_t pdu, uint16_t tid, const uint8_t *full, int len, int max,
                       const uint8_t *cont) {
  uint8_t d[180];
  int off = cont[0] == 2 ? be16(cont + 1) : 0, take;
  if (max > 150) max = 150;
  if (off > len) { sdp_error(tid, 5); return; }
  take = len - off < max ? len - off : max;
  wbe16(d, (uint16_t)take);
  memcpy(d + 2, full + off, (unsigned)take);
  if (off + take < len) { d[2 + take] = 2; wbe16(d + 3 + take, (uint16_t)(off + take)); take += 3; }
  else d[2 + take] = 0;
  sdp_send(pdu, tid, d, take + 3);
}
static void sdp_server(const uint8_t *p, int n) {
  uint8_t full[sizeof ag_rec + 8];
  uint16_t tid;
  int all, k, len;
  if (n < 5) return;
  tid = be16(p + 1);
  p += 5;
  n -= 5;
  switch (p[-5]) {
    case 0x02:                                     /* service search */
      if (de(p, n, &all) < 0 || all + 3 > n) { sdp_error(tid, 3); return; }
      {
        uint8_t d[10];
        int hit = pattern_ok(p, n);
        wbe16(d, (uint16_t)hit);
        wbe16(d + 2, (uint16_t)hit);
        d[4] = 0x00; d[5] = 0x01; d[6] = 0x00; d[7] = 0x00;
        k = hit ? 8 : 4;
        d[k] = 0;
        sdp_send(0x03, tid, d, k + 1);
      }
      return;
    case 0x04:                                     /* service attribute */
      if (n < 7 || be16(p) != 0x0001 || be16(p + 2) != 0x0000) { sdp_error(tid, 2); return; }
      len = rec_attrs(p + 6, n - 6, full);
      if (len < 0 || de(p + 6, n - 6, &all) < 0) { sdp_error(tid, 3); return; }
      sdp_answer(0x05, tid, full, len, be16(p + 4), p + 6 + all);
      return;
    case 0x06: {                                   /* service search attribute */
      int a2;
      if (de(p, n, &all) < 0 || all + 2 > n || de(p + all + 2, n - all - 2, &a2) < 0) {
        sdp_error(tid, 3);
        return;
      }
      if (pattern_ok(p, n)) {
        uint8_t one[sizeof ag_rec + 8];
        int l1 = rec_attrs(p + all + 2, n - all - 2, one);
        if (l1 < 0) { sdp_error(tid, 3); return; }
        full[0] = 0x35;
        full[1] = (uint8_t)l1;
        memcpy(full + 2, one, (unsigned)l1);
        len = l1 + 2;
      } else {
        full[0] = 0x35;
        full[1] = 0;
        len = 2;
      }
      sdp_answer(0x07, tid, full, len, be16(p + all), p + all + 2 + a2);
      return;
    }
    default:
      sdp_error(tid, 3);
  }
}
static void sdp_ask(void) {                       /* the headset's Hands-Free record */
  uint8_t b[40];
  int k = 0;
  b[k++] = 0x06;
  wbe16(b + k, ++S.sdp_tid); k += 2;
  k += 2;
  b[k++] = 0x35; b[k++] = 0x03; b[k++] = 0x19; b[k++] = 0x11; b[k++] = 0x1E;
  b[k++] = 0x00; b[k++] = 0xF0;                   /* most bytes per answer */
  b[k++] = 0x35; b[k++] = 0x06;
  b[k++] = 0x09; b[k++] = 0x00; b[k++] = 0x04;    /* protocol descriptor list */
  b[k++] = 0x09; b[k++] = 0x03; b[k++] = 0x11;    /* supported features */
  memcpy(b + k, S.sdp_cont, (unsigned)S.sdp_cont[0] + 1u);
  k += S.sdp_cont[0] + 1;
  wbe16(b + 3, (uint16_t)(k - 5));
  acl_send(S.ch[L_SDP_OUT].rcid, b, k);
}
static void rf_connect(void);
static void sdp_client(const uint8_t *p, int n) {
  int take, i;
  if (n < 7 || p[0] != 0x07) { say("hag sdp no answer"); l2_close(L_SDP_OUT); return; }
  take = be16(p + 5);
  if (7 + take + 1 > n) return;
  if (S.sdp_acc_n + take <= (int)sizeof S.sdp_acc) {
    memcpy(S.sdp_acc + S.sdp_acc_n, p + 7, (unsigned)take);
    S.sdp_acc_n = (uint16_t)(S.sdp_acc_n + take);
  }
  i = p[7 + take];                                 /* continuation */
  if (i > 0 && i <= 16 && 7 + take + 1 + i <= n) {
    memcpy(S.sdp_cont, p + 7 + take, (unsigned)i + 1u);
    sdp_ask();
    return;
  }
  for (i = 0; i + 5 <= S.sdp_acc_n; i++) {        /* RFCOMM UUID then its channel */
    const uint8_t *q = S.sdp_acc + i;
    if (q[0] == 0x19 && q[1] == 0x00 && q[2] == 0x03 && q[3] == 0x08) S.hf_chan = q[4];
    if (i + 6 <= S.sdp_acc_n && q[0] == 0x09 && q[1] == 0x03 && q[2] == 0x11 && q[3] == 0x09)
      S.hf_feat_sdp = be16(q + 4);
  }
  l2_close(L_SDP_OUT);
  sayx("hag sdp hf chan=", S.hf_chan);
  if (!S.hf_chan) { C->disconnect(S.h, 0x13); return; }
  if (S.ch[L_RFCOMM].st == CH_FREE) {
    set_st(HAG_RFCOMM);
    l2_open(L_RFCOMM, 3);
  }
}

/* ---- RFCOMM ---- */
static uint8_t fcs(const uint8_t *p, int n) {
  uint8_t c = 0xFF;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = (uint8_t)(c & 1 ? (c >> 1) ^ 0xE0 : c >> 1);
  }
  return (uint8_t)(0xFF - c);
}
/* cmd: a command (SABM, DISC, UIH) or a response (UA, DM); the C/R bit follows from who
 * started the session */
static void rf_frame(uint8_t dlci, uint8_t ctl, int cmd, const uint8_t *d, int n, int credits) {
  /* ctl as sent, P/F included; credits >= 0: a UIH with the credit byte (P/F set here) */
  uint8_t b[HAG_N1 + 8];
  int k = 0, cr = cmd ? S.rf_init : !S.rf_init;
  if (n > (int)HAG_N1) return;
  b[k++] = (uint8_t)(dlci << 2 | cr << 1 | 1);
  b[k++] = (uint8_t)(ctl | (credits >= 0 ? 0x10 : 0));   /* 0xEF -> 0xFF */
  if (n > 127) { b[k++] = (uint8_t)(n << 1); b[k++] = (uint8_t)(n >> 7); }
  else b[k++] = (uint8_t)(n << 1 | 1);
  if (credits >= 0) b[k++] = (uint8_t)credits;
  if (n) memcpy(b + k, d, (unsigned)n);
  k += n;
  b[k] = fcs(b, (ctl & 0xEF) == 0xEF ? 2 : 3);
  acl_send(S.ch[L_RFCOMM].rcid, b, k + 1);
}
static void rf_sabm(uint8_t dlci) { rf_frame(dlci, 0x3F, 1, 0, 0, -1); }  /* P set */
static void rf_ua(uint8_t dlci) { rf_frame(dlci, 0x73, 0, 0, 0, -1); }    /* F set */
static void rf_mcc(uint8_t type, int cmd, const uint8_t *d, int n) {
  uint8_t b[16];
  if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;  /* a long test command: its head comes back */
  b[0] = (uint8_t)(type << 2 | (cmd ? 2 : 0) | 1);
  b[1] = (uint8_t)(n << 1 | 1);
  memcpy(b + 2, d, (unsigned)n);
  rf_frame(0, 0xEF, 1, b, n + 2, -1);
}
static void rf_pn(int cmd, uint8_t cl, uint8_t k) {
  uint8_t d[8];
  d[0] = S.rf_dlci;
  d[1] = cl;
  d[2] = 0;
  d[3] = 0;
  wr16(d + 4, S.rf_n1);
  d[6] = 0;
  d[7] = k;
  rf_mcc(0x20, cmd, d, 8);
}
static void rf_msc(int cmd) {
  uint8_t d[2] = {(uint8_t)(S.rf_dlci << 2 | 3), 0x8D};    /* RTC RTR DV */
  rf_mcc(0x38, cmd, d, 2);
}
static void rf_connect(void) {                    /* we start the session */
  S.rf_init = 1;
  S.rf = RF_MUX;
  S.rf_dlci = (uint8_t)(S.hf_chan << 1);           /* D 0: the responder's server channel */
  rf_sabm(0);
}
static void rf_credit(void) {                     /* credits back, no data: costs no credit */
  rf_frame(S.rf_dlci, 0xEF, 1, 0, 0, HAG_CREDITS - S.rf_rx_cred);
  S.rf_rx_cred = HAG_CREDITS;
}
static void rf_send(const char *s, int n) {      /* in frames of N1, a credit each */
  if (S.rf != RF_OPEN || n <= 0) return;
  while (n > 0) {
    int take = n < S.rf_n1 ? n : S.rf_n1;
    if (!S.rf_tx_cred) {                           /* held until the headset gives credits */
      if (S.pend_n + n <= (int)sizeof S.pend) {
        memmove(S.pend + S.pend_n, s, (unsigned)n);
        S.pend_n = (uint8_t)(S.pend_n + n);
      } else {
        say("hag rf lost");
      }
      return;
    }
    S.rf_tx_cred--;
    if (S.rf_rx_cred < 3) {
      rf_frame(S.rf_dlci, 0xEF, 1, (const uint8_t *)s, take, HAG_CREDITS - S.rf_rx_cred);
      S.rf_rx_cred = HAG_CREDITS;
    } else {
      rf_frame(S.rf_dlci, 0xEF, 1, (const uint8_t *)s, take, -1);
    }
    s += take;
    n -= take;
  }
}
static void rf_open_now(void) {
  if (S.rf == RF_OPEN || !S.rf_msc_in || !S.rf_msc_out) return;
  S.rf = RF_OPEN;
  set_st(HAG_SLC);
  say("hag rfcomm open");
}
/* the peer closed RFCOMM (DISC, DM or the L2CAP channel): the service level connection is gone.
 * The ACL is not dropped at once, so our UA and L2CAP answers get out and the peer can end the
 * link itself; if it has not after HAG_BYE_MS, we do. */
static void hung_up(void) {
  S.rf = RF_OFF;
  S.rf_msc_in = S.rf_msc_out = 0;
  S.ob_n = S.pend_n = 0;
  if (S.sco != NONE) C->disconnect_sync_connection(S.sco, 0x13);
  S.slc = 0;
  if (S.st >= HAG_RFCOMM && !S.t_bye) {
    say("hag hung up");
    S.t_bye = C->now_ms() + HAG_BYE_MS;
    if (!S.t_bye) S.t_bye = 1;
  }
}
static void at_line(const char *l);
static void rf_in(const uint8_t *p, int n) {
  uint8_t dlci, ctl;
  int k = 2, len;
  if (n < 4) return;
  dlci = p[0] >> 2;
  ctl = p[1] & 0xEF;
  len = p[2] >> 1;
  if (!(p[2] & 1)) { len |= p[3] << 7; k++; }
  k++;
  if (ctl == 0xEF && (p[1] & 0x10) && dlci) {     /* credits come first */
    if (k >= n) return;
    S.rf_tx_cred = (uint8_t)(S.rf_tx_cred + p[k]);
    k++;
    if (S.pend_n && S.rf_tx_cred) {
      char t[HAG_OB];
      uint8_t n0 = S.pend_n;
      memcpy(t, S.pend, n0);
      S.pend_n = 0;
      rf_send(t, n0);
    }
  }
  if (k + len + 1 > n) return;
  switch (ctl) {
    case 0x2F:                                     /* SABM */
      if (dlci == 0) { S.rf_init = 0; S.rf = RF_MUX; rf_ua(0); break; }
      S.rf_dlci = dlci;
      rf_ua(dlci);
      S.rf = RF_DLC;
      rf_msc(1);
      S.rf_msc_out = 1;
      break;
    case 0x63:                                     /* UA */
      if (dlci == 0 && S.rf == RF_MUX) {
        S.rf = RF_PN;
        S.rf_n1 = HAG_N1;
        rf_pn(1, 0xF0, HAG_CREDITS);
        S.rf_rx_cred = HAG_CREDITS;
      } else if (dlci == S.rf_dlci && S.rf == RF_PN) {
        S.rf = RF_DLC;
        rf_msc(1);
        S.rf_msc_out = 1;
      }
      break;
    case 0x0F:                                     /* DM */
    case 0x43:                                     /* DISC */
      if (ctl == 0x43) rf_ua(dlci);
      if (dlci == S.rf_dlci || dlci == 0) hung_up();   /* the UA leaves before the link goes */
      break;
    case 0xEF:                                     /* UIH */
      if (dlci == 0 && len >= 2) {                 /* multiplexer control */
        const uint8_t *m = p + k;
        uint8_t type = m[0] >> 2, cmd = m[0] & 2, ml = m[1] >> 1;
        if (ml + 2 > len) break;                   /* a message longer than its frame */
        if (type == 0x20 && ml >= 8) {             /* PN */
          S.rf_n1 = rd16(m + 6) && rd16(m + 6) < HAG_N1 ? rd16(m + 6) : HAG_N1;
          if (cmd) {
            S.rf_dlci = m[2];
            S.rf_tx_cred = m[9];
            rf_pn(0, (m[3] & 0xF0) == 0xF0 ? 0xE0 : 0, HAG_CREDITS);
            S.rf_rx_cred = HAG_CREDITS;
          } else {
            S.rf_tx_cred = m[9];
            rf_sabm(S.rf_dlci);
          }
        } else if (type == 0x38 && ml >= 2) {      /* MSC */
          if (cmd) {
            rf_mcc(0x38, 0, m + 2, 2);
            S.rf_msc_in = 1;
          }
          rf_open_now();
        } else if (type == 0x24 && cmd) {          /* RPN: the same values back */
          rf_mcc(0x24, 0, m + 2, ml);
        } else if (type == 0x14 && cmd) {          /* RLS */
          rf_mcc(0x14, 0, m + 2, ml);
        } else if (type == 0x08 && cmd) {          /* test */
          rf_mcc(0x08, 0, m + 2, ml);
        } else if (cmd) {                          /* not supported */
          uint8_t t = m[0];
          rf_mcc(0x04, 0, &t, 1);
        }
        break;
      }
      if (dlci != S.rf_dlci || S.rf != RF_OPEN) break;
      if (len && S.rf_rx_cred) S.rf_rx_cred--;
      for (int i = 0; i < len; i++) {
        char c = (char)p[k + i];
        if (c == '\r') {
          S.at[S.at_n] = 0;
          if (S.at_n) at_line(S.at);
          S.at_n = 0;
        } else if (c != '\n' && S.at_n < sizeof S.at - 1) {
          S.at[S.at_n++] = c;
        }
      }
      if (S.rf_rx_cred < 3) rf_credit();           /* hand credits back */
      break;
  }
}

/* ---- HFP: the AG's side of the AT exchange ---- */
static void at_out(const char *s) {               /* "\r\n" s "\r\n", into the answer */
  int n = S.ob_n;
  if (n + 4 > (int)sizeof S.ob) return;
  S.ob[n++] = '\r'; S.ob[n++] = '\n';
  while (*s && n < (int)sizeof S.ob - 2) S.ob[n++] = *s++;
  S.ob[n++] = '\r'; S.ob[n++] = '\n';
  S.ob_n = (uint8_t)n;
}
static void at_flush(void) {                      /* one frame for one answer */
  uint8_t n = S.ob_n;
  S.ob_n = 0;
  rf_send(S.ob, n);
}
static int starts(const char *l, const char *p) {
  while (*p) if (*l++ != *p++) return 0;
  return 1;
}
static uint32_t num(const char *s) {
  uint32_t v = 0;
  while (*s >= '0' && *s <= '9') v = v * 10u + (uint32_t)(*s++ - '0');
  return v;
}
static void audio(int on);
static void at_do(const char *l);
static void at_line(const char *l) {
  at_do(l);
  at_flush();
}
static void at_do(const char *l) {
  static const char *const just_ok[] = {
    "AT+VGS=",
    "AT+VGM=",
    "AT+NREC=",
    "AT+BIA=",
    "AT+CMEE=",
    "AT+CLIP=",
    "AT+CCWA=",
    "AT+XAPL=",
    "AT+IPHONEACCEV=",
    "AT+BAC=",
    "AT+BIND",
    "AT+BIEV=",
    "AT+CLCC",
    "AT+CNUM",
    "AT+BTRH?",
    "AT+CHUP",
    "ATA",
    "AT+XEVENT=",
    "AT+CSRSF=",
  };
  unsigned i;
  say(l);
  if (starts(l, "AT+BRSF=")) {
    S.hf_feat = num(l + 8);
    at_out("+BRSF: " HAG_AG_FEAT_S);
  } else if (starts(l, "AT+CIND=?")) {
    at_out("+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),"
           "(\"callheld\",(0-2)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))");
  } else if (starts(l, "AT+CIND?")) {
    at_out("+CIND: 1,0,0,0,5,0,5");
  } else if (starts(l, "AT+CMER=")) {
    at_out("OK");
    if (!S.slc) { S.slc = 1; set_st(HAG_READY); ev(HAG_EV_READY); say("hag slc up"); }
    return;
  } else if (starts(l, "AT+CHLD=?")) {
    at_out("+CHLD: (0,1,2,3)");
  } else if (starts(l, "AT+COPS?")) {
    at_out("+COPS: 0,0,\"BLOWFANG\"");
  } else if (starts(l, "AT+BVRA=")) {
    at_out("OK");
    if (l[8] == '1') { ev(HAG_EV_TALK); audio(1); }
    else { ev(HAG_EV_STOP); audio(0); }
    return;
  } else if (starts(l, "AT+CKPD")) {              /* a headset-profile button */
    at_out("OK");
    if (S.sco == NONE) { ev(HAG_EV_TALK); audio(1); }
    else { ev(HAG_EV_STOP); audio(0); }
    return;
  } else {
    for (i = 0; i < sizeof just_ok / sizeof just_ok[0]; i++)
      if (starts(l, just_ok[i])) { at_out("OK"); return; }
    at_out("ERROR");
    return;
  }
  at_out("OK");
}

/* ---- audio ---- */
static void audio(int on) {
  if (S.h == NONE || !S.slc) return;
  if (on && S.sco == NONE) {
    C->setup_sync_connection(S.h, 8000, 8000, 7, 0x0060, 0xFF, 4);  /* as JieLi's own HFP */
  } else if (!on && S.sco != NONE) {
    C->disconnect_sync_connection(S.sco, 0x13);
  }
}
#ifdef HAG_RAW
static void hag_raw(const uint8_t *p, int n);      /* each voice packet's CVSD bytes, as they came */
#endif
static void esco_poll(void) {
  int n, k;
  uint32_t hash;
  uint8_t *p;
  int16_t tmp[HAG_ESCO_LEN];
  while (C->get_esco_packet && (p = C->get_esco_packet(&n, &hash)) != 0) {
#ifdef HAG_TRACE                                   /* each talk's first packet, then one in 200: size, bytes 0-2 */
    if (S.n_esco % 200u == 0)
      sayx("hag esco ", (uint32_t)n << 24 | (n > 0 ? p[0] : 0u) << 16 | (n > 1 ? p[1] : 0u) << 8 | (n > 2 ? p[2] : 0u));
    S.n_esco++;
#endif
    if (n > 0 && n <= HAG_ESCO_LEN) {
      cvsd_decode(&S.dec, p, tmp, (unsigned)n);    /* a byte is one 8 kHz sample */
#ifdef HAG_RAW
      hag_raw(p, n);                               /* the module's copy of the air bits (mod/hspcm.c) */
#endif
      for (k = 0; k < n; k++) {
        if (S.pcm_h - S.pcm_t >= HAG_PCM_N) { S.esco_lost++; S.pcm_t++; }
        S.pcm[S.pcm_h++ & (HAG_PCM_N - 1)] = tmp[k];
      }
      S.esco_in += (uint32_t)n;
#ifdef HAG_PLAY                                    /* the module's audio, as fast as the headset's comes in */
      if (S.playing) {
        for (k = 0; k < n; k++) {
          if (S.out_t != S.out_h) tmp[k] = S.out[S.out_t++ & (HAG_OUT_N - 1)];
          else tmp[k] = 0, S.out_under++;
        }
        cvsd_encode(&S.enc, tmp, S.play_air, (unsigned)n);
        if (C->send_esco_packet) C->send_esco_packet(0, S.play_air, n);
        C->free_esco_packet(p);
        continue;
      }
#endif
#if HAG_BEEP_MS > 0
      if (S.beep_n) {                              /* talk now: the microphone is live */
        static const int16_t beep8[8] = {0, 4243, 6000, 4243, 0, -4243, -6000, -4243};
        for (k = 0; k < n; k++) tmp[k] = S.beep_n ? (S.beep_n--, beep8[S.beep_ph++ & 7u]) : 0;
        cvsd_encode(&S.beep_enc, tmp, S.beep_air, (unsigned)n);
        if (C->send_esco_packet) C->send_esco_packet(0, S.beep_air, n);
        C->free_esco_packet(p);
        continue;
      }
#endif
#ifdef HAG_TONE                                    /* 1 kHz back instead of silence, to test the way out */
      {
        static const int16_t sine8[8] = {0, 5657, 8000, 5657, 0, -5657, -8000, -5657};
        for (k = 0; k < n; k++) tmp[k] = sine8[S.tone_ph++ & 7u];
        cvsd_encode(&S.tone_enc, tmp, S.idle, (unsigned)n);
      }
#endif
      if (C->send_esco_packet) C->send_esco_packet(0, S.idle, n);   /* silence back */
    }
    C->free_esco_packet(p);
  }
}

/* ---- HCI events ---- */
static int is_peer(const uint8_t *a) { return !memcmp(a, S.peer, 6); }
static void link_reset(void) {
  memset(S.ch, 0, sizeof S.ch);
  S.h = NONE;
  S.sco = NONE;
  S.rf = RF_OFF;
  S.rf_msc_in = S.rf_msc_out = 0;
  S.slc = 0;
  S.encrypted = 0;
  S.called = 0;
  S.hf_chan = 0;
  S.at_n = 0;
  S.ob_n = S.pend_n = 0;                          /* nothing of the last link's AT goes to the next */
  S.talking = 0;
#ifdef HAG_PLAY
  S.playing = 0;
#endif
  S.rx_n = S.rx_want = 0;
  S.t_grace = 0;
  S.t_bye = 0;
}
static void find(void) {                          /* page the bond, or look for a headset */
  link_reset();
  if (S.have_key) {
    memcpy(S.peer, S.bond, 6);
    set_st(HAG_PAGE);
    C->create_connection(S.peer, 0xCC18, 1, 0, 0, 1);
  } else {
    S.have_best = 0;
    S.best_rssi = -128;
    set_st(HAG_FIND);
    C->inquiry(HAG_LAP, HAG_INQ_LEN, 0);
  }
}
static void inq_one(const uint8_t *a, uint8_t psrm, uint32_t cod, uint16_t clk, int8_t rssi) {
  /* each answer: its RSSI (top byte) and class of device, no address */
  sayx("hag inq rssi.cod=", (uint32_t)(uint8_t)rssi << 24 | (cod & 0xFFFFFFu));
  if (((cod >> 8) & 0x1Fu) != 0x04) return;        /* audio/video devices only */
  if (S.have_best && rssi <= S.best_rssi) return;
  memcpy(S.best, a, 6);
  S.best_psrm = psrm;
  S.best_clk = (uint16_t)(clk | 0x8000u);
  S.best_rssi = rssi;
  S.have_best = 1;
}
static void page_best(void) {                     /* the strongest headset that answered */
  sayx("hag headset rssi=", (uint8_t)S.best_rssi);
  memcpy(S.peer, S.best, 6);
  set_st(HAG_PAGE);
  C->create_connection(S.peer, 0xCC18, S.best_psrm, 0, S.best_clk, 1);
}
static void encrypted(void) {
  S.encrypted = 1;
  say("hag encrypted");
  if (S.called && !HAG_DIAL_BACK) return;          /* (the bench: a computer playing a headset) */
  if (S.called) S.t_grace = C->now_ms() + HAG_GRACE_MS;   /* let it open HFP first */
  else { set_st(HAG_SDP); l2_open(L_SDP_OUT, 1); }
}
static void hci_event(const uint8_t *e, int n) {
  const uint8_t *d = e + 2;
  if (n < 2 || (e[1] + 2 > n && e[0] != 0x2F)) return;   /* (an extended inquiry result may
                                                   come cut to its first bytes: only those are read) */
  switch (e[0]) {
    case 0x01:                                     /* inquiry complete */
      if (S.st != HAG_FIND) break;
      if (S.have_best) {
        page_best();
      } else {
        S.t_st = C->now_ms() - HAG_STEP_MS + HAG_RETRY_MS;   /* again in a while */
      }
      break;
    case 0x02:                                     /* inquiry result */
      if (d[0] >= 1 && e[1] >= 15)                 /* one answer an event, as controllers send */
        inq_one(d + 1, d[7], (uint32_t)(d[10] | d[11] << 8 | d[12] << 16), rd16(d + 13), -100);
      break;
    case 0x22:                                     /* inquiry result with RSSI */
    case 0x2F:                                     /* extended inquiry result */
      if (d[0] >= 1 && e[1] >= 15)
        inq_one(d + 1, d[7], (uint32_t)(d[9] | d[10] << 8 | d[11] << 16), rd16(d + 12), (int8_t)d[14]);
      break;
    case 0x04:                                     /* connection request */
      if (d[9] == 0x01) {                          /* ACL */
        if (S.h == NONE && S.st <= HAG_PAGE) {
          if (S.st == HAG_FIND) C->cancel_inquiry();
          memcpy(S.peer, d, 6);
          S.called = 1;
          set_st(HAG_PAGE);
          C->accept_connection_request((uint8_t *)d, 1);   /* stay as we are, as JieLi's do */
        } else {
          C->reject_connection_request((uint8_t *)d, 0x0D);
        }
      } else if (S.h != NONE && is_peer(d)) {       /* the headset opens the voice link */
        C->accept_sco_connection_request((uint8_t *)d, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFF, 0, 2,
                                         0x03C8);
      } else {
        C->reject_connection_request((uint8_t *)d, 0x0D);
      }
      break;
    case 0x03:                                     /* connection complete */
      if (d[9] != 0x01 || !is_peer(d + 3)) break;
      if (d[0]) {
        sayx("hag conn fail=", d[0]);
        link_reset();
        set_st(HAG_OFF);
        S.t_st = C->now_ms() - HAG_STEP_MS + HAG_RETRY_MS;
        break;
      }
      S.h = rd16(d + 1) & 0x0FFFu;
      set_st(HAG_LINK);
      say("hag link up");
      C->authentication_requested(S.h);
      break;
    case 0x05: {                                   /* disconnection complete */
      uint16_t h = rd16(d + 1) & 0x0FFFu;
      if (d[0]) break;
      if (h == S.sco) {
        S.sco = NONE;
        if (S.st == HAG_TALK) set_st(HAG_READY);
        say("hag voice down");
        if (S.talking) ev(HAG_EV_STOP);            /* the headset closed it: the talk ends too */
#ifdef HAG_PLAY
        S.playing = 0;
#endif
        break;
      }
      if (h != S.h) break;
      sayx("hag link down why=", d[3]);
      ev(HAG_EV_LOST);
      link_reset();
      set_st(HAG_OFF);
      S.t_st = C->now_ms() - HAG_STEP_MS + HAG_RETRY_MS;   /* look again soon */
      break;
    }
    case 0x06:                                     /* authentication complete */
      if ((rd16(d + 1) & 0x0FFFu) != S.h) break;
      if (d[0]) {
        sayx("hag auth fail=", d[0]);
        if (d[0] == 0x05 || d[0] == 0x06) S.have_key = 0;   /* the headset forgot us */
        C->disconnect(S.h, 0x05);
        break;
      }
      C->set_connection_encryption(S.h, 1);
      break;
    case 0x08:                                     /* encryption change */
      if ((rd16(d + 1) & 0x0FFFu) != S.h) break;
      if (d[0] || !d[3]) { sayx("hag enc fail=", d[0]); C->disconnect(S.h, 0x05); break; }
      if (!S.encrypted) encrypted();
      break;
    case 0x16:                                     /* PIN code request: an older headset */
      C->pin_code_request_reply((uint8_t *)d, 4, (const uint8_t *)"0000");
      break;
    case 0x17:                                     /* link key request */
      if (S.have_key && !memcmp(d, S.bond, 6)) C->link_key_request_reply((uint8_t *)d, S.key);
      else C->link_key_request_negative_reply((uint8_t *)d);
      break;
    case 0x18:                                     /* link key notification: the bond */
      memcpy(S.bond, d, 6);
      memcpy(S.key, d + 6, 16);
      S.have_key = 1;
      say("hag bonded");
      break;
    case 0x31:                                     /* IO capability request */
      C->io_capability_request_reply((uint8_t *)d, 3, 0, 0x04);   /* no IO, general bonding */
      break;
    case 0x33:                                     /* user confirmation: Just Works */
      C->user_confirmation_request_reply((uint8_t *)d);
      break;
    case 0x2C:                                     /* synchronous connection complete */
      if (d[0]) { sayx("hag voice fail=", d[0]); break; }
      S.sco = rd16(d + 1) & 0x0FFFu;
      cvsd_dec_init(&S.dec);
#ifdef HAG_RAW
      hag_raw(0, 0);                               /* a new voice link: the decoder starts afresh */
#endif
#ifdef HAG_TONE
      cvsd_enc_init(&S.tone_enc);
#endif
      S.pcm_h = S.pcm_t = 0;
#ifdef HAG_PLAY
      cvsd_enc_init(&S.enc);
      S.out_under = 0;
#endif
#ifdef HAG_TRACE
      S.n_esco = 0;
#endif
#if HAG_BEEP_MS > 0
      cvsd_enc_init(&S.beep_enc);
      S.beep_n = S.talking ? (uint16_t)(HAG_BEEP_MS * 8u) : 0;   /* (not for a play) */
#endif
      set_st(HAG_TALK);
      sayx("hag voice up air=", d[16]);
      break;
    default:
      break;
  }
}

/* ---- ACL in: L2CAP, reassembled ---- */
static void l2_in(const uint8_t *p, int n) {
  uint16_t cid = rd16(p + 2);
  hag_ch_t *c;
  if (rd16(p) + 4 != n) return;
  if (cid == 1) { sig_in(p + 4, n - 4); return; }
  c = ch_lcid(cid);
  if (!c || c->st != CH_OPEN) return;
  if (c == &S.ch[L_SDP_IN]) sdp_server(p + 4, n - 4);
  else if (c == &S.ch[L_SDP_OUT]) sdp_client(p + 4, n - 4);
  else if (c == &S.ch[L_RFCOMM]) rf_in(p + 4, n - 4);
}
static void ch_up(hag_ch_t *c) {
  c->st = CH_OPEN;
  sayx("hag l2 open psm=", c->psm);
  if (c == &S.ch[L_SDP_OUT]) {
    S.sdp_cont[0] = 0;
    S.sdp_acc_n = 0;
    sdp_ask();
  } else if (c == &S.ch[L_RFCOMM] && c->out) {
    rf_connect();
  } else if (c == &S.ch[L_RFCOMM]) {
    S.t_grace = 0;                                 /* the headset is doing it */
    set_st(HAG_RFCOMM);
  }
}
static void acl_in(const uint8_t *p, int n) {
  uint16_t hf = rd16(p), len = rd16(p + 2);
  const uint8_t *d = p + 4;
  if ((hf & 0x0FFFu) != S.h || len + 4 > n) return;
  if ((hf >> 12 & 3u) != 1) {                      /* a start */
    S.rx_n = 0;
    if (len < 4) return;
    S.rx_want = (uint16_t)(rd16(d) + 4);
    if (S.rx_want > sizeof S.rx) { S.rx_want = 0; return; }
  }
  if (!S.rx_want || S.rx_n + len > S.rx_want) { S.rx_want = 0; return; }
  memcpy(S.rx + S.rx_n, d, len);
  S.rx_n = (uint16_t)(S.rx_n + len);
  if (S.rx_n == S.rx_want) {
    S.rx_want = 0;
    l2_in(S.rx, S.rx_n);
  }
}

/* ---- the calls ---- */
void hag_open(const hag_ctrl_t *c, const uint8_t *bond_addr, const uint8_t *bond_key) {
  memset(&S, 0, sizeof S);
  C = c;
  for (unsigned i = 0; i < sizeof S.idle; i++) S.idle[i] = 0x55;   /* bits alternating */
  if (bond_addr && bond_key) {
    memcpy(S.bond, bond_addr, 6);
    memcpy(S.key, bond_key, 16);
    S.have_key = 1;
  }
  if (own_addr && C->write_local_address) C->write_local_address(own_addr);
  C->write_simple_pairing_mode(1);
  C->write_class_of_device(HAG_COD);
  C->write_local_name(HAG_NAME);
  C->write_page_timeout(0x2000);                   /* 5.12 s */
  C->write_scan_enable(3);                         /* a headset may call us */
  find();
}
void hag_address(const uint8_t *addr) { own_addr = addr; }
void hag_close(void) {
  if (S.st == HAG_FIND) C->cancel_inquiry();
  if (S.sco != NONE) C->disconnect_sync_connection(S.sco, 0x13);
  if (S.h != NONE) C->disconnect(S.h, 0x13);
  C->write_scan_enable(0);
  S.st = HAG_OFF;
}
#ifdef HAG_TRACE
/* where an event's peer address starts in its parameters (0 or 1), 2 when it is not in bytes 0-1:
 * no address of anyone's device reaches a log */
static int trace_addr_at(uint8_t code) {
  switch (code) {
    case 0x04: case 0x16: case 0x17: case 0x18: case 0x20: case 0x31: case 0x32: case 0x33:
    case 0x34: case 0x38: case 0x3B: case 0x3D:
      return 0;
    case 0x02: case 0x07: case 0x12: case 0x22: case 0x2F: case 0x36:
      return 1;
    default:
      return code >= 0xF0 ? 0 : 2;                 /* vendor events: shown without their bytes */
  }
}
#endif
void hag_hci_in(int type, const uint8_t *p, int n) {
  if (!C) return;
#ifdef HAG_TRACE                                   /* each event and ACL packet in, before it is handled */
  if (type == 4 && n >= 2) {                        /* bytes that are part of an address show 00 */
    int a = trace_addr_at(p[0]);
    uint32_t b2 = n > 2 && a > 0 ? p[2] : 0u, b3 = n > 3 && a > 1 ? p[3] : 0u;
    sayx("hag ev ", (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | b2 << 8 | b3);
  }
  else if (type == 2 && n >= 8) sayx("hag acl ", (uint32_t)n << 16 | rd16(p + 6));
#endif
  if (type == 4) hci_event(p, n);
  else if (type == 2 && n >= 4) acl_in(p, n);
}
void hag_poll(void) {
  uint32_t now;
  if (!C) return;
  now = C->now_ms();
  if (S.t_grace && (int32_t)(now - S.t_grace) >= 0) {
    S.t_grace = 0;
    if (S.st == HAG_LINK && S.ch[L_RFCOMM].st == CH_FREE) { set_st(HAG_SDP); l2_open(L_SDP_OUT, 1); }
  }
  if (S.t_bye && (int32_t)(now - S.t_bye) >= 0) {
    S.t_bye = 0;
    if (S.st == HAG_READY || S.st == HAG_TALK) set_st(HAG_LINK);   /* "stuck" again if no answer */
    if (S.h != NONE) sayx("hag bye rc=", (uint32_t)C->disconnect(S.h, 0x13));
    else say("hag bye");
  }
  if (S.st == HAG_TALK) esco_poll();
  if (S.st == HAG_READY || S.st == HAG_TALK) return;
  if ((int32_t)(now - S.t_st) < (int32_t)(S.st == HAG_PAGE ? HAG_PAGE_MS : HAG_STEP_MS)) return;   /* t_st may be a hair after now */
  if (S.st == HAG_OFF || S.st == HAG_FIND || S.st == HAG_PAGE) {
    if (S.st == HAG_FIND) C->cancel_inquiry();
    if (S.st == HAG_FIND && S.have_best) page_best();   /* an answer that came after its inquiry's
                                                   end (image 8 may hand the two events up the other way) */
    else find();
  } else {                                         /* a step stuck: start again */
    sayx("hag stuck st=", S.st);
    C->disconnect(S.h, 0x13);
    S.t_st = now;
  }
}
int hag_state(void) { return S.st; }
int hag_event(void) {
  uint8_t e;
  if (S.ev_t == S.ev_h) return HAG_EV_NONE;
  e = S.evq[S.ev_t];
  S.ev_t = (uint8_t)((S.ev_t + 1u) % 8u);
  return e;
}
int hag_pcm(int16_t *out, int n) {
  int k = 0;
  while (k < n && S.pcm_t != S.pcm_h) out[k++] = S.pcm[S.pcm_t++ & (HAG_PCM_N - 1)];
  return k;
}
int hag_bond(uint8_t *addr, uint8_t *key) {
  if (!S.have_key) return 0;
  memcpy(addr, S.bond, 6);
  memcpy(key, S.key, 16);
  return 1;
}
int hag_talk(int on) {
  if (S.st != HAG_READY && S.st != HAG_TALK) return 0;
  if (on && S.sco == NONE) { at_out("+BVRA: 1"); ev(HAG_EV_TALK); }   /* (the same events as the button's) */
  if (!on && S.sco != NONE) { at_out("+BVRA: 0"); ev(HAG_EV_STOP); }
  at_flush();
  audio(on);
  return 1;
}

#ifdef HAG_PLAY
/* The module's audio to the headset: the voice link opened without +BVRA (the AG may open audio
 * whenever the service level connection is up), and no talk event, so it is not taken for a talk.
 * Samples queued with hag_out go out as fast as the headset's own packets come in (one of ours
 * for each of theirs); when none wait, silence. hag_play(0) closes the voice link. */
int hag_play(int on) {
  if (S.st != HAG_READY && S.st != HAG_TALK) return 0;
  if (on && !S.playing) {
    S.out_h = S.out_t = 0;
    S.out_under = 0;
  }
  S.playing = (uint8_t)(on != 0);
  audio(on);
  return 1;
}
int hag_out(const int16_t *x, int n) {
  int k = 0;
  while (k < n && S.out_h - S.out_t < HAG_OUT_N) S.out[S.out_h++ & (HAG_OUT_N - 1)] = x[k++];
  return k;
}
int hag_out_room(void) { return (int)(HAG_OUT_N - (S.out_h - S.out_t)); }
uint32_t hag_out_under(void) { return S.out_under; }
#endif
