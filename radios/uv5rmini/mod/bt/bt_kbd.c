/* bt/bt_kbd.c: part of mod/ble.c (included with -D BT_KBD, after bt_att.c): the keyboard host.
 * The radio as LE central and HID-over-GATT host (bt_kbd.h has the calls):
 *   scan       active scan; a keyboard is an advertisement with the HID service 0x1812 or the
 *              keyboard appearance 0x03C1, or (once bonded) the bonded address, its private
 *              addresses resolved with the keyboard's IRK
 *   connect    LE Create Connection (ll_hci_create_conn_ext: the standard 25 bytes)
 *   security   first, before anything else: with a bond, encryption with its LTK; without, LE
 *              legacy pairing as initiator (bt_aes.c's c1/s1), DisplayOnly: a keyboard (IO
 *              KeyboardOnly) gets a passkey to type, others Just Works; the keyboard hands over
 *              its LTK, EDIV, Rand and IRK, kept as the bond
 *   GATT       the HID service (Find By Type Value), its characteristics (Read By Type 0x2803),
 *              Protocol Mode 0x2A4E set to boot (0), notifications on Boot Keyboard Input 0x2A22
 *              (or, without one, on every notifying Report 0x2A4D)
 *   reports    8 bytes (modifiers, reserved, six keys) turned into key-down and key-up events,
 *              Caps Lock kept here and sent to the keyboard's light (Boot Keyboard Output 0x2A32)
 * Facts used: Bluetooth Core 5.x Vol 3 Parts F (ATT), G (GATT), H (SMP); HID over GATT Profile
 * 1.0; USB HID Usage Tables (keyboard page 0x07). Written here from those documents.
 * SPDX-License-Identifier: MIT */
#include "bt_aes.c"
#include "bt_kbd.h"

#define KQ_N 16u
#define KREP_MAX 4
#define KBD_SMP_MS 40000u                          /* pairing: the passkey is typed by a person */
#define KBD_ATT_MS 10000u
#define KBD_CONN_MS 8000u
/* Our pairing request again when nothing answers it: on the bench (2026-12-08) BlueZ as the
 * stand-in keyboard let our first request go unanswered on two links of three, though the
 * controller had sent it (out=0), and the link sat 40 s to the time-out. Every answer seen,
 * the stand-in's and the K250's, came within 0.3 s. */
#ifndef KBD_REQ_AGAIN_MS
#define KBD_REQ_AGAIN_MS 3000u
#endif
/* and the first request a moment after the link is up: hamlet's kernel (2026-12-08) logged
 * "ACL packet for unknown connection handle" at every unanswered request (events and ACL data
 * come up separate USB pipes, so a request sent at once can beat the connection's event and be
 * dropped) and none at the links that paired */
#ifndef KBD_REQ_DELAY_MS
#define KBD_REQ_DELAY_MS 300u
#endif
#ifndef KBD_REQ_TRIES
#define KBD_REQ_TRIES 3u                           /* sends in all, the first one counted */
#endif

enum { SM_IDLE, SM_RSP, SM_CONF, SM_RAND, SM_ENC, SM_KEYS, SM_DONE, SM_PUB, SM_CHECK };
enum { AT_IDLE, AT_SVC, AT_CHR, AT_FIND, AT_CCCD, AT_DONE };

static struct {
  u8 open, st, why, sm, at, method, keysize, rkd, got, caps, leds, pairing;
  u8 peer_t, peer[6], own[6], la_t, la[6], la_disc;
  int8_t rssi;
  char name[17];
  u32 repeat_ms, t_st, t_smp, t_att, t_lost;
  u8 preq[7], pres[7], tk[16], mrand[16], sconf[16];
  u32 passkey;
  /* the bond: what the keyboard handed over */
  u8 bonded, b_t, b_addr[6], ltk[16], rnd[8], irk[16], have_irk;
  u16 ediv;
  /* GATT */
  u16 svc_s, svc_e, next, h_pm, h_in, h_out, h_rep[KREP_MAX], sub[KREP_MAX + 1];
  u8 n_rep, n_sub, i_sub;
  u8 prev[6], prev_mods, rep_key;
  u32 rep_t;
  u8 pool[16];                                     /* randomness: everything heard, stirred */
  u32 n_keys, n_rep_in, n_adv;
  char typed[33];
  u8 n_typed;
  /* passkey entry with keypress notifications: our confirm waits for the keyboard's "entry
     completed" (the K250 heard all six digits and never answered a confirm sent before them) */
  u8 kp_wait, kp_seen, kp_n, kp_flag;
  u32 kp_t;
  u8 req_n, req_wait;                              /* pairing requests sent on this link; the first one due */
  u32 req_t;
#ifdef BT_SC
  /* LE Secure Connections: our P-256 key (the controller's), the keyboard's, the DHKey, the
     passkey's 20 rounds (one bit each), the last nonces and the MacKey */
  u8 sc, sc_round, have_pub, pub_wait, have_dh, dh_wait, dh_todo;
  u8 pub[64], ppub[64], priv[32], dh[32], na[16], nb[16], cb[16], mackey[16];
  u32 t_dh;
#endif
} K;
#ifdef BT_SC
/* P-256 from JieLi's crypto_toolbox_Osize.a (micro-ecc; big-endian byte strings, X then Y). The
 * controller's own LE P-256 commands lead only to weak hooks that do nothing (ll_keys.c), so the
 * host does it. About a second each on the radio: the key at open, before any link; the DHKey
 * a pass after our first confirm went out (the keyboard then waits for a person). */
typedef const void *uecc_curve_t;
int uECC_make_key(u8 *pub, u8 *priv, uecc_curve_t curve);
int uECC_shared_secret(const u8 *pub, const u8 *priv, u8 *secret, uecc_curve_t curve);
int uECC_valid_public_key(const u8 *pub, uecc_curve_t curve);
uecc_curve_t uECC_secp256r1(void);
void uECC_set_rng(int (*rng)(u8 *dest, unsigned size));
static void rnd_get(u8 out[16]);
static int sc_rng(u8 *d, unsigned n) {
  u8 r[16];
  for (unsigned i = 0; i < n; i++) {
    if (!(i & 15u)) rnd_get(r);
    d[i] = r[i & 15u];
  }
  return 1;
}
static void sc_flip(u8 *d, const u8 *s, int n) {   /* 32-byte coordinates: big-endian <-> LSB first */
  for (int c = 0; c < n; c += 32)
    for (int i = 0; i < 32; i++) d[c + i] = s[c + 31 - i];
}
static void sc_key(void) {
  u8 be[64];
  char t[40], *p;
  u32 t0 = now_ms();
  int ok;
  uECC_set_rng(sc_rng);
  ok = uECC_make_key(be, K.priv, uECC_secp256r1());
  if (ok) sc_flip(K.pub, be, 64);
  K.have_pub = (u8)(ok != 0);
  p = mm_int(mm_put(t, "kbd p256 ok="), ok);
  mm_int(mm_put(p, " ms="), (int32_t)(now_ms() - t0));
  line(t);
}
#endif
static bt_key_t kq[KQ_N];
static u32 kq_head, kq_tail;

