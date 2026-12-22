/* pigcfg.h: PigAlarm's per-owner settings, one block for the Mini's relay (radios/uv5rmini/mod/
 * pignus.c -D PIG_16FSK=1) and the K6's receiver (c/k6/mod/pig16alrx.c). Jeff 2026-12-22, for the
 * PigAlarm release: "Move to settings first", so one set of release files serves every owner.
 *
 * What one owner sets: the call sign the relay sends in Morse before and after each over, the
 * repeater's input (where the Mini sends, 70 cm) with its PL, and the repeater's output (where
 * the K6 listens). Until now these were compiled in (AG7EW, 440.850 MHz, PL 100.0 Hz, 145.750 MHz).
 *
 * How they get onto a radio: each module carries one pigcfg_t in its image, found by its magic.
 * The release ships the module with the block unset (sum 0). The installer writes the owner's
 * values and the sum into the module's bytes before it signs them (modem/pigcfg.py; the web
 * flasher does the same), exactly as it writes the owner's key into an image. A module reads
 * the block once at its start: a block whose sum and values check out is used, anything else
 * (unset, damaged, out of range) falls back to the PIGCFG_* defaults below, which are today's
 * values, so an unset module behaves as before.
 *
 * Layout (little endian, 28 bytes, 4-byte aligned):
 *   0  magic[8]   "PIGCFG1\0"
 *   8  call[8]    A-Z 0-9 '/', 3 to 7 characters, NUL padded
 *   16 up_hz      the repeater's input: the Mini sends here (PIGCFG_UP_MIN..PIGCFG_UP_MAX)
 *   20 down_hz    the repeater's output: the K6 listens here (PIGCFG_DOWN_MIN..PIGCFG_DOWN_MAX)
 *   24 pl_dhz     the input's PL in tenths of a Hz (670..2541), 0 for none
 *   26 sum        pigcfg_sum() of bytes 8..25; 0 means unset
 * Header only, no statics: each user takes what it needs.
 * SPDX-License-Identifier: MIT */
#ifndef PIGCFG_H
#define PIGCFG_H
#include <stdint.h>

#define PIGCFG_MAGIC "PIGCFG1"
#define PIGCFG_CALL_MAX 7u

#ifndef PIGCFG_CALL
#define PIGCFG_CALL "AG7EW"
#endif
#ifndef PIGCFG_UP_HZ
#define PIGCFG_UP_HZ 440850000u
#endif
#ifndef PIGCFG_DOWN_HZ
#define PIGCFG_DOWN_HZ 145750000u
#endif
#ifndef PIGCFG_PL_DHZ
#define PIGCFG_PL_DHZ 1000u
#endif

#define PIGCFG_UP_MIN 420000000u        /* the Mini sends on 70 cm only (the image's tx_on) */
#define PIGCFG_UP_MAX 450000000u
#define PIGCFG_DOWN_MIN 18000000u       /* the K6's receiver */
#define PIGCFG_DOWN_MAX 1300000000u
#define PIGCFG_PL_MIN 670u
#define PIGCFG_PL_MAX 2541u

typedef struct {
  char magic[8];
  char call[8];
  uint32_t up_hz;
  uint32_t down_hz;
  uint16_t pl_dhz;
  uint16_t sum;
} pigcfg_t;

_Static_assert(sizeof(pigcfg_t) == 28, "pigcfg_t is 28 bytes");

/* a module's block, as shipped: the defaults, sum 0 (unset). volatile, so that the compiler reads
 * the bytes the installer wrote instead of folding in these values. */
#define PIGCFG_BLOCK(name)                                                         \
  __attribute__((used, aligned(4))) static const volatile pigcfg_t name = {        \
    PIGCFG_MAGIC, PIGCFG_CALL, PIGCFG_UP_HZ, PIGCFG_DOWN_HZ, PIGCFG_PL_DHZ, 0}

/* bytes 8..25 summed (each byte times its place, so that swapped bytes don't pass), never 0 */
static inline uint16_t pigcfg_sum(const volatile uint8_t *b)
{
  uint32_t s = 0x5047u, i;
  for (i = 8; i < 26; i++) s += (uint32_t)b[i] * (i - 7u);
  s &= 0xFFFFu;
  return (uint16_t)(s ? s : 1u);
}

