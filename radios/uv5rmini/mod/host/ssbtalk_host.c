/* ssbtalk_host.c: a talk through ssblive_core.h and ssbtalk_core.h on the PC, slot by slot, as
 * mod/hsssb.c runs them: the voice link hands over 60 samples each 7.5 ms, the loop stalls, the
 * interrupt comes late, a talk outlasts an over. Checked: every write of the voice goes out once
 * and in order, only 0x70 and 0x36 are written and 0x36 never above the bias, each over ends
 * inside ST_CAP muted, and the last one carries AG7EW. SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define SL_YIELD() ((void)0)
#define SL_FFT(x) sl_fft_sw(x)
#include "ssblive_core.h"
static void wr(uint32_t reg, uint32_t v);
#define ST_WRITE(reg, v) wr((reg), (v))
#include "ssbtalk_core.h"

#define BIAS 120u
#define MAX_W (60u * 8000u)
#define CHECK(c) do { if (!(c)) { printf("ssbtalk: line %d: %s (talk of %u, stall %u)\n", __LINE__, #c, g_len, g_stall); exit(1); } } while (0)

static sl_state sl;
static st_t t;
static uint8_t want[MAX_W], got[MAX_W], keyed[ST_CAP + 8u];
static uint32_t n_want, n_got, g_len, g_stall, r36, r70, in_voice, writes;

static void wr(uint32_t reg, uint32_t v) {
  writes++;
  if (reg == 0x36u) {
    CHECK((v >> 8) <= BIAS && (v & 0xC0u) == 0xC0u && (v & 0x38u) <= 0x10u);
    r36 = v;
  } else {
    CHECK(reg == 0x70u && (v & 0x80u) && v < 0x100u);
    r70 = v;
  }
  if (in_voice) got[n_got++] = (uint8_t)(reg == 0x36u ? v : v & 0x7Fu);
}

/* AG7EW read back from the note's on and off, a unit at a time, its start the first key-down */
static int ident(uint32_t n) {
  uint32_t i, u, at = 0;
  while (at < n && !keyed[at]) at++;
  if (at + ST_UNITS * ST_UNIT > n + ST_UNIT) return 0;
  for (u = 0; u < ST_UNITS; u++) {
    i = at + u * ST_UNIT + ST_UNIT / 2u;
    if ((i < n && keyed[i]) != (ST_CW[u >> 5] >> (u & 31u) & 1u)) return 0;
  }
  return 1;
}

/* len samples spoken; the loop stops for stall slots every two seconds; every skip-th slot's
   interrupt is lost (0: none). The overs it took */
static uint32_t talk(uint32_t len, uint32_t stall, uint32_t skip, uint32_t *late, uint32_t *dry) {
  static int16_t pcm[SL_HOP];
  uint32_t now = 0, fed = 0, blk = 0, overs = 0, i, owed = 0, n = 0, gap = 0, seed = 1u, lost = 0;
  int ended = 0;
  uint8_t w[SL_HOP];
  g_len = len;
  g_stall = stall;
  n_want = n_got = *late = *dry = 0;
  memset(&t, 0, sizeof t);
  sl_init(&sl, 0, 16);
  st_begin(&t, BIAS);
  r36 = st_muted(&t);
  for (;; now++) {
    int stalled = stall && now % 16000u >= 16000u - stall;
    if (!stalled && now % 60u == 0u) {             /* the loop: what the voice link has by now */
      uint32_t have = now < len ? now : len;
      while (fed < have || (now >= len && !ended)) {
        if (fed < have) {
          seed = seed * 1103515245u + 12345u;
          pcm[blk++] = (int16_t)((int32_t)(seed >> 16 & 0x3FFFu) - 8192);
          fed++;
        } else {                                   /* the end: the block filled up, and one more */
          while (blk < SL_HOP) pcm[blk++] = 0;
        }
        if (blk == SL_HOP) {
          int last = fed == have && now >= len;
          for (i = 0; i < (last ? 2u : 1u); i++) {
            sl_block(&sl, pcm, w);
            if (st_put(&t, w, SL_HOP)) {
              memcpy(want + n_want, w, SL_HOP);
              n_want += SL_HOP;
            } else lost++;
            memset(pcm, 0, sizeof pcm);
          }
          blk = 0;
          if (last) ended = 1;
        }
      }
      if (ended) t.ended = 1;
    }
    if (t.phase == ST_DONE) {
      if (!gap) {                                  /* keyed down: what it left */
        overs++;
        *late += t.late;
        *dry += t.dry;
        CHECK((r36 >> 8) == ST_MUTE && t.total <= ST_CAP && r70 >= 0x80u);
        CHECK(!t.ided || ident(n));
        if (t.ided) break;
        CHECK(overs < 40u);
      }
      if (++gap < 400u) continue;                  /* 50 ms to key up again */
      gap = n = 0;
      st_begin(&t, BIAS);
    }
    if (skip && now % skip == 0u) { owed++; continue; }
    writes = 0;
    in_voice = t.phase == ST_IN_VOICE && st_held(&t) && t.total < ST_LEAD + ST_VOICE;
    if (owed && t.phase == ST_IN_VOICE && in_voice) got[n_got++] = want[t.out];
    if (in_voice && !st_held(&t)) in_voice = 0;
    st_slot(&t, 1u + owed);
    CHECK(writes <= 1u);
    in_voice = 0;
    for (; t.phase == ST_IN_ID || t.phase == ST_DONE; owed--) {
      keyed[n++] = (r36 >> 8) > ST_MUTE;
      if (!owed) break;
    }
    owed = 0;
  }
  CHECK(!lost && !st_held(&t));
  return overs;
}

int main(void) {
  static const uint32_t lens[] = {
    0,
    1,
    400,
    8000,
    ST_VOICE - 64u,
    ST_VOICE,
    ST_VOICE + 1u,
    160000,
  };
  uint32_t i, late, dry, n;
  for (i = 0; i < sizeof lens / sizeof *lens; i++) {
    n = talk(lens[i], 0, 0, &late, &dry);
    CHECK(!late && !dry && n_got == n_want && !memcmp(got, want, n_want));
    CHECK(n == 1u + n_want / (ST_VOICE + 1u) || n == 2u + n_want / (ST_VOICE + 1u));
    printf("ssbtalk: %.2f s in %u over(s), %u writes in order\n", lens[i] / 8000.0, n, n_want);
  }
  n = talk(80000u, 2000u, 0, &late, &dry);          /* the loop away 250 ms at a time: the lead covers it */
  CHECK(!late && !dry && n_got == n_want && !memcmp(got, want, n_want));
  n = talk(30000u, 4800u, 0, &late, &dry);          /* 600 ms: a hole, and nothing lost or doubled */
  CHECK(!late && dry && n_got == n_want && !memcmp(got, want, n_want));
  printf("ssbtalk: the loop away 250 ms: no hole; 600 ms: %u empty slots\n", dry);
  n = talk(30000u, 0, 97u, &late, &dry);            /* interrupts lost: their writes skipped, time kept */
  CHECK(late && !dry && n_got == n_want);
  printf("ssbtalk: %u late slots skipped\nssbtalk: ok\n", late);
  return 0;
}
