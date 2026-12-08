/* bt/bt_aes.c: part of mod/ble.c (included with -D BT_KBD). AES-128 (encryption only, FIPS-197)
 * and the three LE legacy pairing functions built on it (Bluetooth Core, Vol 3 Part H 2.2):
 * c1 (the confirm value), s1 (the short-term key) and ah (resolving a private address).
 * Written here from the standards; mod/host/kbd_host.c checks them against the specification's
 * own sample values. Synchronous, about a millisecond on the radio: no controller round trip.
 *
 * Byte order: Bluetooth sends these values least significant octet first, AES works most
 * significant first. bt_e() takes and gives LSB-first arrays, as they travel, and turns them
 * round for the cipher.
 * SPDX-License-Identifier: MIT */

static const u8 aes_sbox[256] = {
  0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
  0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
  0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
  0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
  0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
  0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
  0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
  0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
  0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
  0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
  0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
  0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
  0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
  0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
  0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
  0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

static u8 aes_xt(u8 x) { return (u8)(x << 1 ^ (x & 0x80 ? 0x1b : 0)); }

/* one block, MSB-first key and state; the round keys are made as the rounds go */
static void aes128(const u8 key[16], u8 s[16]) {
  u8 k[16], rc = 1;
  memcpy(k, key, 16);
  for (int i = 0; i < 16; i++) s[i] ^= k[i];
  for (int round = 1; round <= 10; round++) {
    u8 t[16];
    for (int i = 0; i < 16; i++) t[i] = aes_sbox[s[i]];
    for (int c = 0; c < 4; c++)                    /* shift rows: row r moves r columns left */
      for (int r = 0; r < 4; r++) s[4 * c + r] = t[4 * ((c + r) & 3) + r];
    if (round < 10)
      for (int c = 0; c < 4; c++) {                /* mix columns */
        u8 *a = s + 4 * c, a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], x = (u8)(a0 ^ a1 ^ a2 ^ a3);
        a[0] = (u8)(a0 ^ x ^ aes_xt((u8)(a0 ^ a1)));
        a[1] = (u8)(a1 ^ x ^ aes_xt((u8)(a1 ^ a2)));
        a[2] = (u8)(a2 ^ x ^ aes_xt((u8)(a2 ^ a3)));
        a[3] = (u8)(a3 ^ x ^ aes_xt((u8)(a3 ^ a0)));
      }
    k[0] ^= (u8)(aes_sbox[k[13]] ^ rc);            /* the next round key */
    k[1] ^= aes_sbox[k[14]];
    k[2] ^= aes_sbox[k[15]];
    k[3] ^= aes_sbox[k[12]];
    for (int i = 4; i < 16; i++) k[i] ^= k[i - 4];
    rc = aes_xt(rc);
    for (int i = 0; i < 16; i++) s[i] ^= k[i];
  }
}

/* e(k, p) as the pairing functions use it, on LSB-first arrays */
static void bt_e(const u8 k[16], const u8 p[16], u8 out[16]) {
  u8 kk[16], s[16];
  for (int i = 0; i < 16; i++) kk[i] = k[15 - i], s[i] = p[15 - i];
  aes128(kk, s);
  for (int i = 0; i < 16; i++) out[i] = s[15 - i];
}

/* c1(k, r, preq, pres, iat, ia, rat, ra): preq and pres are the 7-byte pairing request and
 * response as sent (code first), ia and ra the 6-byte addresses as sent */
static void bt_c1(const u8 k[16], const u8 r[16], const u8 preq[7], const u8 pres[7], u8 iat,
                  const u8 ia[6], u8 rat, const u8 ra[6], u8 out[16]) {
  u8 p[16];
  p[0] = iat;
  p[1] = rat;
  memcpy(p + 2, preq, 7);
  memcpy(p + 9, pres, 7);
  for (int i = 0; i < 16; i++) p[i] ^= r[i];
  bt_e(k, p, out);
  memcpy(p, ra, 6);
  memcpy(p + 6, ia, 6);
  memset(p + 12, 0, 4);
  for (int i = 0; i < 16; i++) p[i] ^= out[i];
  bt_e(k, p, out);
}

/* s1(k, r1, r2): r1 the responder's random, r2 the initiator's; the low halves of both */
static void bt_s1(const u8 k[16], const u8 r1[16], const u8 r2[16], u8 out[16]) {
  u8 p[16];
  memcpy(p, r2, 8);
  memcpy(p + 8, r1, 8);
  bt_e(k, p, out);
}

/* ah(irk, prand): a resolvable private address is prand (its top 3 bytes) and this hash */
static u32 bt_ah(const u8 irk[16], const u8 prand[3]) {
  u8 p[16] = {0}, o[16];
  memcpy(p, prand, 3);
  bt_e(irk, p, o);
  return (u32)o[0] | (u32)o[1] << 8 | (u32)o[2] << 16;
}

