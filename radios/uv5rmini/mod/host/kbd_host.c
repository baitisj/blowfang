/* kbd_host.c: mod/bt/bt_kbd.c (the keyboard host) on a PC. A keyboard is played here, with
 * its own side of the pairing worked out with bt_aes.c's functions: it advertises (a mouse and
 * a keyboard that is not open to pairing advertise beside it), is connected to, pairs with a
 * passkey, hands over its keys, answers the HID service's discovery, sends reports, drops the
 * link, and comes back from a private address that only its IRK resolves. Every packet the
 * host sends is checked byte for byte; the pairing's confirm values are checked against what
 * the keyboard works out. First the specification's own sample values for AES, c1, s1, ah.
 *   cc -std=c11 -Wall -Werror -D BLE_HOST -D BLE_DRY -D BT_KBD -D KBD_HOST -I mod mod/host/kbd_host.c -o kbd_host && ./kbd_host
 * (also with -D BT_SERIAL and with -D BT_APP: the same checks, the other builds' code paths)
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ble.c"

void P33_CON_SET(u16 addr, u8 start, u8 len, u8 data) { (void)addr; (void)start; (void)len; (void)data; }
void adc_pmu_detect_en(u32 en) { (void)en; }
void adc_pmu_ch_select(u32 ch) { (void)ch; }
int esc_run(void (*f)(void *), void *arg) { (void)f; (void)arg; return 0; }
void esc_out(int rc) { printf("esc_out %d\n", rc); exit(1); }
#ifdef BT_APP
int bt_app_start(const mm_api_t *api) { (void)api; return 0; }
int bt_app_poll(uint32_t now) { (void)now; return 0; }
void bt_app_end(void) {}
#endif

/* ---- the controller, as far as the keyboard host calls it ---- */
static int n_scan_on, n_scan_off, n_cc, n_cancel, n_enc, n_dis;
static u8 cc_p[25], enc_ltk[16];
static u32 enc_lo, enc_hi;
static u16 enc_ediv, enc_h;
void ll_hci_scan_set_params(u8 type, u16 interval, u16 window) { (void)type; (void)interval; (void)window; }
int ll_hci_scan_enable(u8 enable, u8 dup) { (void)dup; if (enable) n_scan_on++; else n_scan_off++; return 0; }
int ll_hci_create_conn_ext(const u8 *p) { memcpy(cc_p, p, 25); n_cc++; return 0; }
int ll_hci_create_conn_cancel(void) { n_cancel++; return 0; }
int ll_hci_start_encryption(u16 h, u32 lo, u32 hi, u16 ediv, const u8 *ltk) {
  enc_h = h; enc_lo = lo; enc_hi = hi; enc_ediv = ediv; memcpy(enc_ltk, ltk, 16); n_enc++; return 0;
}
int ll_hci_get_le_rand(void) { return 0; }
static int n_dle;
static u16 dle_oct, dle_time;
void ll_hci_set_data_length(u16 h, u16 o, u16 t) { (void)h; n_dle++; dle_oct = o; dle_time = t; }
int ll_hci_connection_update(u16 h, u16 a, u16 b, u16 c, u16 d, u16 e, u16 f) {
  (void)h; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0;
}
int ll_hci_disconnect(u16 h, u8 r) { (void)h; (void)r; n_dis++; return 0; }
#ifdef BT_SC
/* micro-ecc as the host calls it, stood in for: made-up keys, big-endian as micro-ecc gives them */
static int n_p256, n_dh;
static u8 p256_be[64], dh_be[32], dh_pub[64];
int uECC_make_key(u8 *pub, u8 *priv, uecc_curve_t c) { (void)c; memcpy(pub, p256_be, 64); memset(priv, 0x11, 32); n_p256++; return 1; }
int uECC_valid_public_key(const u8 *pub, uecc_curve_t c) { (void)c; return pub[0] != 0xEE; }
int uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *sec, uecc_curve_t c) {
  (void)priv; (void)c; memcpy(dh_pub, pub, 64); memcpy(sec, dh_be, 32); n_dh++; return 1;
}
uecc_curve_t uECC_secp256r1(void) { return 0; }
void uECC_set_rng(int (*rng)(u8 *, unsigned)) { (void)rng; }
#endif

static u8 sent[16][40];
static int sent_n[16], nsent;
static void capture(int type, const u8 *p, int n) {
  if (type != HCI_ACL || nsent >= 16) return;
  memcpy(sent[nsent], p, (unsigned)n);
  sent_n[nsent++] = n;
}
static uint32_t clk;
static void say(const char *t) { printf("   say: %s\n", t); }
static uint32_t ms(void) { return clk; }
static uint32_t ticks(void) { return 0; }
static void dly(uint32_t us) { (void)us; }
static void lines(const char *const *l, uint32_t n) { printf("   screen: %s / %s / %s / %s\n", l[0], l[1], l[2], l[3]); (void)n; }

