/* pig16tx.c: PigAlarm's 16-FSK sender (modem/pigfsk.py, docs/pigfsk.md) on the UV-5R Mini, for
 * the cross-band repeater: 440.850 MHz in with PL 100 Hz, 145.750 out, where the K6's PIG 16FSK
 * module (c/k6/mod/pig16rx.c) listens. A RAM module (level 4, image 7 on); nothing is flashed.
 *
 * The transmission, as modem/pigfsk.py's transmission() lays it out, all on one clock:
 *   PL only for PIG_LEAD_MS (the repeater opens), AG7EW in Morse (800 Hz, 25 wpm),
 *   then PIG_PACKETS packets, PIG_GAP_MS apart, then AG7EW again and PIG_TAIL_MS of PL.
 * The tones come from the chip's tone generator (REG_71, one word a symbol, REG_70 its level)
 * and the PL from its sub-audio generator (REG_51, REG_07, written after each key-up: the
 * image clears 0x51 there), the microphone off. The image keys
 * for at most 10 s at a time, so the module keys down and up again every PIG_KEY_MS without
 * stopping the clock: a symbol that straddles the change loses a few ms, which the code
 * absorbs, and the repeater's squelch never sees the gap.
 *
 * Lines (all start "pig16"):
 *   pig16 tx hz=440850000 n=160 pl=1000 pa=1 packets=2 bat=NNN
 *   pig16 key k=N at=MS rc=0          each keying (rc: tx_on's answer)
 *   pig16 sent ms=MS keys=N           the end (said keyed down)
 *   pig16 stop at=MS                  EXIT or the cable's stop, keyed down at once
 *
 *   -D PIG_TEXT="AG7EW PIG TEST"   the payload (30 bytes, padded with spaces)
 *   -D PIG_N=640                   160 quick (4.8 s, default: the final cut), 320 fast, 640 slow, 1280 slower
 *   -D PIG_PACKETS=1               -D PIG_HZ=440850000   -D PIG_PL=1000 (tenths of Hz, 0 none)
 *   -D PIG_PA=1                    the amplifier's step (0: the chip's leak only, a bench's worth;
 *                                  the image clamps it to the radio's own low power)
 *   -D PIG_TGAIN=0x2A              REG_70's tone level (deviation; 0x2A ~2.6 kHz on air,
 *                                  0x3C was 3.6 kHz and 4.7 kHz through the repeater)
 *   -D PIG_PLGAIN=0x4A             REG_51's PL level
 * Build: tools/mini_mod.py build ../mod/pig16tx.c --level 4 -o pig16tx.m5u
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../../../c/common/pigfsk_tx.h"

#if MM_NEED_LEVEL < 4
#error "build with --level 4 (the radio's own power limit and the battery)"
#endif
#ifndef PIG_TEXT
#define PIG_TEXT "AG7EW PIG TEST"
#endif
#ifndef PIG_N
#define PIG_N 160u
#endif
#ifndef PIG_PACKETS
#define PIG_PACKETS 1u
#endif
#ifndef PIG_HZ
#define PIG_HZ 440850000u
#endif
#ifndef PIG_PL
#define PIG_PL 1000u
#endif
#ifndef PIG_PA
#define PIG_PA 1u
#endif
#ifndef PIG_TGAIN
#define PIG_TGAIN 0x2Au
#endif
#ifndef PIG_PLGAIN
#define PIG_PLGAIN 0x4Au
#endif
#ifndef PIG_LEAD_MS
#define PIG_LEAD_MS 1000u
#endif
#ifndef PIG_GAP_MS
#define PIG_GAP_MS 500u
#endif
#ifndef PIG_TAIL_MS
#define PIG_TAIL_MS 300u
#endif
#ifndef PIG_KEY_MS
#define PIG_KEY_MS 9500u                 /* under the image's 10 s */
#endif
#if PIG_N != 160 && PIG_N != 320 && PIG_N != 640 && PIG_N != 1280
#error "PIG_N: 160, 320, 640 or 1280"
#endif

#define CW_WORD 8260u                    /* 0x71: 800 Hz */
#define CW_UNIT_MS 48u                   /* 25 wpm */
#define CW_N 52                          /* AG7EW in units, first in bit 0, 1 = tone (as fstv.c's cue) */
static const uint32_t CW_UNITS[2] = {0x5771771Du, 0x0001DD11u};
#define TONE_ON (0x8000u | (PIG_TGAIN << 8))

static const mm_api_t *A;
static uint32_t t_next, t_key, t_start, keys_n;
static int stopped;
static uint16_t on70 = 0xFFFFu, on71 = 0xFFFFu;

static void say_key(int rc) {
  char t[64], *p;
  p = mm_put(t, "pig16 key k=");
  p = mm_int(p, (int32_t)keys_n);
  p = mm_put(p, " at=");
  p = mm_int(p, (int32_t)((A->ticks() - t_start) / 10u));
  p = mm_put(p, " rc=");
  mm_int(p, rc);
  A->say_q(t);
}

/* the PL on the sub-audio generator (as mini_rf.c's CTCSS): after every keying, because the
   image's tx_on clears 0x51 and 0x52's top bits at each key-up (system/rf.c), and 0x51 and 0x07
   are the module's while keyed */