#ifdef BT_SC
/* ---- LE Secure Connections (Vol 3 Part H 2.2.5 to 2.2.8): AES-CMAC (RFC 4493) and f4, f5, f6
 * on it. The same byte order rule: the functions take LSB-first arrays as they travel, and lay
 * each one into the CMAC message most significant octet first, as the specification writes
 * them. mod/host/kbd_host.c checks them against the specification's sample values (Appendix D). */
static void aes_cmac(const u8 key[16], const u8 *m, int n, u8 out[16]) {   /* MSB-first */
  u8 k1[16], x[16] = {0};
  aes128(key, x);                                  /* L = AES(K, 0) */
  for (int r = 0; r < 2; r++) {                    /* K1, then K2 = K1's K1 */
    u8 c = x[0] & 0x80;
    for (int i = 0; i < 15; i++) x[i] = (u8)(x[i] << 1 | x[i + 1] >> 7);
    x[15] = (u8)(x[15] << 1 ^ (c ? 0x87 : 0));
    if (r == 0) memcpy(k1, x, 16);
  }
  /* x is K2 now: the last block is padded with K2, or taken whole with K1 */
  int nb = n ? (n + 15) / 16 : 1, whole = n && n % 16 == 0;
  u8 s[16] = {0};
  for (int b = 0; b < nb; b++) {
    for (int i = 0; i < 16; i++) {
      int j = b * 16 + i;
      u8 v = j < n ? m[j] : (j == n ? 0x80 : 0);
      if (b == nb - 1) v ^= whole ? k1[i] : x[i];
      s[i] ^= v;
    }
    aes128(key, s);
  }
  memcpy(out, s, 16);
}
static u8 *sc_put(u8 *d, const u8 *lsb, int n) {  /* a value into the message, MSB first */
  for (int i = 0; i < n; i++) d[i] = lsb[n - 1 - i];
  return d + n;
}
static void sc_out(const u8 msb[16], u8 out[16]) { for (int i = 0; i < 16; i++) out[i] = msb[15 - i]; }

/* f4(U, V, X, Z): the confirm values; U, V the public keys' X coordinates (32 bytes) */
static void bt_f4(const u8 u[32], const u8 v[32], const u8 x[16], u8 z, u8 out[16]) {
  u8 m[65], k[16], o[16], *p = sc_put(m, u, 32);
  p = sc_put(p, v, 32);
  *p = z;
  sc_put(k, x, 16);
  aes_cmac(k, m, 65, o);
  sc_out(o, out);
}

/* f5(W, N1, N2, A1, A2): the MacKey and the LTK from the DHKey; an address is its type, then
 * its 6 bytes as sent */
static void bt_f5(const u8 w[32], const u8 n1[16], const u8 n2[16], u8 t1, const u8 a1[6],
                  u8 t2, const u8 a2[6], u8 mackey[16], u8 ltk[16]) {
  static const u8 salt[16] = {0x6C, 0x88, 0x83, 0x91, 0xAA, 0xF5, 0xA5, 0x38,
                              0x60, 0x37, 0x0B, 0xDB, 0x5A, 0x60, 0x83, 0xBE};
  u8 m[53], t[16], o[16], *p;
  sc_put(m, w, 32);
  aes_cmac(salt, m, 32, t);
  m[0] = 0;                                        /* counter */
  m[1] = 0x62, m[2] = 0x74, m[3] = 0x6C, m[4] = 0x65;   /* "btle" */
  p = sc_put(m + 5, n1, 16);
  p = sc_put(p, n2, 16);
  *p++ = t1;
  p = sc_put(p, a1, 6);
  *p++ = t2;
  p = sc_put(p, a2, 6);
  p[0] = 0x01, p[1] = 0x00;                        /* length: 256 bits */
  aes_cmac(t, m, 53, o);
  sc_out(o, mackey);
  m[0] = 1;
  aes_cmac(t, m, 53, o);
  sc_out(o, ltk);
}

/* f6(W, N1, N2, R, IOcap, A1, A2): the DHKey checks; io = {IO capability, OOB, AuthReq} as in the
 * pairing request/response bytes 1..3 */
static void bt_f6(const u8 w[16], const u8 n1[16], const u8 n2[16], const u8 r[16], const u8 io[3],
                  u8 t1, const u8 a1[6], u8 t2, const u8 a2[6], u8 out[16]) {
  u8 m[65], k[16], o[16], *p = sc_put(m, n1, 16);
  p = sc_put(p, n2, 16);
  p = sc_put(p, r, 16);
  p = sc_put(p, io, 3);
  *p++ = t1;
  p = sc_put(p, a1, 6);
  *p++ = t2;
  sc_put(p, a2, 6);
  sc_put(k, w, 16);
  aes_cmac(k, m, 65, o);
  sc_out(o, out);
}
#endif
