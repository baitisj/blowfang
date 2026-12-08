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
int ll_hci_connection_update(u16 h, u16 a, u16 b, u16 c, u16 d, u16 e, u16 f) {
  (void)h; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return 0;
}
int ll_hci_disconnect(u16 h, u8 r) { (void)h; (void)r; n_dis++; return 0; }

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
static void enc_change(u8 status) {
  const u8 e[] = {0x08, 4, status, (u8)H, 0x00, 0x01};
  nsent = 0;
  evt(e, sizeof e);
}

static void hexv(const char *h, u8 *o, int n, int lsb) {   /* the specification writes values MSB first */
  u8 t[32];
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
  memcpy(preq, (const u8[]){0x01, 0x00, 0x00, 0x05, 16, 0x00, 0x03}, 7);
  want("connected: pairing request (DisplayOnly, bonding + MITM, 16, keys: its LTK and IRK)", 6, preq, 7);
  {
    uint32_t then = clk - 1;
    nsent = 0;
    kbd_run(then);
    none("a pairing stamped after the loop's now: not given up (no Pairing Failed)");
    check(n_dis == 0, "  and no Disconnect");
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
    adv(1, 1, rpa, d, 0);
    check(n_cc == 2 && !memcmp(cc_p + 6, rpa, 6), "its private address, resolved: connect");
    conn_complete(1, rpa);
    check(n_enc == 2 && !memcmp(enc_ltk, ltk, 16) && enc_ediv == 0x1234 && enc_lo == 0x84838281u &&
              enc_hi == 0x88878685u,
          "bonded: encryption with its LTK, EDIV, Rand (no pairing)");
    none("nothing sent before encryption");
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
  printf("%s\n", fails ? "FAILED" : "PASS");
  return fails != 0;
}
