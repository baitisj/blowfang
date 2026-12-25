/* gp0find: where does the BK4829's GP0 line go on the UV-21 Pro? (docs/mic.md, the per-radio
   plan; the Mini's radios/uv5rmini/mod/gp0find.c, the same test on the AC695N)

   On the K6 the RF chip's GP0 pin reaches an MCU input (PB1), and GP0 can carry the chip's own
   microphone converter as a 1-bit stream (register 0x34 code 12, Tyler Carr's flux_radio PR 46):
   the K6's mic input, which runs through the base since level 20. Nobody knows whether GP0
   reaches the UV-21's AT32F421 at all. This module looks, with nothing keyed, the cable in and no
   hands, while SURF receives:

     1. as found: registers 0x30, 0x33, 0x34 and each port's mode, pull and input ("gf found",
        "gf port");
     2. follow: GP0 driven (register 0x33 bit 8 clear) as a plain output (0x34 code 0, its level
        from 0x33 bit 0) through a 63-step m-sequence, every MCU input read after each step. A pin
        wired to GP0 agrees all 63 times ("gf follow"), or disagrees all 63 times through an
        inverter ("gf inv"). The same with GP0 not driven is the control ("gf ctl follow": must
        come out empty);
     3. codes: each of 0x34's sixteen output selects, GP0 driven, NS reads of every input in a
        tight loop: the pins that moved at least EDGE_MIN times and the busiest pin's count ("gf
        code"). On the K6 (0x4819) codes 12 to 14 gave a bitstream of about 340,000 edges a
        100 ms and 15 a 13 MHz clock; code 1 is a steady high. Control: code 13 with GP0 not
        driven ("gf ctl code");
     4. everything put back as found and read back ("gf back"), then "gf end".

   Inputs only: a pin set as an output or to its alternate function is never turned round, and its
   input says nothing. A pin in analog mode (PA0 the VOX level, PA1 the battery, and any unused
   one) is an input for the run (its digital input on) and put back. The RF chip's bus (PB3, PB5,
   PB6) and SWD (PA13, PA14) are left alone.

   Register 0x33 goes through the receive-only gate (FACTS.md: it never takes 0x001C, the transmit
   paths): every bit but 8 and 0 (GP0's enable and level) is written back as read, so GPIO2-4
   never move. Only in receive (register 0x30 without its transmit bits 0x000E); nothing
   transmits. GP0 is driven for well under a second in all; a pin of ours that drives the same
   line (none is known) would fight it only that long.

   Settings (-D): NS reads a code (4096), EDGE_MIN (4), STEP_US the follow test's settle (100).
   Returns 0, or -1 not in receive (nothing written), -2 register 0x33 did not take GP0's bits
   (put back first), -3 something did not read back as found.
   SPDX-License-Identifier: MIT */
#include "uv21_mod.h"

#ifndef NS
#define NS 4096u
#endif
#ifndef EDGE_MIN
#define EDGE_MIN 4u
#endif
#ifndef STEP_US
#define STEP_US 100u
#endif

#ifndef REG32
#define REG32(a) (*(volatile uint32_t *)(a))
#endif
#define G_CFGR 0x00u                     /* AT32F421 GPIO: the STM32F0's offsets */
#define G_PULL 0x0Cu
#define G_IDT 0x10u
#define GP0_OFF (1u << 8)                /* register 0x33: 1 = GP0 not driven */
#define GP0_LVL 1u                       /* register 0x33: GP0's level as a plain output */
#define SEL 0x000Fu                      /* register 0x34: GP0's output select */
#define TX_BITS 0x000Eu                  /* register 0x30: the transmit enables */

#define NP 4u
static const uint32_t BASE[NP] = {
    0x48000000u,
    0x48000400u,
    0x48000800u,
    0x48001400u,
};
static const char NAME[NP] = {
    'a',
    'b',
    'c',
    'f',
};
static const uint32_t SKIP[NP] = {
    (1u << 13) | (1u << 14),             /* SWD */
    (1u << 3) | (1u << 5) | (1u << 6),   /* the RF chip's bus */
    0u,
    0u,
};

