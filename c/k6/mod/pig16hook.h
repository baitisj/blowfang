/* pig16hook: hand a decoded PigAlarm packet to an alarm module kept in the K6's SPI library,
   inside the receiver's own RAM (no base flash; PigAlarm's K6 notes, 2026-12-17).

   Why: the 16-FSK receiver (pig16rx.c, its pr_t state about 9 KB) and PigAlarm's alarm (latch,
   wheek, big font, heartbeat: about 9 KB of code) don't fit one 16.7 KB module block. They never
   need to run at once: PA11 is the receiver's audio input and the speaker's PWM, so the K6 can't
   listen while it rings. So the receiver, built with -D PIG_ALARM_SLOT=n, on each good packet:

     1. reads slot n's header and name (c/k6/k6_lib.h) into its stack (ph_check): 'K' '6' 'M' 1,
        an unpacked module (no LZ4, not a code page or a card deck), its API level within this
        image's, its entry inside its code, its name block "K6NM" + PIG_ALARM_NAME ("PIGALARM"),
        and room for it; when any of these fails it says so and just keeps listening;
     2. reads the alarm's code (fl_read, level 5) to the TOP of its scratch, over pr_t's buffers,
        which are idle while it rings (K6 modules are position-independent, no statics: k6_mod.h);
     3. writes the hand-off block ph_t at the scratch's start (4-aligned): the packet, its Es/N0
        and RSSI, and `room`, the bytes after the block the alarm may use;
     4. puts the radio's set-up back as at its end (ph_go from here), and calls the alarm's entry with the radio's own API table, as km_run does (dsb, isb);
     5. sets up and listens again when the alarm returns 0, or stops with the
        alarm's return when it is above 0.

   The alarm is an ordinary signed module (K6_MODULE_NAME("PIGALARM")), installed UNPACKED
   (`k6_install.py run --install n`, the runner's mod.run "install"). It finds the block with
   ph_get, which also serves a run on its own from the library (no block: all its scratch).
   A slot is written only by the core's install, which checks the image's tag under the radio's
   key and reads it back; a module can't check that tag (no key), so step 1's checks guard
   against an empty or wrong slot, not against a forged one.

   The alarm runs on the receiver's stack (one frame deeper: a few hundred bytes at most) and
   under the same watchdog rule (a base API call other than ms/ticks/delay_us/clock_get at
   least every 13 s). It must leave the radio's registers, PA11 and the amp as it found them
   (the receiver re-tunes and re-arms its own set-up after, either way).
   SPDX-License-Identifier: MIT */
#ifndef PIG16HOOK_H
#define PIG16HOOK_H
#include <stdint.h>
#include "../k6_mod.h"

#ifndef PIG_ALARM_NAME
#define PIG_ALARM_NAME "PIGALARM"
#endif
#define PH_VER 1u
#define PH_PAYLOAD 30u
#define PH_MIN_ROOM 256u    /* the least work space an alarm is given */
#define PH_LIB_BASE 0x110000u
#define PH_SLOT_BYTES 0x4000u
#define PH_SLOTS 32u

typedef struct {
  char magic[4];            /* 'P' 'I' 'G' '6' */
  uint8_t ver;              /* PH_VER */
  uint8_t len;              /* payload bytes (30) */
  uint16_t room;            /* the bytes after this block the alarm may use */
  int16_t rssi_dbm;         /* REG_67 at the decode */
  int8_t snr;               /* Es/N0, dB (pr_t snr_q8 >> 8) */
  uint8_t chk;              /* the low byte of the sum of every byte above and of pay */
  uint8_t pay[PH_PAYLOAD];  /* the packet: PigAlarm's line, NUL padded */
  uint8_t spare[6];
} ph_t;                     /* 48 bytes */

typedef char ph_size_check[sizeof(ph_t) == 48 ? 1 : -1];

enum {
  PH_EMPTY = -1,            /* nothing there, or not an unpacked runnable module */
  PH_NAME = -2,             /* a module, but not PIG_ALARM_NAME */
  PH_ROOM = -3,             /* its code and PH_MIN_ROOM don't fit the scratch */
  PH_IO = -4,               /* fl_read refused (an image without the SPI calls) */
  PH_LEVEL = -5             /* it needs a newer API than this image's */
};

static uint8_t ph_sum(const ph_t *b) {
  const uint8_t *p = (const uint8_t *)b;
  uint32_t i, s = 0;
  for (i = 0; i < 11u; i++) s += p[i];
  for (i = 0; i < PH_PAYLOAD; i++) s += b->pay[i];
  return (uint8_t)s;
}

