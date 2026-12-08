/* SPDX-License-Identifier: MIT
 * p256t: how long P-256 takes on the Mini (LE Secure Connections, docs/uv5rmini-bluetooth.md).
 * JieLi's crypto_toolbox_Osize.a (micro-ecc) makes two key pairs and the shared secret both ways,
 * each step timed and said on the cable; the radio's own clock (48 MHz). A "p256 start" line
 * with no line after it within 4 s means the step outlasted the watchdog (the image comes back
 * by itself, MODULE HUNG). Build: tools/mini_mod.py build mod/p256t.c --jl-lib crypto_toolbox_Osize.a */
#include "mini_mod.h"

typedef const void *uecc_curve_t;
int uECC_make_key(uint8_t *pub, uint8_t *priv, uecc_curve_t curve);
int uECC_shared_secret(const uint8_t *pub, const uint8_t *priv, uint8_t *secret, uecc_curve_t curve);
int uECC_valid_public_key(const uint8_t *pub, uecc_curve_t curve);
uecc_curve_t uECC_secp256r1(void);

static const mm_api_t *A;
static void step(const char *what, int ok, uint32_t t0) {
  char t[64], *p = mm_put(mm_put(t, "p256 "), what);
  p = mm_int(mm_put(p, " ok="), ok);
  mm_int(mm_put(p, " ms="), (int32_t)(A->ms() - t0));
  A->say(t);
  A->delay_us(1);                                  /* (the watchdog: fed between steps) */
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static uint8_t pa[64], da[32], pb[64], db[32], sa[32], sb[32];
  uint32_t t0;
  int ok, same = 1;
  (void)ram;
  (void)ram_len;
  A = api;
  api->say("p256 start");
  api->delay_us(1);
  t0 = api->ms();
  ok = uECC_make_key(pa, da, uECC_secp256r1());
  step("key a", ok, t0);
  t0 = api->ms();
  ok = uECC_make_key(pb, db, uECC_secp256r1());
  step("key b", ok, t0);
  t0 = api->ms();
  ok = uECC_valid_public_key(pb, uECC_secp256r1());
  step("valid", ok, t0);
  t0 = api->ms();
  ok = uECC_shared_secret(pb, da, sa, uECC_secp256r1());
  step("dh a", ok, t0);
  t0 = api->ms();
  ok = uECC_shared_secret(pa, db, sb, uECC_secp256r1());
  step("dh b", ok, t0);
  for (int i = 0; i < 32; i++) same &= sa[i] == sb[i];
  {
    char t[48], *p = mm_int(mm_put(t, "p256 end same="), same);
    mm_hex(mm_put(p, " s0="), sa[0], 2);
    api->say(t);
  }
  return same ? 0 : 1;
}