static int fails;
static void check(int ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  fails += !ok;
}
static void dump(void) {
  for (int i = 0; i < nsent; i++) {
    printf("      got:");
    for (int k = 0; k < sent_n[i]; k++) printf(" %02x", sent[i][k]);
    printf("\n");
  }
}
#define H 0x0041u                                  /* the keyboard link's handle */
static void evt(const u8 *e, int n) { host_in(HCI_EVT, e, n); }
/* what went out is taken by the keyboard at once: the controller's completed packets */
static void done(void) {
  int k = tx_k;
  if (k) {
    const u8 e[] = {0x13, 5, 1, (u8)H, 0, (u8)k, 0};
    evt(e, sizeof e);
  }
}
static void from_kbd(u16 cid, const u8 *d, int n) {
  u8 b[64] = {(u8)H, (u8)(0x20 | H >> 8), (u8)(n + 4), 0, (u8)n, 0, (u8)cid, 0};
  memcpy(b + 8, d, (unsigned)n);
  nsent = 0;
  host_in(HCI_ACL, b, 8 + n);
}
/* packet i went to the keyboard on cid with exactly these bytes */
static int is(int i, u16 cid, const u8 *r, int n) {
  return i < nsent && sent_n[i] == 8 + n && sent[i][0] == (u8)H && sent[i][6] == cid && sent[i][4] == n &&
         !memcmp(sent[i] + 8, r, (unsigned)n);
}
static void want(const char *what, u16 cid, const u8 *r, int n) {
  int ok = nsent == 1 && is(0, cid, r, n);
  check(ok, what);
  if (!ok) dump();
  done();
}
static void none(const char *what) {
  check(nsent == 0, what);
  if (nsent) dump();
}

/* an advertising report: one advertiser, event type et, address type at */
static void adv(u8 et, u8 at, const u8 a[6], const u8 *d, int dl) {
  u8 b[64] = {0x3E, (u8)(dl + 12), 0x02, 1, et, at, a[0], a[1], a[2], a[3], a[4], a[5], (u8)dl};
  memcpy(b + 13, d, (unsigned)dl);
  b[13 + dl] = (u8)-61;                            /* rssi */
  nsent = 0;
  evt(b, 14 + dl);
}
static void conn_complete(u8 at, const u8 a[6]) {
  const u8 e[] = {0x3E, 19, 0x01, 0x00, (u8)H, 0x00, 0x00, at, a[0], a[1], a[2], a[3], a[4], a[5],
                  24, 0, 0, 0, 0x2C, 0x01, 0};
  nsent = 0;
  evt(e, sizeof e);
}
/* the pairing request waits KBD_REQ_DELAY_MS after the link is up (a Linux host drops ACL that
 * beats the connection's event): nothing before, then the loop sends it */
static void req_after_delay(void) {
  check(nsent == 0, "connected: no pairing request at once");
  clk += 299;
  kbd_run(clk);
  check(nsent == 0, "  nor at 299 ms");
  clk += 1;
  kbd_run(clk);
}
static void enc_change(u8 status) {
  const u8 e[] = {0x08, 4, status, (u8)H, 0x00, 0x01};
  nsent = 0;
  evt(e, sizeof e);
}

static void hexv(const char *h, u8 *o, int n, int lsb) {   /* the specification writes values MSB first */
  u8 t[64];
  for (int i = 0; i < n; i++) {
    unsigned v;
    sscanf(h + 2 * i, "%2x", &v);
    t[i] = (u8)v;
  }
  for (int i = 0; i < n; i++) o[i] = lsb ? t[n - 1 - i] : t[i];
}