static void pl_on(void) {
  if (!PIG_PL) return;
  A->fd_write(0x51, (uint16_t)(0x9000u | PIG_PLGAIN));
  A->fd_write(0x07, (uint16_t)((PIG_PL * 206489u / 100000u) & 0x1FFFu));
}

/* key up (again): -> tx_on's answer */
static int key_up(void) {
  int rc = A->tx_on(10000u, PIG_PA);
  t_key = A->ticks();
  keys_n++;
  if (!rc) pl_on();
  on70 = on71 = 0xFFFFu;                 /* write the tone again after a keying */
  say_key(rc);
  return rc;
}

/* one piece of the transmission: REG_70/71 as given for ticks (100 us) on the clock. -> 0, or -1
   stopped (EXIT, the cable, or a keying refused) */
static int emit(uint32_t ticks, uint16_t r70, uint16_t r71) {
  uint32_t n = 0;
  if (stopped) return -1;
  if (A->ticks() - t_key >= PIG_KEY_MS * 10u) {
    A->tx_off();
    if (key_up()) {
      stopped = 1;
      return -1;
    }
  }
  if (r71 != on71) A->fd_write(0x71, on71 = r71);
  if (r70 != on70) A->fd_write(0x70, on70 = r70);
  t_next += ticks;
  while ((int32_t)(A->ticks() - t_next) < 0) {
    if ((++n & 63u) == 0 && ((A->keys() & 0xFFu) == MM_KEY_EXIT || A->poll())) {
      stopped = 1;
      return -1;
    }
    A->delay_us(200);
  }
  return 0;
}

/* silence (PL only) for ms, in pieces so a keying can come between them */
static int quiet(uint32_t ms) {
  while (ms) {
    uint32_t m = ms > 100u ? 100u : ms;
    if (emit(m * 10u, 0, on71 == 0xFFFFu ? 0 : on71)) return -1;
    ms -= m;
  }
  return 0;
}

static int cw_id(void) {
  int i;
  for (i = 0; i < CW_N; i++)
    if (emit(CW_UNIT_MS * 10u, (CW_UNITS[i >> 5] >> (i & 31) & 1u) ? 0xBC00u : 0, CW_WORD)) return -1;
  return 0;
}

static int packet(const uint8_t *sym, const uint16_t *word) {
  uint32_t i;
  for (i = 0; i < PFT_NSYM; i++)          /* n / 8000 s = n x 5 / 4 ticks: whole for 160 and up */
    if (emit(PIG_N * 5u / 4u, TONE_ON, word[sym[i]])) return -1;
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char text[] = PIG_TEXT;
  uint8_t pay[PFT_PAYLOAD], sym[PFT_NSYM];
  uint16_t word[16], r51, r07;
  const char *l[4] = {"PIG 16FSK TX", "440.850 PL 100", "", "EXIT: STOP"};
  char t[96], *p;
  uint32_t i, k;
  int rc = 0;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;
  for (i = 0; i < PFT_PAYLOAD; i++) pay[i] = i < sizeof(text) - 1u ? (uint8_t)text[i] : (uint8_t)' ';
  pft_symbols(pay, sym);
  for (k = 0; k < 16u; k++) word[k] = pft_bk_word(k, PIG_N);

  p = mm_put(t, "pig16 tx hz=");
  p = mm_int(p, (int32_t)PIG_HZ);
  p = mm_put(p, " n=");
  p = mm_int(p, (int32_t)PIG_N);
  p = mm_put(p, " pl=");
  p = mm_int(p, (int32_t)PIG_PL);
  p = mm_put(p, " pa=");
  p = mm_int(p, (int32_t)PIG_PA);
  p = mm_put(p, " packets=");
  p = mm_int(p, (int32_t)PIG_PACKETS);
  p = mm_put(p, " bat=");
  mm_int(p, (int32_t)api->batt());
  api->say(t);

  api->tune(PIG_HZ, 1);
  r51 = api->fd_read(0x51);
  r07 = api->fd_read(0x07);
  api->fd_write(0x70, 0);
  api->fd_write(0x71, 0);
  l[2] = "SENDING";
  api->lines(l, 4);
  t_start = t_next = api->ticks();
  if (key_up()) {
    stopped = 1;
  } else {
    t_next = api->ticks();
    if (!quiet(PIG_LEAD_MS) && !cw_id() && !quiet(300u)) {
      for (i = 0; i < PIG_PACKETS; i++) {
        if (i && quiet(PIG_GAP_MS)) break;
        if (packet(sym, word)) break;
      }
      if (!stopped && !quiet(300u) && !cw_id()) quiet(PIG_TAIL_MS);
    }
  }
  api->fd_write(0x70, 0);
  api->tx_off();
  api->fd_write(0x71, 0);
  api->fd_write(0x51, r51);
  api->fd_write(0x07, r07);
  api->tune(PIG_HZ, 1);
  p = mm_put(t, stopped ? "pig16 stop at=" : "pig16 sent ms=");
  p = mm_int(p, (int32_t)((api->ticks() - t_start) / 10u));
  p = mm_put(p, " keys=");
  mm_int(p, (int32_t)keys_n);
  api->say(t);
  l[2] = stopped ? "STOPPED" : "SENT";
  api->lines(l, 4);
  rc = stopped ? -2 : (int)PIG_PACKETS;
  return rc;
}
