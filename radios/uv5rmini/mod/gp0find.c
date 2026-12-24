/* gp0find.c: where does the BK4829's GP0 line go on the Mini? (docs/mic.md, the per-radio plan)
 *
 * On the K6 the RF chip's GP0 pin reaches an MCU input (PB1), and GP0 can carry the chip's own
 * microphone converter as a 1-bit stream (register 0x34 code 12, Tyler Carr's flux_radio PR 46):
 * the K6's mic input. Nobody knows yet whether GP0 reaches the Mini's AC695N at all. This module
 * looks, with nothing keyed, the cable in and no hands:
 *
 *   1. as found: registers 0x30, 0x33, 0x34 and every port's OUT IN DIR DIE PU PD ("gf found",
 *      "gf port");
 *   2. follow: GP0 is driven (register 0x33 bit 8 clear) as a plain output (0x34 code 0, the
 *      level from 0x33 bit 0) through a 63-step m-sequence, and every MCU input pin is read after
 *      each step. A pin wired to GP0 agrees all 63 times ("gf follow"), or disagrees all 63
 *      times through an inverter ("inv"). The same pattern with GP0 not driven is the control
 *      ("gf ctl follow": must come out empty);
 *   3. codes: each of 0x34's sixteen output selects in turn, GP0 driven, NS reads of every input
 *      in a tight loop: the pins that moved at least EDGE_MIN times and the ones last read high
 *      ("gf code"). On the K6 (0x4819) codes 12 to 14 gave a bitstream of about 340,000 edges a
 *      100 ms and 15 a 13 MHz clock; code 1 is a steady high. Control: code 13 with GP0 not
 *      driven ("gf ctl code");
 *   4. everything put back as found and read back ("gf back"), then "gf end".
 *
 * Inputs only: a pin the image drives (DIR 0) is never turned round, and its IN says nothing.
 * An input whose digital input is off (an analog pin) has it switched on for the run and put
 * back. The chip's bus (PC0, PC1, PA10) is left alone.
 *
 * Register 0x33 is refused by fd_write (it holds this board's path switches, pins 3 to 5), so
 * bits 8 and 0 (GP0's enable and level) are written over the chip's bus pins, the way
 * micprobe.c writes 0x30's mic bits: every other bit of 0x33 is written back exactly as read, so
 * the path switches never move. Only in receive (0x30 = 0xBFF1) with the amplifier idle; nothing
 * transmits. 0x34's low nibble goes through fd_write. GP0 is driven for well under a second in
 * all; a pin of ours that drives the same line (none is known) would fight it only that long.
 *
 * Level 1 (fd_read, fd_write, delay_us, poll). Returns 0, or -1 not in receive (nothing written),
 * -2 a write to 0x33 did not read back (put back as found first).
 * Build: tools/mini_mod.py build ../mod/gp0find.c -o gp0find.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef NS
#define NS 4096u                        /* reads of the ports for each code */
#endif
#ifndef EDGE_MIN
#define EDGE_MIN 4u                     /* edges in NS reads that count as moving */
#endif
#ifndef STEP_US
#define STEP_US 100u                    /* the follow test's settle after each step */
#endif

#ifndef REG32                           /* mod/host/gp0find_host.c puts the ports in a model */
#define REG32(a) (*(volatile uint32_t *)(a))
#endif
#define PORT(b, o) REG32((b) + (o))
#define P_OUT 0x00u
#define P_IN  0x04u
#define P_DIR 0x08u
#define P_DIE 0x0Cu
#define P_PU  0x10u
#define P_PD  0x14u
#define PA 0x1E5000u
#define PB 0x1E5040u
#define PC 0x1E5080u
#define USB_CON0 REG32(0x1E5100u)
#define USB_CON1 REG32(0x1E5104u)

/* the BK4829's bus (system/rf.c): chip select PC1, clock PA10, data PC0 */
#define BUS_CS 1u
#define BUS_CLK 10u
#define BUS_DATA 0u
#define STATE_RX 0xBFF1u
#define GP0_OFF (1u << 8)               /* register 0x33: 1 = GP0 not driven */
#define GP0_LVL 1u                      /* register 0x33: GP0's level as a plain output */
#define SEL 0x000Fu                     /* register 0x34: GP0's output select */

#define NP 3u
static const uint32_t BASE[NP] = {
  PA,
  PB,
  PC,
};
static const uint32_t SKIP[NP] = {      /* the chip's bus */
  1u << BUS_CLK,
  0u,
  (1u << BUS_CS) | (1u << BUS_DATA),
};

