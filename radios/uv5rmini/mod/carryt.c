/* carryt.c: does the Mini's compiler drop a carry? A test module for one suspected pi32v2-llvm
 * miscompile (-Os, no LTO): in the unrolled sum below the compiler was seen to put a 64-bit pair
 * shift between the low add and the add-with-carry of a 64-bit sum, which in the simulator
 * changes the carry (sums off by 2^32). This runs that function (hfit_err_u, kept out of line)
 * on 40 fixed pseudo-random inputs and compares each sum with one worked out on the PC
 * (the table below, from xorshift32 inputs, exact arithmetic). Prints "ct bad k got exp" for the
 * first few that differ, then "ct end n=40 bad=B". No RF, no screen work, well under a second.
 * On the Mini (2026-12-09): bad=30, the simulator's count, so the chip really loses the carry.
 * That was pi32v2-llvm 23.1.6-2; 23.1.8-5 builds it soundly (no fault found, 0 of 40 wrong in the simulator).
 * To rebuild the faulty one: PI32V2_BIN at 23.1.6-2 and `mini_mod.py build ... --lint expect`.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

typedef long long fx_acc;
static inline int fx_rshr(fx_acc x, int n) { return (int)((x + ((fx_acc)1 << (n - 1))) >> n); }

/* the unrolled fx_hfit_err that sotto 5a1fd96 had (reverted in 7a8cd23) */
__attribute__((noinline)) fx_acc hfit_err_u(const short *sw, const short *w, int nb, int ar, int ai) {
  int i;
  fx_acc err = 0;
  for (i = 0; i + 1 < nb; i += 2) {
    int er = sw[2 * i] - fx_rshr((fx_acc)ar * w[i], 15), ei = sw[2 * i + 1] - fx_rshr((fx_acc)ai * w[i], 15);
    int fr = sw[2 * i + 2] - fx_rshr((fx_acc)ar * w[i + 1], 15),
        fi = sw[2 * i + 3] - fx_rshr((fx_acc)ai * w[i + 1], 15);
    err += (fx_acc)er * er + (fx_acc)ei * ei + (fx_acc)fr * fr + (fx_acc)fi * fi;
  }
  if (i < nb) {
    int er = sw[2 * i] - fx_rshr((fx_acc)ar * w[i], 15), ei = sw[2 * i + 1] - fx_rshr((fx_acc)ai * w[i], 15);
    err += (fx_acc)er * er + (fx_acc)ei * ei;
  }
  return err;
}

static const unsigned long long expect[40] = {
  0x00000159B2F7FDFDULL,
  0x000001FC0B83F5FAULL,
  0x0000048A650525E0ULL,
  0x000001D2E156EA9CULL,
  0x0000055F54ACCD09ULL,
  0x0000000ABCA68696ULL,
  0x0000014BAEBC96DDULL,
  0x00000309EB05EABCULL,
  0x000005552F632EBBULL,
  0x00000017FACB8C5CULL,
  0x0000011750C647D0ULL,
  0x000002CE130A8346ULL,
  0x0000004CA9F10AA7ULL,
  0x000001D3019D4784ULL,
  0x000000158A215FA3ULL,
  0x0000028013F92919ULL,
  0x000002CE76E0B61AULL,
  0x0000022B551A035AULL,
  0x00000245CD1CB292ULL,
  0x00000218D0C2F072ULL,
  0x0000018632A8D503ULL,
  0x000005B2B02BC0C5ULL,
  0x000001814771E4EAULL,
  0x000000B62B822EC5ULL,
  0x000002907B150C78ULL,
  0x000001EE0FB41898ULL,
  0x000003CABA4DF5F1ULL,
  0x0000011115462C0BULL,
  0x000001497371D207ULL,
  0x000006292E061E69ULL,
  0x00000003964D9EDDULL,
  0x0000009C056643F0ULL,
  0x0000020CB5E5CBBAULL,
  0x0000026DFA39CBEDULL,
  0x00000040A1EC47A7ULL,
  0x0000007DB32A6B10ULL,
  0x000000464923A7B2ULL,
  0x00000000EFBD5444ULL,
  0x00000120ADC3596BULL,
  0x00000306EC730428ULL
};

static volatile uint32_t seed = 0x2545F491;   /* volatile: the inputs are not folded at build time */
static short sw[32], w[16];

static uint32_t xs(uint32_t s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[96], *p;
  uint32_t s = seed, t0 = api->ms();
  int bad = 0;
  (void)ram;
  (void)ram_len;
  api->say("ct start hfit_err_u n=40");
  for (int k = 0; k < 40; k++) {
    s = xs(s);
    int nb = 1 + (int)(s % 16);
    for (int i = 0; i < 2 * nb; i++) s = xs(s), sw[i] = (short)s;
    for (int i = 0; i < nb; i++) s = xs(s), w[i] = (short)(s & 0x7FFF);
    s = xs(s);
    int ar = (int32_t)s >> 11;
    s = xs(s);
    int ai = (int32_t)s >> 11;
    unsigned long long got = (unsigned long long)hfit_err_u(sw, w, nb, ar, ai);
    if (got != expect[k]) {
      if (++bad <= 6) {
        p = mm_put(t, "ct bad k=");
        p = mm_int(p, k);
        p = mm_put(p, " nb=");
        p = mm_int(p, nb);
        p = mm_put(p, " got=");
        p = mm_hex(p, (uint32_t)(got >> 32), 8);
        p = mm_hex(p, (uint32_t)got, 8);
        p = mm_put(p, " exp=");
        p = mm_hex(p, (uint32_t)(expect[k] >> 32), 8);
        p = mm_hex(p, (uint32_t)expect[k], 8);
        api->say(t);
      }
    }
  }
  p = mm_put(t, "ct end n=40 bad=");
  p = mm_int(p, bad);
  p = mm_put(p, " ms=");
  p = mm_int(p, (int32_t)(api->ms() - t0));
  api->say(t);
  return bad;
}
