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
     4. puts the radio's set-up back as at its end (ph_call from here), and calls the alarm's
        entry with the radio's own API table, as km_run does (dsb, isb);
     5. sets up and listens again when the alarm returns 0, or stops with the alarm's return
        when it is above 0.

   Version 2 (2026-12-18, PigAlarm's three asks in the handoff doc):
     - ticks: the receiver also calls the alarm with no packet (why PH_WHY_TICK, len 0, pay all 0,
       rssi now) about once a minute while nothing is being decoded, so the alarm can keep its
       heartbeat watch;
     - the keep area: PH_KEEP (32) bytes right after ph_t (ph_keep) that the receiver copies in
       before each call and back after it, all 0 at its start: the alarm's counts, its last
       packet (to drop an over's second copy), its heartbeat clock;
     - flags: the alarm sets PH_KEEP_SCREEN in its ph_t before it returns, and the receiver then
       draws nothing until its next packet, so the alarm's last screen stays up;
     - copies: the sender puts an alert twice in its over, back to back (pignus.c PIG16_COPIES),
       and nothing is heard while the alarm rings, so the second copy used to land in the ring.
       Now the receiver holds a good packet (ph_hold_*) and keeps listening until its copy is
       heard or PIG_ALARM_COPY_MS (one packet and half a second) has passed, then calls the alarm
       once, with the best copy's Es/N0 and RSSI and how many copies it heard (ph_t copies). A
       different packet inside that time hands the held one over at once and is held in its
       place. The cost: a packet whose copy never comes reaches the alarm one packet later.
   The work space starts after the keep area.

   The alarm is an ordinary signed module (K6_MODULE_NAME("PIGALARM")), installed UNPACKED
   (`k6_install.py run --install n --replaces PIGALARM`, the runner's mod.run "install" and
   "replaces", which name what the slot holds now: docs/k6-modules.md). It finds the block with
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
#define PH_VER 2u           /* 2 (2026-12-18, PigAlarm's asks): ticks, the keep area, flags */
#define PH_PAYLOAD 30u
#define PH_MIN_ROOM 256u    /* the least work space an alarm is given */
#define PH_LIB_BASE 0x110000u
#define PH_SLOT_BYTES 0x4000u
#define PH_SLOTS 32u
#define PH_KEEP 32u         /* the keep area's bytes, right after ph_t */

/* why: what the call is for */
#define PH_WHY_PACKET 0u    /* a good packet (len 30, pay, snr, rssi at the decode) */
#define PH_WHY_TICK 1u      /* no packet: the receiver's tick (PIG_ALARM_TICK_S, len 0; rssi now) */
/* flags: the alarm's answer, set in its ph_t before it returns */
#define PH_KEEP_SCREEN 1u   /* leave my screen up: the receiver draws nothing until its next packet */

typedef struct {
  char magic[4];            /* 'P' 'I' 'G' '6' */
  uint8_t ver;              /* PH_VER */
  uint8_t len;              /* payload bytes (30) */
  uint16_t room;            /* the bytes after this block the alarm may use */
  int16_t rssi_dbm;         /* REG_67 at the decode */
  int8_t snr;               /* Es/N0, dB (pr_t snr_q8 >> 8) */
  uint8_t chk;              /* the low byte of the sum of every byte above and of pay */
  uint8_t pay[PH_PAYLOAD];  /* the packet: PigAlarm's line, NUL padded (all 0 on a tick) */
  uint8_t why;              /* PH_WHY_* */
  uint8_t flags;            /* PH_KEEP_SCREEN ...: the alarm writes these, the receiver reads them */
  uint8_t copies;           /* the packet's copies heard in its over (1, 2 ...; 0 on a tick) */
  uint8_t spare[3];
} ph_t;                     /* 48 bytes; then the keep area (PH_KEEP bytes), then the work space */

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
   it and its keep area), or 0 when it runs on its own (*work, *room: all its scratch, 4-aligned).
   The alarm may write the block's flags (PH_KEEP_SCREEN) and its keep area (ph_keep), which the
   receiver holds for it from one call to the next (all 0 at the receiver's start). */
__attribute__((unused)) static ph_t *ph_get(const k6_api_t *api, uint8_t **work, uint32_t *room) {
  uint32_t n = 0;
  uint8_t *a = (uint8_t *)api->scratch(&n), *b = (uint8_t *)(((uint32_t)a + 3u) & ~3u);
  ph_t *h = (ph_t *)b;
  n -= n >= (uint32_t)(b - a) ? (uint32_t)(b - a) : n;
  if (n >= sizeof(ph_t) + PH_KEEP && h->magic[0] == 'P' && h->magic[1] == 'I' && h->magic[2] == 'G' &&
      h->magic[3] == '6' && h->ver == PH_VER && h->chk == ph_sum(h) && h->room <= n - sizeof(ph_t) - PH_KEEP) {
    *work = b + sizeof(ph_t) + PH_KEEP;
    *room = h->room;
    return h;
  }
  *work = b;
  *room = n;
  return 0;
}

/* The keep area: PH_KEEP bytes the receiver keeps between calls (the alarm's counts, its last
   packet, its heartbeat clock) */
__attribute__((unused)) static uint8_t *ph_keep(ph_t *h) { return (uint8_t *)h + sizeof(ph_t); }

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
  if (total < sizeof(ph_t) + PH_KEEP + PH_MIN_ROOM + ((code + 7u) & ~7u)) return PH_ROOM;
  return (int)code;
}

/* The receiver's packet in waiting: a good packet held until its over's next copy */
typedef struct {
  uint8_t pay[PH_PAYLOAD];
  int8_t snr;               /* the best copy's */
  uint8_t copies;           /* 0: nothing held */
  int16_t rssi_dbm;         /* the best copy's */
  uint32_t t;               /* ms at its first copy */
} ph_hold_t;

__attribute__((unused)) static void ph_hold_put(ph_hold_t *h, const uint8_t *pay, int snr, int rssi_dbm, uint32_t now) {
  uint32_t i;
  for (i = 0; i < PH_PAYLOAD; i++) h->pay[i] = pay[i];
  h->snr = (int8_t)(snr < -128 ? -128 : snr > 127 ? 127 : snr);
  h->rssi_dbm = (int16_t)rssi_dbm;
  h->copies = 1;
  h->t = now;
}

/* *d = *s, a byte at a time (a struct copy would call memcpy: no runtime in a module) */
__attribute__((unused)) static void ph_hold_copy(ph_hold_t *d, const ph_hold_t *s) {
  const uint8_t *a = (const uint8_t *)s;
  uint8_t *b = (uint8_t *)d;
  uint32_t i;
  for (i = 0; i < sizeof *d; i++) b[i] = a[i];
}

/* A good packet at now. 1 when *out (the caller's) is to go to the alarm now: this packet when
   wait_ms is 0; the held one with this as its copy (copies + 1, the better Es/N0 kept); or the
   held one when this one differs (which is then held in its place). 0: held, keep listening. */
__attribute__((unused)) static int ph_hold_add(ph_hold_t *h, const uint8_t *pay, int snr, int rssi_dbm,
                                               uint32_t now, uint32_t wait_ms, ph_hold_t *out) {
  uint32_t i, same = h->copies != 0;
  if (!wait_ms) {
    ph_hold_put(out, pay, snr, rssi_dbm, now);
    return 1;
  }
  for (i = 0; same && i < PH_PAYLOAD; i++) same = h->pay[i] == pay[i];
  if (same) {
    ph_hold_copy(out, h);
    if (out->copies < 255u) out->copies++;
    if (snr > out->snr) out->snr = (int8_t)(snr > 127 ? 127 : snr), out->rssi_dbm = (int16_t)rssi_dbm;
    h->copies = 0;
    return 1;
  }
  if (h->copies) {
    ph_hold_copy(out, h);
    ph_hold_put(h, pay, snr, rssi_dbm, now);
    return 1;
  }
  ph_hold_put(h, pay, snr, rssi_dbm, now);
  return 0;
}

/* 1 when the held packet's time is up (*out: it, and nothing held after) */
__attribute__((unused)) static int ph_hold_due(ph_hold_t *h, uint32_t now, uint32_t wait_ms, ph_hold_t *out) {
  if (!h->copies || now - h->t < wait_ms) return 0;
  ph_hold_copy(out, h);
  h->copies = 0;
  return 1;
}

/* Step 2, once the receiver has put its set-up back: run the alarm ph_check passed (hdr as it
   read it) from the scratch at base (4-aligned, total bytes), handing it pay (0: a tick, all 0),
   its copies heard and keep (PH_KEEP bytes the caller holds between calls: copied in before, back after). Its
   flags land in *flags. Overwrites everything there. The alarm's return, or PH_IO. */
__attribute__((unused)) static int ph_call(const k6_api_t *api, uint8_t *base, uint32_t total, uint32_t slot,
                                           const uint8_t *hdr, uint32_t why, const uint8_t *pay, int snr,
                                           int rssi_dbm, uint32_t copies, uint8_t *keep, uint8_t *flags) {
  typedef int (*entry_t)(const k6_api_t *);
  uint32_t code = (uint32_t)hdr[4] | (uint32_t)hdr[5] << 8, entry = (uint32_t)hdr[6] | (uint32_t)hdr[7] << 8, i,
           top = (total - code) & ~7u;           /* the code's place: 8-aligned, at the top */
  ph_t *b = (ph_t *)base;
  entry_t f;
  int r;
  *flags = 0;
  if (api->fl_read(PH_LIB_BASE + slot * PH_SLOT_BYTES + KM_HDR, base + top, code) != 0) return PH_IO;
  for (i = 0; i < sizeof(ph_t); i++) base[i] = 0;
  b->magic[0] = 'P', b->magic[1] = 'I', b->magic[2] = 'G', b->magic[3] = '6';
  b->ver = PH_VER;
  b->len = pay ? PH_PAYLOAD : 0u;
  b->room = (uint16_t)(top - sizeof(ph_t) - PH_KEEP);
  b->rssi_dbm = (int16_t)rssi_dbm;
  b->snr = (int8_t)(snr < -128 ? -128 : snr > 127 ? 127 : snr);
  for (i = 0; i < PH_PAYLOAD; i++) b->pay[i] = pay ? pay[i] : 0u;
  b->why = (uint8_t)why;
  b->copies = (uint8_t)(pay ? (copies > 255u ? 255u : copies) : 0u);
  b->chk = ph_sum(b);
  for (i = 0; i < PH_KEEP; i++) base[sizeof(ph_t) + i] = keep ? keep[i] : 0u;
  f = (entry_t)((uint32_t)(base + top + entry) | 1u);
  __asm volatile("dsb\n\tisb" ::: "memory");
  r = f(api);
  *flags = b->flags;
  if (keep)
    for (i = 0; i < PH_KEEP; i++) keep[i] = base[sizeof(ph_t) + i];
  return r;
}

/* Version 1's call: a packet (one copy), no keep area kept, the flags not read */
__attribute__((unused)) static int ph_go(const k6_api_t *api, uint8_t *base, uint32_t total, uint32_t slot,
                                         const uint8_t *hdr, const uint8_t *pay, int snr, int rssi_dbm) {
  uint8_t fl;
  return ph_call(api, base, total, slot, hdr, PH_WHY_PACKET, pay, snr, rssi_dbm, 1u, 0, &fl);
}
#endif