static const mm_api_t *A;
static uint32_t mask[NP];               /* the inputs looked at */
static uint32_t die0[NP];               /* DIE as found */
static uint8_t cnt[NP][16];
static uint16_t edges[NP][16];
static char ln[160];

static void say(void) { A->say(ln); }

static char *masks(char *p, const char *tag, const uint32_t *m) {
  p = mm_put(p, tag);
  for (uint32_t k = 0; k < NP; k++) {
    p = mm_put(p, k ? " " : "");
    *p++ = (char)('a' + k);
    *p++ = '=';
    p = mm_hex(p, m[k] & 0xFFFFu, 4);
  }
  *p = 0;
  return p;
}

/* ---- register 0x33 over the chip's bus (micprobe.c's bus_write) ---- */
#ifndef GF_HOST
static void bus_pin(uint32_t port, uint32_t pin, int level) {
  uint32_t m = 1u << pin;
  if (level) PORT(port, P_OUT) |= m;
  else PORT(port, P_OUT) &= ~m;
  PORT(port, P_DIR) &= ~m;
}

static void bus_write(uint32_t reg, uint32_t v) {
  uint32_t word = (reg & 0x7Fu) << 16 | (v & 0xFFFFu);
  bus_pin(PC, BUS_CS, 0);
  A->delay_us(3);
  for (int i = 23; i >= 0; i--) {
    bus_pin(PA, BUS_CLK, 0);
    bus_pin(PC, BUS_DATA, (word >> i) & 1u);
    A->delay_us(3);
    bus_pin(PA, BUS_CLK, 1);
    A->delay_us(3);
  }
  bus_pin(PC, BUS_CS, 1);
  A->delay_us(3);
  bus_pin(PA, BUS_CLK, 0);
  bus_pin(PC, BUS_DATA, 0);
}
#endif

static void ports(void) {
  for (uint32_t k = 0; k < NP; k++) {
    char *p = mm_put(ln, "gf port ");
    *p++ = (char)('a' + k);
    *p = 0;
    p = mm_hex(mm_put(p, " out="), PORT(BASE[k], P_OUT), 4);
    p = mm_hex(mm_put(p, " in="), PORT(BASE[k], P_IN), 4);
    p = mm_hex(mm_put(p, " dir="), PORT(BASE[k], P_DIR), 4);
    p = mm_hex(mm_put(p, " die="), PORT(BASE[k], P_DIE), 4);
    p = mm_hex(mm_put(p, " pu="), PORT(BASE[k], P_PU), 4);
    mm_hex(mm_put(p, " pd="), PORT(BASE[k], P_PD), 4);
    say();
  }
  char *p = mm_hex(mm_put(ln, "gf usb con0="), USB_CON0, 8);
  mm_hex(mm_put(p, " con1="), USB_CON1, 8);
  say();
}

/* the follow test: 63 steps of x^6 + x^5 + 1 on GP0's level, `off` = GP0 not driven (control) */
static void follow(uint32_t r33, uint32_t off, const char *tag) {
  uint32_t lfsr = 0x3Fu, fol[NP], inv[NP], most[NP];
  for (uint32_t k = 0; k < NP; k++)
    for (uint32_t b = 0; b < 16u; b++) cnt[k][b] = 0;
  for (uint32_t i = 0; i < 63u; i++) {
    uint32_t bit = lfsr & 1u, nb = ((lfsr >> 5) ^ (lfsr >> 4)) & 1u;
    lfsr = (lfsr >> 1) | (nb << 5);
    bus_write(0x33, (r33 & ~(GP0_OFF | GP0_LVL)) | off | bit);
    A->delay_us(STEP_US);
    for (uint32_t k = 0; k < NP; k++) {
      uint32_t in = PORT(BASE[k], P_IN);
      for (uint32_t b = 0; b < 16u; b++)
        if (((in >> b) & 1u) == bit) cnt[k][b]++;
    }
  }
  for (uint32_t k = 0; k < NP; k++) {
    fol[k] = inv[k] = most[k] = 0;
    for (uint32_t b = 0; b < 16u; b++) {
      if (!((mask[k] >> b) & 1u)) continue;
      if (cnt[k][b] == 63u) fol[k] |= 1u << b;
      if (cnt[k][b] == 0u) inv[k] |= 1u << b;
      if (cnt[k][b] >= 56u || cnt[k][b] <= 7u) most[k] |= 1u << b;
    }
  }
  char *p = mm_put(ln, tag);
  p = masks(p, " follow ", fol);
  p = masks(p, " inv ", inv);
  masks(p, " most ", most);
  say();
}

