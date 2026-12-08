/* bk_start.inc: the BK4819 family's start-up words, chosen by the chip's ID (REG_00). Receive
   only. SPDX-License-Identifier: MIT

   The shared core's stage 4 (docs/bk-core.md). A BK4819 and a BK4829 want different start-up
   values: the WaveX project's notes on the UV-32, which ships with either, say a 4819 hears
   nothing on the 4829's. So a radio that can carry either asks the chip first.

   0x4829: the words Baofeng's own firmware sends, read from the UV-21 Pro's stock image
           (docs/uv21-characteristics.md) and held, write for write, by the UV-21 base's tests
           (radios/uv21/base/bk.c still carries its own copy of them, until its next radio check).
           Then the PA off, the FSK defaults, voice inversion off, every GPIO released, no
           interrupts.
   0x4819: none yet. No radio of ours with that chip has said what its stock firmware sends
           (the UV-32's dump will, if ours has one). bk_start returns 0 and writes nothing.

   Include it after bk_rx.inc's BK_H / BK_RD / BK_WR are defined. Every write goes through the
   includer's BK_WR, so through its receive-only gate. */
#ifndef BK_START_INC
#define BK_START_INC
#include <stdint.h>

#define BK_ID_4819 0x4819u
#define BK_ID_4829 0x4829u

static const uint16_t BK_START_29A[][2] = {
    {0x00, 0x8000}, {0x00, 0x0000},                   /* soft reset */
    {0x37, 0x9D1F}, {0x10, 0x0318}, {0x11, 0x033A}, {0x12, 0x03DB}, {0x13, 0x03DE},
    {0x14, 0x0210}, {0x49, 0x2A32}, {0x7B, 0x73DC}, {0x17, 0x7829}, {0x1C, 0x0422},
    {0x1D, 0x2AAB}, {0x1E, 0x4C58}, {0x1F, 0x1657}, {0x3E, 0x94C6}, {0x73, 0x6681},
    {0x77, 0x88EF}, {0x28, 0x0B40}, {0x29, 0xAA00}, {0x2A, 0x6600}, {0x2C, 0x0022},
    {0x2F, 0x9890}, {0x53, 0x2028}, {0x7E, 0x303E}, {0x19, 0x1041}, {0x3A, 0x9A7C},
    {0x46, 0x6050}, {0x4D, 0xA015}, {0x4E, 0x5C10}, {0x4F, 0x2A28}, {0x4C, 0xE520},
    {0x25, 0x6DBA},
};
static const uint16_t BK_START_29B[][2] = {
    {0x7D, 0xE912}, {0x48, 0xB3FF},
    {0x09, 0x006F}, {0x09, 0x106B}, {0x09, 0x2067}, {0x09, 0x3062},   /* DTMF coefficients */
    {0x09, 0x4050}, {0x09, 0x5047}, {0x09, 0x603A}, {0x09, 0x702C},
    {0x09, 0x8041}, {0x09, 0x9037}, {0x09, 0xA025}, {0x09, 0xB017},
    {0x09, 0xC0E4}, {0x09, 0xD0CB}, {0x09, 0xE0B5}, {0x09, 0xF09F},
    {0x75, 0xFA02}, {0x74, 0xFEF0}, {0x44, 0x8D8F}, {0x45, 0x3359},
    {0x36, 0x0022},                                   /* the PA off */
    {0x72, 0x3065}, {0x5C, 0x5665}, {0x5D, 0x0F00},   /* FSK: 1200 baud and its framing */
};

/* start the chip whose REG_00 read id; 1 if there are words for it, 0 (nothing written) if not */
static inline int bk_start(BK_H h, int c, uint32_t id) {
  unsigned i;
  BK_USE(h, c);
  if (id != BK_ID_4829) return 0;
  for (i = 0; i < sizeof BK_START_29A / sizeof BK_START_29A[0]; i++)
    BK_WR(h, c, BK_START_29A[i][0], BK_START_29A[i][1]);
  BK_WR(h, c, 0x40u, (uint16_t)((BK_RD(h, c, 0x40u) & 0xF000u) | 0x050Au));   /* keeps REG_40's top nibble */
  for (i = 0; i < sizeof BK_START_29B / sizeof BK_START_29B[0]; i++)
    BK_WR(h, c, BK_START_29B[i][0], BK_START_29B[i][1]);
  BK_WR(h, c, 0x31u, (uint16_t)(BK_RD(h, c, 0x31u) & ~0x0002u));              /* voice inversion off */
  BK_WR(h, c, 0x07u, 0x61CE);
  BK_WR(h, c, 0x33u, 0xFF00);                                                 /* every GPIO released, low */
  BK_WR(h, c, 0x3Fu, 0x0000);                                                 /* no interrupts */
  return 1;
}

#endif
