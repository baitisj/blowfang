/* hfp_host.c: the headset host (mod/bt/hfp_ag.c) on the PC, against a scripted headset.
 *
 * The test plays the controller and a headset: it answers the host's controller calls with the
 * HCI events a controller would give, and runs a small Hands-Free unit on the other end of the
 * link (L2CAP, an SDP server with a Hands-Free record, RFCOMM as responder or initiator, the AT
 * commands of HFP 1.7). Two runs:
 *   A  no bond: inquiry (the strongest audio device wins, a phone is passed over), page, Secure
 *      Simple Pairing (Just Works), encryption, SDP client (the answer cut in two), RFCOMM as
 *      initiator with credits, the service level connection, AT+BVRA=1 opens eSCO, CVSD
 *      packets decode to the same samples as bt/cvsd.c alone, idle CVSD goes back,
 *      AT+BVRA=0 closes it, the link drops, the host pages the bond and answers with its key
 *   B  the headset calls: connection request, its SDP query of our AG record (cut to a small
 *      maximum, read back with continuations), RFCOMM opened by the headset to our channel
 * Known RFCOMM frames are checked byte for byte (SABM and UA on DLCI 0 from TS 07.10 traces).
 * Prints ok/FAIL lines; exits 1 on a failed check.
 * SPDX-License-Identifier: MIT */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../bt/cvsd.c"
#include "../bt/hfp_ag.c"
#include "../hsenc_core.h"

static int bad;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) bad = 1;
}
static int n_quiet;
static void check_q(int ok, const char *what) {   /* per packet: printed only when it fails */
  n_quiet++;
  if (!ok) check(0, what);
}

/* ---- the fake controller: calls are logged as text, ACL out is queued for the headset ---- */
static char calls[64][96];
static int n_calls;
static uint32_t now;
static int verbose;
static void logc(const char *fmt, unsigned a, unsigned b) {
  if (n_calls < 64) snprintf(calls[n_calls++], 96, fmt, a, b);
  if (verbose) { printf("  call "); printf(fmt, a, b); printf("\n"); }
}
static int called(const char *pfx) {
  for (int i = 0; i < n_calls; i++)
    if (!strncmp(calls[i], pfx, strlen(pfx))) return 1;
  return 0;
}
static void clear(void) { n_calls = 0; }

static uint8_t out_q[32][400];
static int out_n[32], out_h, out_t;
static uint8_t txbuf[400];
static uint8_t key_given[16];
static int key_reply;

static void c_scan(uint8_t e) { logc("scan %u", e, 0); }
static void c_cod(uint32_t c) { logc("cod %06X", c, 0); }
static void c_name(const char *n) { (void)n; logc("name", 0, 0); }
static void c_ssp(uint8_t on) { logc("ssp %u", on, 0); }
static void c_ptmo(uint16_t t) { logc("page_timeout %u", t, 0); }
static void c_inq(uint32_t lap, uint8_t len, uint8_t num) { (void)num; logc("inquiry %06X %u", lap, len); }
static void c_inq_x(void) { logc("cancel_inquiry", 0, 0); }
static uint8_t page_addr[6];
static void c_conn(const uint8_t *a, uint16_t pkt, uint8_t psrm, uint8_t rsv, uint16_t clk, uint8_t rs) {
  (void)pkt; (void)psrm; (void)rsv; (void)rs;
  memcpy(page_addr, a, 6);
  logc("create_connection %02X clk=%04X", a[0], clk);
}
static void c_accept(uint8_t *a, uint8_t role) { logc("accept %02X role=%u", a[0], role); }
static void c_reject(uint8_t *a, uint8_t r) { logc("reject %02X %u", a[0], r); }
static void c_io(uint8_t *a, uint8_t io, uint8_t oob, uint8_t auth) { (void)a; (void)oob; logc("io_cap %u auth=%u", io, auth); }
static void c_conf(uint8_t *a) { (void)a; logc("user_confirm", 0, 0); }
static void c_key(uint8_t *a, const uint8_t *k) { (void)a; memcpy(key_given, k, 16); key_reply = 1; logc("link_key_reply", 0, 0); }
static void c_nokey(uint8_t *a) { (void)a; logc("link_key_negative", 0, 0); }
static void c_pin(uint8_t *a, uint8_t l, const uint8_t *p) { (void)a; (void)p; logc("pin %u", l, 0); }
static void c_auth(uint16_t h) { logc("auth %u", h, 0); }
static int c_enc(uint16_t h, int on) { logc("encrypt %u %u", h, (unsigned)on); return 0; }
static unsigned sync_args[7];
static void c_sync(uint16_t h, uint32_t tx, uint32_t rx, uint16_t lat, uint16_t v, uint8_t re, uint16_t pkt) {
  sync_args[0] = h; sync_args[1] = tx; sync_args[2] = rx; sync_args[3] = lat;
  sync_args[4] = v; sync_args[5] = re; sync_args[6] = pkt;
  logc("setup_sync %u voice=%04X", h, v);
}
static void c_acc_sco(uint8_t *a, uint32_t tx, uint32_t rx, uint16_t l, uint16_t f, uint8_t r, uint16_t p) {
  (void)a; (void)tx; (void)rx; (void)l; (void)f; (void)r;
  logc("accept_sco pkt=%04X", p, 0);
}
static int c_disc(uint16_t h, uint8_t r) { logc("disconnect %u why=%02X", h, r); return 0; }
static int c_disc_sync(uint32_t h, uint8_t r) { logc("disconnect_sync %u why=%02X", h, r); return 0; }
static uint8_t *c_txbuf(int len) { return len <= (int)sizeof txbuf ? txbuf : 0; }
static int c_send(uint8_t *p, int n) {
  if (p != txbuf) { check(0, "ACL sent from the controller's buffer"); return 0; }
  memcpy(out_q[out_h], p, (unsigned)n);
  out_n[out_h] = n;
  out_h = (out_h + 1) % 32;
  return 0;
}
/* eSCO: packets the test offers, and what the host sends back */
static uint8_t esco_in[64][60];
static int esco_have, esco_next, esco_freed, esco_sent, esco_sent_idle;
static uint8_t esco_out[64 * 60];                 /* what the AG sent back */
static uint8_t *c_esco_get(int *len, uint32_t *hash) {
  *hash = 0;
  if (esco_next >= esco_have) return 0;
  *len = 60;
  return esco_in[esco_next++];
}
static void c_esco_free(uint8_t *p) { (void)p; esco_freed++; }
static int c_esco_send(void *priv, uint8_t *p, int n) {
  (void)priv;
  for (int i = 0; i < n; i++) {
    esco_sent_idle += p[i] == 0x55;
    if (esco_sent + i < (int)sizeof esco_out) esco_out[esco_sent + i] = p[i];
  }
  esco_sent += n;
  return 0;
}
static uint32_t c_now(void) { return now; }
static void c_say(const char *l) { if (verbose) printf("  hag: %s\n", l); }

