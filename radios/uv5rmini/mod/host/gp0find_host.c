/* gp0find_host.c: mod/gp0find.c on the PC against a model of the Mini's ports and the BK4829's
 * GP0 pin, wired three ways: to no MCU pin, straight to PB1 (an analog pin with its digital input
 * off, as found), and through an inverter to PC4. A noisy input (PA3, moving on its own) stands
 * in for a line that moves whatever GP0 does. Checks:
 *   - the follow test names the wired pin (inv for the inverter) and nothing else, and its
 *     control (GP0 not driven) names nothing;
 *   - the code sweep shows the wired pin moving at codes 12 to 15 and steady at 0, 1 and 10, the
 *     noisy pin moving at every code and in the control, and the wired pin still in the control;
 *   - register 0x33's path switches (pins 3, 4, 5) are never written other than as found, only
 *     0x33 goes over the bus, 0x34 only through fd_write, and both read back as found at the end;
 *     every port's DIE is put back as found;
 *   - not in receive: nothing written, -1.
 *   cc -std=c99 -Wall -Wextra -Werror -I radios/uv5rmini/mod radios/uv5rmini/mod/host/gp0find_host.c
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GF_HOST 1
static volatile uint32_t *host_reg(uint32_t a);
#define REG32(a) (*host_reg(a))
static void bus_write(uint32_t reg, uint32_t v);
#include "../gp0find.c"

enum { WIRE_NONE, WIRE_PB1, WIRE_PC4_INV };

static int wire, fails;
static uint16_t chip[0x80];
static uint16_t r33_found;
static uint32_t port[3][6];             /* OUT IN DIR DIE PU PD */
static uint32_t die_found[3];
static uint32_t noise = 0xACE1u, reads, now_ticks;
static char said[64][200];
static int nsaid;

static void fail(const char *why) {
  printf("FAIL: %s\n", why);
  fails++;
}

static uint32_t rnd(void) {
  noise = (noise >> 1) ^ ((0u - (noise & 1u)) & 0xB400u);
  return noise & 1u;
}

/* GP0's level now, or -1 when it is not driven */
static int gp0(void) {
  uint32_t c = chip[0x34] & 0xFu;
  if (chip[0x33] & 0x100u) return -1;
  reads++;
  switch (c) {
  case 0: return chip[0x33] & 1u;
  case 1: case 10: return 1;
  case 9: case 11: return (reads / 300u) & 1u;
  case 12: case 13: case 14: return (int)rnd();
  case 15: return reads & 1u;
  default: return 0;
  }
}

static void ports_in(uint32_t k) {
  uint32_t in = port[k][P_OUT / 4] & ~port[k][P_DIR / 4];      /* outputs read as driven */
  int g = gp0();
  if (k == 0 && (port[0][P_DIE / 4] >> 3) & 1u && rnd()) in |= 1u << 3;
  if (wire == WIRE_PB1 && k == 1) {
    int lv = g < 0 ? (int)((port[1][P_PU / 4] >> 1) & 1u) : g;
    if ((port[1][P_DIE / 4] >> 1) & 1u && lv) in |= 1u << 1;
  }
  if (wire == WIRE_PC4_INV && k == 2) {
    int lv = g < 0 ? 0 : !g;
    if ((port[2][P_DIE / 4] >> 4) & 1u && lv) in |= 1u << 4;
  }
  port[k][P_IN / 4] = in;
}

static uint32_t usb[2];
static uint32_t junk;

static volatile uint32_t *host_reg(uint32_t a) {
  static const uint32_t base[3] = {PA, PB, PC};
  for (uint32_t k = 0; k < 3; k++)
    if (a >= base[k] && a < base[k] + 0x18u) {
      uint32_t o = (a - base[k]) / 4u;
      if (o == P_IN / 4) ports_in(k);
      return &port[k][o];
    }
  if (a == 0x1E5100u) return &usb[0];
  if (a == 0x1E5104u) return &usb[1];
  fail("a register outside the ports");
  return &junk;
}

static void bus_write(uint32_t reg, uint32_t v) {
  if (reg != 0x33u) fail("the bus took a register other than 0x33");
  if ((v & 0x3838u) != (r33_found & 0x3838u)) fail("0x33's path switches moved");
  if ((v & ~0x0101u) != (r33_found & ~0x0101u)) fail("0x33 changed outside GP0's two bits");
  chip[0x33] = (uint16_t)v;
}

static void h_say(const char *s) {
  printf("%s\n", s);
  if (nsaid < 64) snprintf(said[nsaid++], sizeof said[0], "%s", s);
}
static uint32_t h_ticks(void) { return now_ticks += 3u; }
static uint16_t h_fd_read(uint8_t reg) { return chip[reg & 0x7Fu]; }
static int h_fd_write(uint8_t reg, uint16_t v) {
  if (reg == 0x30u || reg == 0x33u || reg == 0x36u || reg == 0x37u) return -1;
  if (reg != 0x34u) fail("fd_write to a register other than 0x34");
  chip[reg] = v;
  return 0;
}
static void h_delay_us(uint32_t us) { now_ticks += us / 100u; }
static void h_tune(uint32_t hz, int wide) { (void)hz; (void)wide; fail("tune"); }
static uint32_t h_rx_hz(void) { return 440850000u; }
static uint32_t h_ms(void) { return now_ticks / 10u; }
static int h_poll(void) { return 0; }