/* The alarm's side: the hand-off block when a receiver called it (*work, *room: the bytes after
   it), or 0 when it runs on its own (*work, *room: all its scratch, 4-aligned) */
__attribute__((unused)) static const ph_t *ph_get(const k6_api_t *api, uint8_t **work, uint32_t *room) {
  uint32_t n = 0;
  uint8_t *a = (uint8_t *)api->scratch(&n), *b = (uint8_t *)(((uint32_t)a + 3u) & ~3u);
  const ph_t *h = (const ph_t *)b;
  n -= n >= (uint32_t)(b - a) ? (uint32_t)(b - a) : n;
  if (n >= sizeof(ph_t) && h->magic[0] == 'P' && h->magic[1] == 'I' && h->magic[2] == 'G' && h->magic[3] == '6' &&
      h->ver == PH_VER && h->chk == ph_sum(h) && h->room <= n - sizeof(ph_t)) {
    *work = b + sizeof(ph_t);
    *room = h->room;
    return h;
  }
  *work = b;
  *room = n;
  return 0;
}

/* The receiver's side, step 1, before it gives up anything: is slot `slot` an alarm it can run
   with total bytes of scratch? Reads the slot's header and name block into hdr (32 bytes, the
   caller's own: not the scratch). The alarm's code length, or a PH_* code. */
__attribute__((unused)) static int ph_check(const k6_api_t *api, uint32_t slot, uint32_t total, uint8_t *hdr) {
  static const char want[12] = PIG_ALARM_NAME;
  uint32_t code, entry, i;
  if (slot >= PH_SLOTS) return PH_EMPTY;
  if (api->level < 5 || api->fl_read(PH_LIB_BASE + slot * PH_SLOT_BYTES, hdr, 32u) != 0) return PH_IO;
  code = (uint32_t)hdr[4] | (uint32_t)hdr[5] << 8;
  entry = (uint32_t)hdr[6] | (uint32_t)hdr[7] << 8;
  if (hdr[0] != 'K' || hdr[1] != '6' || hdr[2] != 'M' || hdr[3] != KM_ABI || (hdr[13] & ~0x01u) != 0 ||
      code < 32u || entry >= code || (entry & 1u))
    return PH_EMPTY;
  if (hdr[12] > api->level) return PH_LEVEL;
  if (hdr[16] != 'K' || hdr[17] != '6' || hdr[18] != 'N' || hdr[19] != 'M') return PH_NAME;
  for (i = 0; i < 12u; i++)
    if (hdr[20 + i] != (uint8_t)want[i]) return PH_NAME;
  if (total < sizeof(ph_t) + PH_MIN_ROOM + ((code + 7u) & ~7u)) return PH_ROOM;
  return (int)code;
}

/* Step 2, once the receiver has put its set-up back: run the alarm ph_check passed (hdr as it
   read it) from the scratch at base (4-aligned, total bytes), handing it pay. Overwrites
   everything there. The alarm's return, or PH_IO. */
__attribute__((unused)) static int ph_go(const k6_api_t *api, uint8_t *base, uint32_t total, uint32_t slot,
                                         const uint8_t *hdr, const uint8_t *pay, int snr, int rssi_dbm) {
  typedef int (*entry_t)(const k6_api_t *);
  uint32_t code = (uint32_t)hdr[4] | (uint32_t)hdr[5] << 8, entry = (uint32_t)hdr[6] | (uint32_t)hdr[7] << 8, i,
           top = (total - code) & ~7u;           /* the code's place: 8-aligned, at the top */
  ph_t *b = (ph_t *)base;
  entry_t f;
  if (api->fl_read(PH_LIB_BASE + slot * PH_SLOT_BYTES + KM_HDR, base + top, code) != 0) return PH_IO;
  for (i = 0; i < sizeof(ph_t); i++) base[i] = 0;
  b->magic[0] = 'P', b->magic[1] = 'I', b->magic[2] = 'G', b->magic[3] = '6';
  b->ver = PH_VER;
  b->len = PH_PAYLOAD;
  b->room = (uint16_t)(top - sizeof(ph_t));
  b->rssi_dbm = (int16_t)rssi_dbm;
  b->snr = (int8_t)(snr < -128 ? -128 : snr > 127 ? 127 : snr);
  for (i = 0; i < PH_PAYLOAD; i++) b->pay[i] = pay[i];
  b->chk = ph_sum(b);
  f = (entry_t)((uint32_t)(base + top + entry) | 1u);
  __asm volatile("dsb\n\tisb" ::: "memory");
  return f(api);
}
#endif