static void c_addr(const uint8_t *a) { logc("address %02X", a[0], 0); }
static const hag_ctrl_t ctrl = {
  c_addr,
  c_scan,
  c_cod,
  c_name,
  c_ssp,
  c_ptmo,
  c_inq,
  c_inq_x,
  c_conn,
  c_accept,
  c_reject,
  c_io,
  c_conf,
  c_key,
  c_nokey,
  c_pin,
  c_auth,
  c_enc,
  c_sync,
  c_acc_sco,
  c_disc,
  c_disc_sync,
  c_txbuf,
  c_send,
  c_esco_get,
  c_esco_free,
  c_esco_send,
  c_now,
  c_say,
};

/* ---- events into the host ---- */
static void evt(uint8_t code, const uint8_t *p, int n) {
  uint8_t b[260];
  b[0] = code;
  b[1] = (uint8_t)n;
  memcpy(b + 2, p, (unsigned)n);
  hag_hci_in(4, b, n + 2);
}
static const uint8_t HS[6] = {0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6};     /* the headset */
static const uint8_t HS2[6] = {0xA2, 0x11, 0x22, 0x33, 0x44, 0x55};    /* a weaker one */
static const uint8_t PH[6] = {0xA3, 0x66, 0x77, 0x88, 0x99, 0xAA};     /* a phone */
static const uint8_t KEY[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
#define H 0x0B

static void ev_inq_rssi(const uint8_t *a, uint32_t cod, int8_t rssi) {
  uint8_t d[15] = {1};
  memcpy(d + 1, a, 6);
  d[7] = 1;
  d[9] = (uint8_t)cod; d[10] = (uint8_t)(cod >> 8); d[11] = (uint8_t)(cod >> 16);
  d[12] = 0x34; d[13] = 0x12;
  d[14] = (uint8_t)rssi;
  evt(0x22, d, 15);
}
static void ev_addr(uint8_t code, const uint8_t *a) { evt(code, a, 6); }
static void ev_conn_complete(const uint8_t *a, uint8_t st) {
  uint8_t d[11] = {st, H, 0};
  memcpy(d + 3, a, 6);
  d[9] = 1;
  evt(0x03, d, 11);
}
static void ev_h(uint8_t code, uint8_t st, uint16_t h, int extra, uint8_t x) {
  uint8_t d[4] = {st, (uint8_t)h, (uint8_t)(h >> 8), x};
  evt(code, d, 3 + extra);
}

/* ---- the headset's end of the link ---- */
static struct {
  uint16_t sdp_cid_ours, sdp_cid_ag, rf_cid_ours, rf_cid_ag, out_psm;
  int rf_init;                                     /* the headset started the RFCOMM session */
  int bye;                                         /* the headset is hanging up RFCOMM */
  uint8_t dlci, rf_open, msc_rsp, credits_ag;      /* credits the AG gave us */
  uint8_t owe;                                     /* data frames taken since credits went back */
  uint8_t chan_ag;                                 /* what our SDP query of the AG found */
  int at_step;
  char got[1024];
  int got_n;
  uint8_t sdp_acc[256];
  int sdp_acc_n, sdp_done;
  uint8_t last_frame[160];
  int last_frame_n, frames_ok, frames_all;
} HF;

static int split_next;
static void hs_acl_split(uint16_t cid, const uint8_t *d, int n, int first);
static void hs_acl(uint16_t cid, const uint8_t *d, int n) {      /* headset -> host */
  uint8_t b[400];
  if (split_next && n > 8) { split_next = 0; hs_acl_split(cid, d, n, 7); return; }
  b[0] = H; b[1] = 0x20;                           /* PB 10 */
  wr16(b + 2, (uint16_t)(n + 4));
  wr16(b + 4, (uint16_t)n);
  wr16(b + 6, cid);
  memcpy(b + 8, d, (unsigned)n);
  hag_hci_in(2, b, n + 8);
}
static void hs_acl_split(uint16_t cid, const uint8_t *d, int n, int first) {   /* in two pieces */
  uint8_t b[400], l2[400];
  wr16(l2, (uint16_t)n);
  wr16(l2 + 2, cid);
  memcpy(l2 + 4, d, (unsigned)n);
  b[0] = H; b[1] = 0x20;
  wr16(b + 2, (uint16_t)first);
  memcpy(b + 4, l2, (unsigned)first);
  hag_hci_in(2, b, first + 4);
  b[1] = 0x10;                                     /* PB 01: continuing */
  wr16(b + 2, (uint16_t)(n + 4 - first));
  memcpy(b + 4, l2 + first, (unsigned)(n + 4 - first));
  hag_hci_in(2, b, n + 4 - first + 4);
}
static void hs_sig(uint8_t code, uint8_t id, const uint8_t *d, int n) {
  uint8_t b[64];
  b[0] = code; b[1] = id;
  wr16(b + 2, (uint16_t)n);
  memcpy(b + 4, d, (unsigned)n);
  hs_acl(1, b, n + 4);
}
static void hs_rf(uint8_t dlci, uint8_t ctl, int cmd, const uint8_t *d, int n, int credits) {
  uint8_t b[160];
  int k = 0, cr = cmd ? HF.rf_init : !HF.rf_init;
  b[k++] = (uint8_t)(dlci << 2 | cr << 1 | 1);
  b[k++] = (uint8_t)(ctl | (credits >= 0 ? 0x10 : 0));
  b[k++] = (uint8_t)(n << 1 | 1);
  if (credits >= 0) b[k++] = (uint8_t)credits;
  if (n) memcpy(b + k, d, (unsigned)n);
  k += n;
  b[k] = fcs(b, (ctl & 0xEF) == 0xEF ? 2 : 3);
  hs_acl(HF.rf_cid_ag, b, k + 1);
}
static void hs_mcc(uint8_t type, int cmd, const uint8_t *d, int n) {
  uint8_t b[16];
  b[0] = (uint8_t)(type << 2 | (cmd ? 2 : 0) | 1);
  b[1] = (uint8_t)(n << 1 | 1);
  memcpy(b + 2, d, (unsigned)n);
  hs_rf(0, 0xEF, 1, b, n + 2, -1);
}
static void hs_at(const char *s) {
  char b[64];
  int n = snprintf(b, sizeof b, "%s\r", s);
  if (!HF.credits_ag) { check(0, "the AG gave the headset credits"); return; }
  HF.credits_ag--;
  hs_rf(HF.dlci, 0xEF, 1, (const uint8_t *)b, n, HF.owe ? HF.owe : -1);
  HF.owe = 0;
}
static const char *const at_script[] = {
  "AT+BRSF=191",
  "AT+CIND=?",
  "AT+CIND?",
  "AT+CMER=3,0,0,1",
  "AT+VGS=10",
  "AT+FOO",
  0,
};
static void hs_next_at(void) {
  if (at_script[HF.at_step]) hs_at(at_script[HF.at_step++]);
}
/* the headset's SDP server: a Hands-Free record, RFCOMM channel 5, answered in two parts */
static const uint8_t hf_attrs[] = {
  0x35, 0x1E, 0x35, 0x1C,
  0x09, 0x00, 0x04, 0x35, 0x0C, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, 0x05,
  0x09, 0x03, 0x11, 0x09, 0x00, 0x1F,
  0x09, 0x00, 0x05, 0x35, 0x00,                    /* filler so the answer is cut in two */
};
static void hs_sdp_in(const uint8_t *p, int n) {
  uint8_t r[80];
  int half = (int)sizeof hf_attrs / 2, off = 0, take;
  if (n >= 3 && p[n - 3] == 2) off = p[n - 1];      /* our continuation: 2 bytes, offset */
  check_q(p[0] == 0x06 && p[5] == 0x35 && be16(p + 8) == 0x111E, "the AG asks the headset for 0x111E");
  take = off == 0 ? half : (int)sizeof hf_attrs - off;
  r[0] = 0x07;
  r[1] = p[1]; r[2] = p[2];
  wbe16(r + 5, (uint16_t)take);
  memcpy(r + 7, hf_attrs + off, (unsigned)take);
  if (off == 0) { r[7 + take] = 2; r[8 + take] = 0; r[9 + take] = (uint8_t)half; wbe16(r + 3, (uint16_t)(take + 5)); hs_acl(HF.sdp_cid_ag, r, take + 10); }
  else { r[7 + take] = 0; wbe16(r + 3, (uint16_t)(take + 3)); hs_acl(HF.sdp_cid_ag, r, take + 8); }
}
static void hs_sdp_answer(const uint8_t *p, int n) {     /* the AG's answer to our query */
  int take = be16(p + 5), c = p[7 + take];
  check_q(p[0] == 0x07 && take <= 24, "the AG keeps to the asked maximum");
  memcpy(HF.sdp_acc + HF.sdp_acc_n, p + 7, (unsigned)take);
  HF.sdp_acc_n += take;
  if (c) {                                         /* ask again with its state */
    uint8_t q[40];
    int k = 0;
    q[k++] = 0x06; q[k++] = 0; q[k++] = 9; k += 2;
    q[k++] = 0x35; q[k++] = 3; q[k++] = 0x19; q[k++] = 0x11; q[k++] = 0x1F;
    q[k++] = 0; q[k++] = 24;
    q[k++] = 0x35; q[k++] = 5; q[k++] = 0x0A; q[k++] = 0; q[k++] = 0; q[k++] = 0xFF; q[k++] = 0xFF;
    memcpy(q + k, p + 7 + take, (unsigned)c + 1u);
    k += c + 1;
    wbe16(q + 3, (uint16_t)(k - 5));
    hs_acl(HF.sdp_cid_ag, q, k);
    return;
  }
  (void)n;
  HF.sdp_done = 1;
  for (int i = 0; i + 5 <= HF.sdp_acc_n; i++)
    if (HF.sdp_acc[i] == 0x19 && HF.sdp_acc[i + 1] == 0 && HF.sdp_acc[i + 2] == 3 && HF.sdp_acc[i + 3] == 8)
      HF.chan_ag = HF.sdp_acc[i + 4];
}
static void hs_rf_in(const uint8_t *p, int n) {
  uint8_t dlci = p[0] >> 2, ctl = p[1] & 0xEF, crd = 0;
  int k = 3, len = p[2] >> 1, cr = p[0] >> 1 & 1;
  int is_cmd = ctl == 0x2F || ctl == 0x43 || ctl == 0xEF;
  int ag_init = !HF.rf_init;
  HF.frames_all++;
  HF.frames_ok += p[n - 1] == fcs(p, ctl == 0xEF ? 2 : 3) &&
                  cr == (is_cmd ? ag_init : !ag_init);
  memcpy(HF.last_frame, p, (unsigned)n);
  HF.last_frame_n = n;
  if (ctl == 0xEF && (p[1] & 0x10)) { crd = p[k]; k++; HF.credits_ag = (uint8_t)(HF.credits_ag + crd); }
  if (ctl == 0x2F) {                               /* SABM */
    hs_rf(dlci, 0x73, 0, 0, 0, -1);
    return;
  }
  if (ctl == 0x63) {                               /* UA */
    if (HF.bye) return;                            /* the answer to our DISC */
    if (dlci == 0 && HF.rf_init) {                 /* our session is up: PN for the AG's channel */
      uint8_t d[8] = {HF.dlci, 0xF0, 0, 0, 120, 0, 0, 4};
      hs_mcc(0x20, 1, d, 8);
    } else if (dlci == HF.dlci && HF.rf_init) {
      uint8_t m[2] = {(uint8_t)(HF.dlci << 2 | 3), 0x8D};
      hs_mcc(0x38, 1, m, 2);
    }
    return;
  }
  if (ctl != 0xEF) return;
  if (dlci == 0) {
    const uint8_t *m = p + k;
    uint8_t type = m[0] >> 2, cmd = m[0] & 2;
    if (type == 0x20 && cmd) {                     /* PN from the AG */
      uint8_t d[8];
      memcpy(d, m + 2, 8);
      check_q(m[3] == 0xF0, "the AG asks for credit flow control");
      HF.dlci = m[2];
      HF.credits_ag = m[9];
      d[1] = 0xE0;
      d[7] = 4;                                    /* credits for the AG */
      hs_mcc(0x20, 0, d, 8);
    } else if (type == 0x20) {                     /* PN answer to ours */
      HF.credits_ag = m[9];
      hs_rf(HF.dlci, 0x3F, 1, 0, 0, -1);
    } else if (type == 0x38 && cmd) {              /* MSC from the AG: answer, send ours */
      hs_mcc(0x38, 0, m + 2, 2);
      if (!HF.rf_init) {
        uint8_t mm[2] = {(uint8_t)(HF.dlci << 2 | 3), 0x8D};
        hs_mcc(0x38, 1, mm, 2);
      }
    } else if (type == 0x38) {                     /* MSC answer: open, start the AT */
      HF.msc_rsp = 1;
      if (!HF.rf_open) { HF.rf_open = 1; hs_next_at(); }
    }
    return;
  }
  if (len) {
    HF.owe++;
    memcpy(HF.got + HF.got_n, p + k, (unsigned)len);
    HF.got_n += len;
    HF.got[HF.got_n] = 0;
    if (strstr(HF.got + HF.got_n - len, "OK\r\n") || strstr(HF.got + HF.got_n - len, "ERROR\r\n"))
      hs_next_at();
    else if (HF.owe >= 2) {                        /* credits back on their own, as stacks do */
      hs_rf(HF.dlci, 0xEF, 1, 0, 0, HF.owe);
      HF.owe = 0;
    }
  }
}
static void hs_l2_in(const uint8_t *p, int n) {
  uint16_t cid = rd16(p + 2);
  const uint8_t *d = p + 4;
  if (cid == 1) {
    uint8_t code = d[0], id = d[1], r[16];
    const uint8_t *q = d + 4;
    check_q(id != 0, "signalling identifiers are not 0");
    if (code == 0x02) {                            /* connection request from the AG */
      uint16_t psm = rd16(q), scid = rd16(q + 2), mine = psm == 1 ? 0x70 : 0x71;
      if (psm == 1) { HF.sdp_cid_ag = scid; HF.sdp_cid_ours = mine; }
      else { HF.rf_cid_ag = scid; HF.rf_cid_ours = mine; }
      wr16(r, mine); wr16(r + 2, scid); wr16(r + 4, 0); wr16(r + 6, 0);
      hs_sig(0x03, id, r, 8);
      wr16(r, scid); wr16(r + 2, 0); r[4] = 1; r[5] = 2; wr16(r + 6, 895);
      hs_sig(0x04, 0x33, r, 8);
    } else if (code == 0x03) {                     /* answer to ours */
      uint16_t dcid = rd16(q), scid = rd16(q + 2);
      if (scid == 0x70) HF.sdp_cid_ag = dcid; else HF.rf_cid_ag = dcid;
      wr16(r, dcid); wr16(r + 2, 0);
      hs_sig(0x04, 0x34, r, 4);
    } else if (code == 0x04) {                     /* the AG's configure request */
      uint16_t dcid = rd16(q);
      check_q(rd16(q + 6) == 672 && q[4] == 1, "the AG offers MTU 672");
      wr16(r, dcid == 0x70 ? HF.sdp_cid_ag : HF.rf_cid_ag); wr16(r + 2, 0); wr16(r + 4, 0);
      hs_sig(0x05, id, r, 6);
      if (dcid == 0x71 && HF.rf_init) {            /* our channel is up both ways: start */
        HF.dlci = (uint8_t)(HF.chan_ag << 1);      /* D 0: the AG is the responder */
        hs_rf(0, 0x3F, 1, 0, 0, -1);
      }
      if (dcid == 0x70 && HF.out_psm == 1) {       /* our SDP channel: ask for the AG record */
        uint8_t q2[40];
        int k = 0;
        q2[k++] = 0x06; q2[k++] = 0; q2[k++] = 9; k += 2;
        q2[k++] = 0x35; q2[k++] = 3; q2[k++] = 0x19; q2[k++] = 0x11; q2[k++] = 0x1F;
        q2[k++] = 0; q2[k++] = 24;
        q2[k++] = 0x35; q2[k++] = 5; q2[k++] = 0x0A; q2[k++] = 0; q2[k++] = 0; q2[k++] = 0xFF; q2[k++] = 0xFF;
        q2[k++] = 0;
        wbe16(q2 + 3, (uint16_t)(k - 5));
        hs_acl(HF.sdp_cid_ag, q2, k);
      }
    } else if (code == 0x06) {                     /* disconnection request */
      wr16(r, rd16(q)); wr16(r + 2, rd16(q + 2));
      hs_sig(0x07, id, r, 4);
    }
    return;
  }
  if (cid == HF.sdp_cid_ours) {
    if (d[0] == 0x06) hs_sdp_in(d, n - 4);
    else hs_sdp_answer(d, n - 4);
  } else if (cid == HF.rf_cid_ours) {
    hs_rf_in(d, n - 4);
  }
}
static void pump(void) {                          /* deliver what the host sent, until quiet */
  for (int guard = 0; guard < 500 && out_t != out_h; guard++) {
    uint8_t *p = out_q[out_t];
    int n = out_n[out_t];
    out_t = (out_t + 1) % 32;
    check_q((rd16(p) & 0x0FFF) == H && rd16(p + 2) + 4 == n && rd16(p + 4) + 4 == rd16(p + 2),
            "ACL out well formed");
    hs_l2_in(p + 4, n - 4);
  }
}

int main(int argc, char **argv) {
  uint8_t ba[6], bk[16];
  verbose = argc > 1 && !strcmp(argv[1], "-v");
  memset(&HF, 0, sizeof HF);

  /* golden RFCOMM frames: SABM on DLCI 0 from the initiator, and the UA back */
  {
    uint8_t sabm[3] = {0x03, 0x3F, 0x01}, ua[3] = {0x03, 0x73, 0x01};
    check(fcs(sabm, 3) == 0x1C, "FCS of SABM DLCI 0 = 1C");
    check(fcs(ua, 3) == 0xD7, "FCS of UA DLCI 0 = D7");
  }

  /* ---- A: no bond ---- */
  printf("-- A: no bond, the AG finds and pairs\n");
  now = 1000;
  {
    static const uint8_t own[6] = {0x02, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
    hag_address(own);
  }
  hag_open(&ctrl, 0, 0);
  check(called("address 02"), "our own classic address written first");
  check(called("ssp 1") && called("cod 400204") && called("scan 3"), "set up: SSP, phone class, scans on");
  check(called("inquiry 9E8B33 4") && hag_state() == HAG_FIND, "no bond: inquiry");
  clear();
  evt(0x01, (const uint8_t *)"\0", 1);           /* image 8 may hand the end up before the answer */
  ev_inq_rssi(HS, 0x240404, -45);
  now += HAG_RETRY_MS + 10;
  hag_poll();
  check(called("create_connection A1") && hag_state() == HAG_PAGE, "an answer after its inquiry's end: paged at the retry");
  hag_close();
  hag_open(&ctrl, 0, 0);
  clear();
  ev_inq_rssi(PH, 0x5A020C, -30);                  /* a phone, loudest: passed over */
  ev_inq_rssi(HS2, 0x240404, -70);
  ev_inq_rssi(HS, 0x240404, -45);
  evt(0x01, (const uint8_t *)"\0", 1);
  check(called("create_connection A1 clk=9234") && hag_state() == HAG_PAGE, "pages the strongest headset (clock offset valid)");
  clear();
  now += 800;
  ev_conn_complete(HS, 0);
  check(called("auth 11") && hag_state() == HAG_LINK, "link up: authentication asked");
  clear();
  ev_addr(0x17, HS);
  check(called("link_key_negative"), "no key yet: negative reply");
  ev_addr(0x31, HS);
  check(called("io_cap 3 auth=4"), "IO capability: no input, no output, general bonding");
  {
    uint8_t d[10];
    memcpy(d, HS, 6); d[6] = 0x40; d[7] = 0xE2; d[8] = 1; d[9] = 0;
    evt(0x33, d, 10);
  }
  check(called("user_confirm"), "Just Works confirmed");
  {
    uint8_t d[23];
    memcpy(d, HS, 6); memcpy(d + 6, KEY, 16); d[22] = 4;
    evt(0x18, d, 23);
  }
  check(hag_bond(ba, bk) && !memcmp(ba, HS, 6) && !memcmp(bk, KEY, 16), "the bond is kept");
  ev_h(0x06, 0, H, 0, 0);
  check(called("encrypt 11 1"), "authenticated: encryption asked");
  ev_h(0x08, 0, H, 1, 1);
  check(hag_state() == HAG_SDP && out_h != out_t, "encrypted: SDP channel asked");
  pump();
  check(HF.chan_ag == 0 && S.hf_chan == 5, "SDP: the headset's RFCOMM channel 5 found (answer in two parts)");
  check(S.hf_feat_sdp == 0x1F, "SDP: the headset's features read");
  check(HF.frames_all > 4 && HF.frames_ok == HF.frames_all, "RFCOMM frames: FCS and C/R right");
  check(HF.dlci == 10, "RFCOMM: DLCI 10 for channel 5");
  check(S.rf == RF_OPEN && HF.rf_open, "RFCOMM open both ways");
  check(strstr(HF.got, "\r\n+BRSF: 4\r\n\r\nOK\r\n") != 0, "AT+BRSF answered with voice recognition");
  check(strstr(HF.got, "+CIND: (\"service\",(0,1)),(\"call\",(0,1))") != 0, "AT+CIND=? answered");
  check(strstr(HF.got, "+CIND: 1,0,0,0,5,0,5\r\n") != 0, "AT+CIND? answered");
  check(strstr(HF.got, "ERROR") != 0 && HF.at_step == 6, "unknown AT gets ERROR, script done");
  check(hag_state() == HAG_READY && hag_event() == HAG_EV_READY, "service level connection up");
  check(S.hf_feat == 191, "the headset's features noted");

  /* multiplexer messages from a careless or hostile headset: a 40-byte test command (the AG
     sends its first 14 bytes back), then one whose length runs past its frame (no answer) */
  {
    uint8_t t[42];
    int before;
    t[0] = 0x08 << 2 | 2 | 1;
    t[1] = 40 << 1 | 1;
    for (int i = 0; i < 40; i++) t[2 + i] = (uint8_t)(0x30 + i);
    hs_rf(0, 0xEF, 1, t, 42, -1);
    pump();
    check(HF.last_frame_n == 3 + 16 + 1 && HF.last_frame[3] == (0x08 << 2 | 1) &&
              HF.last_frame[4] == (14 << 1 | 1) && !memcmp(HF.last_frame + 5, t + 2, 14),
          "RFCOMM test command of 40 bytes: 14 come back");
    before = HF.frames_all;
    hs_rf(0, 0xEF, 1, t, 4, -1);
    pump();
    check(HF.frames_all == before, "RFCOMM message longer than its frame: no answer");
  }

  /* the button: AT+BVRA=1 */
  clear();
  HF.got_n = 0;
  split_next = 1;                                  /* this one comes in two ACL pieces */
  hs_at("AT+BVRA=1");
  pump();
  check(hag_event() == HAG_EV_TALK, "AT+BVRA=1: talk");
  check(called("setup_sync 11 voice=0060") && sync_args[1] == 8000 && sync_args[3] == 7 &&
        sync_args[5] == 0xFF && sync_args[6] == 4, "eSCO asked as JieLi's HFP does (CVSD)");
  {
    uint8_t d[17] = {0, 2, 0};                   /* voice link handle 2 */
    memcpy(d + 3, HS, 6); d[9] = 2; d[12] = 60; d[14] = 60; d[16] = 2;
    evt(0x2C, d, 17);
  }
  check(hag_state() == HAG_TALK, "voice link up");
  {
    /* the talker, CVSD coded as a headset would, in 60-byte packets */
    static int16_t x[64 * 60], y[64 * 60], got[64 * 60];
    hs_gen_t g;
    cvsd_enc_t enc;
    cvsd_dec_t dec;
    int n = 0, k;
    hs_gen_init(&g);
    hs_gen(&g, x, 64 * 60);
    cvsd_enc_init(&enc);
    cvsd_encode(&enc, x, &esco_in[0][0], 64 * 60);
    cvsd_dec_init(&dec);
    cvsd_decode(&dec, &esco_in[0][0], y, 64 * 60);
    for (k = 0; k < 8; k++) {                      /* 8 packets come up between passes */
      esco_have += 8;
      hag_poll();
      n += hag_pcm(got + n, 64 * 60 - n);
    }
    check(n == 64 * 60 && !memcmp(got, y, sizeof y), "eSCO packets decode to bt/cvsd.c's samples");
    check(esco_freed == 64, "every eSCO packet handed back");
#ifndef HAG_TONE
    check(esco_sent == 64 * 60 && esco_sent_idle >= esco_sent - HAG_BEEP_MS * 8 - 60,
          "idle CVSD sent back, as much as heard (after the beep)");
    {                                              /* the beep: 1 kHz in the earpiece, HAG_BEEP_MS long */
      static int16_t back[64 * 60];
      cvsd_dec_t bd;
      double re = 0, im = 0, all = 0;
      cvsd_dec_init(&bd);
      cvsd_decode(&bd, esco_out, back, 64 * 60);
      for (k = 80; k < HAG_BEEP_MS * 8; k++) {
        re += back[k] * cos(k * 0.78539816339744831);
        im += back[k] * sin(k * 0.78539816339744831);
        all += (double)back[k] * back[k];
      }
      check(HAG_BEEP_MS > 0 && 2 * (re * re + im * im) / (HAG_BEEP_MS * 8 - 80) > 0.8 * all && all > 2000.0 * 2000.0 * (HAG_BEEP_MS * 8 - 80),
            "a talk's first packets carry the beep (1 kHz)");
    }
#else
    {                                              /* the test tone: 1 kHz after decoding */
      static int16_t back[64 * 60];
      double re = 0, im = 0, all = 0;
      cvsd_dec_init(&dec);
      cvsd_decode(&dec, esco_out, back, 64 * 60);
      for (k = 800; k < 64 * 60; k++) {
        re += back[k] * cos(k * 0.78539816339744831);
        im += back[k] * sin(k * 0.78539816339744831);
        all += (double)back[k] * back[k];
      }
      re /= 64 * 60 - 800; im /= 64 * 60 - 800; all /= 64 * 60 - 800;
      if (verbose) printf("  tone 1k %.0f of rms %.0f\n", sqrt(2 * (re * re + im * im)), sqrt(all));
      check(esco_sent == 64 * 60 && 2 * (re * re + im * im) > 0.8 * all && all > 3000.0 * 3000.0,
            "HAG_TONE: 1 kHz sent back, as much as heard");
    }
#endif
    {
      int big = 0;
      for (k = 0; k < n; k++) big |= got[k] > 4000 || got[k] < -4000;
      check(big, "the decoded talker is not silence");
    }
  }
  clear();
  hs_at("AT+BVRA=0");
  pump();
  check(hag_event() == HAG_EV_STOP && called("disconnect_sync 2"), "AT+BVRA=0: stop, eSCO closed");
  ev_h(0x05, 0, 2, 1, 0x16);
  check(hag_state() == HAG_READY, "voice link down, still connected");
  clear();
  if (verbose) printf("  tx_cred=%u pend=%u rf=%u st=%d\n", S.rf_tx_cred, S.pend_n, S.rf, hag_state());
  check(hag_talk(1) && called("setup_sync 11"), "the radio's own PTT opens the voice link too");
  pump();
  check(strstr(HF.got, "+BVRA: 1") != 0, "and tells the headset (+BVRA: 1)");
  check(hag_event() == HAG_EV_TALK, "the radio's PTT: the same talk event as the button's");
  {
    uint8_t d[17] = {0, 3, 0};                   /* voice link handle 3 */
    memcpy(d + 3, HS, 6); d[9] = 2; d[12] = 60; d[14] = 60; d[16] = 2;
    evt(0x2C, d, 17);
  }
  check(hag_state() == HAG_TALK, "the radio's voice link up");
  ev_h(0x05, 0, 3, 1, 0x13);                       /* the headset closes it while the PTT is held */
  check(hag_event() == HAG_EV_STOP && hag_state() == HAG_READY, "the headset closed the voice: stop");
  clear();
  check(hag_talk(0) && hag_event() == HAG_EV_NONE && !called("disconnect_sync"),
        "the PTT let go after that: nothing more (no second stop)");
#ifdef HAG_PLAY
  {                                                /* audio to the headset: a received talk played */
    static int16_t x[16 * 60], y[16 * 60];
    hs_gen_t g;
    cvsd_dec_t dec;
    int k, q = 0;
    double e = 0, all = 0;
    clear();
    HF.got_n = 0;
    HF.got[0] = 0;
    check(hag_play(1) && called("setup_sync 11") && hag_event() == HAG_EV_NONE, "play: voice link asked, no talk event");
    pump();
    check(strstr(HF.got, "+BVRA") == 0, "play: no +BVRA to the headset");
    {
      uint8_t d[17] = {0, 4, 0};                 /* voice link handle 4 */
      memcpy(d + 3, HS, 6); d[9] = 2; d[12] = 60; d[14] = 60; d[16] = 2;
      evt(0x2C, d, 17);
    }
    check(hag_state() == HAG_TALK && hag_event() == HAG_EV_NONE, "play: voice link up, still no talk event");
    hs_gen_init(&g);
    hs_gen(&g, x, 16 * 60);
    q = hag_out(x, 16 * 60);
    check(q == 16 * 60 && hag_out_room() == (int)HAG_OUT_N - 16 * 60, "play: samples queued");
    esco_have = esco_next = esco_sent = 0;
    for (k = 0; k < 4; k++) {                      /* the headset's packets pace ours */
      esco_have += 5;
      hag_poll();
    }
    check(esco_sent == 20 * 60 && hag_out_under() == 4 * 60, "play: one packet out per packet in, then silence");
    {
      static uint8_t want[16 * 60];
      cvsd_enc_t enc;
      cvsd_enc_init(&enc);
      cvsd_encode(&enc, x, want, 16 * 60);
      check(!memcmp(esco_out, want, sizeof want), "play: the air bytes are bt/cvsd.c's coding of what was queued");
      cvsd_dec_init(&dec);
      cvsd_decode(&dec, esco_out, y, 16 * 60);
      for (k = 0; k < 16 * 60; k++) {
        e += (double)y[k] * y[k];
        all += (double)x[k] * x[k];
      }
      if (verbose) printf("  play rms %.0f of %.0f\n", sqrt(e / (16 * 60)), sqrt(all / (16 * 60)));
      check(all > 0 && e > all * 0.25, "play: the headset hears it at about its level");
    }
    ev_h(0x05, 0, 4, 1, 0x13);                     /* the headset closes it */
    check(hag_state() == HAG_READY && hag_event() == HAG_EV_NONE, "play: voice down, no stop event");
    clear();
    check(hag_play(0) && !called("disconnect_sync"), "play: closing after that does nothing more");
  }
#endif

  /* the link drops: the bond is paged */
  clear();
  ev_h(0x05, 0, H, 1, 0x08);
  check(hag_event() == HAG_EV_LOST && hag_state() == HAG_OFF, "link lost reported");
  now += HAG_RETRY_MS + 10;
  hag_poll();
  check(called("create_connection A1") && !memcmp(page_addr, HS, 6) && hag_state() == HAG_PAGE, "the bond is paged again");
  ev_conn_complete(HS, 0);
  ev_addr(0x17, HS);
  check(key_reply && !memcmp(key_given, KEY, 16), "link key request answered with the bond");
  ev_conn_complete(HS, 0);                         /* (harmless repeat) */
  hag_close();
  check(called("disconnect 11 why=13") && called("scan 0"), "close: link ended, scans off");

  /* ---- B: the headset calls ---- */
  printf("-- B: the headset calls, reads our record, opens RFCOMM\n");
  memset(&HF, 0, sizeof HF);
  out_h = out_t = 0;
  clear();
  now = 50000;
  hag_open(&ctrl, HS, KEY);
  check(called("create_connection A1") && hag_state() == HAG_PAGE, "with a bond: page at once");
  clear();
  {
    uint8_t d[10];
    memcpy(d, HS, 6); d[6] = 0x04; d[7] = 0x04; d[8] = 0x24; d[9] = 1;
    evt(0x04, d, 10);
  }
  check(called("accept A1 role=1"), "its call accepted");
  ev_conn_complete(HS, 0);
  ev_addr(0x17, HS);
  ev_h(0x06, 0, H, 0, 0);
  ev_h(0x08, 0, H, 1, 1);
  check(hag_state() == HAG_LINK && out_h == out_t, "encrypted: waits for the headset first");
  /* the headset opens SDP to us and reads the AG record, 24 bytes at a time */
  HF.out_psm = 1;
  {
    uint8_t r[4];
    wr16(r, 1); wr16(r + 2, 0x70);
    HF.sdp_cid_ours = 0x70;
    hs_sig(0x02, 7, r, 4);
  }
  pump();
  check(HF.sdp_done && HF.chan_ag == HAG_CHAN, "our AG record read back: RFCOMM channel 2");
  {
    int fe = 0;
    for (int i = 0; i + 6 <= HF.sdp_acc_n; i++)
      fe |= HF.sdp_acc[i] == 0x09 && HF.sdp_acc[i + 1] == 3 && HF.sdp_acc[i + 2] == 0x11 &&
            be16(HF.sdp_acc + i + 4) == HAG_SDP_FEAT;
    check(fe && HF.sdp_acc[0] == 0x35, "the record lists its features, in a sequence");
  }
  /* then RFCOMM to our channel, the headset as initiator */
  HF.rf_init = 1;
  HF.out_psm = 3;
  {
    uint8_t r[4];
    wr16(r, 3); wr16(r + 2, 0x71);
    HF.rf_cid_ours = 0x71;
    hs_sig(0x02, 8, r, 4);
  }
  pump();
  check(HF.frames_all > 3 && HF.frames_ok == HF.frames_all, "RFCOMM as responder: FCS and C/R right");
  check(S.rf == RF_OPEN && S.rf_dlci == 4, "RFCOMM open on DLCI 4 (our channel 2)");
  check(hag_state() == HAG_READY, "service level connection up again");
  now += 3000;
  hag_poll();
  check(S.ch[L_SDP_OUT].st == CH_FREE, "no SDP query of our own after the headset did it all");
  /* the headset hangs up RFCOMM: answered, and the link is left to it for a while */
  clear();
  HF.bye = 1;
  hs_rf(4, 0x53, 1, 0, 0, -1);                     /* DISC, P set */
  pump();
  check(HF.last_frame_n == 4 && HF.last_frame[0] >> 2 == 4 && HF.last_frame[1] == 0x73,
        "DISC of the channel answered with UA");
  hs_rf(0, 0x53, 1, 0, 0, -1);                     /* then the session */
  pump();
  check(HF.last_frame[0] >> 2 == 0 && HF.last_frame[1] == 0x73, "DISC of the session answered with UA");
  check(S.rf == RF_OFF && !S.slc && !called("disconnect 11"), "the link is not dropped at once");
  now += HAG_BYE_MS + 10;
  hag_poll();
  check(called("disconnect 11 why=13"), "the headset kept the link: we end it after HAG_BYE_MS");
  hag_close();

  printf("ok   %d packet checks\n", n_quiet);
  printf("%s\n", bad ? "hfp_host FAIL" : "hfp_host ok");
  return bad;
}