/* one output select: NS reads of every port, edges per pin */
static void code(uint32_t r33, uint32_t r34, uint32_t c, uint32_t off, const char *tag) {
  uint32_t prev[NP], mv[NP], hi[NP], t;
  A->fd_write(0x34, (r34 & ~SEL) | c);
  bus_write(0x33, (r33 & ~(GP0_OFF | GP0_LVL)) | off);
  A->delay_us(200);
  for (uint32_t k = 0; k < NP; k++) {
    prev[k] = PORT(BASE[k], P_IN);
    for (uint32_t b = 0; b < 16u; b++) edges[k][b] = 0;
  }
  t = A->ticks();
  for (uint32_t i = 0; i < NS; i++) {
    for (uint32_t k = 0; k < NP; k++) {
      uint32_t in = PORT(BASE[k], P_IN), x = (in ^ prev[k]) & mask[k];
      prev[k] = in;
      for (uint32_t b = 0; x; b++, x >>= 1)
        if ((x & 1u) && edges[k][b] < 0xFFFFu) edges[k][b]++;
    }
  }
  t = A->ticks() - t;
  for (uint32_t k = 0; k < NP; k++) {
    mv[k] = 0;
    hi[k] = prev[k] & mask[k];
    for (uint32_t b = 0; b < 16u; b++)
      if (edges[k][b] >= EDGE_MIN) mv[k] |= 1u << b;
  }
  char *p = mm_int(mm_put(ln, tag), (int32_t)c);
  p = masks(p, " edges ", mv);
  p = masks(p, " hi ", hi);
  p = mm_int(mm_put(p, " t100us="), (int32_t)t);
  /* the busiest pin's edge count, for a rate */
  uint32_t best = 0;
  for (uint32_t k = 0; k < NP; k++)
    for (uint32_t b = 0; b < 16u; b++)
      if (edges[k][b] > best) best = edges[k][b];
  mm_int(mm_put(p, " max="), (int32_t)best);
  say();
}

static int put_back(uint32_t r33, uint32_t r34) {
  A->fd_write(0x34, r34);
  bus_write(0x33, r33);
  for (uint32_t k = 0; k < NP; k++) PORT(BASE[k], P_DIE) = die0[k];
  uint32_t n33 = A->fd_read(0x33), n34 = A->fd_read(0x34);
  char *p = mm_hex(mm_put(ln, "gf back r33="), n33, 4);
  p = mm_hex(mm_put(p, " r34="), n34, 4);
  mm_put(p, n33 == r33 && n34 == r34 ? " ok" : " DIFFERS");
  say();
  return n33 == r33 && n34 == r34;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  uint32_t r30, r33, r34, r36;
  int rc = 0;
  char *p;

  (void)ram;
  (void)ram_len;
  A = api;
  r30 = api->fd_read(0x30);
  r33 = api->fd_read(0x33);
  r34 = api->fd_read(0x34);
  r36 = api->fd_read(0x36);
  p = mm_hex(mm_put(ln, "gf found r30="), r30, 4);
  p = mm_hex(mm_put(p, " r33="), r33, 4);
  p = mm_hex(mm_put(p, " r34="), r34, 4);
  p = mm_hex(mm_put(p, " r36="), r36, 4);
  mm_int(mm_put(p, " hz="), (int32_t)api->rx_hz());
  say();
  ports();
  if (r30 != STATE_RX || (r36 & 0x0080u)) {
    api->say("gf not in receive: nothing written");
    api->say("gf end -1");
    return -1;
  }

  for (uint32_t k = 0; k < NP; k++) {
    mask[k] = PORT(BASE[k], P_DIR) & ~SKIP[k] & 0xFFFFu;
    die0[k] = PORT(BASE[k], P_DIE);
  }
  p = masks(mm_put(ln, "gf inputs"), " ", mask);
  say();
  for (uint32_t k = 0; k < NP; k++) PORT(BASE[k], P_DIE) = die0[k] | mask[k];

  /* GP0 driven as a plain output: does it come back on our side? */
  api->fd_write(0x34, r34 & ~SEL);
  bus_write(0x33, r33 & ~GP0_OFF);
  if ((api->fd_read(0x33) & (GP0_OFF | 0x3838u)) != (r33 & 0x3838u)) {
    put_back(r33, r34);
    api->say("gf end -2");
    return -2;
  }
  follow(r33, 0, "gf");
  api->poll();
  follow(r33, GP0_OFF, "gf ctl");
  api->poll();

  for (uint32_t c = 0; c < 16u; c++) {
    code(r33, r34, c, 0, "gf code=");
    api->poll();
  }
  code(r33, r34, 13u, GP0_OFF, "gf ctl code=");

  if (!put_back(r33, r34)) rc = -2;
  ports();
  p = mm_int(mm_put(ln, "gf end "), rc);
  say();
  return rc;
}