/* ---- randomness: the controller's LE Rand answers, adverts, timer readings, all stirred
 * through AES. A passkey and the pairing random come out of it. ---- */
static void rnd_mix(const u8 *d, int n) {
  u8 t[16];
#ifndef BLE_HOST
  u32 x = T2_CNT ^ now_ms() << 16;
#else
  u32 x = now_ms();
#endif
  for (int i = 0; i < n; i++) K.pool[i & 15] ^= d[i];
  for (int i = 0; i < 4; i++) K.pool[12 + i] ^= (u8)(x >> 8 * i);
  bt_e(K.pool, K.pool, t);
  memcpy(K.pool, t, 16);
}
static void rnd_get(u8 out[16]) {
  static const u8 one[1] = {0x5A};
  u32 hw[4] = {0x5A};
#ifndef BLE_HOST
  /* the chip's random source: JL_RAND R64L, as JieLi's rand32() and micro-ecc's default RNG */
  for (int i = 0; i < 4; i++) hw[i] = *(volatile u32 *)0x1E3B00u;
#endif
  rnd_mix((const u8 *)hw, 16);                     /* stirred before anything comes out: the P-256 */
  bt_e(K.pool, K.pool + 0, out);                   /* key is made at open, before any LE Rand */
  rnd_mix(one, 1);
}

static void kq_put(u8 usage, u8 mods, u8 down, char ch) {
  if ((kq_head + 1u) % KQ_N == kq_tail) return;    /* full: the oldest stay, this one is lost */
  kq[kq_head].usage = usage;
  kq[kq_head].mods = mods;
  kq[kq_head].down = down;
  kq[kq_head].ch = ch;
  kq_head = (kq_head + 1u) % KQ_N;
}

/* US layout: usage 0x04-0x38 to ASCII, Shift (and Caps Lock for letters); Ctrl gives 0 */
static char kbd_ascii(u8 u, u8 mods, u8 caps) {
  static const char plain[] = "1234567890\r\x1b\b\t -=[]\\#;'`,./";
  static const char shift[] = "!@#$%^&*()\r\x1b\b\t _+{}|~:\"~<>?";
  int sh = (mods & 0x22u) != 0;
  if (mods & 0x11u) return 0;
  if (u >= 0x04 && u <= 0x1D) return (char)((sh ^ caps ? 'A' : 'a') + (u - 0x04));
  if (u >= 0x1E && u <= 0x38) return (sh ? shift : plain)[u - 0x1E];
  return 0;
}

/* six digits, leading zeros kept */
static char *kbd_pk(char *p, u32 v) {
  for (int i = 5; i >= 0; i--, v /= 10u) p[i] = (char)('0' + v % 10u);
  p[6] = 0;
  return p + 6;
}

/* a state change: one short line on the cable (25 characters, about as many milliseconds: the
 * loop may hold that much with a link up) and the screen soon */
static void kbd_say_state(u8 st) {
  char t[40], *p;
  if (K.st == st) return;
  K.st = st;
  K.t_st = now_ms();
  p = mm_int(mm_put(t, "kbd st="), st);
  p = mm_hex(mm_put(p, " why="), K.why, 2);
  if (st == BT_KBD_PASSKEY) kbd_pk(mm_put(p, " passkey "), K.passkey);
  line(t);
  show_soon();
}

#ifdef BT_APP
static void show(void) {}                          /* the screen is the module's (bt.h) */
#else
/* the screen: the keyboard's state, the passkey to type (or the serial link's state, or the
 * keyboard's name), the last ten characters typed */
static void show(void) {
  static const char *const st[7] = {"KBD OFF", "KBD SCAN", "KBD CONN", "KBD PAIR",
                                    "TYPE THIS", "KBD READY", "KBD LOST"};
  static char l1[11], l2[11];
  const char *text[4] = {st[K.st < 7 ? K.st : 0], l1, l2, "KEY ENDS"};
  if (K.st == BT_KBD_PASSKEY) mm_put(kbd_pk(l1, K.passkey), " ENT");
  else if (K.st == BT_KBD_SCAN && !K.bonded) mm_put(l1, "HOLD KBD");  /* what a person does now */
#ifdef BT_SERIAL
  else mm_put(l1, conn != 0xFFFFu ? "SERIAL ON" : "SERIAL ADV");
#else
  else {
    memcpy(l1, K.name, 10);
    l1[10] = 0;
  }
#endif
  mm_put(l2, K.n_typed > 10 ? K.typed + K.n_typed - 10 : K.typed);
  if (K.st == BT_KBD_SCAN && !K.bonded && !K.n_typed) mm_put(l2, "POWER KEY");
  A->lines(text, 4);
}
#endif

/* ---- the link ---- */
/* One L2CAP frame to the keyboard, in packets of at most 27 bytes (the controller's LE ACL size):
 * the first with the L2CAP header, the rest as continuations (Secure Connections' public key is
 * 65 bytes; everything else fits one packet). */
static void kbd_l2cap(u16 cid, const u8 *d, int n) {
  u8 b[8 + 23];
  int off = 0, first = 1;
  if (kbd_h == 0xFFFFu || n > 80 || !ble_to_controller) return;
  if ((oq_head + OQ_N - oq_tail) % OQ_N + (u32)(n + 4 + 26) / 27 >= OQ_N) {
    oq_lost++;                                     /* the frame whole or not at all */
    return;
  }
  while (first || off < n) {
    int h = first ? 8 : 4, k = n - off, room = (int)sizeof b - h;
    if (k > room) k = room;
    b[0] = (u8)kbd_h;
    b[1] = (u8)((kbd_h >> 8 & 0x0Fu) | (first ? 0u : 0x10u));
    b[2] = (u8)(h - 4 + k);
    b[3] = 0;
    if (first) {
      b[4] = (u8)n;
      b[5] = 0;
      b[6] = (u8)cid;
      b[7] = (u8)(cid >> 8);
    }
    memcpy(b + h, d + off, (unsigned)k);
    oq[oq_head].n = (u8)(h + k);
    memcpy(oq[oq_head].b, b, (unsigned)(h + k));
    oq_head = (oq_head + 1u) % OQ_N;
    off += k;
    first = 0;
  }
  tx_pump();
}

static void kbd_drop(u8 why) {
  K.why = why;
  if (kbd_h != 0xFFFFu) ll_hci_disconnect(kbd_h, 0x13);
}

