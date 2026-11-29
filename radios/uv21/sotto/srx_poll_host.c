/* srx_poll_host: [S12] sottorx_core.h's srx_poll against a scripted BK4829 FSK receiver on this
   machine, for tests/test_uv21_sotto.py.

   The chip's model: once armed it may raise a stray RX-done with no sync while it sits on noise or
   the lead-in (the K6 pager counted these as idle_rd; on the K6, re-arming on one landed in the
   first packet's preamble and lost it: first packet 7/20, 20/20 with idlekeep). A CLR_RX write to
   REG_59 drops the bit lock the preamble built, so a re-arm inside the PREAMBLE_MS before a sync
   loses that packet. Then the sync, the packet's words through the FIFO at the baud rate
   (almost-full at SR_THR words) and its RX-done.

   argv[1]: ms from arming to the stray RX-done (0: none). argv[2]: ms from arming to the sync.
   Prints "syncs=N got=B rearm_in_preamble=R". SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include "../mod/sottorx_core.h"

#define PREAMBLE_MS (16u * 8u * 1000u / SR_BAUD)  /* 16 bytes of 0x55 */

static uint32_t now_ms, t_stray, t_sync, t_last_clr = 0xFFFFFFFFu;
static int stray_done, synced, lost, words_out, irq_line;
static uint16_t flags, latched, en;
static int rearm_in_preamble;

static uint32_t f_ms(void) { return now_ms; }
static uint32_t f_ticks(void) { return now_ms * 10u; }
static void f_say(const char *s) { (void)s; }
static void f_delay(uint32_t us) { (void)us; }
static void f_tune(uint32_t hz, int wide) { (void)hz, (void)wide; }

static void raise(uint16_t f) {
  if (en & f) flags |= f, irq_line = 1;
}

static uint16_t f_read(uint8_t r) {
  if (r == SRX_REG_STATUS) return (uint16_t)irq_line;
  if (r == SRX_REG_IRQ_FLAGS) return latched;
  if (r == SRX_REG_FIFO) return (uint16_t)(0xA9A9u + words_out++);
  return 0;
}

static int f_write(uint8_t r, uint16_t v) {
  if (r == SRX_REG_IRQ_FLAGS) latched = flags, flags = 0, irq_line = 0;
  if (r == SRX_REG_IRQ_EN) en = v;
  if (r == SRX_REG_FSK_CTRL && (v & SRX_CTRL_CLR_RX)) {
    t_last_clr = now_ms;
    if (!synced && now_ms + PREAMBLE_MS >= t_sync && now_ms < t_sync) rearm_in_preamble++, lost = 1;
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc < 3) return 2;
  t_stray = (uint32_t)atoi(argv[1]), t_sync = (uint32_t)atoi(argv[2]);
  um_api_t api = {0};
  api.abi = UM_ABI, api.level = UM_LEVEL;
  api.say = f_say, api.ticks = f_ticks, api.fd_read = f_read, api.fd_write = f_write;
  api.delay_us = f_delay, api.tune = f_tune, api.ms = f_ms;
  static srx_t s;
  srx_arm(&api, &s, 440850000u);
  uint32_t word_ms = SRX_WORD_US / 1000u + 1u, t_word = 0;
  int words = SR_LEN / 2, sent = 0, got = -1;
  for (now_ms = 1; now_ms < t_sync + 4u * SRX_PKT_MS && got < 0; now_ms++) {
    if (t_stray && now_ms == t_stray && !stray_done) stray_done = 1, raise(SRX_IRQ_RX_DONE);
    if (now_ms == t_sync && !lost) synced = 1, raise(SRX_IRQ_RX_SYNC), t_word = now_ms;
    if (synced && sent < words && now_ms - t_word >= word_ms) {
      t_word = now_ms, sent++;
      if (sent % SR_THR == 0) raise(SRX_IRQ_RX_FULL);
      if (sent == words) raise(SRX_IRQ_RX_DONE);
    }
    if (srx_poll(&api, &s)) got = s.got;
  }
  printf("syncs=%u got=%d rearm_in_preamble=%d\n", (unsigned)s.syncs, got, rearm_in_preamble);
  return 0;
}