typedef struct {
  const um_api_t *api;
  uint32_t mask[NP];                     /* the inputs looked at */
  uint32_t cfgr0[NP];                    /* the modes as found */
  uint8_t cnt[NP][16];
  uint16_t edges[NP][16];
  char ln[72];
} gf_t;

static void say(gf_t *g) { g->api->say(g->ln); }

static char *masks(char *p, const uint32_t *m) {
  for (uint32_t k = 0; k < NP; k++) {
    *p++ = ' ';
    *p++ = NAME[k];
    *p++ = '=';
    p = um_hex(p, m[k] & 0xFFFFu, 4);
  }
  *p = 0;
  return p;
}

static void ports(gf_t *g) {
  for (uint32_t k = 0; k < NP; k++) {
    char *p = um_put(g->ln, "gf port ");
    *p++ = NAME[k];
    p = um_hex(um_put(p, " mode="), REG32(BASE[k] + G_CFGR), 8);
    p = um_hex(um_put(p, " pull="), REG32(BASE[k] + G_PULL), 8);
    um_hex(um_put(p, " in="), REG32(BASE[k] + G_IDT), 4);
    say(g);
  }
}

/* the follow test: 63 steps of x^6 + x^5 + 1 on GP0's level, off = GP0 not driven (control) */
static void follow(gf_t *g, uint32_t r33, uint32_t off, const char *tag) {
  uint32_t lfsr = 0x3Fu, fol[NP], inv[NP];
  for (uint32_t k = 0; k < NP; k++)
    for (uint32_t b = 0; b < 16u; b++) g->cnt[k][b] = 0;
  for (uint32_t i = 0; i < 63u; i++) {
    uint32_t bit = lfsr & 1u, nb = ((lfsr >> 5) ^ (lfsr >> 4)) & 1u;
    lfsr = (lfsr >> 1) | (nb << 5);
    g->api->fd_write(0x33, (uint16_t)((r33 & ~(GP0_OFF | GP0_LVL)) | off | bit));
    g->api->delay_us(STEP_US);
    for (uint32_t k = 0; k < NP; k++) {
      uint32_t in = REG32(BASE[k] + G_IDT);
      for (uint32_t b = 0; b < 16u; b++)
        if (((in >> b) & 1u) == bit) g->cnt[k][b]++;
    }
  }
  for (uint32_t k = 0; k < NP; k++) {
    fol[k] = inv[k] = 0;
    for (uint32_t b = 0; b < 16u; b++) {
      if (!((g->mask[k] >> b) & 1u)) continue;
      if (g->cnt[k][b] == 63u) fol[k] |= 1u << b;
      if (g->cnt[k][b] == 0u) inv[k] |= 1u << b;
    }
  }
  masks(um_put(um_put(g->ln, tag), " follow"), fol);
  say(g);
  masks(um_put(um_put(g->ln, tag), " inv"), inv);
  say(g);
}

/* one output select: NS reads of every port, edges per pin */
static void code(gf_t *g, uint32_t r33, uint32_t r34, uint32_t c, uint32_t off, const char *tag) {
  uint32_t prev[NP], mv[NP], t, best = 0;
  g->api->fd_write(0x34, (uint16_t)((r34 & ~SEL) | c));
  g->api->fd_write(0x33, (uint16_t)((r33 & ~(GP0_OFF | GP0_LVL)) | off));
  g->api->delay_us(200);
  for (uint32_t k = 0; k < NP; k++) {
    prev[k] = REG32(BASE[k] + G_IDT);
    for (uint32_t b = 0; b < 16u; b++) g->edges[k][b] = 0;
  }
  t = g->api->ticks();
  for (uint32_t i = 0; i < NS; i++) {
    for (uint32_t k = 0; k < NP; k++) {
      uint32_t in = REG32(BASE[k] + G_IDT), x = (in ^ prev[k]) & g->mask[k];
      prev[k] = in;
      for (uint32_t b = 0; x; b++, x >>= 1)
        if ((x & 1u) && g->edges[k][b] < 0xFFFFu) g->edges[k][b]++;
    }
  }
  t = g->api->ticks() - t;
  for (uint32_t k = 0; k < NP; k++) {
    mv[k] = 0;
    for (uint32_t b = 0; b < 16u; b++) {
      if (g->edges[k][b] >= EDGE_MIN) mv[k] |= 1u << b;
      if (g->edges[k][b] > best) best = g->edges[k][b];
    }
  }
  char *p = um_int(um_put(g->ln, tag), (int32_t)c);
  p = masks(p, mv);
  p = um_int(um_put(p, " max="), (int32_t)best);
  um_int(um_put(p, " t="), (int32_t)t);
  say(g);
}