static void vectors(void) {
  u8 k[16], s[16], want_[16], z[16] = {0}, r[16], preq[7], pres[7], ia[6], ra[6], out[16], r1[16], r2[16], irk[16], p3[3];
  hexv("000102030405060708090a0b0c0d0e0f", k, 16, 0);     /* FIPS-197 appendix C.1 */
  hexv("00112233445566778899aabbccddeeff", s, 16, 0);
  hexv("69c4e0d86a7b0430d8cdb78070b4c55a", want_, 16, 0);
  aes128(k, s);
  check(!memcmp(s, want_, 16), "AES-128 (FIPS-197 C.1)");
  hexv("5783D52156AD6F0E6388274EC6702EE0", r, 16, 1);     /* Core Vol 3 Part H 2.2.3 */
  hexv("07071000000101", preq, 7, 1);
  hexv("05000800000302", pres, 7, 1);
  hexv("A1A2A3A4A5A6", ia, 6, 1);
  hexv("B1B2B3B4B5B6", ra, 6, 1);
  hexv("1e1e3fef878988ead2a74dc5bef13b86", want_, 16, 1);
  bt_c1(z, r, preq, pres, 1, ia, 0, ra, out);
  check(!memcmp(out, want_, 16), "c1 (Core Vol 3 Part H 2.2.3)");
  hexv("000F0E0D0C0B0A091122334455667788", r1, 16, 1);     /* 2.2.4 */
  hexv("010203040506070899AABBCCDDEEFF00", r2, 16, 1);
  hexv("9a1fe1f0e8b0f49b5b4216ae796da062", want_, 16, 1);
  bt_s1(z, r1, r2, out);
  check(!memcmp(out, want_, 16), "s1 (Core Vol 3 Part H 2.2.4)");
  hexv("ec0234a357c8ad05341010a60a397d9b", irk, 16, 1);     /* Core Vol 6 Part C 1 (ah) */
  hexv("708194", p3, 3, 1);
  check(bt_ah(irk, p3) == 0x0dfbaa, "ah (Core Vol 6 Part C 1)");
#ifdef BT_SC
  {
    u8 u[32], v[32], x[16], w[32], n2[16], a1[6], a2[6], mk[16], ltk[16], rr[16], m[64];
    static const u8 io[3] = {0x02, 0x01, 0x01};
    hexv("2b7e151628aed2a6abf7158809cf4f3c", k, 16, 0);   /* RFC 4493 4: empty, 16 and 64 bytes */
    aes_cmac(k, m, 0, out);
    hexv("bb1d6929e95937287fa37d129b756746", want_, 16, 0);
    check(!memcmp(out, want_, 16), "AES-CMAC empty (RFC 4493)");
    hexv("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
         "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710", m, 64, 0);
    aes_cmac(k, m, 16, out);
    hexv("070a16b46b4d4144f79bdd9dd04a287c", want_, 16, 0);
    check(!memcmp(out, want_, 16), "AES-CMAC 16 bytes (RFC 4493)");
    aes_cmac(k, m, 64, out);
    hexv("51f0bebf7e3b9d92fc49741779363cfe", want_, 16, 0);
    check(!memcmp(out, want_, 16), "AES-CMAC 64 bytes (RFC 4493)");
    hexv("20b003d2f297be2c5e2c83a7e9f9a5b9eff49111acf4fddbcc0301480e359de6", u, 32, 1);   /* Vol 3 Part H D.2 */
    hexv("55188b3d32f6bb9a900afcfbeed4e72a59cb9ac2f19d7cfb6b4fdd49f47fc5fd", v, 32, 1);
    hexv("d5cb8454d177733effffb2ec712baeab", x, 16, 1);
    hexv("f2c916f107a9bd1cf1eda1bea974872d", want_, 16, 1);
    bt_f4(u, v, x, 0, out);
    check(!memcmp(out, want_, 16), "f4 (Core Vol 3 Part H D.2)");
    hexv("ec0234a357c8ad05341010a60a397d9b99796b13b4f866f1868d34f373bfa698", w, 32, 1);   /* D.3 */
    hexv("a6e8e7cc25a75f6e216583f7ff3dc4cf", n2, 16, 1);
    hexv("56123737bfce", a1, 6, 1);
    hexv("a713702dcfc1", a2, 6, 1);
    bt_f5(w, x, n2, 0, a1, 0, a2, mk, ltk);
    hexv("2965f176a1084a02fd3f6a20ce636e20", want_, 16, 1);
    check(!memcmp(mk, want_, 16), "f5 MacKey (Core Vol 3 Part H D.3)");
    hexv("6986791169d7cd23980522b594750a38", want_, 16, 1);
    check(!memcmp(ltk, want_, 16), "f5 LTK (Core Vol 3 Part H D.3)");
    hexv("12a3343bb453bb5408da42d20c2d0fc8", rr, 16, 1);   /* D.4 */
    bt_f6(mk, x, n2, rr, io, 0, a1, 0, a2, out);
    hexv("e3c473989cd0e8c5d26c0b09da958f61", want_, 16, 1);
    check(!memcmp(out, want_, 16), "f6 (Core Vol 3 Part H D.4)");
  }
#endif
}

#ifdef BT_SC
/* ---- LE Secure Connections, passkey entry: a keyboard that answers with SC (as the K250 does,
 * AuthReq 0x1D). The controller's P-256 is stood in for: made-up keys and a made-up DHKey, the
 * same on both sides; what is checked is the exchange and f4/f5/f6 as both sides use them. ---- */