static const char *line(const char *head) {
  for (int i = 0; i < nsaid; i++)
    if (!strncmp(said[i], head, strlen(head))) return said[i];
  return "";
}

static void expect(const char *head, const char *part) {
  const char *l = line(head);
  if (!strstr(l, part)) {
    printf("FAIL: \"%s\" lacks \"%s\" (line: %s)\n", head, part, l);
    fails++;
  }
}

static void reset(int w, uint16_t r30) {
  static const uint32_t init[3][6] = {
    /* OUT     IN  DIR     DIE     PU      PD */
    {0x23C8u, 0u, 0xD83Fu, 0xD83Fu, 0x5010u, 0u},      /* PA10 is the bus clock (an output) */
    {0x04B0u, 0u, 0xF84Eu, 0xF84Cu, 0x0800u, 0u},      /* PB1 an input, its digital input off */
    {0x0002u, 0u, 0xFF7Cu, 0xFF7Cu, 0x003Cu, 0u},      /* PC0/PC1 the bus (outputs) */
  };
  memcpy(port, init, sizeof port);
  for (int k = 0; k < 3; k++) die_found[k] = port[k][P_DIE / 4];
  memset(chip, 0, sizeof chip);
  chip[0x00] = 0x4829u;
  chip[0x30] = r30;
  chip[0x33] = r33_found = 0xC720u;     /* 0xFF00 out of reset, then the image's receive path */
  chip[0x36] = 0x0022u;
  wire = w;
  nsaid = 0;
}

static int run(void) {
  mm_api_t api;
  memset(&api, 0, sizeof api);
  api.abi = MM_ABI;
  api.level = 1;
  api.say = h_say;
  api.ticks = h_ticks;
  api.fd_read = h_fd_read;
  api.fd_write = h_fd_write;
  api.delay_us = h_delay_us;
  api.tune = h_tune;
  api.rx_hz = h_rx_hz;
  api.ms = h_ms;
  api.poll = h_poll;
  return mm_main(&api, 0, 0);
}

static void ends_clean(void) {
  if (chip[0x33] != r33_found || chip[0x34] != 0) fail("0x33/0x34 not put back");
  for (int k = 0; k < 3; k++)
    if (port[k][P_DIE / 4] != die_found[k]) fail("DIE not put back");
  expect("gf back", " ok");
  expect("gf end", "gf end 0");
}

int main(void) {
  printf("-- not in receive\n");
  reset(WIRE_PB1, 0x0000u);
  if (run() != -1) fail("not in receive: rc");
  if (chip[0x33] != r33_found) fail("not in receive: 0x33 written");
  expect("gf end", "gf end -1");

  printf("-- GP0 wired to no pin\n");
  reset(WIRE_NONE, 0xBFF1u);
  if (run() != 0) fail("none: rc");
  expect("gf follow", "follow a=0000 b=0000 c=0000 inv a=0000 b=0000 c=0000");
  expect("gf ctl follow", "follow a=0000 b=0000 c=0000 inv a=0000 b=0000 c=0000");
  expect("gf code=13 ", "edges a=0008 b=0000 c=0000");
  expect("gf ctl code=13", "edges a=0008 b=0000 c=0000");
  ends_clean();

  printf("-- GP0 wired to PB1 (digital input off as found)\n");
  reset(WIRE_PB1, 0xBFF1u);
  if (run() != 0) fail("pb1: rc");
  expect("gf inputs", "b=f84e");     /* PB1 among the inputs */
  expect("gf follow", "follow a=0000 b=0002 c=0000 inv a=0000 b=0000 c=0000");
  expect("gf ctl follow", "follow a=0000 b=0000 c=0000 inv a=0000 b=0000 c=0000");
  expect("gf code=0 ", "edges a=0008 b=0000 c=0000");
  expect("gf code=1 ", "edges a=0008 b=0000 c=0000 hi a=");
  expect("gf code=1 ", " b=0002");
  expect("gf code=12 ", "edges a=0008 b=0002 c=0000");
  expect("gf code=13 ", "edges a=0008 b=0002 c=0000");
  expect("gf code=15 ", "edges a=0008 b=0002 c=0000");
  expect("gf ctl code=13", "edges a=0008 b=0000 c=0000");
  ends_clean();

  printf("-- GP0 through an inverter to PC4\n");
  reset(WIRE_PC4_INV, 0xBFF1u);
  if (run() != 0) fail("pc4: rc");
  expect("gf follow", "follow a=0000 b=0000 c=0000 inv a=0000 b=0000 c=0010");
  expect("gf code=14 ", "edges a=0008 b=0000 c=0010");
  ends_clean();

  printf(fails ? "gp0find_host: %d FAILED\n" : "gp0find_host: all passed\n", fails);
  return fails != 0;
}