static int put_back(gf_t *g, uint32_t r33, uint32_t r34) {
  int same = 1;
  g->api->fd_write(0x34, (uint16_t)r34);
  g->api->fd_write(0x33, (uint16_t)r33);
  for (uint32_t k = 0; k < NP; k++) {
    REG32(BASE[k] + G_CFGR) = g->cfgr0[k];
    if (REG32(BASE[k] + G_CFGR) != g->cfgr0[k]) same = 0;
  }
  uint32_t n33 = g->api->fd_read(0x33), n34 = g->api->fd_read(0x34);
  if (n33 != r33 || n34 != r34) same = 0;
  char *p = um_hex(um_put(g->ln, "gf back r33="), n33, 4);
  p = um_hex(um_put(p, " r34="), n34, 4);
  um_put(p, same ? " ok" : " DIFFERS");
  say(g);
  return same;
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  gf_t *g = (gf_t *)ram;
  uint32_t r30, r33, r34;
  int rc = 0;
  char *p;

  if (ram_len < sizeof(gf_t)) return -4;
  g->api = api;
  r30 = api->fd_read(0x30);
  r33 = api->fd_read(0x33);
  r34 = api->fd_read(0x34);
  p = um_hex(um_put(g->ln, "gf found r30="), r30, 4);
  p = um_hex(um_put(p, " r33="), r33, 4);
  p = um_hex(um_put(p, " r34="), r34, 4);
  um_int(um_put(p, " hz="), (int32_t)api->rx_hz());
  say(g);
  ports(g);
  if (r30 & TX_BITS) {
    api->say("gf not in receive: nothing written");
    api->say("gf end -1");
    return -1;
  }

  /* inputs (mode 0) and analog pins (mode 3, made inputs for the run), less the skipped ones */
  for (uint32_t k = 0; k < NP; k++) {
    uint32_t m = REG32(BASE[k] + G_CFGR), in = 0, an = 0;
    g->cfgr0[k] = m;
    for (uint32_t b = 0; b < 16u; b++) {
      uint32_t mode = (m >> (2 * b)) & 3u;
      if ((SKIP[k] >> b) & 1u) continue;
      if (mode == 0u) in |= 1u << b;
      if (mode == 3u) an |= 3u << (2 * b);
    }
    g->mask[k] = in;
    for (uint32_t b = 0; b < 16u; b++)
      if ((an >> (2 * b)) & 3u) g->mask[k] |= 1u << b;
    if (an) REG32(BASE[k] + G_CFGR) = m & ~an;
  }
  masks(um_put(g->ln, "gf inputs"), g->mask);
  say(g);

  /* GP0 driven as a plain output: does it come back on our side? */
  api->fd_write(0x34, (uint16_t)(r34 & ~SEL));
  api->fd_write(0x33, (uint16_t)(r33 & ~GP0_OFF));
  if ((api->fd_read(0x33) & (GP0_OFF | 0x001Cu)) != (r33 & 0x001Cu)) {
    put_back(g, r33, r34);
    api->say("gf end -2");
    return -2;
  }
  follow(g, r33, 0, "gf");
  follow(g, r33, GP0_OFF, "gf ctl");
  for (uint32_t c = 0; c < 16u; c++) code(g, r33, r34, c, 0, "gf code=");
  code(g, r33, r34, 13u, GP0_OFF, "gf ctl code=");

  if (!put_back(g, r33, r34)) rc = -3;
  ports(g);
  p = um_int(um_put(g->ln, "gf end "), rc);
  say(g);
  return rc;
}