static int collect(u8 *out, int max) {            /* the L2CAP frame that went out, put together */
  int have = 0, want_ = -1;
  for (int round = 0; round < 4; round++) {
    for (int i = 0; i < nsent; i++) {
      int pb = sent[i][1] & 0x30, n = sent_n[i] - 4;
      const u8 *d = sent[i] + 4;
      if (pb != 0x10) {
        want_ = d[0] | d[1] << 8;
        d += 4, n -= 4, have = 0;
      }
      if (have + n > max) return -1;
      memcpy(out + have, d, (unsigned)n);
      have += n;
    }
    nsent = 0;
    if (want_ >= 0 && have >= want_) break;
    done();                                        /* the controller took them: the rest follow */
  }
  done();
  return want_ >= 0 && have == want_ ? have : -1;
}
static void from_kbd_long(u16 cid, const u8 *d, int n) {   /* in 27-byte packets, as a controller gives them */
  int off = 0, first = 1;
  nsent = 0;
  while (off < n) {
    u8 b[40];
    int h = first ? 8 : 4, k = n - off > 27 - (h - 4) ? 27 - (h - 4) : n - off;
    b[0] = (u8)H;
    b[1] = (u8)((first ? 0x20 : 0x10) | H >> 8);
    b[2] = (u8)(h - 4 + k);
    b[3] = 0;
    if (first) b[4] = (u8)n, b[5] = 0, b[6] = (u8)cid, b[7] = 0;
    memcpy(b + h, d + off, (unsigned)k);
    host_in(HCI_ACL, b, h + k);
    off += k;
    first = 0;
  }
}
static void sc_test(const u8 mac[6]) {
  static const u8 kb2[6] = {0x41, 0x22, 0x33, 0x44, 0x55, 0xC6};
  u8 pres[7] = {0x02, 0x02, 0x00, 0x1D, 16, 0x00, 0x03}, preq[7], pka[64], pkb[64], dh[32];
  u8 f[80], c[16], na[16], nb[16], cb[16], mk[16], ltk[16], r[16] = {0}, e[16];
  bt_kbd_status_t st;
  u32 pk;
  int n, ok = 1;
  memset(&K, 0, sizeof K);
  memcpy(K.own, mac, 6);
  n_p256 = n_dh = 0;
  for (int i = 0; i < 64; i++) pka[i] = (u8)(0xA0 + i), pkb[i] = (u8)(0x30 + 3 * i);
  for (int i = 0; i < 32; i++) dh[i] = (u8)(0x55 ^ i * 7);
  sc_flip(p256_be, pka, 64);
  sc_flip(dh_be, dh, 32);
  bt_kbd_open(0);
  check(n_p256 == 1 && K.have_pub && !memcmp(K.pub, pka, 64), "SC: open makes our P-256 key (big-endian turned LSB first)");
  {
    const u8 d[] = {2, 0x01, 0x05, 3, 0x03, 0x12, 0x18, 3, 0x19, 0xC1, 0x03};
    adv(0, 1, kb2, d, sizeof d);
  }
  conn_complete(1, kb2);
  req_after_delay();
  memcpy(preq, (const u8[]){0x01, 0x00, 0x00, 0x0D, 16, 0x00, 0x03}, 7);
  want("SC: pairing request with SC", 6, preq, 7);
  from_kbd(6, pres, 7);
  bt_kbd_status(&st);
  pk = st.passkey;
  check(st.state == BT_KBD_PASSKEY, "SC: keyboard answers SC + MITM, KeyboardOnly: passkey shown");
  n = collect(f, sizeof f);
  check(n == 65 && f[0] == 0x0C && !memcmp(f + 1, pka, 64), "SC: our public key sent (65 bytes in three packets)");
  {
    u8 p[65];
    p[0] = 0x0C;
    memcpy(p + 1, pkb, 64);
    from_kbd_long(6, p, 65);
  }
  check(K.dh_todo && n_dh == 0, "SC: its public key in (in pieces): the DHKey a pass later");
  for (int i = 0; i < 20 && ok; i++) {
    u8 z = (u8)(0x80 | (pk >> i & 1u)), p[17];
    n = collect(f, sizeof f);
    ok &= n == 17 && f[0] == 0x03;
    memcpy(c, f + 1, 16);
    for (int j = 0; j < 16; j++) nb[j] = (u8)(i * 16 + j);
    p[0] = 0x03;
    bt_f4(pkb, pka, nb, z, p + 1);                 /* the keyboard's confirm for this bit */
    memcpy(cb, p + 1, 16);
    from_kbd(6, p, 17);
    n = collect(f, sizeof f);
    ok &= n == 17 && f[0] == 0x04;
    memcpy(na, f + 1, 16);
    bt_f4(pka, pkb, na, z, e);
    ok &= !memcmp(e, c, 16);                       /* our confirm checks out on its side */
    p[0] = 0x04;
    memcpy(p + 1, nb, 16);
    from_kbd(6, p, 17);
    if (!ok) printf("      round %d failed\n", i);
  }
  check(ok, "SC: 20 passkey rounds, each confirm right on both sides");
  check(K.sm == SM_CHECK && K.dh_wait && nsent == 0, "SC: DHKey not made yet: waiting for it");
  {
    u8 want_be[64];
    sc_flip(want_be, pkb, 64);
    clk += 200;
    nsent = 0;
    kbd_run(clk);
    check(n_dh == 1 && !memcmp(dh_pub, want_be, 64), "SC: the next pass makes the DHKey from its key (big-endian)");
  }
  bt_f5(dh, na, nb, 0, mac, 1, kb2, mk, ltk);
  r[0] = (u8)pk, r[1] = (u8)(pk >> 8), r[2] = (u8)(pk >> 16);
  bt_f6(mk, na, nb, r, preq + 1, 0, mac, 1, kb2, e);
  n = collect(f, sizeof f);
  check(n == 17 && f[0] == 0x0D && !memcmp(f + 1, e, 16), "SC: DHKey in: our check Ea = f6(MacKey, Na, Nb, passkey, ...)");
  {
    u8 p[17];
    p[0] = 0x0D;
    bt_f6(mk, nb, na, r, pres + 1, 1, kb2, 0, mac, p + 1);
    p[1] ^= 1;                                     /* first a wrong one */
    {
      u8 sm = K.sm;
      from_kbd(6, p, 17);
      n = collect(f, sizeof f);
      check(n == 2 && f[0] == 0x05 && f[1] == 0x0B, "SC: a wrong DHKey check: Pairing Failed 0x0B");
      K.sm = sm;                                   /* (and again, right this time) */
    }
    p[1] ^= 1;
    n_enc = 0;
    from_kbd(6, p, 17);
  }
  check(n_enc == 1 && !memcmp(enc_ltk, ltk, 16) && !enc_lo && !enc_hi && !enc_ediv,
        "SC: its check right: encryption with f5's LTK, EDIV and Rand 0");
  enc_change(0);
  none("SC: encrypted: waiting for its identity (no LTK comes with SC)");
  {
    u8 m[17], a[8] = {0x09, 1};
    m[0] = 0x08;
    memset(m + 1, 0x77, 16);
    from_kbd(6, m, 17);
    memcpy(a + 2, kb2, 6);
    from_kbd(6, a, 8);
  }
  check(K.bonded && K.have_irk && K.sm == SM_DONE && !memcmp(K.ltk, ltk, 16), "SC: its IRK and address in: bonded, GATT next");
}
#endif