/* 1 for a call sign this block can carry: 3-7 of A-Z 0-9 '/', then NULs, with a digit in it */
static inline int pigcfg_call_ok(const volatile char *c)
{
  uint32_t i, n = 0, digit = 0;
  for (i = 0; i < 8u; i++) {
    char ch = c[i];
    if (!ch) break;
    if (ch >= '0' && ch <= '9') digit = 1;
    else if (!((ch >= 'A' && ch <= 'Z') || ch == '/')) return 0;
    n++;
  }
  if (n < 3u || n > PIGCFG_CALL_MAX || !digit) return 0;
  for (; i < 8u; i++)
    if (c[i]) return 0;
  return 1;
}

/* 1 when every field is one the radios can use */
static inline int pigcfg_ok(const volatile pigcfg_t *c)
{
  return pigcfg_call_ok(c->call) && c->up_hz >= PIGCFG_UP_MIN && c->up_hz <= PIGCFG_UP_MAX &&
         c->down_hz >= PIGCFG_DOWN_MIN && c->down_hz <= PIGCFG_DOWN_MAX &&
         (c->pl_dhz == 0u || (c->pl_dhz >= PIGCFG_PL_MIN && c->pl_dhz <= PIGCFG_PL_MAX));
}

/* the block into out: 1 if the installer's values were taken, 0 if the defaults were */
static inline int pigcfg_load(const volatile pigcfg_t *blk, pigcfg_t *out)
{
  static const char def[8] = PIGCFG_CALL;
  const volatile uint8_t *b = (const volatile uint8_t *)blk;
  uint32_t i;
  int set = blk->sum != 0u && blk->sum == pigcfg_sum(b) && pigcfg_ok(blk);
  for (i = 0; i < 8u; i++) out->call[i] = set ? blk->call[i] : def[i];
  out->up_hz = set ? blk->up_hz : PIGCFG_UP_HZ;
  out->down_hz = set ? blk->down_hz : PIGCFG_DOWN_HZ;
  out->pl_dhz = (uint16_t)(set ? blk->pl_dhz : PIGCFG_PL_DHZ);
  out->sum = blk->sum;
  return set;
}

/* the K6's lean read (its module RAM is tight): the repeater output alone, the block's if its sum
 * checks and the value is in range, else the default; *set says which */
static inline uint32_t pigcfg_down(const volatile pigcfg_t *blk, uint32_t *set)
{
  uint32_t hz = blk->down_hz;
  *set = blk->sum != 0u && blk->sum == pigcfg_sum((const volatile uint8_t *)blk) &&
         hz >= PIGCFG_DOWN_MIN && hz <= PIGCFG_DOWN_MAX;
  return *set ? hz : PIGCFG_DOWN_HZ;
}

#ifdef PIGCFG_MORSE
/* Morse for A-Z, 0-9 and '/': a leading 1, then the elements from the first, 1 = dash */
static inline uint32_t pigcfg_morse_code(char ch)
{
  static const uint8_t az[26] = {5, 24, 26, 12, 2, 18, 14, 16, 4, 23, 13, 20, 7,
                                 6, 15, 22, 29, 10, 8, 3, 9, 17, 11, 25, 27, 28};
  static const uint8_t dg[10] = {63, 47, 39, 35, 33, 32, 48, 56, 60, 62};
  if (ch >= 'A' && ch <= 'Z') return az[ch - 'A'];
  if (ch >= '0' && ch <= '9') return dg[ch - '0'];
  if (ch == '/') return 50u;            /* -..-. */
  return 0u;
}

/* the call sign as Morse units, the first in bit 0 of w[0], 1 = tone: a dot one unit on, a dash
 * three, one off between elements, three off after each character (the same as pig16_tx.h's
 * AG7EW table, 52 units). Returns the units, or 0 if they don't fit nw words. */
static inline uint32_t pigcfg_morse(const char *call, uint32_t *w, uint32_t nw)
{
  uint32_t n = 0, i, k;
  for (k = 0; k < nw; k++) w[k] = 0;
  for (i = 0; i < 8u && call[i]; i++) {
    uint32_t c = pigcfg_morse_code(call[i]), b = 0;
    if (!c) return 0;
    while (c >> (b + 1)) b++;           /* b elements below the leading 1 */
    while (b--) {
      uint32_t on = (c >> b) & 1u ? 3u : 1u;
      if (n + on + 1u > nw * 32u) return 0;
      while (on--) {
        w[n >> 5] |= 1u << (n & 31u);
        n++;
      }
      n++;                              /* the gap after an element */
    }
    n += 2u;                            /* three units after a character in all */
  }
  return n <= nw * 32u ? n : 0;
}
#endif

#endif