static void kbd_scan(void) {
  static const u8 events[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
  static const u8 le_events[8] = {0x07, 0, 0, 0, 0, 0, 0, 0};   /* + advertising reports */
  dev_hci_set_event_mask(events);
  ll_hci_set_event_mask(le_events);
  ll_hci_scan_set_params(1, 48, 24);               /* active, every 30 ms for 15 ms */
  ll_hci_scan_enable(1, 0);
  ll_hci_get_le_rand();
  kbd_say_state(BT_KBD_SCAN);
}

/* is this advertisement the bonded keyboard: its identity address, or a private address its
 * IRK resolves (top two bits 01: resolvable) */
static int kbd_is_bonded(u8 t, const u8 *a) {
  if (!K.bonded) return 0;
  if (t == K.b_t && !memcmp(a, K.b_addr, 6)) return 1;
  if (t == 1 && K.have_irk && (a[5] & 0xC0u) == 0x40u) {
    u32 h = (u32)a[0] | (u32)a[1] << 8 | (u32)a[2] << 16;
    return bt_ah(K.irk, a + 3) == h;
  }
  return 0;
}

static void kbd_adv(const u8 *b, int n) {
  int nr = b[3], o = 4;
  for (int r = 0; r < nr && o + 9 <= n; r++) {
    u8 et = b[o], at = b[o + 1];
    const u8 *a = b + o + 2;
    int dl = b[o + 8];
    const u8 *d = b + o + 9;
    int8_t rssi;
    int kb = 0, flags = -1, look = -1;
    char nm[17] = {0};
    if (o + 9 + dl + 1 > n) return;
    rssi = (int8_t)d[dl];
    K.n_adv++;
    rnd_mix(a, 6);
    for (int i = 0; i + 1 < dl;) {                 /* the advertising data's structures */
      int l = d[i], ty = d[i + 1];
      if (l == 0 || i + 1 + l > dl) break;
      if ((ty == 0x02 || ty == 0x03))
        for (int j = 2; j + 1 <= l; j += 2)
          if (d[i + j] == 0x12 && d[i + j + 1] == 0x18) kb = 1;
      if (ty == 0x01 && l >= 2) flags = d[i + 2];
      if (ty == 0x19 && l >= 3) look = d[i + 2] | d[i + 3] << 8;
      if ((ty == 0x08 || ty == 0x09) && l >= 2) {
        int m = l - 1 > 16 ? 16 : l - 1;
        memcpy(nm, d + i + 2, (unsigned)m);
        nm[m] = 0;
      }
      i += 1 + l;
    }
    o += 9 + dl + 1;
    if (et == 0 || et == 1) {                      /* connectable: a scan response may follow it */
      K.la_t = at;
      memcpy(K.la, a, 6);
      K.la_disc = (u8)(et == 0 && flags > 0 && (flags & 3));
    } else if (et != 4 || at != K.la_t || memcmp(a, K.la, 6)) {
      continue;                                    /* not connectable, or a reply from someone else */
    }
    if (K.st != BT_KBD_SCAN) continue;
    if (K.bonded) {
      if (!kbd_is_bonded(at, a)) continue;
    } else {
      /* a keyboard, open to pairing: the HID service or the keyboard look (a mouse has the
       * service too, its look 0x03C2), and discoverable (a keyboard on its way back to a
       * host it knows advertises without that); the plain HID look 0x03C0 with the service
       * passes too (some keyboards say only that) */
      if (look == 0x03C1) kb = 1;
      else if (look >= 0 && look != 0x03C0) kb = 0;
      if (!kb || !K.la_disc) continue;
    }
    /* this one: stop scanning and connect (30 to 50 ms, no latency, 3 s timeout) */
    {
      u8 p[25] = {48, 0, 48, 0, 0, at, a[0], a[1], a[2], a[3], a[4], a[5], 0,
                  24, 0, 40, 0, 0, 0, 0x2C, 0x01, 0, 0, 0, 0};
      K.peer_t = at;
      memcpy(K.peer, a, 6);
      K.rssi = rssi;
      if (nm[0]) memcpy(K.name, nm, sizeof K.name);
      at &= 1u;                                    /* (0x02/0x03: identity addresses, after resolving) */
      p[5] = at;
      ll_hci_scan_enable(0, 0);
      ll_hci_create_conn_ext(p);
      kbd_say_state(BT_KBD_CONNECT);
    }
    return;
  }
}

/* the keyboard's L2CAP frames that come in pieces, put back together (kbd_frag) */
static u8 kf_b[72];
static u16 kf_n, kf_want;
static u32 kf_frags, kf_whole, kf_lost;

/* ---- pairing (LE legacy, the radio the initiator) ---- */
static void smp_send(const u8 *d, int n) {
  K.t_smp = now_ms();
  kbd_l2cap(6, d, n);
}

/* the send side at a glance: packets with the controller (all, the keyboard's), waiting in the
 * list, lost for want of room; events the ring dropped (a lost "completed packets" event leaves
 * its room taken for the rest of the link) */
static void kbd_tx_say(const char *what) {
  char t[96], *p = mm_put(t, what);
  p = mm_int(mm_put(p, " sm="), (int32_t)K.sm);
  p = mm_int(mm_put(p, " out="), tx_out);
  p = mm_int(mm_put(p, " k="), tx_k);
  p = mm_int(mm_put(p, " q="), (int32_t)((oq_head + OQ_N - oq_tail) % OQ_N));
  p = mm_int(mm_put(p, " lost="), (int32_t)oq_lost);
#if !defined(BLE_HOST)
  p = mm_int(mm_put(p, " drop="), (int32_t)in_drop);
#endif
  mm_int(mm_put(p, " h="), (int32_t)kbd_h);
  line(t);
}

static void smp_fail(u8 reason) {
  u8 f[2] = {0x05, reason};
  smp_send(f, 2);
  K.sm = SM_IDLE;
  kbd_drop(reason);
}

static void smp_start(void) {
  /* DisplayOnly, no OOB, bonding + MITM (+ Secure Connections), 16-byte keys; we hand over
   * nothing, the keyboard its LTK (EncKey; not with Secure Connections, where both sides make
   * it) and IRK (IdKey) */
#ifdef BT_SC
  static const u8 req[7] = {0x01, 0x00, 0x00, 0x0D, 16, 0x00, 0x03};
  K.sc = 0;
  K.pub_wait = K.dh_wait = K.dh_todo = 0;
  if (!K.have_pub) sc_key();                       /* (made at open; again only if that failed) */
#else
  static const u8 req[7] = {0x01, 0x00, 0x00, 0x05, 16, 0x00, 0x03};
#endif
  memcpy(K.preq, req, 7);
  K.got = 0;
  K.sm = SM_RSP;
  K.req_wait = 0;
  K.req_n = 1;
  K.req_t = now_ms();
  kbd_say_state(BT_KBD_PAIR);
  smp_send(req, 7);
  kbd_tx_say("kbd smp req");                       /* (handed down, or waiting, or lost: which) */
}

static void smp_confirm_out(void) {
  u8 c[17];
  c[0] = 0x03;
  bt_c1(K.tk, K.mrand, K.preq, K.pres, 0, K.own, K.peer_t, K.peer, c + 1);
  smp_send(c, 17);
}

static void gatt_start(void);

#ifdef BT_SC
/* ---- LE Secure Connections (Vol 3 Part H 2.3.5.6), the radio the initiator: public keys,
 * then passkey entry's 20 rounds (or one Just Works round), then the DHKey checks; the LTK is
 * f5's, made on both sides ---- */
static void sc_pub_out(void) {
  u8 p[65];
  p[0] = 0x0C;
  memcpy(p + 1, K.pub, 64);                        /* X then Y, each LSB first: as the controller gave it */
  K.pub_wait = 0;
  smp_send(p, 65);
}
static u8 sc_z(void) { return K.method ? (u8)(0x80u | (K.passkey >> K.sc_round & 1u)) : 0; }
static void sc_confirm_out(void) {
  u8 c[17];
  rnd_get(K.na);
  c[0] = 0x03;
  bt_f4(K.pub, K.ppub, K.na, sc_z(), c + 1);
  smp_send(c, 17);
}
static void sc_r(u8 r[16]) {                       /* ra = rb: the passkey (Just Works: 0) */
  memset(r, 0, 16);
  if (K.method) r[0] = (u8)K.passkey, r[1] = (u8)(K.passkey >> 8), r[2] = (u8)(K.passkey >> 16);
}
static void sc_check_out(void) {
  u8 e[17], r[16];
  K.dh_wait = 0;
  bt_f5(K.dh, K.na, K.nb, 0, K.own, K.peer_t, K.peer, K.mackey, K.ltk);
  sc_r(r);
  e[0] = 0x0D;
  bt_f6(K.mackey, K.na, K.nb, r, K.preq + 1, 0, K.own, K.peer_t, K.peer, e + 1);
  smp_send(e, 17);
}
#endif

static void smp_keys_check(void) {
  /* what the keyboard said it would hand over (pres[6]): EncKey bit 0 (two packets), IdKey
     bit 1 (two packets) */
  u8 want = (u8)((K.rkd & 1u ? 3u : 0u) | (K.rkd & 2u ? 12u : 0u));
#ifdef BT_SC
  if (K.sc) want &= (u8)~3u;                       /* (the LTK is f5's: K.got has it already) */
#endif
  if ((K.got & want) != want) return;
  if (K.got & 3u) K.bonded = 1;
  if (!(K.got & 8u)) {                             /* no identity address: the one it used */
    K.b_t = K.peer_t;
    memcpy(K.b_addr, K.peer, 6);
  }
  K.sm = SM_DONE;
  gatt_start();
}

static void smp_in(const u8 *d, int n) {
  u8 op = n > 0 ? d[0] : 0;
  K.t_smp = now_ms();
  {                                                /* every pairing packet heard: its code (K250, 2026-12-08) */
    char t[48], *p = mm_hex(mm_put(t, "kbd smp op="), op, 2);
    p = mm_hex(mm_put(p, " b1="), n > 1 ? d[1] : 0, 2);
    if (op == 0x02 && n >= 7) {                    /* the response whole: io oob auth key init resp */
      p = mm_put(p, " rsp=");
      for (int i = 1; i < 7; i++) p = mm_hex(p, d[i], 2);
    }
    p = mm_int(mm_put(p, " n="), n);
    mm_int(mm_put(p, " sm="), (int32_t)K.sm);
    line(t);
  }
  switch (op) {
    case 0x02:                                     /* pairing response */
      if (K.sm != SM_RSP || n < 7) return;
      memcpy(K.pres, d, 7);
      K.keysize = d[4] < 16 ? d[4] : 16;
      K.rkd = d[6];
      memset(K.tk, 0, 16);
      /* passkey when either side wants MITM and the keyboard can type (KeyboardOnly 2,
         KeyboardDisplay 4); Just Works otherwise */
      if (((d[3] | K.preq[3]) & 0x04u) && (d[1] == 0x02 || d[1] == 0x04)) {
        u8 r[16];
        rnd_get(r);
        K.passkey = ((u32)r[0] | (u32)r[1] << 8 | (u32)r[2] << 16 | (u32)(r[3] & 0x7F) << 24) % 1000000u;
        K.tk[0] = (u8)K.passkey;
        K.tk[1] = (u8)(K.passkey >> 8);
        K.tk[2] = (u8)(K.passkey >> 16);
        K.method = 1;
        kbd_say_state(BT_KBD_PASSKEY);
      } else {
        K.method = 0;
      }
#ifdef BT_SC
      if (d[3] & K.preq[3] & 0x08u) {              /* both Secure Connections: public keys first */
        K.sc = 1;
        K.sc_round = 0;
        K.have_dh = 0;
        K.sm = SM_PUB;
        if (K.have_pub) sc_pub_out();
        else smp_fail(0x08);                       /* no key of ours: unspecified reason */
        return;
      }
#endif
      rnd_get(K.mrand);
      K.sm = SM_CONF;
      /* our confirm at once: the K250 opens its passkey entry only once it has it (2026-12-08) */
      K.kp_wait = 0;
      K.kp_seen = K.kp_n = 0;
      smp_confirm_out();
      return;
    case 0x0E:                                     /* keypress notification */
      if (n < 2) return;
      K.kp_seen = 1;
      K.kp_t = now_ms();
      if (d[1] == 1) K.kp_n++;                     /* a digit */
      else if (d[1] == 2 && K.kp_n) K.kp_n--;      /* erased */
      else if (d[1] == 0 || d[1] == 3) K.kp_n = 0; /* started, cleared */
      else if (d[1] == 4) K.kp_wait = 1;           /* completed: its confirm should follow, else ours again */
      return;
#ifdef BT_SC
    case 0x0C:                                     /* the keyboard's public key */
      if (!K.sc || K.sm != SM_PUB || n < 65) return;
      memcpy(K.ppub, d + 1, 64);
      if (!memcmp(K.ppub, K.pub, 64)) {            /* our own sent back: refused (2.3.5.6.1) */
        smp_fail(0x08);
        return;
      }
      K.dh_todo = 1;                               /* the DHKey: a pass from now (kbd_run) */
      K.t_dh = now_ms();
      K.sm = SM_CONF;
      if (K.method) sc_confirm_out();              /* passkey: round 1's confirm is ours; Just Works: its */
      return;
    case 0x0D: {                                   /* the keyboard's DHKey check */
      u8 e[16], r[16];
      if (!K.sc || K.sm != SM_CHECK || K.dh_wait || n < 17) return;
      sc_r(r);
      bt_f6(K.mackey, K.nb, K.na, r, K.pres + 1, K.peer_t, K.peer, 0, K.own, e);
      if (memcmp(e, d + 1, 16)) {
        smp_fail(0x0B);                            /* DHKey check failed */
        return;
      }
      for (int i = K.keysize; i < 16; i++) K.ltk[i] = 0;
      K.ediv = 0;
      memset(K.rnd, 0, 8);
      K.got |= 3u;                                 /* the bond's key: f5's LTK, EDIV and Rand 0 */
      K.sm = SM_ENC;
      K.pairing = 1;
      ll_hci_start_encryption(kbd_h, 0, 0, 0, K.ltk);
      return;
    }
#endif
    case 0x03:                                     /* the keyboard's confirm */
#ifdef BT_SC
      if (K.sc) {
        u8 r[17];
        if (K.sm != SM_CONF || n < 17) return;
        memcpy(K.cb, d + 1, 16);
        if (!K.method) rnd_get(K.na);
        r[0] = 0x04;
        memcpy(r + 1, K.na, 16);
        K.sm = SM_RAND;
        smp_send(r, 17);
        return;
      }
#endif
      if (K.sm != SM_CONF || n < 17) return;
      memcpy(K.sconf, d + 1, 16);
      {
        u8 r[17];
        r[0] = 0x04;
        memcpy(r + 1, K.mrand, 16);
        K.sm = SM_RAND;
        kbd_say_state(BT_KBD_PAIR);
        smp_send(r, 17);
      }
      return;
    case 0x04: {                                   /* the keyboard's random: check, then the STK */
      u8 c[16], stk[16];
      if (K.sm != SM_RAND || n < 17) return;
#ifdef BT_SC
      if (K.sc) {
        memcpy(K.nb, d + 1, 16);
        bt_f4(K.ppub, K.pub, K.nb, sc_z(), c);
        if (memcmp(c, K.cb, 16)) {
          smp_fail(0x04);                          /* confirm value failed */
          return;
        }
        if (K.method && ++K.sc_round < 20) {       /* the passkey's next bit */
          K.sm = SM_CONF;
          sc_confirm_out();
          return;
        }
        K.sm = SM_CHECK;
        if (K.have_dh) sc_check_out();
        else K.dh_wait = 1;                        /* when the DHKey is made (kbd_run) */
        return;
      }
#endif
      bt_c1(K.tk, d + 1, K.preq, K.pres, 0, K.own, K.peer_t, K.peer, c);
      if (memcmp(c, K.sconf, 16)) {
        smp_fail(0x04);                            /* confirm value failed */
        return;
      }
      bt_s1(K.tk, d + 1, K.mrand, stk);
      for (int i = K.keysize; i < 16; i++) stk[i] = 0;
      K.sm = SM_ENC;
      K.pairing = 1;                               /* encrypted with the STK: the keys come next */
      ll_hci_start_encryption(kbd_h, 0, 0, 0, stk);
      return;
    }
    case 0x05:                                     /* pairing failed */
      K.sm = SM_IDLE;
      kbd_drop(n > 1 ? d[1] : 0x08);
      return;
    case 0x06:                                     /* encryption information: the LTK */
      if (n >= 17) memcpy(K.ltk, d + 1, 16), K.got |= 1u;
      break;
    case 0x07:                                     /* master identification: EDIV, Rand */
      if (n >= 11) K.ediv = (u16)(d[1] | d[2] << 8), memcpy(K.rnd, d + 3, 8), K.got |= 2u;
      break;
    case 0x08:                                     /* identity information: the IRK */
      if (n >= 17) memcpy(K.irk, d + 1, 16), K.have_irk = 1, K.got |= 4u;
      break;
    case 0x09:                                     /* identity address */
      if (n >= 8) K.b_t = d[1], memcpy(K.b_addr, d + 2, 6), K.got |= 8u;
      break;
    case 0x0B:                                     /* the keyboard asks for security */
      if (K.sm == SM_IDLE && !K.bonded) smp_start();
      return;
    default:
      return;
  }
  if (K.sm == SM_KEYS) smp_keys_check();
}

/* ---- GATT client: the HID service, boot protocol, notifications on ---- */
static void att_out(const u8 *d, int n) {
  K.t_att = now_ms();
  kbd_l2cap(4, d, n);
}

static void gatt_next_sub(void);

static void gatt_start(void) {
  static const u8 q[9] = {0x06, 0x01, 0x00, 0xFF, 0xFF, 0x00, 0x28, 0x12, 0x18};
  K.svc_s = K.svc_e = K.h_pm = K.h_in = K.h_out = 0;
  K.n_rep = K.n_sub = K.i_sub = 0;
  K.at = AT_SVC;
  att_out(q, 9);
}

static void gatt_chr(void) {
  u8 q[7] = {0x08, (u8)K.next, (u8)(K.next >> 8), (u8)K.svc_e, (u8)(K.svc_e >> 8), 0x03, 0x28};
  K.at = AT_CHR;
  att_out(q, 7);
}

static void gatt_chr_done(void) {
  if (K.h_pm) {                                    /* boot protocol: a write command, no answer */
    u8 w[4] = {0x52, (u8)K.h_pm, (u8)(K.h_pm >> 8), 0x00};
    att_out(w, 4);
  }
  if (K.h_in) K.sub[K.n_sub++] = K.h_in;
  else
    for (int i = 0; i < K.n_rep; i++) K.sub[K.n_sub++] = K.h_rep[i];
  if (!K.n_sub) {
    kbd_drop(0x7F);                                /* no keyboard input to listen to */
    return;
  }
  K.i_sub = 0;
  gatt_next_sub();
}

/* the client configuration of sub[i_sub]: looked for behind its value (Find Information) */
static void gatt_next_sub(void) {
  u16 h = K.sub[K.i_sub];
  u16 e = (u16)(h + 3u) > K.svc_e ? K.svc_e : (u16)(h + 3u);
  u8 q[5] = {0x04, (u8)(h + 1u), (u8)((h + 1u) >> 8), (u8)e, (u8)(e >> 8)};
  K.at = AT_FIND;
  att_out(q, 5);
}

static void gatt_sub_done(void) {
  if (++K.i_sub < K.n_sub) {
    gatt_next_sub();
    return;
  }
  K.at = AT_DONE;
  memset(K.prev, 0, 6);
  K.prev_mods = 0;
  K.rep_key = 0;
  kbd_say_state(BT_KBD_READY);
  if (K.leds) bt_kbd_leds(K.leds);
}

static void kbd_report(const u8 *r, int n) {
  u32 now = now_ms();
  u8 mods;
  if (n != 8) return;
  K.n_rep_in++;
  mods = r[0];
  for (int i = 2; i < 8; i++)
    if (r[i] == 0x01) return;                      /* too many keys at once: the report says nothing */
  for (int i = 0; i < 6; i++) {                    /* released */
    u8 u = K.prev[i];
    int still = 0;
    if (!u) continue;
    for (int j = 2; j < 8; j++) still |= r[j] == u;
    if (!still) {
      kq_put(u, mods, 0, 0);
      if (u == K.rep_key) K.rep_key = 0;
    }
  }
  for (int j = 2; j < 8; j++) {                    /* pressed */
    u8 u = r[j];
    int was = 0;
    char ch;
    if (!u) continue;
    for (int i = 0; i < 6; i++) was |= K.prev[i] == u;
    if (was) continue;
    if (u == 0x39) {                               /* Caps Lock: kept here, and on its light */
      K.caps ^= 1;
      bt_kbd_leds((u8)((K.leds & ~2u) | (K.caps ? 2u : 0u)));
    }
    ch = kbd_ascii(u, mods, K.caps);
    kq_put(u, mods, 1, ch);
    K.n_keys++;
    if (ch >= ' ' && ch < 127) {
      if (K.n_typed >= sizeof K.typed - 1) {
        for (u32 i = 0; i + 1 < sizeof K.typed - 1; i++) K.typed[i] = K.typed[i + 1];
        K.n_typed--;
      }
      K.typed[K.n_typed++] = ch;
      K.typed[K.n_typed] = 0;
      show_key();
    }
    K.rep_key = u;
    K.rep_t = now + 500u;                          /* the first repeat after half a second */
  }
  memcpy(K.prev, r + 2, 6);
  K.prev_mods = mods;
}

static void att_client_in(const u8 *d, int n) {
  u8 op = n > 0 ? d[0] : 0;
  if (op == 0x1B || op == 0x1D) {                  /* notification, indication */
    u16 h;
    if (n < 3) return;
    h = (u16)(d[1] | d[2] << 8);
    for (int i = 0; i < K.n_sub; i++)
      if (K.sub[i] == h) kbd_report(d + 3, n - 3);
    if (op == 0x1D) {
      static const u8 c[1] = {0x1E};
      kbd_l2cap(4, c, 1);
    }
    return;
  }
  if (op == 0x02) {                                /* the keyboard asks our MTU: 23 */
    static const u8 r[3] = {0x03, 23, 0};
    kbd_l2cap(4, r, 3);
    return;
  }
  if (op != 0x01 && op != 0x05 && op != 0x07 && op != 0x09 && op != 0x13) {
    if (!(op & 0x40u) && (op & 1u) == 0 && n >= 1) {   /* any other request: not supported */
      u8 e[5] = {0x01, op, n >= 3 ? d[1] : 0, n >= 3 ? d[2] : 0, 0x06};
      kbd_l2cap(4, e, 5);
    }
    return;
  }
  K.t_att = 0;
  switch (K.at) {
    case AT_SVC:
      if (op == 0x07 && n >= 5) {
        K.svc_s = (u16)(d[1] | d[2] << 8);
        K.svc_e = (u16)(d[3] | d[4] << 8);
        K.next = K.svc_s;
        gatt_chr();
      } else {
        kbd_drop(0x7E);                            /* no HID service */
      }
      return;
    case AT_CHR:
      if (op == 0x09 && n >= 2) {
        int len = d[1];
        u16 last = K.next;
        for (int o = 2; len >= 7 && o + len <= n; o += len) {
          u16 dh = (u16)(d[o] | d[o + 1] << 8), vh = (u16)(d[o + 3] | d[o + 4] << 8);
          u8 pr = d[o + 2];
          u16 uu = len == 7 ? (u16)(d[o + 5] | d[o + 6] << 8) : 0;
          last = dh;
          if (uu == 0x2A4E) K.h_pm = vh;
          else if (uu == 0x2A22) K.h_in = vh;
          else if (uu == 0x2A32) K.h_out = vh;
          else if (uu == 0x2A4D && (pr & 0x10u) && K.n_rep < KREP_MAX) K.h_rep[K.n_rep++] = vh;
        }
        if (last >= K.svc_e || last < K.next) {
          gatt_chr_done();
        } else {
          K.next = (u16)(last + 1u);
          gatt_chr();
        }
      } else {
        gatt_chr_done();                           /* 0x0A: no more */
      }
      return;
    case AT_FIND: {
      u16 cccd = 0;
      if (op == 0x05 && n >= 2 && d[1] == 1)
        for (int o = 2; o + 4 <= n; o += 4)
          if (d[o + 2] == 0x02 && d[o + 3] == 0x29) {
            cccd = (u16)(d[o] | d[o + 1] << 8);
            break;
          }
      if (!cccd) cccd = (u16)(K.sub[K.i_sub] + 1u);   /* the usual place */
      {
        u8 w[5] = {0x12, (u8)cccd, (u8)(cccd >> 8), 0x01, 0x00};
        K.at = AT_CCCD;
        att_out(w, 5);
      }
      return;
    }
    case AT_CCCD:
      gatt_sub_done();                             /* written, or refused: on to the next */
      return;
    default:
      return;
  }
}

#ifdef BT_KBD_DIAG
/* -D BT_KBD_DIAG: the keyboard link traced as bt_host.c traces a service link (its record's
 * taps, the packets heard by channel, the controller's timers and events), said when the link
 * ends; and the controller's answers to the central's commands. For a link that does not get
 * going (2026-12-08: every link to hamlet's stand-in ended with 08 within 0.2 s). */
static u32 kd_t0, kd_n;
static void kd_start(u16 h, const u8 *b, int n) {
  char t[96], *p;
  u16 to = n >= 20 ? (u16)(b[18] | b[19] << 8) : 0;
  p = mm_hex(mm_put(t, "kbd conn st="), b[3], 2);
  p = mm_int(mm_put(p, " role="), b[6]);
  p = mm_int(mm_put(p, " at="), b[7]);
  p = mm_int(mm_put(p, " int="), n >= 16 ? b[14] | b[15] << 8 : -1);
  p = mm_int(mm_put(p, " lat="), n >= 18 ? b[16] | b[17] << 8 : -1);
  p = mm_int(mm_put(p, " to="), to);
  line(t);
  if (b[3]) return;
  kd_t0 = tr_t0 = now_ms();
  c_to = to;
  rp_n = ep_n = 0;
  ll_n = 0;
  hw_have = 0;
  lk_ok = lk_bad = lk_run = lk_run_max = 0;
  for (int i = 0; i < 40; i++) ch_ok[i] = ch_bad[i] = 0, ch_lv[i] = 0;
  lk_frozen = 0;
  for (int i = 0; i < TN; i++)
    if (tm[i].f && tm[i].priv && tm[i].period == to * 10u) {
      memcpy(cs_a, (u8 *)tm[i].priv, sizeof cs_a);
      cs_have = 1;
#if !defined(BLE_HOST) && !defined(BLE_DRY)
      taps_on((u8 *)tm[i].priv, h);
#endif
    }
}
static void kd_end(const u8 *b) {
  char t[96], *p;
  lk_frozen = 1;
  lk_ent = 0;
  p = mm_hex(mm_put(t, "kbd disc why="), b[5], 2);
  p = mm_int(mm_put(p, " after "), (int32_t)(now_ms() - kd_t0));
  p = mm_int(mm_put(p, " rx="), (int32_t)lk_ok);
  p = mm_int(mm_put(p, " bad="), (int32_t)lk_bad);
  p = mm_int(mm_put(p, " run="), (int32_t)lk_run_max);
  p = mm_int(mm_put(p, " sm="), K.sm);
  p = mm_int(mm_put(p, " tx="), tx_k);
  line(t);
  if (kd_n++ < 3) log_say();                   /* (the first three: they are long) */
}
#endif

/* ---- from the host (bt_host.c's host_in): 1 when it was the keyboard's ---- */
static int kbd_event(const u8 *b, int n) {
#ifdef BT_KBD_DIAG
  if (b[0] == 0x0F && n >= 6 && b[2] != 0) {       /* a command refused: its status and opcode */
    char t[48], *p = mm_hex(mm_put(t, "kbd cmd st="), b[2], 2);
    mm_hex(mm_put(p, " op="), (u32)(b[4] | b[5] << 8), 4);
    line(t);
  }
  if (b[0] == 0x3E && n >= 7 && b[2] == 0x01 && b[6] == 0x00) kd_start((u16)(b[4] | (b[5] & 0x0F) << 8), b, n);
  if (b[0] == 0x05 && n >= 6 && kbd_h != 0xFFFFu && (u16)(b[3] | (b[4] & 0x0F) << 8) == kbd_h) kd_end(b);
#endif
  if (b[0] == 0x3E && n >= 4 && b[2] == 0x02) {           /* advertising reports */
    if (K.open) kbd_adv(b, n);
    return 1;
  }
  if (b[0] == 0x3E && n >= 7 && b[2] == 0x01 && b[6] == 0x00) {   /* a link we started */
    if (b[3] != 0) {                               /* none: cancelled (0x02) or failed */
      K.why = (u8)(0x80u | b[3]);
      K.t_lost = now_ms();
      kbd_say_state(K.open ? BT_KBD_LOST : BT_KBD_OFF);
      return 1;
    }
    kbd_h = (u16)(b[4] | (b[5] & 0x0F) << 8);
    K.req_wait = 0;
    kf_n = kf_want = 0;                            /* (no piece of an old link's frame) */
    K.peer_t = b[7] & 1u;
    K.why = 0;                                     /* (why: this link's failure, if it has one) */
    memcpy(K.peer, b + 8, 6);
    K.sm = SM_IDLE;
    K.at = AT_IDLE;
    K.pairing = 0;
    tx_k = 0;
    if (!K.open) {                                 /* closed while it was coming up */
      ll_hci_disconnect(kbd_h, 0x13);
      return 1;
    }
    if (kbd_is_bonded(K.peer_t, K.peer)) {         /* bonded: encrypt with its key */
      u32 lo = (u32)K.rnd[0] | (u32)K.rnd[1] << 8 | (u32)K.rnd[2] << 16 | (u32)K.rnd[3] << 24;
      u32 hi = (u32)K.rnd[4] | (u32)K.rnd[5] << 8 | (u32)K.rnd[6] << 16 | (u32)K.rnd[7] << 24;
      K.sm = SM_ENC;
      K.t_smp = now_ms();                          /* the encryption's own time, not the old pairing's */
      kbd_say_state(BT_KBD_PAIR);
      ll_hci_start_encryption(kbd_h, lo, hi, K.ediv, K.ltk);
    } else {
#ifdef BT_DLE
      ll_hci_set_data_length(kbd_h, 251, 2120);    /* LL_LENGTH_REQ: frames of up to 251 in one packet */
#endif
      K.req_wait = 1;                              /* smp_start from kbd_run, KBD_REQ_DELAY_MS on */
      K.req_t = now_ms();
    }
    return 1;
  }
  if (b[0] == 0x13 && n >= 7 && kbd_h != 0xFFFFu && (u16)(b[3] | (b[4] & 0x0F) << 8) == kbd_h) {
    int k = b[5] | b[6] << 8;                      /* sent on the keyboard's link: room again */
    if (k > tx_k) k = tx_k;
    tx_k -= k;
    tx_out = tx_out > k ? tx_out - k : 0;
    tx_pump();
    return 1;
  }
  if (b[0] == 0x05 && n >= 6 && kbd_h != 0xFFFFu && (u16)(b[3] | (b[4] & 0x0F) << 8) == kbd_h) {
    kbd_h = 0xFFFFu;
    tx_out = tx_out > tx_k ? tx_out - tx_k : 0;    /* what was with the controller for it is gone */
    tx_k = 0;
    if (!K.why) K.why = (u8)(0x80u | b[5]);
    K.sm = SM_IDLE;
    K.at = AT_IDLE;
    K.rep_key = 0;
    K.t_smp = K.t_att = 0;                         /* no timer of this link may end the next one */
    K.req_wait = 0;
#ifdef BT_SC
    K.dh_todo = 0;
#endif
    if (K.open) {
      kbd_say_state(BT_KBD_LOST);
      K.t_lost = now_ms();
    } else {
      kbd_say_state(BT_KBD_OFF);
    }
    return 1;
  }
  if ((b[0] == 0x08 || b[0] == 0x30) && n >= 5 && kbd_h != 0xFFFFu &&
      (u16)(b[3] | (b[4] & 0x0F) << 8) == kbd_h) {        /* encryption change, key refresh */
    if (b[2] != 0 || (b[0] == 0x08 && n >= 6 && !b[5])) {
      if (b[2] == 0x06) K.bonded = 0;              /* the keyboard forgot us: pair afresh */
      kbd_drop((u8)(0x80u | b[2]));
      return 1;
    }
    if (K.sm == SM_ENC) {
      if (K.pairing) {                             /* after pairing: its keys come now */
        K.sm = SM_KEYS;
        K.pairing = 0;
        smp_keys_check();
      } else {
        K.sm = SM_DONE;
        gatt_start();
      }
    }
    return 1;
  }
  if (b[0] == 0x0E && n >= 14 && b[3] == 0x18 && b[4] == 0x20) {   /* LE Rand's answer */
    rnd_mix(b + 6, 8);
    return 0;
  }
  return 0;
}

/* the keyboard's L2CAP in pieces (start + continuations, or a start cut short): put together
   and said, so a pairing packet that comes in two never goes missing unseen */
static void kbd_acl(u16 cid, const u8 *d, int n);
static void kbd_frag(const u8 *b, int n) {
  char t[64], *p;
  int pb, len;
  if (n < 4) return;
  pb = (b[1] >> 4) & 3;
  len = n - 4;
  kf_frags++;
  p = mm_int(mm_put(t, "kbd frag pb="), pb);
  p = mm_int(mm_put(p, " n="), n);
  p = mm_int(mm_put(p, " have="), kf_n);
  mm_int(mm_put(p, " want="), kf_want);
  line(t);
  if (pb != 1) {                                   /* a start: L2CAP length + 4 header bytes */
    u32 want = len >= 2 ? (u32)(b[4] | b[5] << 8) + 4u : 0;   /* (in 32 bits: 0xFFFF + 4 wrapped) */
    kf_n = 0;
    kf_want = want <= sizeof kf_b ? (u16)want : 0xFFFFu;   /* too long: lost below */
  } else if (!kf_want) {
    kf_lost++;
    return;
  }
  if (kf_n + len > (int)sizeof kf_b || kf_want > sizeof kf_b) {
    kf_lost++;
    kf_n = kf_want = 0;
    return;
  }
  memcpy(kf_b + kf_n, b + 4, (unsigned)len);
  kf_n = (u16)(kf_n + len);
  if (kf_want && kf_n >= kf_want) {
    kf_whole++;
    kbd_acl((u16)(kf_b[2] | kf_b[3] << 8), kf_b + 4, kf_want - 4);
    kf_n = kf_want = 0;
  }
}

static void kbd_acl(u16 cid, const u8 *d, int n) {
  if (cid == 6) smp_in(d, n);
  else if (cid == 4) att_client_in(d, n);
  else if (cid == 5 && n >= 2 && d[0] == 0x12) {   /* the keyboard asks for other timing: yes */
    u8 r[6] = {0x13, d[1], 2, 0, 0, 0};
    kbd_l2cap(5, r, 6);
    if (n >= 12)
      ll_hci_connection_update(kbd_h, (u16)(d[4] | d[5] << 8), (u16)(d[6] | d[7] << 8),
                               (u16)(d[8] | d[9] << 8), (u16)(d[10] | d[11] << 8), 0, 0);
  } else if (cid == 5 && n >= 2 && d[0] != 0x13 && d[0] != 0x01) {
    u8 r[6] = {0x01, d[1], 2, 0, 0, 0};            /* other signalling: rejected */
    kbd_l2cap(5, r, 6);
  }
}

/* ---- the loop's turn: time-outs, autorepeat, scanning again ----
 * A stamp may be newer than the loop's own now (taken at the top of its pass, before the host
 * steps that set the stamps): so the differences are signed. Unsigned, a stamp 2 ms in the
 * future read as 49 days gone, and the radio (2026-12-08, trials cb74b5d and dac109f) gave up
 * every pairing at once ("SMP timeout", Pairing Failed 08 and a Disconnect 0.1 s into each link)
 * and cancelled every connection as it began. */
static int kbd_past(u32 now, u32 t, u32 ms) { return (int32_t)(now - t) >= (int32_t)ms; }

static void kbd_run(u32 now) {
  if (!K.open) return;
  if (K.st == BT_KBD_LOST && kbd_past(now, K.t_lost, 500u) && kbd_h == 0xFFFFu) kbd_scan();
  if (K.st == BT_KBD_CONNECT && kbd_past(now, K.t_st, KBD_CONN_MS)) {
    ll_hci_create_conn_cancel();
    K.why = 0x81;
    K.t_lost = now;
    kbd_say_state(BT_KBD_LOST);
  }
  /* the K250 trial: "completed" came and its confirm did not: ours once more, 3 s on */
#ifdef BT_SC
  if (K.dh_todo && kbd_past(now, K.t_dh, 100u)) {  /* the DHKey, with our confirm on its way */
    u8 be[64], sec[32];
    char t[40], *p;
    u32 t0 = now_ms();
    int ok;
    K.dh_todo = 0;
    sc_flip(be, K.ppub, 64);
    ok = uECC_valid_public_key(be, uECC_secp256r1()) && uECC_shared_secret(be, K.priv, sec, uECC_secp256r1());
    p = mm_int(mm_put(t, "kbd dhkey ok="), ok);
    mm_int(mm_put(p, " ms="), (int32_t)(now_ms() - t0));
    line(t);
    if (!ok) {
      if (K.sc && K.sm != SM_IDLE) smp_fail(0x0B);   /* not a point on the curve */
    } else {
      sc_flip(K.dh, sec, 32);
      K.have_dh = 1;
      if (K.dh_wait && K.sm == SM_CHECK) sc_check_out();
    }
  }
  if (K.sc) K.kp_wait = 0;                         /* (Secure Connections: each confirm has its own nonce) */
#endif
  if (K.kp_wait && K.sm == SM_CONF && kbd_past(now, K.kp_t, 3000u)) {
    K.kp_wait = 0;
    line("kbd smp confirm again");
    smp_confirm_out();
  }
  if (K.req_wait && kbd_h != 0xFFFFu && kbd_past(now, K.req_t, KBD_REQ_DELAY_MS)) {
    K.req_wait = 0;
    if (K.sm == SM_IDLE) smp_start();
  }
  if (K.sm == SM_RSP && K.req_n && K.req_n < KBD_REQ_TRIES && kbd_past(now, K.req_t, KBD_REQ_AGAIN_MS)) {
    K.req_n++;
    K.req_t = now;
    smp_send(K.preq, 7);
    kbd_tx_say("kbd smp req again");
  }
  if (K.sm != SM_IDLE && K.sm != SM_DONE && K.t_smp && kbd_past(now, K.t_smp, KBD_SMP_MS)) {
    K.t_smp = 0;
    kbd_tx_say("kbd smp timeout");                 /* where our side's packets were when it gave up */
    smp_fail(0x08);
  }
  if (K.t_att && kbd_past(now, K.t_att, KBD_ATT_MS)) {
    K.t_att = 0;
    kbd_drop(0x7D);
  }
  if (K.st == BT_KBD_READY && K.rep_key && K.repeat_ms && (int32_t)(now - K.rep_t) >= 0) {
    K.rep_t = now + K.repeat_ms;
    kq_put(K.rep_key, K.prev_mods, 1, kbd_ascii(K.rep_key, K.prev_mods, K.caps));
  }
}

/* ---- the calls (bt_kbd.h) ---- */
int bt_kbd_open(uint32_t repeat_ms) {
  K.repeat_ms = repeat_ms;
  if (K.open) return 0;
  K.open = 1;
  K.why = 0;
#ifdef BT_SC
  if (!K.have_pub) sc_key();                       /* ready before a keyboard asks (about a second) */
#endif
  kbd_scan();
  return 0;
}

int bt_kbd_poll(bt_key_t *k) {
  if (kq_tail == kq_head) return 0;
  *k = kq[kq_tail];
  kq_tail = (kq_tail + 1u) % KQ_N;
  return 1;
}

void bt_kbd_status(bt_kbd_status_t *s) {
  s->state = K.st;
  s->bonded = K.bonded;
  s->rssi = K.rssi;
  s->why = K.why;
  s->passkey = K.st == BT_KBD_PASSKEY ? K.passkey : 0;
  memcpy(s->name, K.name, sizeof s->name);
}

void bt_kbd_leds(uint8_t leds) {
  K.leds = leds;
  if (K.st == BT_KBD_READY && K.h_out) {
    u8 w[4] = {0x52, (u8)K.h_out, (u8)(K.h_out >> 8), leds};
    kbd_l2cap(4, w, 4);
  }
}

void bt_kbd_close(void) {
  if (!K.open) return;
  K.open = 0;
  if (K.st == BT_KBD_SCAN) ll_hci_scan_enable(0, 0);
  if (K.st == BT_KBD_CONNECT) ll_hci_create_conn_cancel();
  if (kbd_h != 0xFFFFu) ll_hci_disconnect(kbd_h, 0x13);
  else kbd_say_state(BT_KBD_OFF);
}

/* the keyboard's lines for the cable, said when no link is up (or at the module's end) */
static void kbd_say(void) {
  char t[96], *p = mm_int(mm_put(t, "kbd st="), K.st);
  p = mm_int(mm_put(p, " bonded="), K.bonded);
  p = mm_hex(mm_put(p, " why="), K.why, 2);
  p = mm_int(mm_put(p, " adv="), (int32_t)K.n_adv);
  p = mm_int(mm_put(p, " reports="), (int32_t)K.n_rep_in);
  p = mm_int(mm_put(p, " keys="), (int32_t)K.n_keys);
  p = mm_int(mm_put(p, " in="), K.h_in);
  p = mm_int(mm_put(p, " rep="), K.n_rep);
  p = mm_int(mm_put(p, " rssi="), K.rssi);
  line(t);
  if (K.n_typed) {
    p = mm_put(mm_put(t, "kbd typed "), K.typed);
    line(t);
  }
}