/* the controller's queue: a wake met by a queued one, or by a full queue, is a run owed, handed
 * out once the queue is empty (JieLi's thread_schedule runs each counted thread once per wake) */
static void queue(void) {
  int m[QW], a[2] = {7, 8}, n = 0;
  check(!q_take(m, QW), "queue: empty, nothing to take");
  os_taskq_post_type("btctrler", MSG_WAKE, 0, 0);
  os_taskq_post_type("btctrler", 0x400002, 2, a);
  os_taskq_post_type("btctrler", MSG_WAKE, 0, 0);
  os_taskq_post_type("btctrler", MSG_WAKE, 0, 0);
  check(wake_owed == 2, "queue: two wakes behind a queued one: owed, not lost");
  check(q_take(m, QW) && m[0] == MSG_WAKE, "queue: the queued wake first");
  check(q_take(m, QW) && m[0] == 0x400002 && m[1] == 7 && m[2] == 8, "queue: then the message behind it, whole");
  check(q_take(m, QW) && m[0] == MSG_WAKE && q_take(m, QW) && m[0] == MSG_WAKE && !q_take(m, QW),
        "queue: then the two owed wakes, and nothing more");
  while (!os_taskq_post_type("btctrler", 0x400002, 2, a)) n++;
  check(n == QN - 1, "queue: full after QN-1 messages, the next one refused");
  check(!os_taskq_post_type("btctrler", MSG_WAKE, 0, 0) && wake_owed == 1, "queue: a wake at a full queue: owed");
  for (int i = 0; i < 300; i++) os_taskq_post_type("btctrler", MSG_WAKE, 0, 0);
  check(wake_owed == 255, "queue: the runs owed stop at 255, as JieLi's count does");
  n = 0;
  while (q_take(m, QW)) n += m[0] == MSG_WAKE;
  check(n == 255 && !wake_owed, "queue: all owed given out once the rest was taken");
  q_full = q_posts = q_wakes = wake_folded = 0;
}

int main(void) {
  static mm_api_t api;
  static const u8 mac[6] = {0x01, 0x4E, 0x49, 0x4D, 0x46, 0xC2};
  /* the keyboard: a static random address, its keys */
  static const u8 kb[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0xC6};
  static const u8 mouse[6] = {0x21, 0x22, 0x33, 0x44, 0x55, 0xC6};
  static const u8 other[6] = {0x31, 0x22, 0x33, 0x44, 0x55, 0xC6};
  static const u8 ltk[16] = {0xA0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0xAF};
  static const u8 irk[16] = {0x1F, 0x2E, 0x3D, 0x4C, 0x5B, 0x6A, 0x79, 0x88, 0x97, 0xA6, 0xB5, 0xC4, 0xD3, 0xE2, 0xF1, 0x00};
  static const u8 rnd[8] = {0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88};
  static const u8 srand[16] = {0x5A, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0xA5};
  u8 preq[7], pres[7] = {0x02, 0x02, 0x00, 0x05, 16, 0x00, 0x03}, tk[16] = {0}, c[17], mrand[16], stk[16];
  bt_kbd_status_t st;
  bt_key_t k;

  api.say = say; api.ms = ms; api.ticks = ticks; api.delay_us = dly; api.lines = lines;
  A = &api;
  ble_to_controller = capture;
  phase = 1;
  memcpy(K.own, mac, 6);

  vectors();
  queue();

  /* ---- scanning ---- */
  bt_kbd_open(0);
  bt_kbd_status(&st);
  check(st.state == BT_KBD_SCAN && n_scan_on == 1, "open: scanning");
  check(!bt_kbd_poll(&k), "poll before a keyboard: nothing (and safe)");
  {
    const u8 d[] = {2, 0x01, 0x06, 3, 0x03, 0x12, 0x18, 3, 0x19, 0xC2, 0x03};   /* a mouse: HID, look 0x03C2 */
    adv(0, 1, mouse, d, sizeof d);
    check(n_cc == 0, "a mouse with the HID service: not taken");
  }
  {
    const u8 d[] = {2, 0x01, 0x04, 3, 0x03, 0x12, 0x18};   /* a keyboard, not discoverable: on its way home */
    adv(0, 1, other, d, sizeof d);
    check(n_cc == 0, "a keyboard not open to pairing: not taken");
  }
  {
    const u8 d[] = {2, 0x01, 0x05};                         /* ours: the HID service in its scan response, */
    const u8 r[] = {3, 0x03, 0x12, 0x18, 3, 0x19, 0xC0, 0x03, 5, 0x09, 'K', '2', '5', '0'};  /* the plain HID look */
    adv(0, 1, kb, d, sizeof d);
    check(n_cc == 0, "its advertisement alone says nothing yet");
    adv(4, 1, kb, r, sizeof r);
    check(n_cc == 1 && n_scan_off == 1 && cc_p[5] == 1 && !memcmp(cc_p + 6, kb, 6) && cc_p[0] == 48 && cc_p[13] == 24 &&
              cc_p[15] == 40 && cc_p[19] == 0x2C && cc_p[20] == 0x01,
          "its scan response (HID service, look 0x03C0): scan off, LE Create Connection to it");
    bt_kbd_status(&st);
    check(st.state == BT_KBD_CONNECT && !strcmp(st.name, "K250") && st.rssi == -61, "connecting; name, rssi");
  }

  /* ---- pairing ---- */
  {                                                /* the loop's now, taken before the stamps of its pass */
    uint32_t then = clk;
    clk += 2;
    kbd_run(then);
    check(n_cancel == 0, "a connection stamped after the loop's now: not timed out");
  }
  conn_complete(1, kb);
#ifdef BT_DLE
  check(n_dle == 1 && dle_oct == 251 && dle_time == 2120, "BT_DLE: longer packets asked at once (251, 2120 us)");
#else
  check(n_dle == 0, "no data length asked (27-byte packets)");
#endif
  req_after_delay();
#ifdef BT_SC
  memcpy(preq, (const u8[]){0x01, 0x00, 0x00, 0x0D, 16, 0x00, 0x03}, 7);
  want("connected: pairing request (DisplayOnly, bonding + MITM + SC, 16, keys: its LTK and IRK)", 6, preq, 7);
  check(n_p256 >= 1, "  our P-256 key asked of the controller");
#else
  memcpy(preq, (const u8[]){0x01, 0x00, 0x00, 0x05, 16, 0x00, 0x03}, 7);
  want("connected: pairing request (DisplayOnly, bonding + MITM, 16, keys: its LTK and IRK)", 6, preq, 7);
#endif
  {
    uint32_t then = clk - 1;
    nsent = 0;
    kbd_run(then);
    none("a pairing stamped after the loop's now: not given up (no Pairing Failed)");
    check(n_dis == 0, "  and no Disconnect");
  }
  {                                                /* no answer (BlueZ, 2026-12-08): the request again at 3 s */
    clk += 2999;
    kbd_run(clk);
    none("2.999 s with no answer: nothing yet");
    clk += 2;
    kbd_run(clk);
    want("3 s with no answer: the same pairing request again", 6, preq, 7);
    nsent = 0;
    clk += 1000;
    kbd_run(clk);
    none("  and not again a second later");
    nsent = 0;
  }
  from_kbd(6, pres, 7);
  bt_kbd_status(&st);
  check(st.state == BT_KBD_PASSKEY && st.passkey < 1000000u, "keyboard can type: passkey shown");
  printf("      passkey %06u\n", (unsigned)st.passkey);
  tk[0] = (u8)st.passkey;
  tk[1] = (u8)(st.passkey >> 8);
  tk[2] = (u8)(st.passkey >> 16);
  check(nsent == 1 && sent_n[0] == 8 + 17 && sent[0][6] == 6 && sent[0][8] == 0x03, "pairing confirm sent");
  memcpy(c, sent[0] + 8, 17);
  done();
  {
    u8 sc[17];
    sc[0] = 0x03;
    bt_c1(tk, srand, preq, pres, 0, mac, 1, kb, sc + 1);   /* the keyboard's confirm, from the passkey typed */
    from_kbd(6, sc, 17);
  }
  check(nsent == 1 && sent_n[0] == 8 + 17 && sent[0][8] == 0x04, "its confirm in: our random out");
  memcpy(mrand, sent[0] + 9, 16);
  done();
  {
    u8 mc[16];
    bt_c1(tk, mrand, preq, pres, 0, mac, 1, kb, mc);
    check(!memcmp(mc, c + 1, 16), "our confirm checks out on the keyboard's side");
  }
  {
    u8 sr[17];
    sr[0] = 0x04;
    memcpy(sr + 1, srand, 16);
    from_kbd(6, sr, 17);
    bt_s1(tk, srand, mrand, stk);
    check(n_enc == 1 && enc_h == H && !enc_lo && !enc_hi && !enc_ediv && !memcmp(enc_ltk, stk, 16),
          "its random in: encryption started with the STK s1(tk, Srand, Mrand)");
  }
  enc_change(0);
  none("encrypted: waiting for its keys");
  {
    u8 m[17];
    m[0] = 0x06;
    memcpy(m + 1, ltk, 16);
    from_kbd(6, m, 17);
    none("its LTK");
    m[0] = 0x07;
    m[1] = 0x34;
    m[2] = 0x12;
    memcpy(m + 3, rnd, 8);
    from_kbd(6, m, 11);
    none("its EDIV and Rand");
    m[0] = 0x08;
    memcpy(m + 1, irk, 16);
    from_kbd(6, m, 17);
    none("its IRK");
    m[0] = 0x09;
    m[1] = 1;
    memcpy(m + 2, kb, 6);
    from_kbd(6, m, 8);
  }
  bt_kbd_status(&st);
  check(st.bonded == 1, "bonded");
  want("keys in: the HID service looked for", 4, (const u8[]){0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28, 0x12, 0x18}, 9);

  /* ---- GATT ---- */
  from_kbd(4, (const u8[]){0x07, 0x10, 0x00, 0x20, 0x00}, 5);
  want("service 0x10-0x20: its characteristics", 4, (const u8[]){0x08, 0x10, 0x00, 0x20, 0x00, 0x03, 0x28}, 7);
  from_kbd(4, (const u8[]){0x09, 7,
                          0x11, 0x00, 0x06, 0x12, 0x00, 0x4E, 0x2A,     /* protocol mode */
                          0x13, 0x00, 0x12, 0x14, 0x00, 0x22, 0x2A,     /* boot keyboard input */
                          0x16, 0x00, 0x0E, 0x17, 0x00, 0x32, 0x2A},    /* boot keyboard output */
           23);
  want("more characteristics asked from 0x17", 4, (const u8[]){0x08, 0x17, 0x00, 0x20, 0x00, 0x03, 0x28}, 7);
  from_kbd(4, (const u8[]){0x01, 0x08, 0x17, 0x00, 0x0A}, 5);
  {
    int ok = nsent == 2 && is(0, 4, (const u8[]){0x52, 0x12, 0x00, 0x00}, 4) &&
             is(1, 4, (const u8[]){0x04, 0x15, 0x00, 0x17, 0x00}, 5);
    check(ok, "no more: boot protocol written, the input's client configuration looked for");
    if (!ok) dump();
    done();
  }
  from_kbd(4, (const u8[]){0x05, 0x01, 0x15, 0x00, 0x02, 0x29}, 6);
  want("notifications on", 4, (const u8[]){0x12, 0x15, 0x00, 0x01, 0x00}, 5);
  from_kbd(4, (const u8[]){0x13}, 1);
  bt_kbd_status(&st);
  check(st.state == BT_KBD_READY, "ready");
  none("nothing more sent");

  /* ---- reports ---- */
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0x02, 0, 0x04, 0, 0, 0, 0, 0}, 11);   /* Shift + a */
  check(bt_kbd_poll(&k) && k.usage == 0x04 && k.down && k.ch == 'A' && k.mods == 2, "Shift+a: 'A' down");
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 0, 0, 0, 0, 0, 0}, 11);
  check(bt_kbd_poll(&k) && k.usage == 0x04 && !k.down, "released");
  check(!bt_kbd_poll(&k), "nothing else");
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 0x39, 0, 0, 0, 0, 0}, 11);       /* Caps Lock */
  want("Caps Lock: its light on", 4, (const u8[]){0x52, 0x17, 0x00, 0x02}, 4);
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 0x39, 0x05, 0, 0, 0, 0}, 11);    /* + b, Caps held */
  bt_kbd_poll(&k);
  check(bt_kbd_poll(&k) && k.usage == 0x05 && k.ch == 'B', "Caps Lock + b: 'B'");
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 0, 0, 0, 0, 0, 0}, 11);
  while (bt_kbd_poll(&k)) {}
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 0x52, 0x1E, 0, 0, 0, 0}, 11);    /* Up and 1 together */
  check(bt_kbd_poll(&k) && k.usage == 0x52 && k.ch == 0 && bt_kbd_poll(&k) && k.usage == 0x1E && k.ch == '1',
        "Up and 1 at once: two events, Up with no character");
  from_kbd(4, (const u8[]){0x1B, 0x14, 0x00, 0, 0, 1, 1, 1, 1, 1, 1}, 11);          /* rollover */
  check(!bt_kbd_poll(&k), "too many keys: the report says nothing");
  from_kbd(4, (const u8[]){0x1B, 0x99, 0x00, 0, 0, 0x06, 0, 0, 0, 0, 0}, 11);
  check(!bt_kbd_poll(&k), "a notification on another handle: not a key");

  /* ---- the link drops; back from a private address ---- */
  {
    const u8 e[] = {0x05, 4, 0x00, (u8)H, 0x00, 0x08};
    nsent = 0;
    evt(e, sizeof e);
    bt_kbd_status(&st);
    check(st.state == BT_KBD_LOST && st.why == 0x88 && kbd_h == 0xFFFFu, "link lost (08)");
  }
  clk += 600;
  kbd_run(clk);
  bt_kbd_status(&st);
  check(st.state == BT_KBD_SCAN && n_scan_on == 2, "half a second later: scanning again");
  {
    u8 rpa[6], pr[3] = {0x9A, 0x8B, 0x47};                 /* top bits 01: resolvable */
    u32 h = bt_ah(irk, pr);
    const u8 d[1] = {0};
    rpa[0] = (u8)h; rpa[1] = (u8)(h >> 8); rpa[2] = (u8)(h >> 16);
    memcpy(rpa + 3, pr, 3);
    u8 bad[6];
    memcpy(bad, rpa, 6);
    bad[0] ^= 1;
    adv(1, 1, bad, d, 0);
    check(n_cc == 1, "a private address its IRK does not resolve: not taken");
    clk += 45000;                                  /* back long after the pairing's last packet */
    adv(1, 1, rpa, d, 0);
    check(n_cc == 2 && !memcmp(cc_p + 6, rpa, 6), "its private address, resolved: connect");
    conn_complete(1, rpa);
    check(n_enc == 2 && !memcmp(enc_ltk, ltk, 16) && enc_ediv == 0x1234 && enc_lo == 0x84838281u &&
              enc_hi == 0x88878685u,
          "bonded: encryption with its LTK, EDIV, Rand (no pairing)");
    none("nothing sent before encryption");
    clk += 10;
    kbd_run(clk);
    check(K.sm == SM_ENC, "bonded, the pairing long past: encryption is not timed out at once");
    none("nothing sent before encryption, a pass later");
    enc_change(0);
    want("encrypted: the HID service looked for again", 4,
         (const u8[]){0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28, 0x12, 0x18}, 9);
  }
  /* closing: its Disconnect */
  bt_kbd_close();
  check(n_dis >= 1, "close: Disconnect asked");
  {
    const u8 e[] = {0x05, 4, 0x00, (u8)H, 0x00, 0x16};
    evt(e, sizeof e);
    bt_kbd_status(&st);
    check(st.state == BT_KBD_OFF, "closed: off");
  }
  kbd_say();
#ifdef BT_SC
  sc_test(mac);
#endif
  printf("%s\n", fails ? "FAILED" : "PASS");
  return fails != 0;
}
